#include "Recorder.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include "SourceUrl.h"

namespace lp::detail {

namespace fs = std::filesystem;

static constexpr size_t kMaxQueueBytes = 256u * 1024 * 1024;   // writer backlog cap (disk stall)
static constexpr size_t kMaxRingBytes = 512u * 1024 * 1024;    // pre-roll memory cap
static constexpr size_t kChunkBytes = 64 * 1024;

std::string autoRecordingBaseName(const std::string& scheme, const std::string& host) {
    const std::tm tm = localTime(std::time(nullptr));
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", &tm);
    return sanitizeForFileName(scheme.empty() ? "file" : scheme) + "_" + sanitizeForFileName(host) + "_" + ts;
}

std::string recordingPartPath(const std::string& dir, const std::string& baseName, const std::string& ext, int part) {
    std::string name = baseName;
    if (part > 0) {
        char suf[16];
        snprintf(suf, sizeof(suf), "_%03d", part);
        name += suf;
    }
    name += ext;
    fs::path p = dir.empty() ? pathFromUtf8(name) : pathFromUtf8(dir) / pathFromUtf8(name);
    return pathToUtf8(p);
}

static void splitFileName(const RecordOptions& o, const std::string& autoBase, const std::string& defExt, std::string& base, std::string& ext) {
    if (o.fileName.empty()) {
        base = autoBase;
        ext = defExt;
        return;
    }
    fs::path p = pathFromUtf8(o.fileName);
    ext = pathToUtf8(p.extension());
    base = pathToUtf8(p.stem());
    if (ext.empty()) ext = defExt;
}

static bool ensureDir(const std::string& dir, std::string* error) {
    if (dir.empty()) return true;
    std::error_code ec;
    fs::create_directories(pathFromUtf8(dir), ec);
    if (ec && !fs::is_directory(pathFromUtf8(dir))) {
        if (error) *error = "cannot create directory " + dir + ": " + ec.message();
        return false;
    }
    return true;
}

// ====================================================================== RawRecorder

RawRecorder::RawRecorder() = default;
RawRecorder::~RawRecorder() { stop(); }

void RawRecorder::setPreroll(double seconds) {
    std::lock_guard<std::mutex> lk(ringMutex_);
    prerollSec_ = seconds;
    if (seconds <= 0) {
        ring_.clear();
        ringBytes_ = 0;
    }
}

void RawRecorder::setEventSink(EventSink sink, std::function<double()> wallclock) {
    sink_ = std::move(sink);
    wallclock_ = std::move(wallclock);
}

void RawRecorder::emit(const std::string& title, const nlohmann::json& data, EventType type) {
    if (!sink_) return;
    AnalysisEvent ev;
    ev.type = type;
    ev.title = title;
    ev.data = data;
    ev.wallclock = wallclock_ ? wallclock_() : 0;
    sink_(std::move(ev));
}

// First TS packet boundary in p (sync byte confirmed one stride later when visible); npos if none.
size_t RawRecorder::findSync(const uint8_t* p, size_t n) const {
    const size_t stride = (size_t)stride_.load();
    for (size_t i = 0; i < n && i < 2 * stride; ++i)
        if (p[i] == 0x47 && (i + stride >= n || p[i + stride] == 0x47)) return i;
    return std::string::npos;
}

// Called with ringMutex_ + qMutex_ held. When the writer backlog is full, drops whole TS packets:
// finishes the packet in progress, then drops until the backlog has drained to 3/4 and resumes at
// the next packet boundary, so the file never contains a partial packet.
void RawRecorder::queueLive(const uint8_t* data, size_t len, double now, bool& warn) {
    size_t begin = 0, end = len;
    auto dropRange = [&](size_t n) {
        droppedBytes_ += n;
        if (now - lastDropWarn_ > 5.0) {
            lastDropWarn_ = now;
            warn = true;
        }
    };
    if (dropping_) {
        if (liveQueueBytes_ + len > kMaxQueueBytes * 3 / 4) {
            dropRange(len);
            return;
        }
        const size_t b = findSync(data, len);
        if (b == std::string::npos) {
            dropRange(len);
            return;
        }
        dropRange(b);
        begin = b;
        dropping_ = false;
    } else if (liveQueueBytes_ + len > kMaxQueueBytes) {
        const size_t b = findSync(data, len);
        end = b == std::string::npos ? 0 : b; // keep the tail of the packet in progress
        dropRange(len - end);
        dropping_ = true;
    }
    if (end <= begin) return;
    QItem it;
    it.data = std::make_shared<std::vector<uint8_t>>(data + begin, data + end);
    liveQueueBytes_ += end - begin;
    queue_.push_back(std::move(it));
    qCv_.notify_one();
}

void RawRecorder::feed(const uint8_t* data, size_t len) {
    if (!len) return;
    const double now = steadyNow();
    bool warn = false;
    {
    std::lock_guard<std::mutex> lk(ringMutex_);
    if (prerollSec_ > 0) {
        if (ring_.empty() || !ring_.back().data || ring_.back().data->size() + len > kChunkBytes || now - ring_.back().t > 0.1 ||
            ring_.back().sealed) {
            Chunk c;
            c.t = now;
            c.data = std::make_shared<std::vector<uint8_t>>();
            c.data->reserve(std::max(kChunkBytes, len));
            ring_.push_back(std::move(c));
        }
        ring_.back().data->insert(ring_.back().data->end(), data, data + len);
        ringBytes_ += len;
        while (!ring_.empty() && (ring_.front().t < now - prerollSec_ || ringBytes_ > kMaxRingBytes) && ring_.size() > 1) {
            ringBytes_ -= ring_.front().data->size();
            ring_.pop_front();
        }
    }
    if (active_.load()) {
        std::lock_guard<std::mutex> qk(qMutex_);
        queueLive(data, len, now, warn);
    }
    }
    if (warn) { // emitted outside the locks: listeners may call back into the player
        const uint64_t b = droppedBytes_.load();
        emit("recorder backlog full - dropping data (disk too slow)",
             {{"dropped_bytes", b}, {"dropped_packets", b / (uint64_t)stride_.load()}}, EventType::Warning);
    }
}

bool RawRecorder::openPart(std::string* error) {
    const std::string path = recordingPartPath(opts_.directory, base_, ext_, part_);
    if (file_.is_open()) file_.close();
    file_.clear();
    file_.open(pathFromUtf8(path), std::ios::binary | std::ios::trunc);
    if (!file_) {
        if (error) *error = "cannot open " + path + " for writing";
        return false;
    }
    fileBytes_ = 0;
    std::lock_guard<std::mutex> lk(statusMutex_);
    status_.currentFile = path;
    status_.fileCount++;
    return true;
}

bool RawRecorder::start(const RecordOptions& opts, const std::string& autoBase, std::string* error) {
    if (active_.load()) {
        if (error) *error = "already recording";
        return false;
    }
    if (writer_.joinable()) writer_.join();
    opts_ = opts;
    splitFileName(opts, autoBase, ".ts", base_, ext_);
    if (!ensureDir(opts.directory, error)) return false;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_ = RecordingStatus{};
        status_.rawMode = true;
    }
    part_ = opts.splitBytes ? 1 : 0;
    aligned_ = false;
    alignBuf_.clear();
    if (!openPart(error)) return false;
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        queue_.clear();
        liveQueueBytes_ = 0;
        stopReq_ = false;
        dropping_ = false;
        droppedBytes_ = 0;
        lastDropWarn_ = 0;
    }
    stride_ = 188;
    double prerollSec = 0;
    {
        std::lock_guard<std::mutex> lk(ringMutex_);
        if (opts.includePreroll && !ring_.empty()) {
            std::lock_guard<std::mutex> qk(qMutex_);
            prerollSec = steadyNow() - ring_.front().t;
            for (auto& c : ring_) {
                c.sealed = true;
                queue_.push_back(QItem{c.data, true}); // shared with the writer: feed() starts a new chunk
            }
        }
        startTime_ = steadyNow();
        {
            std::lock_guard<std::mutex> sk(statusMutex_);
            status_.active = true;
        }
        active_ = true;
    }
    writer_ = std::thread([this] { writerLoop(); });
    emit("recording started: " + status().currentFile,
         {{"action", "start"}, {"file", status().currentFile}, {"raw", true}, {"preroll_seconds", prerollSec}});
    return true;
}

void RawRecorder::writeSplit(const uint8_t* p, size_t n) {
    uint64_t limit = UINT64_MAX;
    const uint64_t stride = (uint64_t)stride_.load();
    if (opts_.splitBytes) limit = std::max<uint64_t>(stride, opts_.splitBytes / stride * stride); // split on packet boundaries
    while (n > 0) {
        if (fileBytes_ >= limit) {
            const std::string prev = status().currentFile;
            ++part_;
            if (!openPart(nullptr)) {
                emit("recording split failed", {{"file", prev}}, EventType::Error);
                return;
            }
            emit("recording split: " + status().currentFile, {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}});
        }
        const size_t take = (size_t)std::min<uint64_t>(n, limit - fileBytes_);
        file_.write(reinterpret_cast<const char*>(p), (std::streamsize)take);
        fileBytes_ += take;
        p += take;
        n -= take;
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.bytesWritten += take;
    }
}

void RawRecorder::writeAligned(const uint8_t* p, size_t n) {
    if (aligned_) {
        writeSplit(p, n);
        return;
    }
    alignBuf_.insert(alignBuf_.end(), p, p + n);
    const size_t sz = alignBuf_.size();
    for (size_t stride : {size_t(188), size_t(204), size_t(192)}) {
        for (size_t i = 0; i + 2 * stride < sz && i < stride; ++i) {
            if (alignBuf_[i] == 0x47 && alignBuf_[i + stride] == 0x47 && alignBuf_[i + 2 * stride] == 0x47) {
                aligned_ = true;
                stride_ = (int)stride;
                writeSplit(alignBuf_.data() + i, sz - i);
                alignBuf_.clear();
                return;
            }
        }
    }
    if (sz > 1024 * 1024) { // not TS-like: write as is
        aligned_ = true;
        writeSplit(alignBuf_.data(), sz);
        alignBuf_.clear();
    }
}

void RawRecorder::writerLoop() {
    for (;;) {
        std::shared_ptr<std::vector<uint8_t>> buf;
        {
            std::unique_lock<std::mutex> lk(qMutex_);
            if (queue_.empty()) {
                lk.unlock();
                file_.flush();
                lk.lock();
            }
            qCv_.wait(lk, [&] { return stopReq_ || !queue_.empty(); });
            if (queue_.empty() && stopReq_) break;
            QItem it = std::move(queue_.front());
            queue_.pop_front();
            if (!it.preroll) liveQueueBytes_ -= it.data->size();
            buf = std::move(it.data);
        }
        writeAligned(buf->data(), buf->size());
    }
    if (!alignBuf_.empty()) {
        // fewer than 3 packets received: start at the first sync byte if any
        size_t i = 0;
        while (i < alignBuf_.size() && alignBuf_[i] != 0x47) ++i;
        if (i < alignBuf_.size()) writeSplit(alignBuf_.data() + i, alignBuf_.size() - i);
        alignBuf_.clear();
    }
    file_.flush();
    file_.close();
}

void RawRecorder::stop() {
    if (!active_.exchange(false)) {
        if (writer_.joinable()) writer_.join();
        return;
    }
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        stopReq_ = true;
        qCv_.notify_all();
    }
    if (writer_.joinable()) writer_.join();
    RecordingStatus st;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.active = false;
        status_.seconds = steadyNow() - startTime_;
        st = status_;
    }
    emit("recording stopped: " + st.currentFile,
         {{"action", "stop"}, {"file", st.currentFile}, {"bytes", st.bytesWritten}, {"files", st.fileCount}, {"seconds", st.seconds}});
}

RecordingStatus RawRecorder::status() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    RecordingStatus s = status_;
    s.droppedBytes = droppedBytes_.load();
    s.droppedPackets = s.droppedBytes / (uint64_t)stride_.load();
    if (s.active) s.seconds = steadyNow() - startTime_;
    return s;
}

// ====================================================================== RemuxRecorder

RemuxRecorder::RemuxRecorder() = default;
RemuxRecorder::~RemuxRecorder() { stop(); }

void RemuxRecorder::setEventSink(EventSink sink, std::function<double()> wallclock) {
    sink_ = std::move(sink);
    wallclock_ = std::move(wallclock);
}

void RemuxRecorder::emit(const std::string& title, const nlohmann::json& data, EventType type) {
    if (!sink_) return;
    AnalysisEvent ev;
    ev.type = type;
    ev.title = title;
    ev.data = data;
    ev.wallclock = wallclock_ ? wallclock_() : 0;
    sink_(std::move(ev));
}

bool RemuxRecorder::start(const RecordOptions& opts, const std::string& autoBase, std::string* error) {
    if (active_.load()) {
        if (error) *error = "already recording";
        return false;
    }
    if (writer_.joinable()) writer_.join();
    opts_ = opts;
    splitFileName(opts, autoBase, "", base_, ext_);
    if (!ensureDir(opts.directory, error)) return false;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_ = RecordingStatus{};
        status_.rawMode = false;
        status_.active = true;
    }
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        queue_.clear();
        queueBytes_ = 0;
        stopReq_ = false;
    }
    part_ = opts.splitBytes ? 1 : 0;
    closedBytes_ = 0;
    partsOpened_ = 0;
    waitKey_ = false;
    droppedPkts_ = 0;
    droppedBytes_ = 0;
    lastDropWarn_ = 0;
    startTime_ = steadyNow();
    writer_ = std::thread([this] { writerLoop(); });
    {
        std::lock_guard<std::mutex> pk(pushMutex_);
        started_ = false;
        armTime_ = steadyNow();
        map_.clear();
        active_ = true;
    }
    emit("recording armed (remux, starts at next keyframe)", {{"action", "start"}, {"raw", false}});
    return true;
}

void RemuxRecorder::restartAtNextKeyframe() {
    std::lock_guard<std::mutex> pk(pushMutex_);
    if (!active_.load() || !started_) return;
    started_ = false;
    armTime_ = steadyNow();
}

void RemuxRecorder::push(AVFormatContext* fmt, const AVPacket* pkt) {
    if (!active_.load() || !fmt || !pkt) return;
    bool warn = false;
    {
    std::lock_guard<std::mutex> pk(pushMutex_);
    if (!active_.load()) return;
    if (!started_) {
        videoIn_ = -1;
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVStream* st = fmt->streams[i];
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && st->codecpar->codec_id != AV_CODEC_ID_NONE &&
                !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
                videoIn_ = (int)i;
                break;
            }
        }
        const bool armTimeout = steadyNow() - armTime_ > 5.0; // keyframe never came: start anyway
        if (videoIn_ >= 0 && !armTimeout && (pkt->stream_index != videoIn_ || !(pkt->flags & AV_PKT_FLAG_KEY))) return;
        Item init;
        map_.assign(fmt->nb_streams, -1);
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVStream* st = fmt->streams[i];
            const auto t = st->codecpar->codec_type;
            if (st->codecpar->codec_id == AV_CODEC_ID_NONE) continue;
            if (t != AVMEDIA_TYPE_VIDEO && t != AVMEDIA_TYPE_AUDIO && t != AVMEDIA_TYPE_SUBTITLE) continue;
            if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;
            StreamDesc sd;
            sd.inIndex = (int)i;
            sd.par = avcodec_parameters_alloc();
            avcodec_parameters_copy(sd.par, st->codecpar);
            sd.tb = st->time_base;
            map_[i] = (int)init.init.size();
            init.init.push_back(sd);
        }
        if (init.init.empty()) return;
        const AVStream* s0 = fmt->streams[pkt->stream_index];
        const int64_t t0 = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        init.startUs = t0 == AV_NOPTS_VALUE ? 0 : av_rescale_q(t0, s0->time_base, AV_TIME_BASE_Q);
        std::lock_guard<std::mutex> qk(qMutex_);
        queue_.push_back(std::move(init));
        qCv_.notify_one();
        started_ = true;
    }
    if (pkt->stream_index < 0 || pkt->stream_index >= (int)map_.size() || map_[pkt->stream_index] < 0) return;
    std::lock_guard<std::mutex> qk(qMutex_);
    if (queueBytes_ + pkt->size > 128u * 1024 * 1024) { // disk stall: drop whole packets, report
        ++droppedPkts_;
        droppedBytes_ += (uint64_t)pkt->size;
        const double now = steadyNow();
        if (now - lastDropWarn_ > 5.0) lastDropWarn_ = now, warn = true;
    } else {
        Item it;
        it.pkt = av_packet_clone(pkt);
        if (!it.pkt) return;
        it.pkt->stream_index = map_[pkt->stream_index];
        queueBytes_ += pkt->size;
        queue_.push_back(std::move(it));
        qCv_.notify_one();
    }
    }
    if (warn)
        emit("recorder backlog full - dropping packets (disk too slow)",
             {{"dropped_packets", droppedPkts_.load()}, {"dropped_bytes", droppedBytes_.load()}}, EventType::Warning);
}

bool RemuxRecorder::restartPart(const std::string& why) {
    const std::string prev = status().currentFile;
    closeOutput();
    part_ = part_ > 0 ? part_ + 1 : 1;
    std::string err;
    const bool ok = openOutput(&err);
    if (ok) emit("recording: " + why + " - continuing in " + status().currentFile, {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}, {"reason", why}});
    else emit("recording failed after " + why + ": " + err, {{"error", err}}, EventType::Error);
    return ok;
}

static bool tsCompatible(const AVOutputFormat* ts, AVCodecID id) {
    switch (id) {
    case AV_CODEC_ID_H264: case AV_CODEC_ID_HEVC: case AV_CODEC_ID_VVC: case AV_CODEC_ID_MPEG1VIDEO:
    case AV_CODEC_ID_MPEG2VIDEO: case AV_CODEC_ID_MPEG4: case AV_CODEC_ID_CAVS: case AV_CODEC_ID_DIRAC:
    case AV_CODEC_ID_AAC: case AV_CODEC_ID_AAC_LATM: case AV_CODEC_ID_MP2: case AV_CODEC_ID_MP3:
    case AV_CODEC_ID_AC3: case AV_CODEC_ID_EAC3: case AV_CODEC_ID_DTS: case AV_CODEC_ID_OPUS:
    case AV_CODEC_ID_S302M: case AV_CODEC_ID_DVB_SUBTITLE: case AV_CODEC_ID_DVB_TELETEXT:
    case AV_CODEC_ID_SMPTE_KLV: case AV_CODEC_ID_SCTE_35:
        return true;
    default:
        return avformat_query_codec(ts, id, FF_COMPLIANCE_NORMAL) == 1;
    }
}

bool RemuxRecorder::openOutput(std::string* error) {
    const AVOutputFormat* ts = av_guess_format("mpegts", nullptr, nullptr);
    bool tsOk = ts != nullptr;
    for (auto& s : streams_)
        if (tsOk && !tsCompatible(ts, s.par->codec_id)) tsOk = false;
    const char* fmtName = tsOk ? "mpegts" : "matroska";
    std::string ext = ext_.empty() ? (tsOk ? ".ts" : ".mkv") : ext_;
    const std::string path = recordingPartPath(opts_.directory, base_, ext, part_);
    if (avformat_alloc_output_context2(&out_, nullptr, fmtName, path.c_str()) < 0 || !out_) {
        if (error) *error = "cannot create muxer";
        return false;
    }
    for (auto& s : streams_) {
        AVStream* os = avformat_new_stream(out_, nullptr);
        avcodec_parameters_copy(os->codecpar, s.par);
        os->codecpar->codec_tag = 0;
        os->time_base = s.tb;
    }
    int r = avio_open(&out_->pb, path.c_str(), AVIO_FLAG_WRITE);
    if (r < 0) {
        if (error) *error = "cannot open " + path + ": " + avErr(r);
        avformat_free_context(out_);
        out_ = nullptr;
        return false;
    }
    r = avformat_write_header(out_, nullptr);
    if (r < 0) {
        if (error) *error = "write header failed: " + avErr(r);
        avio_closep(&out_->pb);
        avformat_free_context(out_);
        out_ = nullptr;
        return false;
    }
    ++partsOpened_;
    std::lock_guard<std::mutex> lk(statusMutex_);
    status_.currentFile = path;
    status_.fileCount++;
    return true;
}

void RemuxRecorder::closeOutput() {
    if (!out_) return;
    av_write_trailer(out_);
    const int64_t sz = avio_tell(out_->pb);
    if (sz > 0) closedBytes_ += (uint64_t)sz;
    avio_closep(&out_->pb);
    avformat_free_context(out_);
    out_ = nullptr;
}

void RemuxRecorder::writerLoop() {
    for (;;) {
        Item it;
        {
            std::unique_lock<std::mutex> lk(qMutex_);
            qCv_.wait(lk, [&] { return stopReq_ || !queue_.empty(); });
            if (queue_.empty() && stopReq_) break;
            it = std::move(queue_.front());
            queue_.pop_front();
            if (it.pkt) queueBytes_ -= it.pkt->size;
        }
        if (!it.init.empty()) {
            const std::string prev = status().currentFile;
            closeOutput();
            for (auto& s : streams_) avcodec_parameters_free(&s.par);
            streams_ = std::move(it.init);
            startUs_ = it.startUs;
            waitKey_ = false;
            lastDts_.assign(streams_.size(), AV_NOPTS_VALUE);
            if (partsOpened_ > 0) part_ = part_ > 0 ? part_ + 1 : 1; // stream change: never overwrite a part
            std::string err;
            if (!openOutput(&err)) emit("recording failed: " + err, {{"error", err}}, EventType::Error);
            else if (partsOpened_ == 1) emit("recording started: " + status().currentFile, {{"action", "start"}, {"file", status().currentFile}, {"raw", false}});
            else emit("recording: stream layout changed - continuing in " + status().currentFile,
                      {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}, {"reason", "stream change"}});
            continue;
        }
        if (!it.pkt) continue;
        if (!out_) {
            av_packet_free(&it.pkt);
            continue;
        }
        const int oi = it.pkt->stream_index;
        if (oi < 0 || oi >= (int)out_->nb_streams) {
            av_packet_free(&it.pkt);
            continue;
        }
        const bool isVideoKey = streams_[oi].par->codec_type == AVMEDIA_TYPE_VIDEO && (it.pkt->flags & AV_PKT_FLAG_KEY);
        bool hasVideo = false;
        for (auto& s : streams_) hasVideo |= s.par->codec_type == AVMEDIA_TYPE_VIDEO;
        if (waitKey_) { // resume after a discontinuity at a keyframe, rebased to it
            if (hasVideo && !isVideoKey) {
                av_packet_free(&it.pkt);
                continue;
            }
            const int64_t t0 = it.pkt->dts != AV_NOPTS_VALUE ? it.pkt->dts : it.pkt->pts;
            if (t0 != AV_NOPTS_VALUE) startUs_ = av_rescale_q(t0, streams_[oi].tb, AV_TIME_BASE_Q);
            lastDts_.assign(streams_.size(), AV_NOPTS_VALUE);
            waitKey_ = false;
            if (!restartPart("timestamp discontinuity")) {
                av_packet_free(&it.pkt);
                continue;
            }
        }
        if (opts_.splitBytes && out_->pb && (uint64_t)avio_tell(out_->pb) >= opts_.splitBytes && isVideoKey) {
            const std::string prev = status().currentFile;
            closeOutput();
            ++part_;
            std::string err;
            if (openOutput(&err)) emit("recording split: " + status().currentFile, {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}});
            else emit("recording split failed: " + err, {{"error", err}}, EventType::Error);
            if (!out_) {
                av_packet_free(&it.pkt);
                continue;
            }
        }
        AVStream* os = out_->streams[oi];
        av_packet_rescale_ts(it.pkt, streams_[oi].tb, os->time_base);
        const int64_t off = av_rescale_q(startUs_, AV_TIME_BASE_Q, os->time_base);
        if (it.pkt->pts != AV_NOPTS_VALUE) it.pkt->pts -= off;
        if (it.pkt->dts != AV_NOPTS_VALUE) it.pkt->dts -= off;
        it.pkt->pos = -1;
        const int64_t dts = it.pkt->dts;
        const bool regress = dts != AV_NOPTS_VALUE && lastDts_[oi] != AV_NOPTS_VALUE && dts <= lastDts_[oi];
        const bool farJump = dts != AV_NOPTS_VALUE && lastDts_[oi] != AV_NOPTS_VALUE &&
                             av_rescale_q(dts - lastDts_[oi], os->time_base, AV_TIME_BASE_Q) > 60LL * AV_TIME_BASE;
        if (regress || farJump || (dts != AV_NOPTS_VALUE && dts < 0 && lastDts_[oi] != AV_NOPTS_VALUE)) {
            // HLS discontinuity / timestamp wrap / source restart: the muxer would reject every packet
            // from here on, so start a new part at the next keyframe instead
            waitKey_ = true;
            av_packet_free(&it.pkt);
            continue;
        }
        if ((it.pkt->dts != AV_NOPTS_VALUE && it.pkt->dts < 0) || (it.pkt->pts != AV_NOPTS_VALUE && it.pkt->pts < 0)) {
            av_packet_free(&it.pkt);
            continue;
        }
        if (dts != AV_NOPTS_VALUE) lastDts_[oi] = dts;
        const int wr = av_interleaved_write_frame(out_, it.pkt); // takes ownership of the reference
        av_packet_free(&it.pkt);
        if (wr < 0) {
            emit("recording write error: " + avErr(wr), {{"error", avErr(wr)}}, EventType::Warning);
            waitKey_ = true;
            continue;
        }
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.bytesWritten = closedBytes_ + (uint64_t)std::max<int64_t>(0, avio_tell(out_->pb));
    }
    closeOutput();
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.bytesWritten = closedBytes_;
    }
    for (auto& s : streams_) avcodec_parameters_free(&s.par);
    streams_.clear();
}

void RemuxRecorder::stop() {
    bool wasActive;
    {
        std::lock_guard<std::mutex> pk(pushMutex_);
        wasActive = active_.exchange(false);
    }
    if (!wasActive) {
        if (writer_.joinable()) writer_.join();
        return;
    }
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        stopReq_ = true;
        qCv_.notify_all();
    }
    if (writer_.joinable()) writer_.join();
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        for (auto& it : queue_) {
            av_packet_free(&it.pkt);
            for (auto& s : it.init) avcodec_parameters_free(&s.par);
        }
        queue_.clear();
    }
    RecordingStatus st;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.active = false;
        status_.seconds = steadyNow() - startTime_;
        st = status_;
    }
    emit("recording stopped: " + st.currentFile,
         {{"action", "stop"}, {"file", st.currentFile}, {"bytes", st.bytesWritten}, {"files", st.fileCount}, {"seconds", st.seconds}});
}

RecordingStatus RemuxRecorder::status() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    RecordingStatus s = status_;
    s.droppedBytes = droppedBytes_.load();
    s.droppedPackets = droppedPkts_.load();
    if (s.active) s.seconds = steadyNow() - startTime_;
    return s;
}


// ====================================================================== EncodeRecorder

static constexpr size_t kEncodeMaxQueueBytes = 512u * 1024 * 1024; // uncompressed backlog cap

EncodeRecorder::EncodeRecorder() = default;
EncodeRecorder::~EncodeRecorder() { stop(); }

void EncodeRecorder::setEventSink(EventSink sink, std::function<double()> wallclock) {
    sink_ = std::move(sink);
    wallclock_ = std::move(wallclock);
}

void EncodeRecorder::emit(const std::string& title, const nlohmann::json& data, EventType type) {
    if (!sink_) return;
    AnalysisEvent ev;
    ev.type = type;
    ev.title = title;
    ev.data = data;
    ev.wallclock = wallclock_ ? wallclock_() : 0;
    sink_(std::move(ev));
}

bool EncodeRecorder::start(const RecordOptions& opts, const std::string& autoBase, bool expectVideo, int audioRate, int audioChannels,
                           std::string* error) {
    if (active_.load()) {
        if (error) *error = "already recording";
        return false;
    }
    if (writer_.joinable()) writer_.join();
    if (!avcodec_find_encoder(AV_CODEC_ID_FFV1) || !avcodec_find_encoder(AV_CODEC_ID_PCM_F32LE)) {
        if (error) *error = "FFmpeg has no FFV1 / PCM encoder";
        return false;
    }
    opts_ = opts;
    splitFileName(opts, autoBase, ".mkv", base_, ext_);
    if (!ensureDir(opts.directory, error)) return false;
    expectVideo_ = expectVideo;
    wantRate_ = audioRate > 0 && audioChannels > 0 ? audioRate : 0;
    wantChannels_ = wantRate_ ? audioChannels : 0;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_ = RecordingStatus{};
        status_.rawMode = false;
        status_.active = true;
    }
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        queue_.clear();
        queueBytes_ = 0;
        stopReq_ = false;
    }
    part_ = opts.splitBytes ? 1 : 0;
    partsOpened_ = 0;
    closedBytes_ = 0;
    startPts_ = NAN;
    lastPtsSeen_ = NAN;
    droppedFrames_ = 0;
    droppedBytes_ = 0;
    lastDropWarn_ = 0;
    startTime_ = steadyNow();
    writer_ = std::thread([this] { writerLoop(); });
    active_ = true;
    emit("recording armed (encode FFV1 + PCM, starts at next frame)", {{"action", "start"}, {"raw", false}, {"encode", true}});
    return true;
}

void EncodeRecorder::push(const AVFrame* f, bool video, double pts, AVRational rate) {
    if (!active_.load() || !f) return;
    size_t bytes = 0;
    if (video) {
        const int sz = av_image_get_buffer_size((AVPixelFormat)f->format, f->width, f->height, 1);
        bytes = sz > 0 ? (size_t)sz : 0;
    } else {
        bytes = (size_t)f->nb_samples * (size_t)std::max(1, f->ch_layout.nb_channels) * sizeof(float);
    }
    bool warn = false;
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        if (stopReq_) return;
        if (queueBytes_ + bytes > kEncodeMaxQueueBytes) {
            ++droppedFrames_;
            droppedBytes_ += bytes;
            const double now = steadyNow();
            if (now - lastDropWarn_ > 5.0) lastDropWarn_ = now, warn = true;
        } else {
            Item it;
            it.frame = av_frame_clone(f);
            if (!it.frame) return;
            it.video = video;
            it.pts = pts;
            it.rate = rate;
            it.bytes = bytes;
            queueBytes_ += bytes;
            queue_.push_back(it);
            qCv_.notify_one();
        }
    }
    if (warn)
        emit("recorder backlog full - dropping frames (encoder or disk too slow)",
             {{"dropped_frames", droppedFrames_.load()}, {"dropped_bytes", droppedBytes_.load()}}, EventType::Warning);
}

void EncodeRecorder::pushVideo(const AVFrame* f, double pts, AVRational frameRate) { push(f, true, pts, frameRate); }
void EncodeRecorder::pushAudio(const AVFrame* f, double pts) { push(f, false, pts, AVRational{0, 1}); }

static AVPixelFormat ffv1Format(AVPixelFormat in) {
    // FFV1 encodes these natively; everything else goes through swscale to the closest one.
    static const AVPixelFormat list[] = {AV_PIX_FMT_YUV420P,      AV_PIX_FMT_YUV422P,      AV_PIX_FMT_YUV444P,
                                         AV_PIX_FMT_YUVA420P,     AV_PIX_FMT_YUVA422P,     AV_PIX_FMT_YUVA444P,
                                         AV_PIX_FMT_YUV422P10LE,  AV_PIX_FMT_YUV422P16LE,  AV_PIX_FMT_YUV444P16LE,
                                         AV_PIX_FMT_YUVA422P16LE, AV_PIX_FMT_YUVA444P16LE, AV_PIX_FMT_YUV420P16LE,
                                         AV_PIX_FMT_BGR0,         AV_PIX_FMT_BGRA,         AV_PIX_FMT_NONE};
    for (const AVPixelFormat* p = list; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == in) return in;
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(in);
    const bool alpha = d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
    const AVPixelFormat best = avcodec_find_best_pix_fmt_of_list(list, in, alpha ? 1 : 0, nullptr);
    return best == AV_PIX_FMT_NONE ? AV_PIX_FMT_YUV422P : best;
}

bool EncodeRecorder::openOutput(const Item& first, std::string* error) {
    const std::string ext = ext_.empty() ? ".mkv" : ext_;
    const std::string path = recordingPartPath(opts_.directory, base_, ext, part_);
    if (avformat_alloc_output_context2(&out_, nullptr, "matroska", path.c_str()) < 0 || !out_) {
        if (error) *error = "cannot create muxer";
        return false;
    }
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        closeOutput();
        return false;
    };
    const AVFrame* vf = first.video ? first.frame : nullptr;
    if (vf) {
        const AVCodec* c = avcodec_find_encoder(AV_CODEC_ID_FFV1);
        venc_ = avcodec_alloc_context3(c);
        vW_ = vf->width;
        vH_ = vf->height;
        vInFmt_ = vf->format;
        venc_->width = vW_;
        venc_->height = vH_;
        venc_->pix_fmt = ffv1Format((AVPixelFormat)vf->format);
        venc_->time_base = AVRational{1, 90000};
        if (first.rate.num > 0 && first.rate.den > 0) venc_->framerate = first.rate;
        venc_->sample_aspect_ratio = vf->sample_aspect_ratio;
        venc_->color_range = vf->color_range;
        venc_->colorspace = vf->colorspace;
        venc_->color_primaries = vf->color_primaries;
        venc_->color_trc = vf->color_trc;
        if (vf->flags & AV_FRAME_FLAG_INTERLACED)
            venc_->field_order = (vf->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) ? AV_FIELD_TT : AV_FIELD_BB;
        venc_->gop_size = 1;
        venc_->thread_count = (int)std::min(8u, std::max(1u, std::thread::hardware_concurrency()));
        venc_->thread_type = FF_THREAD_SLICE;
        if (out_->oformat->flags & AVFMT_GLOBALHEADER) venc_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        AVDictGuard o;
        av_dict_set(&o.d, "level", "3", 0);  // v3: slices (threads) + CRCs
        av_dict_set(&o.d, "slices", "16", 0);
        av_dict_set(&o.d, "slicecrc", "1", 0);
        const int r = avcodec_open2(venc_, c, &o.d);
        if (r < 0) return fail("cannot open FFV1 encoder: " + avErr(r));
        vst_ = avformat_new_stream(out_, nullptr);
        avcodec_parameters_from_context(vst_->codecpar, venc_);
        vst_->time_base = venc_->time_base;
        if (venc_->framerate.num > 0) vst_->avg_frame_rate = venc_->framerate;
        if (venc_->pix_fmt != (AVPixelFormat)vf->format) {
            vconv_ = av_frame_alloc();
            vconv_->format = venc_->pix_fmt;
            vconv_->width = vW_;
            vconv_->height = vH_;
            if (av_frame_get_buffer(vconv_, 32) < 0) return fail("out of memory");
        }
    }
    if (wantRate_ > 0 && wantChannels_ > 0) {
        const AVCodec* c = avcodec_find_encoder(AV_CODEC_ID_PCM_F32LE);
        aenc_ = avcodec_alloc_context3(c);
        aenc_->sample_fmt = AV_SAMPLE_FMT_FLT;
        aenc_->sample_rate = wantRate_;
        av_channel_layout_default(&aenc_->ch_layout, wantChannels_);
        aenc_->time_base = AVRational{1, wantRate_};
        const int r = avcodec_open2(aenc_, c, nullptr);
        if (r < 0) return fail("cannot open PCM encoder: " + avErr(r));
        ast_ = avformat_new_stream(out_, nullptr);
        avcodec_parameters_from_context(ast_->codecpar, aenc_);
        ast_->time_base = aenc_->time_base;
    }
    if (!vst_ && !ast_) return fail("nothing to record");
    av_dict_set(&out_->metadata, "encoder", "Strata Player", 0);
    int r = avio_open(&out_->pb, path.c_str(), AVIO_FLAG_WRITE);
    if (r < 0) return fail("cannot open " + path + ": " + avErr(r));
    r = avformat_write_header(out_, nullptr);
    if (r < 0) return fail("write header failed: " + avErr(r));
    startPts_ = first.pts;
    lastVPts_ = INT64_MIN;
    nextASample_ = INT64_MIN;
    ++partsOpened_;
    std::lock_guard<std::mutex> lk(statusMutex_);
    status_.currentFile = path;
    status_.fileCount++;
    return true;
}

bool EncodeRecorder::writePackets(AVCodecContext* enc, AVStream* st) {
    AVPacket* pkt = av_packet_alloc();
    bool ok = true;
    for (;;) {
        const int r = avcodec_receive_packet(enc, pkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) {
            ok = false;
            break;
        }
        pkt->stream_index = st->index;
        av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
        const int wr = av_interleaved_write_frame(out_, pkt);
        av_packet_unref(pkt);
        if (wr < 0) {
            emit("recording write error: " + avErr(wr), {{"error", avErr(wr)}}, EventType::Warning);
            ok = false;
            break;
        }
    }
    av_packet_free(&pkt);
    return ok;
}

void EncodeRecorder::closeOutput() {
    if (out_ && out_->pb) {
        if (venc_ && vst_) {
            avcodec_send_frame(venc_, nullptr);
            writePackets(venc_, vst_);
        }
        if (aenc_ && ast_) {
            avcodec_send_frame(aenc_, nullptr);
            writePackets(aenc_, ast_);
        }
        av_write_trailer(out_);
        const int64_t sz = avio_tell(out_->pb);
        if (sz > 0) closedBytes_ += (uint64_t)sz;
        avio_closep(&out_->pb);
    }
    if (out_) avformat_free_context(out_);
    out_ = nullptr;
    avcodec_free_context(&venc_);
    avcodec_free_context(&aenc_);
    av_frame_free(&vconv_);
    sws_freeContext(sws_);
    sws_ = nullptr;
    vst_ = ast_ = nullptr;
}

bool EncodeRecorder::restartPart(const Item& it, const std::string& why) {
    const std::string prev = status().currentFile;
    closeOutput();
    part_ = part_ > 0 ? part_ + 1 : 1;
    std::string err;
    const bool ok = openOutput(it, &err);
    if (ok) emit("recording: " + why + " - continuing in " + status().currentFile, {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}, {"reason", why}});
    else emit("recording failed after " + why + ": " + err, {{"error", err}}, EventType::Error);
    return ok;
}

void EncodeRecorder::encodeVideo(const Item& it) {
    if (!venc_ || !vst_) return;
    const AVFrame* src = it.frame;
    AVFrame* in = it.frame;
    if (vconv_) {
        if (av_frame_make_writable(vconv_) < 0) return;
        sws_ = sws_getCachedContext(sws_, src->width, src->height, (AVPixelFormat)src->format, vW_, vH_, venc_->pix_fmt, SWS_POINT, nullptr,
                                    nullptr, nullptr);
        if (!sws_) return;
        sws_scale(sws_, src->data, src->linesize, 0, src->height, vconv_->data, vconv_->linesize);
        av_frame_copy_props(vconv_, src);
        in = vconv_;
    }
    int64_t pts = std::isnan(it.pts) || std::isnan(startPts_) ? lastVPts_ + 1 : (int64_t)std::llround((it.pts - startPts_) * 90000.0);
    if (lastVPts_ != INT64_MIN && pts <= lastVPts_) pts = lastVPts_ + 1;
    lastVPts_ = pts;
    in->pts = pts;
    in->pict_type = AV_PICTURE_TYPE_NONE;
    if (avcodec_send_frame(venc_, in) < 0) return;
    writePackets(venc_, vst_);
}

void EncodeRecorder::encodeAudio(const Item& it) {
    if (!aenc_ || !ast_) return;
    const AVFrame* f = it.frame;
    const int ch = aenc_->ch_layout.nb_channels;
    if (f->ch_layout.nb_channels != ch || f->sample_rate != aenc_->sample_rate || f->format != AV_SAMPLE_FMT_FLTP) return;
    if (!std::isnan(startPts_) && !std::isnan(it.pts) && it.pts + (double)f->nb_samples / f->sample_rate <= startPts_) return; // before the first video frame
    int64_t at = std::isnan(it.pts) || std::isnan(startPts_) ? nextASample_ : (int64_t)std::llround((it.pts - startPts_) * f->sample_rate);
    // keep audio continuous unless it really jumped (> 20 ms)
    if (nextASample_ != INT64_MIN && (at == INT64_MIN || std::llabs(at - nextASample_) < f->sample_rate / 50 || at < nextASample_)) at = nextASample_;
    if (at == INT64_MIN) at = 0;
    int skip = 0;
    if (at < 0) { // starts before the video: trim the head
        skip = (int)std::min<int64_t>(-at, f->nb_samples);
        at = 0;
    }
    const int n = f->nb_samples - skip;
    if (n <= 0) return;
    AVFrame* o = av_frame_alloc();
    o->format = AV_SAMPLE_FMT_FLT;
    o->sample_rate = f->sample_rate;
    o->nb_samples = n;
    av_channel_layout_copy(&o->ch_layout, &aenc_->ch_layout);
    if (av_frame_get_buffer(o, 0) < 0) {
        av_frame_free(&o);
        return;
    }
    float* dst = reinterpret_cast<float*>(o->data[0]);
    for (int c = 0; c < ch; ++c) {
        const float* s = reinterpret_cast<const float*>(f->extended_data[c]) + skip;
        for (int i = 0; i < n; ++i) dst[(size_t)i * ch + c] = s[i];
    }
    o->pts = at;
    nextASample_ = at + n;
    if (avcodec_send_frame(aenc_, o) >= 0) writePackets(aenc_, ast_);
    av_frame_free(&o);
}

void EncodeRecorder::writerLoop() {
    // Before the first part: if no audio has been seen yet, hold the frames for up to 1 s after the
    // first video frame so a source whose audio arrives a little later still gets one file with both.
    std::deque<Item> hold;
    double holdSince = 0;
    for (;;) {
        Item it;
        bool got = false, stopping = false;
        {
            std::unique_lock<std::mutex> lk(qMutex_);
            qCv_.wait_for(lk, std::chrono::milliseconds(100), [&] { return stopReq_ || !queue_.empty(); });
            if (!queue_.empty()) {
                it = queue_.front();
                queue_.pop_front();
                queueBytes_ -= it.bytes;
                got = true;
            } else if (stopReq_) {
                stopping = true;
            }
        }
        const bool holding = partsOpened_ == 0 && expectVideo_ && wantRate_ == 0;
        if (holding && got) {
            if (!it.video) wantRate_ = it.frame->sample_rate, wantChannels_ = it.frame->ch_layout.nb_channels;
            if (it.video && holdSince == 0) holdSince = steadyNow();
            hold.push_back(it);
            got = false;
        }
        const bool release = !hold.empty() && (wantRate_ > 0 || stopping || (holdSince > 0 && steadyNow() - holdSince > 1.0));
        if (release) {
            while (!hold.empty()) {
                Item h = hold.front();
                hold.pop_front();
                process(h);
            }
        }
        if (got) process(it);
        if (stopping && hold.empty()) break;
    }
    closeOutput();
    std::lock_guard<std::mutex> lk(statusMutex_);
    status_.bytesWritten = closedBytes_;
}

void EncodeRecorder::process(Item& it) {
    {
        const AVFrame* f = it.frame;
        if (!it.video) {
            // audio layout of the next part follows the source; a change mid-part starts a new part
            const bool fmtChange = f->sample_rate != wantRate_ || f->ch_layout.nb_channels != wantChannels_;
            wantRate_ = f->sample_rate;
            wantChannels_ = f->ch_layout.nb_channels;
            if (out_ && fmtChange && (!expectVideo_ || vst_)) {
                // continue with the next video frame (or right here for audio-only sources)
                if (!expectVideo_) restartPart(it, "audio format changed");
                else {
                    const std::string prev = status().currentFile;
                    closeOutput();
                    part_ = part_ > 0 ? part_ + 1 : 1;
                    emit("recording: audio format changed - new part at the next video frame", {{"action", "split"}, {"previous", prev}, {"reason", "audio format change"}});
                }
            }
        }
        if (!out_) {
            const bool canStart = it.video || !expectVideo_;
            if (canStart) {
                std::string err;
                if (!openOutput(it, &err)) {
                    emit("recording failed: " + err, {{"error", err}}, EventType::Error);
                    av_frame_free(&it.frame);
                    // don't retry on every frame: stop accepting input
                    active_ = false;
                    return;
                }
                if (partsOpened_ == 1) emit("recording started: " + status().currentFile, {{"action", "start"}, {"file", status().currentFile}, {"raw", false}, {"encode", true}});
            }
        } else if (it.video) {
            const bool fmtChange = !venc_ || f->width != vW_ || f->height != vH_ || f->format != vInFmt_;
            const bool jump = !std::isnan(lastPtsSeen_) && !std::isnan(it.pts) && (it.pts < lastPtsSeen_ - 1.0 || it.pts > lastPtsSeen_ + 10.0);
            const bool split = opts_.splitBytes && out_->pb && (uint64_t)avio_tell(out_->pb) >= opts_.splitBytes;
            if (fmtChange) restartPart(it, "video format changed");
            else if (jump) restartPart(it, "timestamp discontinuity");
            else if (split) {
                const std::string prev = status().currentFile;
                closeOutput();
                ++part_;
                std::string err;
                if (openOutput(it, &err)) emit("recording split: " + status().currentFile, {{"action", "split"}, {"file", status().currentFile}, {"previous", prev}});
                else emit("recording split failed: " + err, {{"error", err}}, EventType::Error);
            }
        }
        if (out_) {
            if (it.video) encodeVideo(it);
            else encodeAudio(it);
            if (it.video && !std::isnan(it.pts)) lastPtsSeen_ = it.pts;
            if (out_ && out_->pb) {
                std::lock_guard<std::mutex> lk(statusMutex_);
                status_.bytesWritten = closedBytes_ + (uint64_t)std::max<int64_t>(0, avio_tell(out_->pb));
            }
        }
        av_frame_free(&it.frame);
    }
}

void EncodeRecorder::stop() {
    const bool wasActive = active_.exchange(false);
    if (!writer_.joinable()) return;
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        stopReq_ = true;
        qCv_.notify_all();
    }
    writer_.join();
    {
        std::lock_guard<std::mutex> qk(qMutex_);
        for (auto& it : queue_) av_frame_free(&it.frame);
        queue_.clear();
        queueBytes_ = 0;
    }
    RecordingStatus st;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        status_.active = false;
        status_.seconds = steadyNow() - startTime_;
        st = status_;
    }
    (void)wasActive;
    emit("recording stopped: " + st.currentFile,
         {{"action", "stop"}, {"file", st.currentFile}, {"bytes", st.bytesWritten}, {"files", st.fileCount}, {"seconds", st.seconds},
          {"dropped_frames", droppedFrames_.load()}});
}

RecordingStatus EncodeRecorder::status() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    RecordingStatus s = status_;
    s.droppedBytes = droppedBytes_.load();
    s.droppedPackets = droppedFrames_.load();
    if (s.active) s.seconds = steadyNow() - startTime_;
    return s;
}

} // namespace lp::detail
