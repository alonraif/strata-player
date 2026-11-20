#pragma once
// Bounded queues between the pipeline threads. Private to lpcore.
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include "FFUtil.h"
#include "Frames.h"

namespace lp::detail {

struct PktItem {
    enum Kind { Packet, Flush, Eof, Reconfig } kind = Packet;
    AVPacket* pkt = nullptr;
    AVCodecParameters* par = nullptr; // Reconfig
    AVRational tb{1, 90000};
    AVRational frameRate{0, 1};  // Reconfig
    AVRational sar{0, 1};        // Reconfig (stream-level sample aspect ratio)
    double startPts = NAN;       // Reconfig
    int streamIndex = -1;        // Reconfig
    int serial = 0;
    double ts = NAN;   // seconds (dts or pts)
    double dur = 0;    // seconds
    void release() {
        av_packet_free(&pkt);
        avcodec_parameters_free(&par);
    }
};

class PacketQueue {
public:
    ~PacketQueue() { clear(); }
    void push(PktItem&& it) {
        std::lock_guard<std::mutex> lk(m_);
        if (it.pkt) bytes_ += (size_t)it.pkt->size;
        if (it.kind == PktItem::Packet) {
            ++packets_;
            sumDur_ += it.dur;
        }
        q_.push_back(std::move(it));
        cv_.notify_one();
    }
    // Returns false on timeout or abort.
    bool pop(PktItem& out, int timeoutMs) {
        std::unique_lock<std::mutex> lk(m_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return abort_ || !q_.empty(); })) return false;
        if (abort_ || q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        if (out.pkt) bytes_ -= (size_t)out.pkt->size;
        if (out.kind == PktItem::Packet) {
            --packets_;
            sumDur_ -= out.dur;
        }
        return true;
    }
    void clear() {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& it : q_) it.release();
        q_.clear();
        bytes_ = 0;
        packets_ = 0;
        sumDur_ = 0;
    }
    // Drops queued media packets but keeps control items (Reconfig / Flush / Eof) in order.
    void clearPackets() {
        std::lock_guard<std::mutex> lk(m_);
        std::deque<PktItem> keep;
        for (auto& it : q_) {
            if (it.kind == PktItem::Packet) it.release();
            else keep.push_back(std::move(it));
        }
        q_.swap(keep);
        bytes_ = 0;
        packets_ = 0;
        sumDur_ = 0;
    }
    // Drops queued packets (oldest first) until the queue spans at most keepSec. Returns dropped count.
    int dropOldest(double keepSec) {
        std::lock_guard<std::mutex> lk(m_);
        int n = 0;
        while (durationLocked() > keepSec && !q_.empty() && q_.front().kind == PktItem::Packet) {
            auto& it = q_.front();
            bytes_ -= it.pkt ? (size_t)it.pkt->size : 0;
            --packets_;
            sumDur_ -= it.dur;
            it.release();
            q_.pop_front();
            ++n;
        }
        return n;
    }
    void setAbort(bool a) {
        std::lock_guard<std::mutex> lk(m_);
        abort_ = a;
        cv_.notify_all();
    }
    size_t bytes() const { std::lock_guard<std::mutex> lk(m_); return bytes_; }
    int packets() const { std::lock_guard<std::mutex> lk(m_); return packets_; }
    double durationSec() const { std::lock_guard<std::mutex> lk(m_); return durationLocked(); }

private:
    double durationLocked() const {
        double span = 0;
        double first = NAN, last = NAN;
        for (const auto& it : q_)
            if (it.kind == PktItem::Packet && !std::isnan(it.ts)) { first = it.ts; break; }
        for (auto r = q_.rbegin(); r != q_.rend(); ++r)
            if (r->kind == PktItem::Packet && !std::isnan(r->ts)) { last = r->ts; break; }
        if (!std::isnan(first) && !std::isnan(last)) span = last - first;
        if (span < 0 || span > 3600) span = 0; // wrap / discontinuity
        return std::max(span, sumDur_);
    }
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<PktItem> q_;
    size_t bytes_ = 0;
    int packets_ = 0;
    double sumDur_ = 0;
    bool abort_ = false;
};

struct FrameItem {
    std::shared_ptr<VideoFrame> frame; // null + eof => end of stream
    bool eof = false;
    int serial = 0;
    double duration = 0;
};

class FrameQueue {
public:
    explicit FrameQueue(size_t cap = 6) : cap_(cap) {}
    // Blocks while full. Returns false if aborted or the item's serial became stale.
    template <typename StaleFn>
    bool push(FrameItem&& it, StaleFn stale) {
        std::unique_lock<std::mutex> lk(m_);
        while (!abort_ && q_.size() >= cap_) {
            if (stale()) return false;
            cv_.wait_for(lk, std::chrono::milliseconds(10));
        }
        if (abort_) return false;
        q_.push_back(std::move(it));
        cv_.notify_all();
        return true;
    }
    bool peek(FrameItem& out, int timeoutMs) {
        std::unique_lock<std::mutex> lk(m_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return abort_ || !q_.empty(); })) return false;
        if (abort_ || q_.empty()) return false;
        out = q_.front();
        return true;
    }
    void popFront() {
        std::lock_guard<std::mutex> lk(m_);
        if (!q_.empty()) q_.pop_front();
        cv_.notify_all();
    }
    size_t size() const { std::lock_guard<std::mutex> lk(m_); return q_.size(); }
    // presentation span of queued frames (seconds)
    double spanSec() const {
        std::lock_guard<std::mutex> lk(m_);
        double first = NAN, last = NAN;
        for (const auto& it : q_) if (it.frame && !std::isnan(it.frame->pts)) { if (std::isnan(first)) first = it.frame->pts; last = it.frame->pts; }
        if (std::isnan(first)) return 0;
        const double s = last - first;
        return s > 0 && s < 60 ? s : 0;
    }
    void clear() {
        std::lock_guard<std::mutex> lk(m_);
        q_.clear();
        cv_.notify_all();
    }
    void setAbort(bool a) {
        std::lock_guard<std::mutex> lk(m_);
        abort_ = a;
        cv_.notify_all();
    }

private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<FrameItem> q_;
    size_t cap_;
    bool abort_ = false;
};

} // namespace lp::detail
