#include "SourceUrl.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <vector>
#include "FFUtil.h"

namespace lp::detail {

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string sanitizeForFileName(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_') out += (char)c;
        else if (c == ':') out += '-';
        else out += '_';
    }
    while (!out.empty() && (out.back() == '.' || out.back() == '_')) out.pop_back();
    if (out.empty()) out = "stream";
    if (out.size() > 64) out.resize(64);
    return out;
}

bool sniffTsFile(const std::string& path) {
    std::string ext = lower(pathToUtf8(pathFromUtf8(path).extension()));
    if (ext == ".ts" || ext == ".m2ts" || ext == ".mts" || ext == ".trp" || ext == ".m2t") return true;
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    if (!f) return false;
    std::vector<unsigned char> buf(204 * 8);
    f.read(reinterpret_cast<char*>(buf.data()), (std::streamsize)buf.size());
    const size_t n = (size_t)f.gcount();
    for (size_t stride : {188u, 192u, 204u}) {
        for (size_t start = 0; start < stride && start < n; ++start) {
            int hits = 0;
            for (size_t i = start; i < n; i += stride) {
                if (buf[i] != 0x47) { hits = -1; break; }
                ++hits;
            }
            if (hits >= 4) return true;
        }
    }
    return false;
}

SourceUrl classifyUrl(const std::string& url) {
    SourceUrl s;
    s.url = url;
    s.avioUrl = url;
    const auto sep = url.find("://");
    if (sep != std::string::npos && sep > 1) s.scheme = lower(url.substr(0, sep));

    std::string rest = sep == std::string::npos ? url : url.substr(sep + 3);
    auto hostOf = [&]() {
        std::string h = rest.substr(0, rest.find_first_of("/?"));
        auto at = h.rfind('@');
        if (at != std::string::npos) h = h.substr(at + 1);
        return h;
    };

    if (s.scheme.empty() || s.scheme == "file") {
        s.isFile = true;
        std::string path = s.scheme == "file" ? rest : url;
        s.avioUrl = path;
        s.host = pathToUtf8(pathFromUtf8(path).stem());
        s.mode = sniffTsFile(path) ? InputMode::TeeTs : InputMode::Demux;
        s.scheme = "file";
        return s;
    }
    s.host = hostOf();
    if (s.scheme == "ndi") {
        s.mode = InputMode::Ndi;
        s.live = true;
        s.host = rest;
        return s;
    }
    if (s.scheme == "udp" || s.scheme == "srt" || s.scheme == "rist" || s.scheme == "tcp") {
        s.mode = InputMode::TeeTs;
        s.live = true;
    } else if (s.scheme == "rtp") {
        s.mode = InputMode::RtpTs;
        s.live = true;
    } else if (s.scheme == "rtmp" || s.scheme == "rtmps" || s.scheme == "rtsp" || s.scheme == "rtsps") {
        s.mode = InputMode::Demux;
        s.live = true;
    } else {
        s.mode = InputMode::Demux; // http(s) etc: live decided after open
    }
    return s;
}

} // namespace lp::detail
