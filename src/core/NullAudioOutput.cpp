// Headless audio output: discards samples, optionally consuming them at real-time rate so the
// audio clock behaves like a real device.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include "AudioOutput.h"
#include "FFUtil.h"

namespace lp {

namespace {

class NullAudioOutput final : public IAudioOutput {
public:
    explicit NullAudioOutput(bool realtime) : realtime_(realtime) {}

    bool open(int sampleRate, int channels) override {
        std::lock_guard<std::mutex> lk(m_);
        if (sampleRate <= 0 || channels <= 0) return false;
        rate_ = sampleRate;
        closed_ = false;
        queued_ = 0;
        last_ = detail::steadyNow();
        return true;
    }
    void close() override {
        std::lock_guard<std::mutex> lk(m_);
        closed_ = true;
        queued_ = 0;
    }
    size_t write(const float*, size_t frames) override {
        if (!realtime_) return closed_.load() || paused_.load() ? 0 : frames;
        const double deadline = detail::steadyNow() + 0.05;
        for (;;) {
            {
                std::lock_guard<std::mutex> lk(m_);
                if (closed_ || paused_ || rate_ <= 0) return 0;
                drainLocked();
                const double room = kBufferSec - queued_;
                if (room > 0) {
                    const size_t fit = std::min(frames, (size_t)std::max(1.0, room * rate_));
                    queued_ += (double)fit / rate_;
                    return fit;
                }
            }
            if (detail::steadyNow() >= deadline) return 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    double buffered() const override {
        std::lock_guard<std::mutex> lk(m_);
        const_cast<NullAudioOutput*>(this)->drainLocked();
        return queued_;
    }
    void setPaused(bool p) override {
        std::lock_guard<std::mutex> lk(m_);
        drainLocked();
        paused_ = p;
    }
    void flush() override {
        std::lock_guard<std::mutex> lk(m_);
        queued_ = 0;
        last_ = detail::steadyNow();
    }
    void setVolume(float) override {}

private:
    void drainLocked() {
        const double now = detail::steadyNow();
        if (!paused_) queued_ = std::max(0.0, queued_ - (now - last_));
        last_ = now;
    }
    static constexpr double kBufferSec = 0.2;
    const bool realtime_;
    mutable std::mutex m_;
    int rate_ = 0;
    double queued_ = 0;
    double last_ = 0;
    std::atomic<bool> closed_{true};
    std::atomic<bool> paused_{false};
};

} // namespace

std::unique_ptr<IAudioOutput> makeNullAudioOutput(bool realtime) { return std::make_unique<NullAudioOutput>(realtime); }

} // namespace lp
