#pragma once
// Private helpers shared by the core implementation files. Not part of the public API.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/timecode.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <string>

namespace lp::detail {

inline std::string avErr(int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return buf;
}

inline double steadyNow() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

inline double tsToSec(int64_t ts, AVRational tb) {
    if (ts == AV_NOPTS_VALUE) return NAN;
    return ts * av_q2d(tb);
}

inline std::filesystem::path pathFromUtf8(const std::string& s) {
#if defined(_WIN32)
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
    return std::filesystem::path(s);
#endif
}

inline std::string pathToUtf8(const std::filesystem::path& p) {
#if defined(_WIN32)
    auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
#else
    return p.string();
#endif
}

inline std::tm localTime(std::time_t t) {
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

struct AVDictGuard {
    AVDictionary* d = nullptr;
    ~AVDictGuard() { av_dict_free(&d); }
};

} // namespace lp::detail
