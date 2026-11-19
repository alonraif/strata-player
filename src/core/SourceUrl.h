#pragma once
// URL classification: decides how the input layer opens a source. Private to lpcore.
#include <string>

namespace lp::detail {

enum class InputMode {
    TeeTs,     // byte-stream TS via avio + custom AVIOContext tee (udp, srt, rist, tcp, ts files)
    RtpTs,     // rtp:// carrying TS: strip RTP header, then tee
    Demux,     // plain avformat_open_input (rtmp, hls, rtsp, mp4/mov/mxf/mkv, ...)
    Ndi,       // ndi://
};

struct SourceUrl {
    std::string url;        // as given
    std::string scheme;     // lower case, "" for plain paths ("file" for file://)
    std::string avioUrl;    // what to hand to avio_open2/avformat_open_input
    std::string host;       // host[:port] or file basename, for auto file names
    InputMode mode = InputMode::Demux;
    bool live = false;      // network protocol (http(s) is decided after open from duration)
    bool isFile = false;
};

SourceUrl classifyUrl(const std::string& url);

// True if the file looks like MPEG-TS (extension or 0x47 sync at 188/192/204 stride).
bool sniffTsFile(const std::string& path);

std::string sanitizeForFileName(const std::string& s);

} // namespace lp::detail
