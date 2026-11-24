// lp::probe, ffmpegVersionInfo, toString(PlayerState)
#include <sstream>
#include "FFUtil.h"
#include "MediaInfoBuilder.h"
#include "NdiConvert.h"
#include "Player.h"
#include "SourceUrl.h"

namespace lp {

const char* toString(PlayerState s) {
    switch (s) {
    case PlayerState::Idle: return "idle";
    case PlayerState::Opening: return "opening";
    case PlayerState::Playing: return "playing";
    case PlayerState::Paused: return "paused";
    case PlayerState::Buffering: return "buffering";
    case PlayerState::Ended: return "ended";
    case PlayerState::Error: return "error";
    }
    return "unknown";
}

namespace {
struct ProbeInterrupt {
    double deadline = 0;
    static int cb(void* opaque) {
        auto* p = static_cast<ProbeInterrupt*>(opaque);
        return detail::steadyNow() > p->deadline ? 1 : 0;
    }
};
} // namespace

bool probe(const std::string& url, MediaInfo& out, std::string* error, double timeoutSec) {
    const detail::SourceUrl src = detail::classifyUrl(url);
    if (src.mode == detail::InputMode::Ndi)
        return detail::probeNdi(redactUrl(url), detail::ndiSourceNameFromUrlPart(src.host), out, error, timeoutSec);
    avformat_network_init();
    ProbeInterrupt intr;
    intr.deadline = detail::steadyNow() + (timeoutSec > 0 ? timeoutSec : 10.0);
    AVFormatContext* fmt = avformat_alloc_context();
    fmt->interrupt_callback.callback = &ProbeInterrupt::cb;
    fmt->interrupt_callback.opaque = &intr;
    detail::AVDictGuard opts;
    const AVInputFormat* ifmt = nullptr;
    if (src.live) {
        av_dict_set(&opts.d, "probesize", "5000000", 0);
        av_dict_set(&opts.d, "analyzeduration", "3000000", 0);
    }
    if (src.mode == detail::InputMode::TeeTs || src.mode == detail::InputMode::RtpTs) {
        if (src.live && src.mode == detail::InputMode::TeeTs) ifmt = av_find_input_format("mpegts");
        av_dict_set(&opts.d, "scan_all_pmts", "1", 0);
    }
    if (src.scheme == "rtsp") av_dict_set(&opts.d, "rtsp_transport", "tcp", 0);
    int r = avformat_open_input(&fmt, src.avioUrl.c_str(), ifmt, &opts.d);
    if (r < 0) {
        if (error) *error = "cannot open " + redactUrl(url) + ": " + (detail::steadyNow() > intr.deadline ? std::string("timeout") : detail::avErr(r));
        return false; // fmt freed by avformat_open_input on failure
    }
    r = avformat_find_stream_info(fmt, nullptr);
    if (r < 0) {
        if (error) *error = "cannot find stream info: " + detail::avErr(r);
        avformat_close_input(&fmt);
        return false;
    }
    bool live = src.live || fmt->duration == AV_NOPTS_VALUE;
    out = detail::buildMediaInfo(fmt, redactUrl(url), live);
    avformat_close_input(&fmt);
    return true;
}

std::string ffmpegVersionInfo() {
    std::ostringstream os;
    auto ver = [](unsigned v) {
        return std::to_string(AV_VERSION_MAJOR(v)) + "." + std::to_string(AV_VERSION_MINOR(v)) + "." + std::to_string(AV_VERSION_MICRO(v));
    };
    os << "FFmpeg " << av_version_info() << "\n";
    os << "libavutil " << ver(avutil_version()) << ", libavcodec " << ver(avcodec_version()) << ", libavformat "
       << ver(avformat_version()) << ", libswscale " << ver(swscale_version()) << ", libswresample " << ver(swresample_version())
       << "\n";
    os << "configuration: " << avformat_configuration();
    return os.str();
}

} // namespace lp
