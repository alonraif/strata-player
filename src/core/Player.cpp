// lp::Player - input / video / audio / presenter threads. See Player.h for the contract.
#include "Player.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include "../analysis/Scte35.h"
#include "Ancillary.h"
#include "Deinterlacer.h"
#include "FFUtil.h"
#include "HwAccel.h"
#include "MediaInfoBuilder.h"
#include "NdiConvert.h"
#include "NdiLib.h"
#include "Queues.h"
#include "Recorder.h"
#include "RtpUtil.h"
#include "SourceUrl.h"

namespace lp {

using namespace detail;

namespace {

constexpr int kIoBufferSize = 64 * 1024;
constexpr double kLiveMaxLatency = 1.5;     // live: catch up when more than this is queued
constexpr double kLiveTargetLatency = 0.3;  // ... down to this
constexpr double kLiveHardCapSec = 4.0;     // live: drop packets above this backlog
constexpr size_t kLiveHardCapBytes = 64u * 1024 * 1024;
constexpr size_t kFileMaxQueueBytes = 32u * 1024 * 1024;
constexpr double kAvNoSyncThreshold = 3.0;  // larger A/V clock gaps are treated as discontinuities

// System clock that can be paused and re-anchored.
class SysClock {
public:
    double get() const {
        if (!valid_) return NAN;
        if (paused_) return pausedPts_;
        return basePts_ + (steadyNow() - baseTime_);
    }
    void set(double pts) {
        basePts_ = pts;
        baseTime_ = steadyNow();
        pausedPts_ = pts;
        valid_ = true;
    }
    void setPaused(bool p) {
        if (p == paused_) return;
        if (p) pausedPts_ = get(), paused_ = true;
        else {
            paused_ = false;
            if (valid_) set(pausedPts_);
        }
    }
    void invalidate() { valid_ = false; }
    bool valid() const { return valid_; }

private:
    double basePts_ = 0, baseTime_ = 0, pausedPts_ = 0;
    bool valid_ = false, paused_ = false;
};

std::string channelShortName(AVChannel ch) {
    switch (ch) {
    case AV_CHAN_FRONT_LEFT: return "L";
    case AV_CHAN_FRONT_RIGHT: return "R";
    case AV_CHAN_FRONT_CENTER: return "C";
    case AV_CHAN_LOW_FREQUENCY: return "LFE";
    case AV_CHAN_SIDE_LEFT: return "Ls";
    case AV_CHAN_SIDE_RIGHT: return "Rs";
    case AV_CHAN_BACK_LEFT: return "Lb";
    case AV_CHAN_BACK_RIGHT: return "Rb";
    case AV_CHAN_BACK_CENTER: return "Cs";
    default: break;
    }
    char buf[32] = {};
    if (av_channel_name(buf, sizeof(buf), ch) < 0 || !buf[0]) return "?";
    return buf;
}

int swsColorspace(const AVFrame* f) {
    switch (f->colorspace) {
    case AVCOL_SPC_BT709: return SWS_CS_ITU709;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: return SWS_CS_ITU601;
    case AVCOL_SPC_SMPTE240M: return SWS_CS_SMPTE240M;
    case AVCOL_SPC_FCC: return SWS_CS_FCC;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: return SWS_CS_BT2020;
    default: return f->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    }
}

int scopeMatrix(const AVFrame* f) {
    switch (f->colorspace) {
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: return 2020;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: return 601;
    case AVCOL_SPC_BT709: return 709;
    default: return f->height >= 720 ? 709 : 601;
    }
}

bool isFullRange(const AVFrame* f) {
    if (f->color_range == AVCOL_RANGE_JPEG) return true;
    const AVPixelFormat p = (AVPixelFormat)f->format;
    return p == AV_PIX_FMT_YUVJ420P || p == AV_PIX_FMT_YUVJ422P || p == AV_PIX_FMT_YUVJ444P || p == AV_PIX_FMT_YUVJ440P ||
           p == AV_PIX_FMT_YUVJ411P;
}

} // namespace

struct Player::Impl {
    IPlayerListener* listener;
    std::unique_ptr<IAudioOutput> audioOut;
    OpenOptions opts;
    SourceUrl src;

    // lifecycle
    std::atomic<bool> running{false};
    std::atomic<bool> abortReq{false};
    std::atomic<PlayerState> state{PlayerState::Idle};
    std::atomic<bool> opening{false};
    double openTime = 0;
    double openDeadline = 0;
    std::atomic<double> lastDataTime{0};
    std::atomic<bool> live{false};
    std::atomic<double> durationSec{NAN};
    std::mutex stateMutex;

    // input
    AVFormatContext* fmt = nullptr;
    AVIOContext* proto = nullptr;
    AVIOContext* customIo = nullptr;
    std::vector<uint8_t> rtpBuf;
    int64_t protoPos = 0;
    int64_t teePos = 0;
    bool protoSeekable = false;
    bool teeMode = false;
    bool rtpMode = false;
    std::atomic<bool> inputEof{false};
    std::atomic<bool> inputLost{false};

    TsAnalyzer ts;
    RawRecorder raw;
    RemuxRecorder remux;
    EncodeRecorder enc;   // NDI (no compressed stream): FFV1 + PCM
    AudioMeter meter;

    // NDI input (InputMode::Ndi): receiver + capture threads in place of avformat
    bool ndiMode = false;
    void* ndiRecv = nullptr;                    // NDIlib_recv_instance_t
    std::string ndiName;
    std::atomic<bool> ndiFirstData{false};
    std::atomic<bool> ndiStop{false};           // open failed: capture threads exit
    std::atomic<int64_t> ndiBase{INT64_MIN};    // first NDI timestamp (100 ns): pts origin
    std::mutex ndiDescMutex;
    NdiVideoDesc ndiV;
    NdiAudioDesc ndiA;

    std::thread inputThread, videoThread, audioThread, presentThread;
    PacketQueue videoQ, audioQ;
    FrameQueue frameQ{6};
    int videoIdx = -1, audioIdx = -1;
    std::atomic<int> serial{0};
    std::atomic<bool> seekReq{false};
    std::atomic<double> seekTarget{0};
    std::atomic<bool> paused{false};
    std::atomic<bool> forcePresentOne{false};
    std::atomic<bool> infoDirty{false};
    std::atomic<bool> videoActive{false}, audioActive{false};
    std::atomic<bool> videoDone{false}, audioDone{false};

    // info
    mutable std::mutex infoMutex;
    MediaInfo info;
    std::string signature;

    // stats
    mutable std::mutex statsMutex;
    PlayerStats st;
    double rateWindowStart = 0;
    uint64_t rateWindowBytes = 0;
    std::string hwName = "none";

    // clocks
    mutable std::mutex clockMutex;
    SysClock sys;
    double audioWrittenPts = NAN;   // pts of the end of the last sample written to the device
    double audioWriteTime = 0;
    std::atomic<bool> audioOutputOk{false};
    std::atomic<int> deintMode{-1};
    // multiviewer
    std::shared_ptr<SharedClock> sharedClock;   // guarded by clockMutex
    std::atomic<double> clockOffset{0};
    std::atomic<bool> audioEnabled{true};
    std::atomic<bool> audioEnableReq{false};
    std::atomic<int> maxOutW{0};
    std::atomic<double> startTimeSec{NAN};
    std::atomic<double> containerStartSec{0};
    std::shared_ptr<SharedClock> getSharedClock() {
        std::lock_guard<std::mutex> lk(clockMutex);
        return sharedClock;
    }
    // Clock used to pace audio when no device consumes it.
    double paceClock() {
        std::lock_guard<std::mutex> lk(clockMutex);
        if (sharedClock) {
            const double s = sharedClock->now();
            return std::isnan(s) ? NAN : s + clockOffset.load();
        }
        return sys.get();
    }
    double lastAudioRetry = 0;  // audio thread
    std::atomic<double> lastPresentedPts{NAN};
    // after a seek: audio is dropped until the first video frame so both restart together
    std::atomic<bool> audioAlign{false};
    // false until the audio pipeline produced its first clock value (or found it has none) after
    // open/seek; the presenter shows the first frame and then holds until then (max 1 s)
    std::atomic<bool> audioClockReady{false};
    bool wasAudioMaster = false; // presenter thread
    bool audioRunning = false;
    double audioFirstRaw = 0;
    std::atomic<double> videoStartPts{NAN};
    // frame stepping (stream pts). A back-step is an exact seek: the input thread seeks to the
    // keyframe at/before the target and the presenter drops the decoded frames before it.
    std::mutex stepMutex;                      // serializes stepFrame/seek/setPaused hand-offs
    std::atomic<double> frameDurSec{0.04};     // duration of the last presented frame
    std::atomic<double> pendingExact{NAN};     // exact target for the next doSeek
    std::atomic<double> exactTarget{NAN};      // active exact target (frames of exactSerial)
    std::atomic<int> exactSerial{-1};
    // the demuxer may land after the requested keyframe (mpegts seeks by timestamp search): exact
    // seeks start this many seconds early; learned (doubled) whenever a seek overshoots
    std::atomic<double> exactBackoff{0};
    std::atomic<int> exactRetries{0};          // retries of the current exact seek
    std::atomic<bool> resyncOnResume{false};   // forward steps moved video past the paused audio
    int exactCheckedSerial = -1;               // presenter thread

    Impl(IPlayerListener* l, std::unique_ptr<IAudioOutput> a) : listener(l), audioOut(std::move(a)) {
        ts.setEventCallback([this](const AnalysisEvent& ev) {
            if (ev.type == EventType::StreamChange) infoDirty = true;
            AnalysisEvent e = ev;
            if (e.type == EventType::Scte35) {
                // Repeated cues (encoders retransmit the same section several times) are reported
                // once per 30 s; the count rides on the next distinct cue.
                const std::string key = e.data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + e.title;
                const double now = steadyNow();
                auto it = scteSeen.find(key);
                if (it != scteSeen.end() && now - it->second < 30.0) {
                    ++scteSuppressed;
                    return;
                }
                scteSeen[key] = now;
                if (scteSeen.size() > 512)
                    for (auto i = scteSeen.begin(); i != scteSeen.end();) i = now - i->second > 30.0 ? scteSeen.erase(i) : std::next(i);
                if (scteSuppressed && e.data.is_object()) e.data["suppressed_repeats"] = scteSuppressed;
                scteSuppressed = 0;
                // The section carries raw 33-bit PTS; put it on the (unwrapped) player timeline.
                e.pts = unwrapNear(e.pts, lastDemuxPts.load());
            }
            if (e.wallclock == 0) e.wallclock = wallclock();
            if (listener) listener->onEvent(e);
        });
        auto sink = [this](AnalysisEvent ev) { emitEvent(std::move(ev)); };
        auto wc = [this] { return wallclock(); };
        raw.setEventSink(sink, wc);
        remux.setEventSink(sink, wc);
        enc.setEventSink(sink, wc);
    }

    double wallclock() const { return openTime > 0 ? steadyNow() - openTime : 0; }

    std::map<std::string, double> scteSeen; // input thread
    uint64_t scteSuppressed = 0;
    std::atomic<double> lastDemuxPts{NAN};
    double lastCatchup = 0;                 // presenter thread
    // Nearest value to ref of raw + k * 2^33/90 kHz (MPEG-TS PTS wrap).
    static double unwrapNear(double raw, double ref) {
        if (std::isnan(raw) || std::isnan(ref)) return raw;
        constexpr double W = 8589934592.0 / 90000.0;
        return raw + std::round((ref - raw) / W) * W;
    }

    void emitEvent(AnalysisEvent ev) {
        if (ev.wallclock == 0) ev.wallclock = wallclock();
        if (listener) listener->onEvent(ev);
    }
    void emitSimple(EventType t, const std::string& title, double pts = NAN, nlohmann::json data = nullptr) {
        AnalysisEvent ev;
        ev.type = t;
        ev.title = title;
        ev.pts = pts;
        ev.data = std::move(data);
        emitEvent(std::move(ev));
    }

    void setState(PlayerState s, const std::string& msg = {}) {
        {
            std::lock_guard<std::mutex> lk(stateMutex);
            if (state.load() == s && msg.empty()) return;
            state = s;
        }
        if (listener) listener->onState(s, msg);
    }

    // ------------------------------------------------------------ custom AVIO (tee)
    static int interruptCb(void* o) {
        auto* d = static_cast<Impl*>(o);
        if (d->abortReq.load()) return 1;
        const double now = steadyNow();
        if (d->opening.load() && now > d->openDeadline) return 1;
        if (d->live.load() && !d->opening.load() && d->state.load() == PlayerState::Playing && d->lastDataTime.load() > 0 &&
            now - d->lastDataTime.load() > 2.0) {
            d->setState(PlayerState::Buffering, "no data received");
            if (d->opts.autoReconnect && !d->inputLost.exchange(true))
                d->emitSimple(EventType::Warning, "input lost, reconnecting", NAN, {{"reason", "no data for 2 s"}});
        }
        return 0;
    }

    void tee(const uint8_t* p, size_t n) {
        noteBytes(n);
        raw.feed(p, n);
        ts.feed(p, n, wallclock());
    }

    void noteBytes(size_t n) {
        const double now = steadyNow();
        lastDataTime = now;
        if (state.load() == PlayerState::Buffering && !paused.load() && !opening.load()) {
            setState(PlayerState::Playing, "data resumed");
            if (inputLost.exchange(false)) emitSimple(EventType::Info, "reconnected", NAN, {{"reason", "data resumed"}});
        }
        std::lock_guard<std::mutex> lk(statsMutex);
        st.bytesRead += n;
        rateWindowBytes += n;
        if (rateWindowStart == 0) rateWindowStart = now;
        if (now - rateWindowStart >= 1.0) {
            st.inputBitrateBps = rateWindowBytes * 8.0 / (now - rateWindowStart);
            rateWindowStart = now;
            rateWindowBytes = 0;
        }
    }

    static int readCb(void* o, uint8_t* buf, int size) {
        auto* d = static_cast<Impl*>(o);
        for (;;) {
            if (d->abortReq.load()) return AVERROR_EXIT;
            if (d->rtpMode) {
                const int n = avio_read_partial(d->proto, d->rtpBuf.data(), (int)d->rtpBuf.size());
                if (n < 0) return n;
                if (n == 0) continue;
                const RtpPayload rp = parseRtp(d->rtpBuf.data(), (size_t)n);
                if (!rp.ok || rp.length == 0) continue;
                const uint8_t* payload = d->rtpBuf.data() + rp.offset;
                if (rp.payloadType != 33 && payload[0] != 0x47) continue; // not MP2T
                const int len = (int)std::min<size_t>(rp.length, (size_t)size);
                memcpy(buf, payload, (size_t)len);
                d->tee(buf, (size_t)len);
                return len;
            }
            const int n = avio_read_partial(d->proto, buf, size);
            if (n < 0) return n;
            if (n == 0) {
                if (avio_feof(d->proto)) return AVERROR_EOF;
                continue;
            }
            const int64_t pos = d->protoPos;
            d->protoPos += n;
            if (!d->protoSeekable) {
                d->tee(buf, (size_t)n);
            } else if (pos <= d->teePos && d->teePos < pos + n) {
                const int64_t skip = d->teePos - pos;
                d->tee(buf + skip, (size_t)(n - skip));
                d->teePos = pos + n;
            } else if (pos > d->teePos && !d->opening.load() && d->teePos != INT64_MAX) {
                // the demuxer skipped ahead on its own: resync the tee here and report the hole
                const int64_t gap = pos - d->teePos;
                d->tee(buf, (size_t)n);
                d->teePos = pos + n;
                d->emitSimple(EventType::Warning, "TS analysis gap: demuxer skipped " + std::to_string(gap) + " bytes", NAN,
                              {{"gap_bytes", gap}, {"offset", pos}});
            } else {
                d->noteBytes(0);
            }
            return n;
        }
    }

    static int64_t seekCb(void* o, int64_t offset, int whence) {
        auto* d = static_cast<Impl*>(o);
        if (whence == AVSEEK_SIZE) return d->protoSeekable ? avio_size(d->proto) : -1;
        if (!d->protoSeekable || d->rtpMode) return AVERROR(ENOSYS);
        const int64_t r = avio_seek(d->proto, offset, whence & ~AVSEEK_FORCE);
        if (r >= 0) d->protoPos = r;
        return r;
    }

    // ------------------------------------------------------------ open
    std::string openErrText(int r) const {
        if (abortReq.load()) return "aborted";
        if (steadyNow() > openDeadline) return "timeout (no data within " + std::to_string((int)std::ceil(opts.openTimeoutSec > 0 ? opts.openTimeoutSec : 10.0)) + " s)";
        return avErr(r);
    }

    bool openInput(std::string& err) {
        AVDictGuard demuxOpts;
        for (auto& [k, v] : opts.avOptions) av_dict_set(&demuxOpts.d, k.c_str(), v.c_str(), 0);
        auto setDefault = [](AVDictionary** d, const char* k, const char* v) {
            if (!av_dict_get(*d, k, nullptr, 0)) av_dict_set(d, k, v, 0);
        };
        const AVInputFormat* ifmt = nullptr;
        AVIOInterruptCB icb{&Impl::interruptCb, this};

        if (teeMode) {
            AVDictGuard protoOpts;
            av_dict_copy(&protoOpts.d, demuxOpts.d, 0);
            if (src.scheme == "udp" || src.scheme == "rtp") {
                setDefault(&protoOpts.d, "overrun_nonfatal", "1");
                setDefault(&protoOpts.d, "buffer_size", "8388608");
                setDefault(&protoOpts.d, "fifo_size", "100000");
            }
            int r = avio_open2(&proto, src.avioUrl.c_str(), AVIO_FLAG_READ, &icb, &protoOpts.d);
            if (r < 0) {
                err = "cannot open " + redactUrl(src.url) + ": " + openErrText(r);
                return false;
            }
            protoSeekable = !src.live && (proto->seekable & AVIO_SEEKABLE_NORMAL);
            protoPos = 0;
            teePos = 0;
            if (rtpMode) rtpBuf.assign(65536, 0);
            auto* iobuf = static_cast<unsigned char*>(av_malloc(kIoBufferSize));
            customIo = avio_alloc_context(iobuf, kIoBufferSize, 0, this, &Impl::readCb, nullptr, &Impl::seekCb);
            customIo->seekable = protoSeekable ? AVIO_SEEKABLE_NORMAL : 0;
            fmt = avformat_alloc_context();
            fmt->pb = customIo;
            fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
            ifmt = av_find_input_format("mpegts");
        } else {
            fmt = avformat_alloc_context();
        }
        fmt->interrupt_callback = icb;
        if (teeMode || rtpMode) {
            setDefault(&demuxOpts.d, "scan_all_pmts", "1");
            setDefault(&demuxOpts.d, "merge_pmt_versions", "1");
        }
        if (src.live) {
            setDefault(&demuxOpts.d, "probesize", "2500000");
            setDefault(&demuxOpts.d, "analyzeduration", "2500000");
            // nobuffer discards everything read during stream analysis. For teed TS sources we keep
            // those packets (captions/timecode/SCTE context from the first seconds) and let the
            // presenter's live catch-up bound latency instead; other live protocols use nobuffer.
            if (!teeMode) setDefault(&demuxOpts.d, "fflags", "nobuffer");
        }
        if (src.scheme == "rtsp" || src.scheme == "rtsps") setDefault(&demuxOpts.d, "rtsp_transport", "tcp");
        if (src.scheme == "rtmp" || src.scheme == "rtmps") setDefault(&demuxOpts.d, "rw_timeout", "15000000");

        int r = avformat_open_input(&fmt, teeMode ? nullptr : src.avioUrl.c_str(), ifmt, &demuxOpts.d);
        if (r < 0) {
            err = "cannot open " + redactUrl(src.url) + ": " + openErrText(r);
            fmt = nullptr; // freed by avformat_open_input
            return false;
        }
        r = avformat_find_stream_info(fmt, nullptr);
        if (r < 0) {
            err = "cannot read stream info from " + redactUrl(src.url) + ": " + openErrText(r);
            return false;
        }
        if (fmt->nb_streams == 0) {
            // some FFmpeg versions return success with no streams when the interrupt fired
            err = "no streams found in " + redactUrl(src.url) + (abortReq || steadyNow() > openDeadline ? ": " + openErrText(0) : std::string());
            return false;
        }
        const bool isLive = src.live || (!src.isFile && fmt->duration == AV_NOPTS_VALUE);
        live = isLive;
        if (!isLive && fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) durationSec = fmt->duration / (double)AV_TIME_BASE;
        return true;
    }

    void closeInput() {
        if (fmt) avformat_close_input(&fmt);
        if (customIo) {
            av_freep(&customIo->buffer);
            avio_context_free(&customIo);
        }
        if (proto) avio_closep(&proto);
    }

    void refreshInfo(bool notify, bool changed) {
        MediaInfo mi = buildMediaInfo(fmt, redactUrl(src.url), live.load());
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            // keep values discovered while decoding
            for (auto& s : mi.streams)
                for (auto& o : info.streams)
                    if (o.index == s.index && s.timecode.empty() && !o.timecode.empty() && o.codecName == s.codecName) s.timecode = o.timecode;
            info = mi;
            signature = streamSignature(fmt);
        }
        if (changed) {
            emitSimple(EventType::StreamChange, "stream parameters changed", NAN, {{"streams", (int)fmt->nb_streams}});
            remux.restartAtNextKeyframe(); // new/changed streams go into a new remux part
        }
        if (notify && listener) listener->onInfo(mi);
    }

    // ------------------------------------------------------------ input thread
    bool filesQueuesFull() const {
        if (!videoActive.load() && !audioActive.load()) return false; // demux only: never wait
        if (videoQ.bytes() + audioQ.bytes() > kFileMaxQueueBytes) return true;
        auto enough = [](const PacketQueue& q) { return q.packets() > 25 && q.durationSec() > 1.0; };
        const bool v = !videoActive.load() || enough(videoQ);
        const bool a = !audioActive.load() || enough(audioQ);
        return v && a;
    }

    std::string videoParSig, audioParSig;
    std::string parSig(int idx) const {
        const AVCodecParameters* cp = fmt->streams[idx]->codecpar;
        return std::to_string(cp->codec_id) + "," + std::to_string(cp->width) + "x" + std::to_string(cp->height) + "," +
               std::to_string(cp->format) + "," + std::to_string(cp->sample_rate) + "," + std::to_string(cp->ch_layout.nb_channels) + "," +
               std::to_string(cp->profile) + "," + std::to_string(cp->extradata_size);
    }

    PktItem makeReconfig(int idx) {
        PktItem it;
        it.kind = PktItem::Reconfig;
        it.par = avcodec_parameters_alloc();
        avcodec_parameters_copy(it.par, fmt->streams[idx]->codecpar);
        AVStream* s = fmt->streams[idx];
        it.tb = s->time_base;
        it.frameRate = s->avg_frame_rate.num > 0 ? s->avg_frame_rate : s->r_frame_rate;
        it.startPts = tsToSec(s->start_time, s->time_base);
        it.sar = av_guess_sample_aspect_ratio(fmt, s, nullptr);
        it.streamIndex = idx;
        it.serial = serial.load();
        return it;
    }

    void inputLoop() {
        setState(PlayerState::Opening);
        opening = true;
        openDeadline = steadyNow() + (opts.openTimeoutSec > 0 ? opts.openTimeoutSec : 10.0);
        std::string err;
        if (!openInput(err)) {
            opening = false;
            closeInput();
            if (!abortReq) {
                emitSimple(EventType::Error, err);
                setState(PlayerState::Error, err);
            }
            return;
        }
        opening = false;

        videoIdx = opts.decodeVideo ? av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
        audioIdx = opts.decodeAudio ? av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, videoIdx, nullptr, 0) : -1;
        if (videoIdx >= 0 && (fmt->streams[videoIdx]->disposition & AV_DISPOSITION_ATTACHED_PIC)) videoIdx = -1;
        if (videoIdx < 0) videoIdx = -1;
        if (audioIdx < 0) audioIdx = -1;
        containerStartSec = fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time / (double)AV_TIME_BASE : 0.0;
        {
            double st0 = NAN;
            if (videoIdx >= 0) st0 = tsToSec(fmt->streams[videoIdx]->start_time, fmt->streams[videoIdx]->time_base);
            startTimeSec = std::isnan(st0) ? containerStartSec.load() : st0;
        }
        refreshInfo(true, false);

        if (videoIdx >= 0) videoParSig = parSig(videoIdx);
        if (audioIdx >= 0) audioParSig = parSig(audioIdx);
        if (videoIdx >= 0) {
            videoActive = true;
            videoQ.push(makeReconfig(videoIdx));
            videoThread = std::thread([this] { videoLoop(); });
            presentThread = std::thread([this] { presentLoop(); });
        }
        if (audioIdx >= 0) {
            audioActive = true;
            audioQ.push(makeReconfig(audioIdx));
            audioThread = std::thread([this] { audioLoop(); });
        }
        setState(paused ? PlayerState::Paused : PlayerState::Playing);
        lastDataTime = steadyNow();

        AVPacket* pkt = av_packet_alloc();
        bool eofSent = false;
        bool waitKey = true;
        double waitKeySince = steadyNow();
        double lastSigCheck = steadyNow();
        const bool isLive = live.load();

        while (!abortReq) {
            if (seekReq.exchange(false) && !isLive) doSeek(eofSent, waitKey);

            if (!isLive && !eofSent) {
                bool waited = false;
                while (!abortReq && !seekReq && filesQueuesFull()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    waited = true;
                }
                if (waited) continue;
            }
            if (eofSent && !isLive) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            const int r = av_read_frame(fmt, pkt);
            if (r == AVERROR(EAGAIN)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            if (r < 0) {
                if (abortReq) break;
                const bool eof = r == AVERROR_EOF || (fmt->pb && avio_feof(fmt->pb));
                if (isLive && opts.autoReconnect) {
                    if (!reconnect(eof ? "end of stream" : "input error: " + avErr(r))) break;
                    eofSent = false;
                    waitKey = true;
                    waitKeySince = steadyNow();
                    continue;
                }
                if (!eof && isLive) {
                    const std::string m = "input error: " + avErr(r);
                    emitSimple(EventType::Error, m);
                }
                if (!eofSent) {
                    eofSent = true;
                    inputEof = true;
                    PktItem e;
                    e.kind = PktItem::Eof;
                    e.serial = serial.load();
                    if (videoActive) videoQ.push(std::move(e));
                    PktItem e2;
                    e2.kind = PktItem::Eof;
                    e2.serial = serial.load();
                    if (audioActive) audioQ.push(std::move(e2));
                    if (isLive) emitSimple(EventType::Warning, eof ? "stream ended" : "stream ended (input error)");
                    checkEnded();
                }
                if (isLive) {
                    // live source finished: idle until close()
                    while (!abortReq) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    break;
                }
                continue;
            }

            handlePacket(pkt, waitKey, waitKeySince);
            av_packet_unref(pkt);

            const double now = steadyNow();
            if (infoDirty.exchange(false) || now - lastSigCheck > 1.0) {
                lastSigCheck = now;
                checkStreamChange();
            }
        }
        av_packet_free(&pkt);
    }

    // Live source lost: close and reopen until it works. Returns false if aborted.
    bool reconnect(const std::string& reason) {
        emitSimple(EventType::Warning, "input lost, reconnecting", NAN, {{"reason", reason}});
        inputLost = true;
        setState(PlayerState::Buffering, "input lost, reconnecting");
        closeInput();
        int attempt = 0;
        while (!abortReq) {
            const double until = steadyNow() + std::max(0.1, opts.reconnectDelaySec);
            while (!abortReq && steadyNow() < until) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (abortReq) break;
            ++attempt;
            opening = true;
            openDeadline = steadyNow() + (opts.openTimeoutSec > 0 ? opts.openTimeoutSec : 10.0);
            std::string err;
            const bool ok = openInput(err);
            opening = false;
            if (ok) break;
            closeInput();
            if (!abortReq) emitSimple(EventType::Warning, "reconnect attempt " + std::to_string(attempt) + " failed", NAN, {{"error", err}});
        }
        if (abortReq) return false;
        // restart the decode pipelines on the new input (stream layout / timestamps may differ)
        const int s = ++serial;
        videoQ.clear();
        audioQ.clear();
        frameQ.clear();
        {
            std::lock_guard<std::mutex> lk(clockMutex);
            sys.invalidate();
            audioWrittenPts = NAN;
        }
        audioClockReady = !opts.realtime;
        inputEof = false;
        videoDone = audioDone = false;
        const int v = videoActive ? av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
        const int a = audioActive ? av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, v, nullptr, 0) : -1;
        PktItem f1;
        f1.kind = PktItem::Flush;
        f1.serial = s;
        PktItem f2 = f1;
        videoIdx = v >= 0 ? v : -1;
        audioIdx = a >= 0 ? a : -1;
        if (videoActive) {
            videoQ.push(std::move(f1));
            if (videoIdx >= 0) videoParSig = parSig(videoIdx), videoQ.push(makeReconfig(videoIdx));
        }
        if (audioActive) {
            audioQ.push(std::move(f2));
            if (audioIdx >= 0) audioParSig = parSig(audioIdx), audioQ.push(makeReconfig(audioIdx));
        }
        refreshInfo(true, true);
        lastDataTime = steadyNow();
        inputLost = false;
        emitSimple(EventType::Info, "reconnected", NAN, {{"attempts", attempt}, {"reason", reason}});
        setState(paused ? PlayerState::Paused : PlayerState::Playing, "reconnected");
        return true;
    }

    void checkStreamChange() {
        const std::string sig = streamSignature(fmt);
        std::string old;
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            old = signature;
        }
        if (sig == old) return;
        refreshInfo(true, true);
        // codec switch on the decoded streams: reopen the decoder only if its parameters changed
        if (videoActive) {
            const int v = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            if (v >= 0 && (v != videoIdx || parSig(v) != videoParSig)) {
                videoIdx = v;
                videoParSig = parSig(v);
                videoQ.push(makeReconfig(v));
            }
        }
        if (audioActive) {
            const int a = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, videoIdx, nullptr, 0);
            if (a >= 0 && (a != audioIdx || parSig(a) != audioParSig)) {
                audioIdx = a;
                audioParSig = parSig(a);
                audioQ.push(makeReconfig(a));
            }
        }
    }

    void doSeek(bool& eofSent, bool& waitKey) {
        const double target = seekTarget.load();
        int64_t tsv = (int64_t)(target * AV_TIME_BASE);
        if (fmt->start_time != AV_NOPTS_VALUE) tsv += fmt->start_time;
        if (teeMode) teePos = INT64_MAX; // suspend the tee during the seek search
        // prefer the keyframe at/before the target; fall back to any position near it
        int r = avformat_seek_file(fmt, -1, INT64_MIN, tsv, tsv, 0);
        if (r < 0) r = avformat_seek_file(fmt, -1, INT64_MIN, tsv, INT64_MAX, 0);
        if (teeMode) {
            teePos = protoPos;
            ts.reset();
        }
        if (r < 0) {
            pendingExact = NAN;
            emitSimple(EventType::Warning, "seek failed: " + avErr(r));
            return;
        }
        const int s = ++serial;
        const double exact = pendingExact.exchange(NAN);
        exactSerial = s;
        exactTarget = exact;
        videoQ.clear();
        audioQ.clear();
        frameQ.clear();
        PktItem f1;
        f1.kind = PktItem::Flush;
        f1.serial = s;
        PktItem f2 = f1;
        if (videoActive) videoQ.push(std::move(f1));
        if (audioActive) audioQ.push(std::move(f2));
        videoStartPts = NAN;
        audioAlign = videoActive.load() && audioActive.load();
        audioClockReady = !opts.realtime;
        eofSent = false;
        inputEof = false;
        videoDone = false;
        audioDone = false;
        waitKey = true;
        {
            std::lock_guard<std::mutex> lk(clockMutex);
            sys.invalidate();
            audioWrittenPts = NAN;
        }
        // an exact seek presents the target frame itself, never the keyframe before it
        if (paused && std::isnan(exact)) forcePresentOne = true;
        if (state.load() == PlayerState::Ended) setState(PlayerState::Playing);
    }

    void handlePacket(AVPacket* pkt, bool& waitKey, double& waitKeySince) {
        const int idx = pkt->stream_index;
        if (idx < 0 || idx >= (int)fmt->nb_streams) return;
        AVStream* stream = fmt->streams[idx];
        const AVMediaType mt = stream->codecpar->codec_type;
        if (!teeMode) noteBytes((size_t)pkt->size);

        PacketStat ps;
        ps.streamIndex = idx;
        ps.mediaType = mt == AVMEDIA_TYPE_VIDEO ? 'v' : mt == AVMEDIA_TYPE_AUDIO ? 'a' : mt == AVMEDIA_TYPE_SUBTITLE ? 's' : 'd';
        ps.pts = tsToSec(pkt->pts, stream->time_base);
        ps.dts = tsToSec(pkt->dts, stream->time_base);
        ps.wallclock = wallclock();
        ps.size = pkt->size;
        ps.keyframe = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
        if (!std::isnan(ps.pts)) lastDemuxPts = ps.pts;
        else if (!std::isnan(ps.dts)) lastDemuxPts = ps.dts;
        if (listener) listener->onPacket(ps);

        if (remux.active()) remux.push(fmt, pkt);

        if (!teeMode && stream->codecpar->codec_id == AV_CODEC_ID_SCTE_35 && pkt->size > 0) {
            Scte35Result sr = parseScte35(pkt->data, (size_t)pkt->size);
            AnalysisEvent ev;
            ev.type = sr.ok ? EventType::Scte35 : EventType::Warning;
            ev.pts = ps.pts;
            ev.title = sr.ok ? sr.summary : "SCTE-35 parse error: " + sr.error;
            ev.data = sr.tree;
            emitEvent(std::move(ev));
        }

        const bool isLive = live.load();
        if (idx == videoIdx && videoActive) {
            if (waitKey) {
                if (!(pkt->flags & AV_PKT_FLAG_KEY) && steadyNow() - waitKeySince < 3.0) return;
                waitKey = false;
            }
            if (isLive && (videoQ.durationSec() > kLiveHardCapSec || videoQ.bytes() > kLiveHardCapBytes)) {
                videoQ.clearPackets(); // keep pending Reconfig/Flush so codec switches still apply
                waitKey = true;
                waitKeySince = steadyNow();
                std::lock_guard<std::mutex> lk(statsMutex);
                st.videoFramesDropped++;
                return;
            }
            PktItem it;
            it.pkt = av_packet_alloc();
            av_packet_ref(it.pkt, pkt);
            it.tb = stream->time_base;
            it.serial = serial.load();
            it.ts = !std::isnan(ps.dts) ? ps.dts : ps.pts;
            it.dur = pkt->duration > 0 ? pkt->duration * av_q2d(stream->time_base) : 0;
            videoQ.push(std::move(it));
        } else if (idx == audioIdx && audioActive) {
            if (isLive && (audioQ.durationSec() > kLiveHardCapSec || audioQ.bytes() > kLiveHardCapBytes)) audioQ.dropOldest(kLiveTargetLatency);
            PktItem it;
            it.pkt = av_packet_alloc();
            av_packet_ref(it.pkt, pkt);
            it.tb = stream->time_base;
            it.serial = serial.load();
            it.ts = !std::isnan(ps.dts) ? ps.dts : ps.pts;
            it.dur = pkt->duration > 0 ? pkt->duration * av_q2d(stream->time_base) : 0;
            audioQ.push(std::move(it));
        }
    }

    void checkEnded() {
        if (!inputEof.load()) return;
        const bool v = !videoActive.load() || videoDone.load();
        const bool a = !audioActive.load() || audioDone.load();
        if (v && a && state.load() != PlayerState::Ended && state.load() != PlayerState::Error)
            setState(PlayerState::Ended, live.load() ? "stream ended" : "end of file");
    }

    // ------------------------------------------------------------ video decode thread
    struct VideoDecoder {
        AVCodecContext* ctx = nullptr;
        HwSetup hw;
        bool hwFailed = false;
        AVRational tb{1, 90000};
        AVRational frameRate{0, 1};
        AVRational sar{0, 1};
        double startPts = NAN;
        int streamIndex = -1;
        SwsContext* swsRgba = nullptr;
        SwsContext* swsScope = nullptr;
        CaptionDecoder captions;
        TimecodeTracker tc;
        Deinterlacer deint;
        std::deque<std::shared_ptr<VideoFrame>> pendingDeint; // waiting for their deinterlaced picture
        bool deintFailed = false;
        std::optional<HdrMetadata> lastHdr;
        bool hdrSeen = false;
        int lastAfd = -1;
        uint64_t framesOut = 0;
        int consecutiveErrors = 0;
        AVCodecParameters* par = nullptr;
        ~VideoDecoder() {
            avcodec_free_context(&ctx);
            releaseHw(hw);
            sws_freeContext(swsRgba);
            sws_freeContext(swsScope);
            avcodec_parameters_free(&par);
        }
    };

    bool openVideoDecoder(VideoDecoder& vd, bool allowHw) {
        avcodec_free_context(&vd.ctx);
        releaseHw(vd.hw);
        const AVCodec* codec = avcodec_find_decoder(vd.par->codec_id);
        if (!codec) {
            emitSimple(EventType::Error, std::string("no decoder for ") + avcodec_get_name(vd.par->codec_id));
            return false;
        }
        vd.ctx = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(vd.ctx, vd.par);
        vd.ctx->pkt_timebase = vd.tb;
        vd.ctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
        vd.ctx->thread_count = std::max(0, opts.decoderThreads);
        // frame threading adds (threads x frame) of decode latency, which a live source can't absorb
        if (live.load()) vd.ctx->thread_type = FF_THREAD_SLICE;
        bool hw = false;
        if (allowHw && opts.hwaccel && !vd.hwFailed) hw = setupHwDecoder(codec, vd.ctx, vd.hw);
        int r = avcodec_open2(vd.ctx, codec, nullptr);
        if (r < 0 && hw) {
            avcodec_free_context(&vd.ctx);
            releaseHw(vd.hw);
            vd.hwFailed = true;
            return openVideoDecoder(vd, false);
        }
        if (r < 0) {
            emitSimple(EventType::Error, "cannot open video decoder: " + avErr(r));
            avcodec_free_context(&vd.ctx);
            return false;
        }
        vd.consecutiveErrors = 0;
        vd.framesOut = 0;
        return true;
    }

    void configureTimecode(VideoDecoder& vd) {
        std::string tag;
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            for (auto& s : info.streams)
                if (s.index == vd.streamIndex) tag = s.timecode;
        }
        vd.tc.configure(vd.frameRate, tag, vd.startPts);
    }

    void videoLoop() {
        VideoDecoder vd;
        AVFrame* frame = av_frame_alloc();
        int mySerial = serial.load();
        while (!abortReq) {
            PktItem it;
            if (!videoQ.pop(it, 50)) continue;
            if (it.kind == PktItem::Reconfig) {
                avcodec_parameters_free(&vd.par);
                vd.par = it.par;
                it.par = nullptr;
                vd.tb = it.tb;
                vd.frameRate = it.frameRate;
                vd.sar = it.sar;
                vd.startPts = it.startPts;
                vd.streamIndex = it.streamIndex;
                vd.hwFailed = false;
                openVideoDecoder(vd, true);
                configureTimecode(vd);
                vd.captions.reset();
                resetDeinterlacer(vd);
                it.release();
                continue;
            }
            if (it.kind == PktItem::Flush) {
                mySerial = it.serial;
                if (vd.ctx) avcodec_flush_buffers(vd.ctx);
                vd.captions.reset();
                vd.tc.reset();
                resetDeinterlacer(vd);
                frameQ.clear();
                it.release();
                continue;
            }
            if (it.serial != serial.load()) {
                it.release();
                continue;
            }
            mySerial = it.serial;
            if (!vd.ctx) {
                if (it.kind == PktItem::Eof) {
                    videoDone = true;
                    checkEnded();
                }
                it.release();
                continue;
            }
            int r;
            if (it.kind == PktItem::Eof) r = avcodec_send_packet(vd.ctx, nullptr);
            else {
                it.pkt->opaque = (void*)(intptr_t)it.pkt->size;
                r = avcodec_send_packet(vd.ctx, it.pkt);
            }
            if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF) noteDecodeError(vd);
            while (!abortReq) {
                r = avcodec_receive_frame(vd.ctx, frame);
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
                if (r < 0) {
                    noteDecodeError(vd);
                    break;
                }
                vd.consecutiveErrors = 0;
                vd.framesOut++;
                std::vector<std::shared_ptr<VideoFrame>> ready;
                processVideoFrame(vd, frame, ready);
                av_frame_unref(frame);
                {
                    std::lock_guard<std::mutex> lk(statsMutex);
                    st.videoFramesDecoded++;
                }
                deliverFrames(vd, ready, mySerial);
            }
            if (it.kind == PktItem::Eof) {
                std::vector<std::shared_ptr<VideoFrame>> ready;
                finishDeinterlacer(vd, ready);
                deliverFrames(vd, ready, mySerial);
                audioAlign = false;
                FrameItem fi;
                fi.eof = true;
                fi.serial = mySerial;
                frameQ.push(std::move(fi), [&] { return abortReq.load() || serial.load() != mySerial; });
                avcodec_flush_buffers(vd.ctx);
            }
            it.release();
        }
        av_frame_free(&frame);
    }

    void deliverFrames(VideoDecoder& vd, std::vector<std::shared_ptr<VideoFrame>>& ready, int mySerial) {
        for (auto& vf : ready) {
            if (std::isnan(videoStartPts.load()) && serial.load() == mySerial) {
                // exact seek: audio restarts with the target frame, not the keyframe before it
                const double ex = exactTarget.load();
                if (std::isnan(ex) || exactSerial.load() != mySerial || std::isnan(vf->pts) ||
                    vf->pts >= ex - frameDuration(vd) / 2)
                    videoStartPts = vf->pts;
            }
            FrameItem fi;
            fi.frame = std::move(vf);
            fi.serial = mySerial;
            fi.duration = frameDuration(vd);
            frameQ.push(std::move(fi), [&] { return abortReq.load() || serial.load() != mySerial; });
        }
        ready.clear();
    }

    double frameDuration(const VideoDecoder& vd) const {
        if (vd.frameRate.num > 0 && vd.frameRate.den > 0) return 1.0 / av_q2d(vd.frameRate);
        return 1.0 / 25;
    }

    void noteDecodeError(VideoDecoder& vd) {
        {
            std::lock_guard<std::mutex> lk(statsMutex);
            st.decodeErrors++;
        }
        vd.consecutiveErrors++;
        if (vd.hw.device && vd.framesOut == 0 && vd.consecutiveErrors >= 5) {
            emitSimple(EventType::Warning, "hardware decoding failed, falling back to software");
            vd.hwFailed = true;
            openVideoDecoder(vd, false);
        }
    }

    void convertToRgba(VideoDecoder& vd, const AVFrame* src, VideoFrame& vf) {
        const int w = src->width, h = src->height;
        if (w <= 0 || h <= 0) return;
        int ow = w, oh = h;
        const int mw = maxOutW.load();
        if (mw > 16 && w > mw) { // tile-sized output: less to convert and upload
            ow = mw & ~1;
            oh = std::max(2, (int)std::lround((double)h * ow / w) & ~1);
        }
        vd.swsRgba = sws_getCachedContext(vd.swsRgba, w, h, (AVPixelFormat)src->format, ow, oh, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!vd.swsRgba) return;
        sws_setColorspaceDetails(vd.swsRgba, sws_getCoefficients(swsColorspace(src)), isFullRange(src) ? 1 : 0, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
                                 1 << 16, 1 << 16);
        vf.rgba.resize((size_t)ow * oh * 4);
        uint8_t* dst[4] = {vf.rgba.data(), nullptr, nullptr, nullptr};
        int dstStride[4] = {ow * 4, 0, 0, 0};
        sws_scale(vd.swsRgba, src->data, src->linesize, 0, h, dst, dstStride);
        vf.width = ow;
        vf.height = oh;
    }

    // Moves deinterlaced pictures out of the filter onto their (FIFO-matched) pending frames.
    void drainDeinterlacer(VideoDecoder& vd, std::vector<std::shared_ptr<VideoFrame>>& out) {
        AVFrame* f = av_frame_alloc();
        while (vd.deint.pull(f)) {
            if (!vd.pendingDeint.empty()) {
                auto vf = std::move(vd.pendingDeint.front());
                vd.pendingDeint.pop_front();
                convertToRgba(vd, f, *vf);
                vf->deinterlaced = true;
                out.push_back(std::move(vf));
            }
            av_frame_unref(f);
        }
        av_frame_free(&f);
        while (vd.pendingDeint.size() > 8) { // filter fell behind / lost frames: don't stall the pipeline
            out.push_back(std::move(vd.pendingDeint.front()));
            vd.pendingDeint.pop_front();
        }
    }

    void finishDeinterlacer(VideoDecoder& vd, std::vector<std::shared_ptr<VideoFrame>>& out) {
        if (!vd.deint.active()) return;
        vd.deint.flush();
        drainDeinterlacer(vd, out);
        for (auto& vf : vd.pendingDeint) out.push_back(std::move(vf));
        vd.pendingDeint.clear();
        vd.deint.reset();
    }

    void resetDeinterlacer(VideoDecoder& vd) {
        vd.deint.reset();
        vd.pendingDeint.clear();
        vd.deintFailed = false;
    }

    void processVideoFrame(VideoDecoder& vd, AVFrame* frame, std::vector<std::shared_ptr<VideoFrame>>& out) {
        AVFrame* srcFrame = frame;
        AVFrame* swFrame = nullptr;
        const bool hwFrame = frame->hw_frames_ctx != nullptr;
        if (hwFrame) {
            swFrame = av_frame_alloc();
            if (av_hwframe_transfer_data(swFrame, frame, 0) < 0) {
                av_frame_free(&swFrame);
                std::lock_guard<std::mutex> lk(statsMutex);
                st.decodeErrors++;
                return;
            }
            av_frame_copy_props(swFrame, frame);
            srcFrame = swFrame;
        }
        {
            std::lock_guard<std::mutex> lk(statsMutex);
            hwName = hwFrame ? vd.hw.name : "none";
        }
        auto vf = std::make_shared<VideoFrame>();
        vf->pts = tsToSec(frame->best_effort_timestamp, vd.tb);
        vf->width = srcFrame->width;
        vf->height = srcFrame->height;
        vf->codedWidth = vd.ctx ? vd.ctx->coded_width : srcFrame->width; // no codec context: NDI
        vf->codedHeight = vd.ctx ? vd.ctx->coded_height : srcFrame->height;
        {
            AVRational sar = frame->sample_aspect_ratio.num > 0 && frame->sample_aspect_ratio.den > 0 ? frame->sample_aspect_ratio : vd.sar;
            vf->sar = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0;
        }
        vf->pictType = av_get_picture_type_char(frame->pict_type);
        vf->keyframe = (frame->flags & AV_FRAME_FLAG_KEY) != 0;
        vf->interlaced = (frame->flags & AV_FRAME_FLAG_INTERLACED) != 0;
        vf->topFieldFirst = (frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) != 0;
        vf->packetSize = (int64_t)(intptr_t)frame->opaque;
        vf->hwDecoded = hwFrame;
        const char* pfn = av_get_pix_fmt_name(hwFrame && vd.ctx ? vd.ctx->sw_pix_fmt : (AVPixelFormat)frame->format);
        vf->pixFmt = pfn ? pfn : "";

        // --- ancillary
        if (const AVFrameSideData* sd = av_frame_get_side_data(frame, AV_FRAME_DATA_A53_CC)) {
            if (vd.captions.feed(sd->data, (size_t)sd->size, vf->pts)) {
                const std::string& t = vd.captions.text();
                emitSimple(EventType::Caption, t.empty() ? "caption cleared" : "CC1: " + t, vf->pts, {{"channel", "CC1"}, {"text", t}});
            }
        }
        vf->captionText = vd.captions.text();

        const TimecodeTracker::Result tr = vd.tc.update(frame, vf->pts);
        vf->timecode = tr.timecode;
        if (tr.first) {
            emitSimple(EventType::Timecode, "first timecode " + tr.timecode + " (" + tr.source + ")", vf->pts,
                       {{"timecode", tr.timecode}, {"source", tr.source}});
            std::lock_guard<std::mutex> lk(infoMutex);
            for (auto& s : info.streams)
                if (s.index == vd.streamIndex && s.timecode.empty()) s.timecode = tr.timecode;
        }
        if (tr.discontinuity)
            emitSimple(EventType::Timecode, "timecode discontinuity " + tr.expected + " -> " + tr.timecode, vf->pts,
                       {{"timecode", tr.timecode}, {"expected", tr.expected}, {"source", tr.source}});

        vf->hdr = extractHdr(frame, vd.par);
        if (vf->hdr && (!vd.hdrSeen || !hdrEqual(vf->hdr, vd.lastHdr))) {
            std::string what = vf->hdr->dolbyVision ? "Dolby Vision" : vf->hdr->hdr10Plus ? "HDR10+" : "HDR10";
            emitSimple(EventType::Hdr, (vd.hdrSeen ? "HDR metadata changed (" : "HDR metadata (") + what + ")", vf->pts, hdrToJson(*vf->hdr));
            if (vf->hdr->hdr10Plus) {
                std::lock_guard<std::mutex> lk(infoMutex);
                for (auto& s : info.streams)
                    if (s.index == vd.streamIndex && s.hdrFormat == "HDR10") s.hdrFormat = "HDR10+";
            }
        }
        if (vf->hdr) {
            vd.hdrSeen = true;
            vd.lastHdr = vf->hdr;
        }
        const int afd = extractAfd(frame);
        if (afd >= 0 && afd != vd.lastAfd) {
            emitSimple(EventType::Afd, "AFD " + std::to_string(afd), vf->pts, {{"afd", afd}, {"previous", vd.lastAfd}});
            vd.lastAfd = afd;
        }
        vf->afd = vd.lastAfd;

        // --- pixel conversion
        const AVPixelFormat sfmt = (AVPixelFormat)srcFrame->format;
        const int w = srcFrame->width, h = srcFrame->height;
        if (w > 0 && h > 0) {
            const int* srcCoef = sws_getCoefficients(swsColorspace(srcFrame));
            const int srcRange = isFullRange(srcFrame) ? 1 : 0;
            int sw = std::min(640, w);
            int sh = std::max(2, (int)std::lround((double)h * sw / w));
            sw &= ~1;
            sh &= ~1;
            if (opts.computeScope) vd.swsScope = sws_getCachedContext(vd.swsScope, w, h, sfmt, sw, sh, AV_PIX_FMT_YUV444P, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (opts.computeScope && vd.swsScope && sw > 0 && sh > 0) {
                sws_setColorspaceDetails(vd.swsScope, srcCoef, srcRange, srcCoef, srcRange, 0, 1 << 16, 1 << 16);
                auto img = std::make_shared<YuvImage>();
                img->width = sw;
                img->height = sh;
                img->y.resize((size_t)sw * sh);
                img->u.resize((size_t)sw * sh);
                img->v.resize((size_t)sw * sh);
                img->fullRange = srcRange == 1;
                img->matrix = scopeMatrix(srcFrame);
                uint8_t* dst[4] = {img->y.data(), img->u.data(), img->v.data(), nullptr};
                int dstStride[4] = {sw, sw, sw, 0};
                sws_scale(vd.swsScope, srcFrame->data, srcFrame->linesize, 0, h, dst, dstStride);
                vf->scope = std::move(img);
            }
        }
        // --- RGBA (optionally deinterlaced; the scope image above stays on the original frame)
        const int dmode = deintMode.load();
        if (dmode == 0 && vd.deint.active()) finishDeinterlacer(vd, out); // switched off: release held frames
        const bool wantDeint = opts.convertRgba && dmode != 0 && !vd.deintFailed && (dmode == 1 || vf->interlaced || vd.deint.active());
        if (wantDeint) {
            if (vd.deint.push(srcFrame, vd.tb, dmode != 1)) {
                vd.pendingDeint.push_back(std::move(vf));
                drainDeinterlacer(vd, out);
            } else {
                vd.deintFailed = true;
                emitSimple(EventType::Warning, vd.deint.error().empty() ? std::string("deinterlacer failed") : vd.deint.error());
                for (auto& p : vd.pendingDeint) out.push_back(std::move(p));
                vd.pendingDeint.clear();
                convertToRgba(vd, srcFrame, *vf);
                out.push_back(std::move(vf));
            }
        } else {
            if (opts.convertRgba) convertToRgba(vd, srcFrame, *vf);
            out.push_back(std::move(vf));
        }
        if (swFrame) av_frame_free(&swFrame);
    }

    // ------------------------------------------------------------ presenter thread
    // Master clock: audio clock while audio plays, else the system clock.
    double masterClock(bool& audioMaster) {
        std::lock_guard<std::mutex> lk(clockMutex);
        audioMaster = false;
        const double now = steadyNow();
        if (audioOutputOk.load() && opts.realtime && !std::isnan(audioWrittenPts) && (paused.load() || now - audioWriteTime < 0.5)) {
            // Raw audio clock = written pts - device buffer estimate. Real devices report buffered()
            // in bursts (CoreAudio pulls 10-40 ms at a time, QAudioSink's free space is polled), so the
            // raw value jitters by more than a frame. Run the system clock as a PLL locked to it:
            // small errors are corrected slowly, big ones (seek, underrun, discontinuity) snap.
            const double a = audioWrittenPts - audioOut->buffered();
            audioMaster = true;
            const double pred = sys.valid() ? sys.get() : NAN;
            // Until the device has actually consumed something the raw clock stands still (the
            // output is pre-filling its buffer); hold the clock there instead of letting it run.
            if (!wasAudioMaster) audioFirstRaw = a, audioRunning = false;
            const bool startedNow = !audioRunning && a > audioFirstRaw + 0.004;
            if (startedNow) audioRunning = true;
            if (std::isnan(pred) || paused.load() || !audioRunning || startedNow || std::fabs(a - pred) > 0.15) {
                sys.set(a);
                if (!audioRunning) sys.setPaused(true), sys.set(a);
            } else {
                sys.set(pred + (a - pred) * 0.02);
            }
            if (std::getenv("LP_DEBUG_SYNC") && !std::isnan(pred) && std::fabs(a - pred) > 0.02)
                fprintf(stderr, "[clk] raw=%.3f pred=%.3f err=%.3f buffered=%.3f t=%.3f\n", a, pred, a - pred, audioWrittenPts - a, wallclock());
            wasAudioMaster = true;
            if (paused.load()) sys.setPaused(true);
            else if (audioRunning) sys.setPaused(false);
            return sys.get();
        }
        wasAudioMaster = false;
        if (!paused.load()) sys.setPaused(false); // may have been held while the device pre-filled
        return sys.get();
    }

    int presentedSinceSync = 0;
    double syncWaitStart = 0;
    void presentLoop() {
        int curSerial = serial.load();
        double frameDur = 0.04;
        while (!abortReq) {
            if (paused.load() && !forcePresentOne.load() && std::isnan(exactTarget.load())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            FrameItem fi;
            if (!frameQ.peek(fi, 20)) continue;
            if (fi.serial != serial.load()) {
                frameQ.popFront();
                continue;
            }
            if (fi.serial != curSerial || presentedSinceSync == 0) {
                if (fi.serial != curSerial) presentedSinceSync = 0;
                curSerial = fi.serial;
            }
            if (fi.eof) {
                frameQ.popFront();
                if (fi.serial == exactSerial.load()) exactTarget = NAN;
                videoDone = true;
                checkEnded();
                continue;
            }
            if (fi.duration > 0) frameDur = fi.duration;
            frameDurSec = frameDur;
            const double pts = fi.frame->pts;
            if (handleExact(fi, frameDur)) continue;
            if (forcePresentOne.exchange(false) || !opts.realtime || std::isnan(pts)) {
                frameQ.popFront();
                present(fi.frame, 0);
                continue;
            }
            if (audioActive.load() && !audioClockReady.load() && presentedSinceSync > 0 && steadyNow() - syncWaitStart < 1.0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            if (auto sc = getSharedClock()) {
                if (presentShared(fi, *sc, frameDur)) continue;
            }
            bool audioMaster = false;
            double clk = masterClock(audioMaster);
            if (std::isnan(clk)) {
                std::lock_guard<std::mutex> lk(clockMutex);
                sys.set(pts);
                clk = pts;
            }
            double diff = pts - clk;
            if (std::getenv("LP_DEBUG_SYNC")) {
                static double lastLog = 0;
                if (steadyNow() - lastLog > 0.25) {
                    lastLog = steadyNow();
                    fprintf(stderr, "[sync] pts=%.3f clk=%.3f diff=%.3f audioMaster=%d vq=%.2f fq=%zu aq=%.2f\n", pts, clk, diff, (int)audioMaster,
                            videoQ.durationSec(), frameQ.size(), audioQ.durationSec());
                }
            }
            if (std::fabs(diff) > kAvNoSyncThreshold) {
                // timestamp discontinuity (or A/V far apart): re-anchor instead of stalling / dropping all
                if (!audioMaster) {
                    std::lock_guard<std::mutex> lk(clockMutex);
                    sys.set(pts);
                }
                frameQ.popFront();
                present(fi.frame, diff);
                continue;
            }
            // live latency control (system clock master; the audio thread handles audio master)
            if (live.load() && !audioMaster) {
                const double backlog = videoQ.durationSec() + frameQ.spanSec();
                // shift once, then let the late frames drain before judging the backlog again
                if (backlog > kLiveMaxLatency && steadyNow() - lastCatchup > 1.0) {
                    lastCatchup = steadyNow();
                    std::lock_guard<std::mutex> lk(clockMutex);
                    sys.set(sys.get() + (backlog - kLiveTargetLatency));
                    continue;
                }
            }
            if (diff > 0.002) {
                std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(std::min(diff, 0.01) * 1e6)));
                continue;
            }
            if (diff < -frameDur && frameQ.size() > 1) {
                if (std::getenv("LP_DEBUG_SYNC"))
                    fprintf(stderr, "[sync] drop pts=%.3f clk=%.3f diff=%.3f audioMaster=%d t=%.3f\n", pts, clk, diff, (int)audioMaster, wallclock());
                frameQ.popFront();
                std::lock_guard<std::mutex> lk(statsMutex);
                st.videoFramesDropped++;
                continue;
            }
            frameQ.popFront();
            present(fi.frame, diff);
        }
    }

    // Exact seek (frame step): drop the frames before the target without presenting them or
    // touching the clock, then show the target. Returns true if the frame was consumed.
    bool handleExact(const FrameItem& fi, double frameDur) {
        const double ex = exactTarget.load();
        if (std::isnan(ex)) return false;
        if (fi.serial != exactSerial.load()) { // a retry seek is on its way: nothing here is wanted
            frameQ.popFront();
            return true;
        }
        const double pts = fi.frame->pts;
        if (exactCheckedSerial != fi.serial) {
            exactCheckedSerial = fi.serial;
            // the demuxer landed after the target (e.g. on the next GOP): seek further back
            const double back = exactBackoff.load();
            if (!std::isnan(pts) && pts > ex + frameDur / 2 && exactRetries.load() < 5 && back < 8.0) {
                const double nb = std::min(8.0, back <= 0 ? 0.5 : back * 2);
                ++exactRetries;
                if (std::getenv("LP_DEBUG_SYNC")) fprintf(stderr, "[step] landed at %.3f past target %.3f, backing off %.1f s\n", pts, ex, nb);
                exactBackoff = nb;
                exactSerial = -1;
                pendingExact = ex;
                seekTarget = std::max(0.0, ex - containerStartSec.load() - nb);
                seekReq = true;
                frameQ.popFront();
                return true;
            }
        }
        if (!std::isnan(pts) && pts < ex - frameDur / 2) {
            frameQ.popFront();
            return true;
        }
        exactTarget = NAN;
        if (!paused.load()) return false; // resume resync: present through the normal (clocked) path
        forcePresentOne = false;
        frameQ.popFront();
        present(fi.frame, 0);
        return true;
    }

    // Presentation against a SharedClock (multiviewer synced mode). Returns true if the frame was
    // handled (presented, dropped or waited on); the caller then loops.
    bool presentShared(const FrameItem& fi, SharedClock& sc, double frameDur) {
        const double pts = fi.frame->pts;
        const double off = clockOffset.load();
        if (!sc.valid()) { // clock not started yet: show the first picture, then hold
            if (presentedSinceSync == 0) {
                frameQ.popFront();
                present(fi.frame, 0);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return true;
        }
        bool audioMaster = false;
        double clk = masterClock(audioMaster);
        if (audioMaster) {
            if (std::getenv("LP_DEBUG_SYNC")) fprintf(stderr, "[drive] audio=%.3f shared=%.3f err=%.3f\n", clk - off, sc.now(), clk - off - sc.now());
            sc.drive(clk - off); // the audible tile keeps lip-sync and drives everyone
        }
        else clk = sc.now() + off;
        const double diff = pts - clk;
        if (diff > 0.002) { // early (possibly by a lot: tiles start at different media times)
            std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(std::min(diff, 0.01) * 1e6)));
            return true;
        }
        if (diff < -frameDur && frameQ.size() > 1) {
            frameQ.popFront();
            std::lock_guard<std::mutex> lk(statsMutex);
            st.videoFramesDropped++;
            return true;
        }
        frameQ.popFront();
        present(fi.frame, diff);
        return true;
    }

    void present(const std::shared_ptr<VideoFrame>& f, double diff) {
        if (presentedSinceSync++ == 0) syncWaitStart = steadyNow();
        lastPresentedPts = f->pts;
        {
            std::lock_guard<std::mutex> lk(statsMutex);
            st.videoFramesPresented++;
            st.avSyncMs = diff * 1000.0;
        }
        if (listener) listener->onVideoFrame(f);
    }

    // ------------------------------------------------------------ audio thread
    struct AudioDecoder {
        AVCodecContext* ctx = nullptr;
        SwrContext* swr = nullptr;
        AVRational tb{1, 90000};
        int inRate = 0, inFmt = -1;
        AVChannelLayout inLayout{};
        int outChannels = 0;
        std::vector<std::string> names;
        std::vector<float> buf;
        ~AudioDecoder() {
            avcodec_free_context(&ctx);
            swr_free(&swr);
            av_channel_layout_uninit(&inLayout);
        }
    };

    bool configureResampler(AudioDecoder& ad, const AVFrame* f) {
        swr_free(&ad.swr);
        av_channel_layout_uninit(&ad.inLayout);
        AVChannelLayout in{};
        if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || f->ch_layout.nb_channels <= 0)
            av_channel_layout_default(&in, f->ch_layout.nb_channels > 0 ? f->ch_layout.nb_channels : 2);
        else
            av_channel_layout_copy(&in, &f->ch_layout);
        AVChannelLayout out{};
        av_channel_layout_copy(&out, &in);
        int r = swr_alloc_set_opts2(&ad.swr, &out, AV_SAMPLE_FMT_FLT, f->sample_rate, &in, (AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
        if (r >= 0) r = swr_init(ad.swr);
        ad.names.clear();
        for (int i = 0; i < out.nb_channels; ++i) ad.names.push_back(channelShortName(av_channel_layout_channel_from_index(&out, (unsigned)i)));
        ad.outChannels = out.nb_channels;
        av_channel_layout_copy(&ad.inLayout, &f->ch_layout);
        ad.inRate = f->sample_rate;
        ad.inFmt = f->format;
        av_channel_layout_uninit(&in);
        av_channel_layout_uninit(&out);
        if (r < 0) {
            swr_free(&ad.swr);
            emitSimple(EventType::Error, "cannot configure audio resampler: " + avErr(r));
            return false;
        }
        meter.configure(ad.inRate, ad.outChannels, ad.names);
        audioOut->close();
        const bool ok = opts.realtime && audioEnabled.load() && audioOut->open(ad.inRate, ad.outChannels);
        if (opts.realtime && audioEnabled.load() && !ok) emitSimple(EventType::Warning, "audio output unavailable - playing video only on system clock");
        if (!ok) audioClockReady = true, lastAudioRetry = steadyNow();
        if (ok) audioOut->setPaused(paused.load());
        audioOutputOk = ok;
        return true;
    }

    void audioLoop() {
        AudioDecoder ad;
        AVFrame* frame = av_frame_alloc();
        int mySerial = serial.load();
        while (!abortReq) {
            // live latency control: keep the audio backlog bounded
            if (live.load() && opts.realtime && audioQ.durationSec() > kLiveMaxLatency) audioQ.dropOldest(kLiveTargetLatency);
            PktItem it;
            if (!audioQ.pop(it, 50)) continue;
            if (it.kind == PktItem::Reconfig) {
                avcodec_free_context(&ad.ctx);
                const AVCodec* codec = avcodec_find_decoder(it.par->codec_id);
                if (codec) {
                    ad.ctx = avcodec_alloc_context3(codec);
                    avcodec_parameters_to_context(ad.ctx, it.par);
                    ad.ctx->pkt_timebase = it.tb;
                    if (avcodec_open2(ad.ctx, codec, nullptr) < 0) {
                        avcodec_free_context(&ad.ctx);
                        emitSimple(EventType::Error, "cannot open audio decoder");
                    }
                } else {
                    emitSimple(EventType::Error, std::string("no decoder for ") + avcodec_get_name(it.par->codec_id));
                }
                ad.tb = it.tb;
                ad.inRate = 0;
                it.release();
                continue;
            }
            if (it.kind == PktItem::Flush) {
                mySerial = it.serial;
                if (ad.ctx) avcodec_flush_buffers(ad.ctx);
                audioOut->flush();
                it.release();
                continue;
            }
            if (it.serial != serial.load()) {
                it.release();
                continue;
            }
            if (!ad.ctx) {
                if (it.kind == PktItem::Eof) finishAudio();
                it.release();
                continue;
            }
            int r = it.kind == PktItem::Eof ? avcodec_send_packet(ad.ctx, nullptr) : avcodec_send_packet(ad.ctx, it.pkt);
            if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF) {
                std::lock_guard<std::mutex> lk(statsMutex);
                st.decodeErrors++;
            }
            while (!abortReq) {
                r = avcodec_receive_frame(ad.ctx, frame);
                if (r < 0) break;
                handleAudioFrame(ad, frame, mySerial);
                av_frame_unref(frame);
            }
            if (it.kind == PktItem::Eof) {
                avcodec_flush_buffers(ad.ctx);
                finishAudio();
            }
            it.release();
        }
        av_frame_free(&frame);
    }

    void finishAudio() {
        audioClockReady = true;
        // let the device drain so the clock reaches the end, then mark done
        const double deadline = steadyNow() + 2.0;
        while (!abortReq && audioOutputOk.load() && audioOut->buffered() > 0.01 && steadyNow() < deadline && !paused.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        audioDone = true;
        checkEnded();
    }

    void handleAudioFrame(AudioDecoder& ad, AVFrame* f, int mySerial) {
        if (f->sample_rate <= 0 || f->nb_samples <= 0) return;
        if (!ad.swr || f->sample_rate != ad.inRate || f->format != ad.inFmt || av_channel_layout_compare(&f->ch_layout, &ad.inLayout) != 0)
            if (!configureResampler(ad, f)) return;
        const int ch = ad.outChannels;
        const int maxOut = swr_get_out_samples(ad.swr, f->nb_samples);
        if (maxOut <= 0) return;
        auto block = std::make_shared<AudioBlock>();
        block->samples.resize((size_t)maxOut * ch);
        uint8_t* outp[1] = {reinterpret_cast<uint8_t*>(block->samples.data())};
        const int got = swr_convert(ad.swr, outp, maxOut, (const uint8_t**)f->extended_data, f->nb_samples);
        if (got <= 0) return;
        block->samples.resize((size_t)got * ch);
        block->pts = tsToSec(f->best_effort_timestamp, ad.tb);
        if (audioAlign.load()) {
            const double deadline = steadyNow() + 2.0;
            while (std::isnan(videoStartPts.load()) && audioAlign.load() && !abortReq && serial.load() == mySerial && steadyNow() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            const double v = videoStartPts.load();
            if (!std::isnan(v) && !std::isnan(block->pts) && block->pts + (double)got / ad.inRate < v) return; // before the video restart
            audioAlign = false;
        }
        block->sampleRate = ad.inRate;
        block->channels = ch;
        block->channelNames = ad.names;
        {
            std::lock_guard<std::mutex> lk(statsMutex);
            st.audioFramesDecoded++;
        }
        meter.push(block->samples.data(), (size_t)got);
        if (listener) listener->onAudio(block);
        if (!opts.realtime) return;

        if (!audioEnabled.load() && audioOutputOk.load()) { // muted tile: release the device
            audioOut->close();
            audioOutputOk = false;
            std::lock_guard<std::mutex> lk(clockMutex);
            audioWrittenPts = NAN;
        } else if (audioEnabled.load() && !audioOutputOk.load() && audioEnableReq.exchange(false)) {
            if (audioOut->open(ad.inRate, ad.outChannels)) {
                audioOut->setPaused(paused.load());
                audioOutputOk = true;
            }
        }
        if (audioOutputOk.load()) {
            // synced: the audible tile waits until the shared clock runs, then catches up to it
            if (auto sc = getSharedClock()) {
                while (!abortReq && serial.load() == mySerial && (!sc->valid() || sc->paused()))
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                // The device paces the audible tile and its audio clock drives the shared clock; only
                // skip audio that is far behind (e.g. right after a synced seek / driver change).
                const double s = sc->now() + clockOffset.load();
                if (!std::isnan(block->pts) && !std::isnan(s) && block->pts + (double)got / ad.inRate < s - 0.5) return;
            }
            size_t off = 0;
            const size_t frames = (size_t)got;
            double stalledSince = 0;
            while (off < frames && !abortReq && serial.load() == mySerial) {
                if (paused.load()) {
                    stalledSince = 0;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }
                const size_t n = audioOut->write(block->samples.data() + off * ch, frames - off);
                off += n;
                if (n == 0) {
                    if (stalledSince == 0) stalledSince = steadyNow();
                    else if (steadyNow() - stalledSince > 1.5) { // device gone / not consuming
                        audioOutputOk = false;
                        lastAudioRetry = steadyNow();
                        emitSimple(EventType::Warning, "audio output lost - playing video only on system clock");
                        break;
                    }
                } else {
                    stalledSince = 0;
                }
                if (n > 0 && !std::isnan(block->pts)) {
                    std::lock_guard<std::mutex> lk(clockMutex);
                    audioWrittenPts = block->pts + (double)off / ad.inRate;
                    audioWriteTime = steadyNow();
                    audioClockReady = true;
                } else if (n == 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }
        } else if (!abortReq && audioEnabled.load() && steadyNow() - lastAudioRetry > 5.0) {
            // retry the device every 5 s (USB headset re-plugged, default device switched back...)
            lastAudioRetry = steadyNow();
            if (audioOut->open(ad.inRate, ad.outChannels)) {
                audioOut->setPaused(paused.load());
                audioOutputOk = true;
                emitSimple(EventType::Info, "audio output restored");
            }
        }
        if (!audioOutputOk.load() && !std::isnan(block->pts)) {
            // no device: pace roughly against the system clock so onAudio stays near real time
            for (;;) {
                if (abortReq || serial.load() != mySerial) break;
                const double clk = paceClock();
                if (std::isnan(clk) || block->pts - clk < 0.2 || std::fabs(block->pts - clk) > kAvNoSyncThreshold) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    }


    // ------------------------------------------------------------ NDI input
    // The input thread owns the receiver and watches for stalls / metadata; video and audio are
    // captured on the video and audio threads (NDIlib_recv_capture_v3 is safe to call concurrently
    // per frame type), converted to AVFrames and fed to the same processVideoFrame /
    // handleAudioFrame path decoded frames take.
    double ndiPts(int64_t t) {
        if (t == INT64_MIN) return NAN;
        int64_t b = ndiBase.load();
        if (b == INT64_MIN) {
            ndiBase.compare_exchange_strong(b, t);
            b = ndiBase.load();
        }
        return (double)(t - b) / 1e7;
    }

    void refreshNdiInfo(bool notify, bool changed) {
        NdiVideoDesc v;
        NdiAudioDesc a;
        {
            std::lock_guard<std::mutex> lk(ndiDescMutex);
            v = ndiV;
            a = ndiA;
        }
        std::string addr;
        if (NdiDiscovery::shared().running())
            for (const auto& s : NdiDiscovery::shared().sources())
                if (s.name == ndiName) addr = s.urlAddress;
        MediaInfo mi = buildNdiMediaInfo(redactUrl(src.url), ndiName, addr, v, a);
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            for (auto& s : mi.streams)
                for (auto& o : info.streams)
                    if (o.index == s.index && s.timecode.empty() && !o.timecode.empty() && o.mediaType == s.mediaType) s.timecode = o.timecode;
            info = mi;
        }
        if (changed) emitSimple(EventType::StreamChange, "stream parameters changed", NAN, {{"streams", (int)mi.streams.size()}});
        if (notify && listener) listener->onInfo(mi);
    }

    void ndiInputLoop() {
#if defined(LP_HAVE_NDI)
        setState(PlayerState::Opening);
        opening = true;
        const double timeout = opts.openTimeoutSec > 0 ? opts.openTimeoutSec : 10.0;
        openDeadline = steadyNow() + timeout;
        const NDIlib_v6* api = ndiApi();
        ndiName = ndiSourceNameFromUrlPart(src.host);
        std::string err;
        if (!api) err = ndiStatus();
        else if (ndiName.empty()) err = "no NDI source name (expected ndi://MACHINE (Source))";
        NDIlib_recv_instance_t recv = err.empty() ? ndiCreateReceiver(ndiName, true, &err) : nullptr;
        if (!recv) {
            opening = false;
            if (!abortReq) {
                emitSimple(EventType::Error, err);
                setState(PlayerState::Error, err);
            }
            return;
        }
        ndiRecv = recv;
        live = true;
        durationSec = NAN;
        refreshNdiInfo(false, false);
        videoActive = opts.decodeVideo;
        videoThread = std::thread([this] { ndiVideoLoop(); });
        if (opts.decodeVideo) presentThread = std::thread([this] { presentLoop(); });
        audioThread = std::thread([this] { ndiAudioLoop(); });

        while (!abortReq && !ndiFirstData.load() && steadyNow() < openDeadline) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (abortReq) {
            opening = false;
            return;
        }
        if (!ndiFirstData.load()) {
            opening = false;
            ndiStop = true;
            err = "cannot open " + redactUrl(src.url) + ": NDI source not found or not sending (timeout after " + std::to_string((int)std::ceil(timeout)) +
                  " s)";
            emitSimple(EventType::Error, err);
            setState(PlayerState::Error, err);
            return;
        }
        // let a first audio frame arrive so the initial MediaInfo has both streams
        const double settle = steadyNow() + 0.3;
        while (!abortReq && steadyNow() < settle) {
            {
                std::lock_guard<std::mutex> lk(ndiDescMutex);
                if (ndiV.valid && ndiA.valid) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        opening = false;
        infoDirty = false;
        refreshNdiInfo(true, false);
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            emitSimple(EventType::Info, "NDI connected: " + ndiName, NAN,
                       {{"source", ndiName}, {"url_address", info.container.metadata.count("ndi_url_address") ? info.container.metadata["ndi_url_address"] : ""}});
        }
        setState(paused ? PlayerState::Paused : PlayerState::Playing);
        lastDataTime = steadyNow();

        std::string lastMeta;
        double lastMetaTime = 0;
        int64_t lastDropped = 0;
        double lastPerf = steadyNow();
        while (!abortReq) {
            NDIlib_metadata_frame_t md;
            const NDIlib_frame_type_e t = api->recv_capture_v3(recv, nullptr, nullptr, &md, 50);
            if (t == NDIlib_frame_type_metadata) {
                std::string xml = md.p_data ? std::string(md.p_data, md.length > 0 ? strnlen(md.p_data, (size_t)md.length) : strlen(md.p_data)) : std::string();
                api->recv_free_metadata(recv, &md);
                const double now = steadyNow();
                if (!xml.empty() && (xml != lastMeta || now - lastMetaTime > 30.0)) { // senders repeat the same XML
                    lastMeta = xml;
                    lastMetaTime = now;
                    const bool cut = xml.size() > 2000;
                    if (cut) xml.resize(2000);
                    std::string head = xml.substr(0, 80);
                    for (char& c : head)
                        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
                    emitSimple(EventType::Info, "NDI metadata: " + head + (xml.size() > 80 ? "..." : ""), NAN, {{"xml", xml}, {"truncated", cut}});
                }
            } else if (t == NDIlib_frame_type_error) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            const double now = steadyNow();
            if (state.load() == PlayerState::Playing && lastDataTime.load() > 0 && now - lastDataTime.load() > 2.0) {
                setState(PlayerState::Buffering, "no data received");
                if (!inputLost.exchange(true)) emitSimple(EventType::Warning, "input lost, reconnecting", NAN, {{"reason", "no NDI frames for 2 s"}});
            }
            if (infoDirty.exchange(false)) refreshNdiInfo(true, true);
            if (now - lastPerf > 1.0) {
                lastPerf = now;
                NDIlib_recv_performance_t total, dropped;
                api->recv_get_performance(recv, &total, &dropped);
                if (dropped.video_frames > lastDropped) {
                    std::lock_guard<std::mutex> lk(statsMutex);
                    st.videoFramesDropped += (uint64_t)(dropped.video_frames - lastDropped);
                }
                lastDropped = std::max(lastDropped, dropped.video_frames);
            }
        }
#endif
    }

    // NDI timecode presence per stream: warn when the sender stamps none (NDI synthesizes it) and when it
    // comes back. -1 = no frame seen yet.
    std::atomic<int64_t> ndiAudioTc{INT64_MAX};
    std::atomic<int> ndiAudioTcStamped{-1};
    std::atomic<int> ndiTcSeen[2] = {{-1}, {-1}};
    void noteNdiTimecode(bool audio, bool stamped) {
        const int now = stamped ? 1 : 0;
        const int was = ndiTcSeen[audio ? 1 : 0].exchange(now);
        if (was == now) return;
        const char* what = audio ? "audio" : "video";
        if (!stamped)
            emitSimple(EventType::Warning, std::string("NDI ") + what + " timecode missing: the sender stamps no timecode (NDI synthesizes one from the sender clock)");
        else if (was == 0)
            emitSimple(EventType::Info, std::string("NDI ") + what + " timecode present again (stamped by the sender)");
    }

    void ndiVideoLoop() {
#if defined(LP_HAVE_NDI)
        const NDIlib_v6* api = ndiApi();
        auto recv = static_cast<NDIlib_recv_instance_t>(ndiRecv);
        VideoDecoder vd;
        vd.tb = AVRational{1, 10000000};
        vd.streamIndex = 0;
        AVFrame* pending = nullptr;
        std::string lastErr;
        while (!abortReq && !ndiStop) {
            NDIlib_video_frame_v2_t v;
            const NDIlib_frame_type_e t = api->recv_capture_v3(recv, &v, nullptr, nullptr, 100);
            if (t == NDIlib_frame_type_error) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            if (t != NDIlib_frame_type_video) continue;
            const int64_t when = ndiFrameTime(v.timestamp, v.timecode);
            const int64_t tc = v.timecode;
            const bool vStamped = ndiTimecodeStamped(v.timecode, v.timestamp);
            if (std::getenv("LP_DEBUG_NDI_TC")) fprintf(stderr, "[ndi-tc] video tc=%lld ts=%lld\n", (long long)v.timecode, (long long)v.timestamp);
            const size_t bytes = (size_t)std::max(0, v.line_stride_in_bytes) * (size_t)std::max(0, v.yres);
            NdiVideoDesc desc;
            std::string err;
            AVFrame* f = ndiVideoToAVFrame(v, pending, desc, &err);
            api->recv_free_video_v2(recv, &v);
            noteBytes(bytes);
            ndiFirstData = true;
            if (!err.empty() && err != lastErr) emitSimple(EventType::Warning, err);
            lastErr = err;
            if (desc.valid) {
                desc.tcStamped = vStamped ? 1 : 0;
                std::lock_guard<std::mutex> lk(ndiDescMutex);
                if (desc != ndiV) ndiV = desc, infoDirty = true;
            }
            noteNdiTimecode(false, vStamped);
            if (!f) continue; // first field of a pair, or unsupported
            const AVRational fr{desc.frN, desc.frD};
            if (fr.num > 0 && fr.den > 0 && av_cmp_q(fr, vd.frameRate) != 0) {
                vd.frameRate = fr;
                vd.tc.configure(fr, "", NAN);
            }
            const double pts = ndiPts(when);
            f->pts = f->best_effort_timestamp = std::isnan(pts) ? AV_NOPTS_VALUE : std::llround(pts * 1e7);
            if (vStamped) attachNdiTimecode(f, tc, desc.frN, desc.frD); // a synthesized one is not the sender's timecode
            f->opaque = (void*)(intptr_t)bytes;
            if (listener) {
                PacketStat ps;
                ps.streamIndex = 0;
                ps.mediaType = 'v';
                ps.pts = ps.dts = pts;
                ps.wallclock = wallclock();
                ps.size = (int)std::min<size_t>(bytes, INT32_MAX);
                ps.keyframe = true;
                listener->onPacket(ps);
            }
            if (enc.active()) enc.pushVideo(f, pts, fr);
            // live pause: keep draining the receiver, show the live picture again on resume
            if (opts.decodeVideo && !paused.load() && !ndiStop) {
                std::vector<std::shared_ptr<VideoFrame>> ready;
                processVideoFrame(vd, f, ready);
                {
                    std::lock_guard<std::mutex> lk(statsMutex);
                    st.videoFramesDecoded++;
                }
                const int aSt = ndiAudioTcStamped.load();
                const std::string aTc = aSt >= 0 ? ndiTimecodeText(ndiAudioTc.load(), desc.frN, desc.frD) : std::string();
                for (auto& vf : ready) {
                    vf->videoTcStamped = vStamped ? 1 : 0;
                    vf->audioTcStamped = (int8_t)aSt;
                    vf->audioTimecode = aSt == 1 ? aTc : std::string();
                }
                deliverFrames(vd, ready, serial.load());
            }
            av_frame_free(&f);
        }
        av_frame_free(&pending);
#endif
    }

    void ndiAudioLoop() {
#if defined(LP_HAVE_NDI)
        const NDIlib_v6* api = ndiApi();
        auto recv = static_cast<NDIlib_recv_instance_t>(ndiRecv);
        AudioDecoder ad;
        ad.tb = AVRational{1, 10000000};
        std::string lastErr;
        while (!abortReq && !ndiStop) {
            NDIlib_audio_frame_v3_t a;
            const NDIlib_frame_type_e t = api->recv_capture_v3(recv, nullptr, &a, nullptr, 100);
            if (t == NDIlib_frame_type_error) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            if (t != NDIlib_frame_type_audio) continue;
            const int64_t when = ndiFrameTime(a.timestamp, a.timecode);
            if (std::getenv("LP_DEBUG_NDI_TC")) fprintf(stderr, "[ndi-tc] audio tc=%lld ts=%lld n=%d\n", (long long)a.timecode, (long long)a.timestamp, a.no_samples);
            const size_t bytes = (size_t)std::max(0, a.no_samples) * (size_t)std::max(0, a.no_channels) * sizeof(float);
            std::string err;
            AVFrame* f = ndiAudioToAVFrame(a, &err);
            const bool aStamped = ndiTimecodeStamped(a.timecode, a.timestamp);
            ndiAudioTc = a.timecode;
            ndiAudioTcStamped = aStamped ? 1 : 0;
            noteNdiTimecode(true, aStamped);
            NdiAudioDesc desc;
            desc.valid = a.sample_rate > 0 && a.no_channels > 0;
            desc.tcStamped = aStamped ? 1 : 0;
            desc.sampleRate = a.sample_rate;
            desc.channels = a.no_channels;
            api->recv_free_audio_v3(recv, &a);
            noteBytes(bytes);
            ndiFirstData = true;
            if (!err.empty() && err != lastErr) emitSimple(EventType::Warning, err);
            lastErr = err;
            if (desc.valid) {
                std::lock_guard<std::mutex> lk(ndiDescMutex);
                if (desc != ndiA) ndiA = desc, infoDirty = true;
            }
            if (!f) continue;
            const double pts = ndiPts(when);
            f->pts = f->best_effort_timestamp = std::isnan(pts) ? AV_NOPTS_VALUE : std::llround(pts * 1e7);
            if (listener) {
                PacketStat ps;
                {
                    std::lock_guard<std::mutex> lk(ndiDescMutex);
                    ps.streamIndex = ndiV.valid ? 1 : 0;
                }
                ps.mediaType = 'a';
                ps.pts = ps.dts = pts;
                ps.wallclock = wallclock();
                ps.size = (int)std::min<size_t>(bytes, INT32_MAX);
                ps.keyframe = true;
                listener->onPacket(ps);
            }
            if (enc.active()) enc.pushAudio(f, pts);
            if (opts.decodeAudio && !paused.load() && !ndiStop) {
                audioActive = true;
                handleAudioFrame(ad, f, serial.load()); // resampler follows rate / layout changes
            }
            av_frame_free(&f);
        }
#endif
    }

    // ------------------------------------------------------------ lifecycle
    void resetForOpen() {
        abortReq = false;
        ndiAudioTc = INT64_MAX;
        ndiAudioTcStamped = -1;
        ndiTcSeen[0] = -1;
        ndiTcSeen[1] = -1;
        videoQ.setAbort(false);
        audioQ.setAbort(false);
        frameQ.setAbort(false);
        videoQ.clear();
        audioQ.clear();
        frameQ.clear();
        serial = 0;
        seekReq = false;
        paused = false;
        forcePresentOne = false;
        infoDirty = false;
        videoActive = audioActive = false;
        videoDone = audioDone = false;
        inputEof = false;
        inputLost = false;
        ndiFirstData = false;
        ndiStop = false;
        ndiBase = INT64_MIN;
        {
            std::lock_guard<std::mutex> lk(ndiDescMutex);
            ndiV = NdiVideoDesc{};
            ndiA = NdiAudioDesc{};
        }
        live = src.live;
        durationSec = NAN;
        videoIdx = audioIdx = -1;
        audioOutputOk = false;
        audioClockReady = !opts.realtime;
        lastPresentedPts = NAN;
        frameDurSec = 0.04;
        pendingExact = NAN;
        exactTarget = NAN;
        exactSerial = -1;
        exactBackoff = 0;
        exactRetries = 0;
        resyncOnResume = false;
        exactCheckedSerial = -1;
        {
            std::lock_guard<std::mutex> lk(clockMutex);
            sys = SysClock{};
            audioWrittenPts = NAN;
        }
        {
            std::lock_guard<std::mutex> lk(statsMutex);
            st = PlayerStats{};
            rateWindowStart = 0;
            rateWindowBytes = 0;
            hwName = "none";
        }
        {
            std::lock_guard<std::mutex> lk(infoMutex);
            info = MediaInfo{};
            signature.clear();
        }
        ts.reset();
        openTime = steadyNow();
        lastDataTime = 0;
    }

    void close() {
        if (!running.exchange(false)) return;
        abortReq = true;
        videoQ.setAbort(true);
        audioQ.setAbort(true);
        frameQ.setAbort(true);
        // release an audio thread blocked in the device (write/open waiting on the GUI thread)
        if (audioOut) audioOut->close();
        if (inputThread.joinable()) inputThread.join();
        if (presentThread.joinable()) presentThread.join();
        if (videoThread.joinable()) videoThread.join();
        if (audioThread.joinable()) audioThread.join();
        raw.stop();
        remux.stop();
        enc.stop();
        if (audioOut) audioOut->close();
        closeInput();
#if defined(LP_HAVE_NDI)
        if (ndiRecv) {
            ndiApi()->recv_destroy(static_cast<NDIlib_recv_instance_t>(ndiRecv)); // after the capture threads joined
            ndiRecv = nullptr;
        }
#endif
        videoQ.clear();
        audioQ.clear();
        frameQ.clear();
        setState(PlayerState::Idle);
    }
};

// ====================================================================== Player

Player::Player(IPlayerListener* listener, std::unique_ptr<IAudioOutput> audio)
    : d(std::make_unique<Impl>(listener, audio ? std::move(audio) : makeNullAudioOutput(true))) {}

Player::~Player() { close(); }

bool Player::open(const OpenOptions& opts) {
    close();
    d->opts = opts;
    d->src = classifyUrl(opts.url);
    d->resetForOpen();
    d->ndiMode = d->src.mode == InputMode::Ndi;
    if (d->ndiMode && !ndiAvailable()) {
        const std::string m = ndiBuiltIn() ? ndiStatus() : std::string("NDI support not built (NDI SDK missing)");
        d->emitSimple(EventType::Error, m);
        d->setState(PlayerState::Error, m);
        return false;
    }
    d->deintMode = opts.deinterlace;
    {
        std::lock_guard<std::mutex> lk(d->clockMutex);
        d->sharedClock = opts.sharedClock;
    }
    d->clockOffset = opts.clockOffsetSec;
    d->audioEnabled = opts.audioEnabled;
    d->maxOutW = opts.maxOutputWidth;
    d->startTimeSec = NAN;
    d->teeMode = d->src.mode == InputMode::TeeTs || d->src.mode == InputMode::RtpTs;
    d->rtpMode = d->src.mode == InputMode::RtpTs;
    // pre-roll only makes sense for sources read at (roughly) real-time rate
    d->raw.setPreroll(d->teeMode && (opts.realtime || d->src.live) ? opts.prerollSeconds : 0);
    avformat_network_init();
    d->running = true;
    d->inputThread = std::thread([this] {
        if (d->ndiMode) d->ndiInputLoop();
        else d->inputLoop();
    });
    return true;
}

void Player::close() { d->close(); }

void Player::setPaused(bool p) {
    if (!d->running) return;
    std::lock_guard<std::mutex> lk(d->stepMutex);
    const PlayerState s = d->state.load();
    if (s != PlayerState::Playing && s != PlayerState::Paused && s != PlayerState::Buffering) return;
    if (!p && d->resyncOnResume.exchange(false) && !d->live.load()) {
        // forward steps moved the picture past the (paused) audio: restart both from the next frame
        double t = d->pendingExact.load();
        if (std::isnan(t)) t = d->exactTarget.load();
        const double last = d->lastPresentedPts.load();
        if (std::isnan(t) && !std::isnan(last)) t = last + d->frameDurSec.load();
        if (!std::isnan(t)) {
            d->exactRetries = 0;
            d->pendingExact = t;
            d->seekTarget = std::max(0.0, t - d->containerStartSec.load() - d->exactBackoff.load());
            d->seekReq = true;
        }
    }
    if (!p && d->ndiMode && d->paused.load()) {
        // live NDI resume: frames received while paused were dropped, so restart presentation
        // from the live edge instead of from the pause point
        d->frameQ.clear();
        if (d->audioOut) d->audioOut->flush();
        std::lock_guard<std::mutex> lk(d->clockMutex);
        d->sys = SysClock{};
        d->audioWrittenPts = NAN;
    }
    d->paused = p;
    if (d->audioOut) d->audioOut->setPaused(p);
    {
        std::lock_guard<std::mutex> lk(d->clockMutex);
        d->sys.setPaused(p);
    }
    d->setState(p ? PlayerState::Paused : PlayerState::Playing);
}

bool Player::seek(double seconds) {
    if (!d->running || d->live.load() || std::isnan(d->durationSec.load())) return false;
    std::lock_guard<std::mutex> lk(d->stepMutex);
    d->pendingExact = NAN;
    d->resyncOnResume = false;
    d->seekTarget = std::max(0.0, seconds);
    d->seekReq = true;
    return true;
}

bool Player::stepFrame(int dir) {
    if (dir == 0 || !d->running || d->live.load() || std::isnan(d->durationSec.load()) || !d->videoActive.load()) return false;
    const PlayerState s = d->state.load();
    if (s != PlayerState::Playing && s != PlayerState::Paused && s != PlayerState::Buffering && s != PlayerState::Ended)
        return false;
    if (s == PlayerState::Ended) { // past the last frame: stay put, stepping back still works
        if (dir > 0) return false;
        d->paused = true;
        if (d->audioOut) d->audioOut->setPaused(true);
        {
            std::lock_guard<std::mutex> lk(d->clockMutex);
            d->sys.setPaused(true);
        }
        d->setState(PlayerState::Paused);
    } else if (!d->paused.load()) {
        setPaused(true);
    }
    std::lock_guard<std::mutex> lk(d->stepMutex);
    const double fd = d->frameDurSec.load();
    // an exact step still in flight: accumulate from its target
    double pending = d->pendingExact.load();
    if (std::isnan(pending)) pending = d->exactTarget.load();
    double target;
    if (dir > 0) {
        if (std::isnan(pending)) {
            d->forcePresentOne = true; // the presenter shows the next queued frame (waits for one)
            d->resyncOnResume = true;
            return true;
        }
        target = pending + fd;
    } else {
        const double base = std::isnan(pending) ? d->lastPresentedPts.load() : pending;
        if (std::isnan(base)) return false;
        target = base - fd;
        const double first = d->startTimeSec.load();
        if (!std::isnan(first) && target < first) target = first;
    }
    d->forcePresentOne = false;
    d->resyncOnResume = false;
    d->exactRetries = 0;
    d->pendingExact = target;
    d->seekTarget = std::max(0.0, target - d->containerStartSec.load() - d->exactBackoff.load());
    d->seekReq = true;
    return true;
}

double Player::frameDuration() const { return d->frameDurSec.load(); }

void Player::setSharedClock(std::shared_ptr<SharedClock> clock) {
    std::lock_guard<std::mutex> lk(d->clockMutex);
    d->sharedClock = std::move(clock);
    d->sys.invalidate(); // own clock re-anchors on the next frame when detached
}
void Player::setClockOffset(double sec) { d->clockOffset = sec; }
void Player::setAudioEnabled(bool enabled) {
    d->audioEnabled = enabled;
    if (enabled) d->audioEnableReq = true;
}
void Player::setMaxOutputWidth(int px) { d->maxOutW = std::max(0, px); }
bool Player::seekPts(double streamPts) {
    if (std::isnan(streamPts)) return false;
    return seek(streamPts - d->containerStartSec.load());
}
double Player::startTime() const { return d->startTimeSec.load(); }

void Player::setDeinterlace(int mode) { d->deintMode = std::clamp(mode, -1, 1); }

void Player::setVolume(float v) {
    if (d->audioOut) d->audioOut->setVolume(std::clamp(v, 0.0f, 1.0f));
}

bool Player::startRecording(const RecordOptions& opts, std::string* error) {
    if (!d->running) {
        if (error) *error = "player is not open";
        return false;
    }
    if (d->ndiMode) {
        NdiAudioDesc a;
        {
            std::lock_guard<std::mutex> lk(d->ndiDescMutex);
            a = d->ndiA;
        }
        const std::string base = autoRecordingBaseName("ndi", ndiSourceNameFromUrlPart(d->src.host));
        return d->enc.start(opts, base, true, a.valid ? a.sampleRate : 0, a.valid ? a.channels : 0, error);
    }
    const std::string base = autoRecordingBaseName(d->src.scheme, d->src.host);
    if (d->teeMode) return d->raw.start(opts, base, error);
    return d->remux.start(opts, base, error);
}

void Player::stopRecording() {
    d->raw.stop();
    d->remux.stop();
    d->enc.stop();
}

RecordingStatus Player::recordingStatus() const {
    if (d->ndiMode) return d->enc.status();
    if (d->teeMode) return d->raw.status();
    return d->remux.status();
}

PlayerState Player::state() const { return d->state.load(); }

MediaInfo Player::info() const {
    std::lock_guard<std::mutex> lk(d->infoMutex);
    return d->info;
}

PlayerStats Player::stats() const {
    PlayerStats s;
    {
        std::lock_guard<std::mutex> lk(d->statsMutex);
        s = d->st;
        s.hwaccel = d->hwName;
        if (d->rateWindowStart > 0 && steadyNow() - d->rateWindowStart > 2.0) s.inputBitrateBps = 0; // stalled
    }
    s.videoQueueSec = d->videoQ.durationSec() + d->frameQ.spanSec();
    s.audioBufferedSec = (d->audioOutputOk.load() && d->audioOut ? d->audioOut->buffered() : 0) + d->audioQ.durationSec();
    s.position = d->lastPresentedPts.load();
    if (!d->videoActive.load()) { // audio-only: report the audio clock
        std::lock_guard<std::mutex> lk(d->clockMutex);
        if (!std::isnan(d->audioWrittenPts)) s.position = d->audioWrittenPts - (d->audioOutputOk.load() ? d->audioOut->buffered() : 0);
    }
    s.wallclock = d->wallclock();
    return s;
}

TsSnapshot Player::tsSnapshot() const {
    if (!d->teeMode) return TsSnapshot{};
    return d->ts.snapshot();
}

bool Player::isTsSource() const { return d->teeMode; }
MeterSnapshot Player::audioMeters() const { return d->meter.snapshot(); }
void Player::resetLoudness() { d->meter.resetLoudness(); }
double Player::duration() const { return d->durationSec.load(); }
bool Player::isLive() const { return d->live.load(); }

} // namespace lp
