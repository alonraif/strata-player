#include "Recorder.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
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

void RawRecorder::feed(const uint8_t* data, size_t len) {
    if (!len) return;
    const double now = steadyNow();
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
        auto buf = std::make_shared<std::vector<uint8_t>>(data, data + len);
        std::lock_guard<std::mutex> qk(qMutex_);
        if (queueBytes_ + len > kMaxQueueBytes) {
            droppedBytes_ += len;
            if (!dropWarned_) {
                dropWarned_ = true;
                emit("recorder backlog full - dropping data (disk too slow)", {{"dropped_bytes", droppedBytes_}}, EventType::Warning);
            }
            return;
        }
        queue_.push_back(std::move(buf));
        queueBytes_ += len;
        qCv_.notify_one();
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
        queueBytes_ = 0;
        stopReq_ = false;
        droppedBytes_ = 0;
        dropWarned_ = false;
    }
    double prerollSec = 0;
    {
        std::lock_guard<std::mutex> lk(ringMutex_);
        if (opts.includePreroll && !ring_.empty()) {
            std::lock_guard<std::mutex> qk(qMutex_);
            prerollSec = steadyNow() - ring_.front().t;
            for (auto& c : ring_) {
                c.sealed = true;
                queue_.push_back(c.data); // shared with the writer: feed() starts a new chunk
                queueBytes_ += c.data->size();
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
    if (opts_.splitBytes) limit = std::max<uint64_t>(188, opts_.splitBytes / 188 * 188);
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
            buf = std::move(queue_.front());
            queue_.pop_front();
            queueBytes_ -= buf->size();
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
    startTime_ = steadyNow();
    writer_ = std::thread([this] { writerLoop(); });
    {
        std::lock_guard<std::mutex> pk(pushMutex_);
        started_ = false;
        map_.clear();
        active_ = true;
    }
    emit("recording armed (remux, starts at next keyframe)", {{"action", "start"}, {"raw", false}});
    return true;
}

void RemuxRecorder::push(AVFormatContext* fmt, const AVPacket* pkt) {
    if (!active_.load() || !fmt || !pkt) return;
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
        if (videoIn_ >= 0 && (pkt->stream_index != videoIn_ || !(pkt->flags & AV_PKT_FLAG_KEY))) return;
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
    if (queueBytes_ + pkt->size > 128u * 1024 * 1024) return; // disk stall: drop
    Item it;
    it.pkt = av_packet_clone(pkt);
    if (!it.pkt) return;
    it.pkt->stream_index = map_[pkt->stream_index];
    queueBytes_ += pkt->size;
    queue_.push_back(std::move(it));
    qCv_.notify_one();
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
            closeOutput();
            for (auto& s : streams_) avcodec_parameters_free(&s.par);
            streams_ = std::move(it.init);
            startUs_ = it.startUs;
            std::string err;
            if (!openOutput(&err)) emit("recording failed: " + err, {{"error", err}}, EventType::Error);
            else emit("recording started: " + status().currentFile, {{"action", "start"}, {"file", status().currentFile}, {"raw", false}});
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
        if ((it.pkt->dts != AV_NOPTS_VALUE && it.pkt->dts < 0) || (it.pkt->pts != AV_NOPTS_VALUE && it.pkt->pts < 0)) {
            av_packet_free(&it.pkt);
            continue;
        }
        av_interleaved_write_frame(out_, it.pkt); // takes ownership of the reference
        av_packet_free(&it.pkt);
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
    if (s.active) s.seconds = steadyNow() - startTime_;
    return s;
}

} // namespace lp::detail
