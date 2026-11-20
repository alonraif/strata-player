#include "SourceUrl.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <vector>
#include "FFUtil.h"
#include "Player.h"

namespace lp::detail {

std::string lowerAscii(std::string s);
std::string lowerAscii(std::string s) {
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
    std::string ext = lowerAscii(pathToUtf8(pathFromUtf8(path).extension()));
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

SourceUrl classifyUrl(const std::string& url);

} // namespace lp::detail

namespace lp {

std::string redactUrl(const std::string& url) {
    const auto sep = url.find("://");
    if (sep == std::string::npos) return url; // plain file path
    const std::string scheme = detail::lowerAscii(url.substr(0, sep));
    std::string rest = url.substr(sep + 3);
    // split off query / fragment
    std::string query;
    const auto q = rest.find('?');
    if (q != std::string::npos) {
        query = rest.substr(q + 1);
        rest = rest.substr(0, q);
    }
    // userinfo
    const auto slash = rest.find('/');
    std::string authority = rest.substr(0, slash);
    std::string path = slash == std::string::npos ? "" : rest.substr(slash);
    const auto at = authority.rfind('@');
    if (at != std::string::npos) {
        std::string user = authority.substr(0, at);
        const auto colon = user.find(':');
        user = colon == std::string::npos ? "***" : user.substr(0, colon) + ":***";
        authority = user + "@" + authority.substr(at + 1);
    }
    // RTMP: rtmp://host/app/<stream key>
    if (scheme.rfind("rtmp", 0) == 0 && path.size() > 1) {
        const auto second = path.find('/', 1);
        if (second != std::string::npos && second + 1 < path.size()) path = path.substr(0, second + 1) + "***";
    }
    // sensitive query parameters
    if (!query.empty()) {
        static const char* keys[] = {"passphrase", "password", "pass", "pwd", "secret", "token", "access_token", "auth", "key",
                                     "apikey", "api_key", "streamid", "sig", "signature", "credential", "credentials"};
        std::string out;
        size_t pos = 0;
        while (pos <= query.size()) {
            size_t amp = query.find('&', pos);
            if (amp == std::string::npos) amp = query.size();
            std::string kv = query.substr(pos, amp - pos);
            const auto eq = kv.find('=');
            if (eq != std::string::npos) {
                const std::string k = detail::lowerAscii(kv.substr(0, eq));
                for (const char* s : keys)
                    if (k == s) {
                        kv = kv.substr(0, eq) + "=***";
                        break;
                    }
            }
            if (!out.empty()) out += '&';
            out += kv;
            pos = amp + 1;
        }
        query = out;
    }
    return url.substr(0, sep) + "://" + authority + path + (q != std::string::npos ? "?" + query : "");
}

} // namespace lp

namespace lp::detail {

SourceUrl classifyUrl(const std::string& url) {
    SourceUrl s;
    s.url = url;
    s.avioUrl = url;
    const auto sep = url.find("://");
    if (sep != std::string::npos && sep > 1) s.scheme = lowerAscii(url.substr(0, sep));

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
