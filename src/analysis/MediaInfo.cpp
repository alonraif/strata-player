// JSON + MediaInfo-style text rendering of lp::MediaInfo.
#include "MediaInfo.h"

#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>

namespace lp {

using nlohmann::json;

namespace {

// ---------------- JSON helpers ----------------
void putStr(json& j, const char* k, const std::string& v) {
    if (!v.empty()) j[k] = v;
}
void putNum(json& j, const char* k, double v) { j[k] = std::isfinite(v) ? json(v) : json(nullptr); }
void putMap(json& j, const char* k, const std::map<std::string, std::string>& m) {
    if (m.empty()) return;
    json o = json::object();
    for (const auto& [a, b] : m) o[a] = b;
    j[k] = std::move(o);
}

// ---------------- text helpers ----------------
std::string sprintf1(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string hexPid(int id) {
    char b[48];
    std::snprintf(b, sizeof b, "%d (0x%X)", id, unsigned(id));
    return b;
}

std::string upperFirst(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 'a' + 'A');
    return s;
}

std::string colorName(const std::string& v) {
    static const std::map<std::string, std::string> m = {
        {"bt709", "BT.709"},          {"bt2020", "BT.2020"},       {"bt2020nc", "BT.2020 non-constant"},
        {"bt2020c", "BT.2020 constant"}, {"bt470bg", "BT.601 PAL"}, {"bt470m", "BT.470 System M"},
        {"smpte170m", "BT.601 NTSC"}, {"smpte240m", "SMPTE 240M"}, {"smpte2084", "PQ"},
        {"arib-std-b67", "HLG"},      {"smpte428", "SMPTE 428"},   {"smpte431", "DCI P3"},
        {"smpte432", "Display P3"},   {"linear", "Linear"},        {"iec61966-2-1", "sRGB/sYCC"},
        {"iec61966-2-4", "xvYCC"},    {"gamma22", "BT.470 System M"}, {"gamma28", "BT.470 System B/G"},
        {"bt2020-10", "BT.2020 (10-bit)"}, {"bt2020-12", "BT.2020 (12-bit)"}, {"film", "Film"},
        {"ycgco", "YCgCo"},           {"gbr", "Identity (RGB)"},  {"fcc", "FCC 73.682"},
        {"ictcp", "ICtCp"},           {"chroma-derived-nc", "Chromaticity-derived non-constant"},
    };
    auto it = m.find(v);
    return it == m.end() ? v : it->second;
}

// Human readable helpers.
std::string lpFormatBitrate(int64_t bps) {
    double v = double(bps);
    if (v >= 1e9) return sprintf1("%.2f Gb/s", v / 1e9);
    if (v >= 1e6) return sprintf1("%.1f Mb/s", v / 1e6);
    if (v >= 1e4) return sprintf1("%.0f kb/s", v / 1e3);
    if (v >= 1e3) return sprintf1("%.1f kb/s", v / 1e3);
    return std::to_string(bps) + " b/s";
}

std::string lpFormatDuration(double s) {
    if (!std::isfinite(s)) return "";
    std::string neg = s < 0 ? "-" : "";
    s = std::fabs(s);
    // round to ms first so 59.9996 doesn't render as "60.000 s"
    double totalMs = std::round(s * 1000.0);
    long long ms = static_cast<long long>(totalMs);
    long long h = ms / 3600000;
    ms -= h * 3600000;
    long long m = ms / 60000;
    ms -= m * 60000;
    double sec = double(ms) / 1000.0;
    std::string out = neg;
    if (h > 0) out += std::to_string(h) + " h " + std::to_string(m) + " min ";
    else if (m > 0) out += std::to_string(m) + " min ";
    out += sprintf1("%.3f s", sec);
    return out;
}

std::string lpFormatSize(int64_t bytes) {
    double v = double(bytes);
    if (v >= 1024.0 * 1024 * 1024) return sprintf1("%.2f GiB", v / (1024.0 * 1024 * 1024));
    if (v >= 1024.0 * 1024) return sprintf1("%.1f MiB", v / (1024.0 * 1024));
    if (v >= 1024.0) return sprintf1("%.1f KiB", v / 1024.0);
    return std::to_string(bytes) + " bytes";
}

std::string lpFormatFrameRate(double fps, const std::string& text) {
    if (!(fps > 0) && text.empty()) return "";
    std::string rational;
    auto p = text.find('(');
    auto q = text.find(')');
    if (p != std::string::npos && q != std::string::npos && q > p) rational = text.substr(p, q - p + 1);
    if (rational.empty() && fps > 0) {
        // recognise NTSC-style rates N*1000/1001
        double n = fps * 1001.0 / 1000.0;
        double rn = std::round(n);
        if (std::fabs(n - rn) < 1e-3 && std::fabs(fps - rn) > 1e-3)
            rational = "(" + std::to_string(static_cast<long long>(rn) * 1000) + "/1001)";
    }
    std::string head;
    if (fps > 0) head = sprintf1("%.3f", fps);
    else head = text.substr(0, p == std::string::npos ? text.size() : p);
    while (!head.empty() && head.back() == ' ') head.pop_back();
    return head + (rational.empty() ? "" : " " + rational) + " fps";
}

} // namespace

nlohmann::json MediaInfo::toJson() const {
    json root;
    json c;
    putStr(c, "url", container.url);
    putStr(c, "format_name", container.formatName);
    putStr(c, "format_long_name", container.formatLongName);
    putNum(c, "duration", container.duration);
    putNum(c, "start_time", container.startTime);
    c["bit_rate"] = container.bitRate;
    c["size_bytes"] = container.sizeBytes;
    c["is_live"] = container.isLive;
    putMap(c, "metadata", container.metadata);
    json progs = json::array();
    for (const auto& p : container.programs) {
        json pj;
        pj["id"] = p.id;
        pj["pmt_pid"] = p.pmtPid;
        pj["pcr_pid"] = p.pcrPid;
        pj["stream_indices"] = p.streamIndices;
        putMap(pj, "metadata", p.metadata);
        progs.push_back(std::move(pj));
    }
    c["programs"] = std::move(progs);
    root["container"] = std::move(c);

    json ss = json::array();
    for (const auto& s : streams) {
        json j;
        j["index"] = s.index;
        j["id"] = s.id;
        putStr(j, "media_type", s.mediaType);
        putStr(j, "codec_name", s.codecName);
        putStr(j, "codec_long_name", s.codecLongName);
        putStr(j, "profile", s.profile);
        putStr(j, "level", s.level);
        putStr(j, "codec_tag", s.codecTag);
        j["bit_rate"] = s.bitRate;
        putStr(j, "time_base", s.timeBase);
        putNum(j, "start_time", s.startTime);
        putNum(j, "duration", s.duration);
        j["nb_frames"] = s.nbFrames;
        putStr(j, "language", s.language);
        if (!s.disposition.empty()) j["disposition"] = s.disposition;
        putMap(j, "metadata", s.metadata);
        // video
        j["width"] = s.width;
        j["height"] = s.height;
        putStr(j, "sar", s.sar);
        putStr(j, "dar", s.dar);
        putStr(j, "field_order", s.fieldOrder);
        putNum(j, "avg_frame_rate", s.avgFrameRate);
        putNum(j, "real_frame_rate", s.realFrameRate);
        putStr(j, "frame_rate_text", s.frameRateText);
        putStr(j, "pix_fmt", s.pixFmt);
        putStr(j, "chroma", s.chroma);
        j["bit_depth"] = s.bitDepth;
        putStr(j, "color_range", s.colorRange);
        putStr(j, "color_primaries", s.colorPrimaries);
        putStr(j, "color_transfer", s.colorTransfer);
        putStr(j, "color_space", s.colorSpace);
        putStr(j, "chroma_location", s.chromaLocation);
        putStr(j, "hdr_format", s.hdrFormat);
        j["has_b_frames"] = s.hasBFrames;
        j["refs"] = s.refs;
        putStr(j, "timecode", s.timecode);
        if (!s.sideData.empty()) j["side_data"] = s.sideData;
        // audio
        j["sample_rate"] = s.sampleRate;
        j["channels"] = s.channels;
        putStr(j, "channel_layout", s.channelLayout);
        putStr(j, "sample_fmt", s.sampleFmt);
        j["bits_per_sample"] = s.bitsPerSample;
        j["frame_size"] = s.frameSize;
        ss.push_back(std::move(j));
    }
    root["streams"] = std::move(ss);
    return root;
}

std::string MediaInfo::toText() const {
    std::ostringstream o;
    auto line = [&](const std::string& k, const std::string& v) {
        if (v.empty()) return;
        std::string key = k;
        if (key.size() < 41) key.append(41 - key.size(), ' ');
        o << key << ": " << v << '\n';
    };
    auto meta = [&](const std::map<std::string, std::string>& m) {
        for (const auto& [k, v] : m) line(upperFirst(k), v);
    };

    const auto& c = container;
    o << "General\n";
    line("Complete name", c.url);
    if (!c.formatName.empty())
        line("Format", c.formatLongName.empty() ? c.formatName : c.formatName + " (" + c.formatLongName + ")");
    if (c.sizeBytes >= 0) line("File size", lpFormatSize(c.sizeBytes));
    if (c.isLive) line("Duration", "Live");
    else line("Duration", lpFormatDuration(c.duration));
    if (c.bitRate > 0) line("Overall bit rate", lpFormatBitrate(c.bitRate));
    line("Start time", lpFormatDuration(c.startTime));
    line("Live", c.isLive ? "Yes" : "No");
    line("Number of streams", std::to_string(streams.size()));
    meta(c.metadata);
    for (const auto& p : c.programs) {
        std::string v = "PMT PID " + (p.pmtPid >= 0 ? hexPid(p.pmtPid) : std::string("-"));
        if (p.pcrPid >= 0) v += ", PCR PID " + hexPid(p.pcrPid);
        auto sn = p.metadata.find("service_name");
        if (sn != p.metadata.end()) v += ", " + sn->second;
        auto sp = p.metadata.find("service_provider");
        if (sp != p.metadata.end()) v += " (" + sp->second + ")";
        if (!p.streamIndices.empty()) {
            v += ", streams";
            for (size_t i = 0; i < p.streamIndices.size(); ++i) v += (i ? "," : " ") + std::to_string(p.streamIndices[i]);
        }
        line("Program " + std::to_string(p.id), v);
    }

    int nv = 0, na = 0, nt = 0, nd = 0;
    for (const auto& s : streams) {
        std::string section;
        if (s.mediaType == "video") section = "Video #" + std::to_string(++nv);
        else if (s.mediaType == "audio") section = "Audio #" + std::to_string(++na);
        else if (s.mediaType == "subtitle") section = "Text #" + std::to_string(++nt);
        else section = "Data #" + std::to_string(++nd);
        o << '\n' << section << '\n';
        if (s.id >= 0) line("ID", hexPid(s.id));
        line("Stream index", std::to_string(s.index));
        std::string fmt = s.codecName;
        if (!s.codecLongName.empty()) fmt += fmt.empty() ? s.codecLongName : " (" + s.codecLongName + ")";
        line("Format", fmt);
        std::string prof = s.profile;
        if (!s.level.empty()) prof += (prof.empty() ? "L" : "@L") + s.level;
        line("Format profile", prof);
        line("Codec ID", s.codecTag);
        if (s.bitRate > 0) line("Bit rate", lpFormatBitrate(s.bitRate));
        line("Duration", lpFormatDuration(s.duration));
        line("Start time", lpFormatDuration(s.startTime));
        line("Time base", s.timeBase);
        if (s.nbFrames > 0) line("Frame count", std::to_string(s.nbFrames));
        if (s.mediaType == "video") {
            if (s.width > 0) line("Width", std::to_string(s.width) + " pixels");
            if (s.height > 0) line("Height", std::to_string(s.height) + " pixels");
            line("Display aspect ratio", s.dar);
            line("Pixel aspect ratio", s.sar);
            line("Frame rate", lpFormatFrameRate(s.avgFrameRate, s.frameRateText));
            if (s.realFrameRate > 0 && std::fabs(s.realFrameRate - s.avgFrameRate) > 1e-3)
                line("Real frame rate", lpFormatFrameRate(s.realFrameRate, ""));
            if (s.fieldOrder == "progressive") line("Scan type", "Progressive");
            else if (s.fieldOrder == "tff") line("Scan type", "Interlaced (TFF)");
            else if (s.fieldOrder == "bff") line("Scan type", "Interlaced (BFF)");
            else if (!s.fieldOrder.empty() && s.fieldOrder != "unknown") line("Scan type", s.fieldOrder);
            line("Pixel format", s.pixFmt);
            line("Chroma subsampling", s.chroma);
            if (s.bitDepth > 0) line("Bit depth", std::to_string(s.bitDepth) + " bits");
            if (s.colorRange == "tv") line("Color range", "Limited");
            else if (s.colorRange == "pc") line("Color range", "Full");
            if (!s.colorPrimaries.empty() || !s.colorTransfer.empty()) {
                std::string pr = s.colorPrimaries.empty() || s.colorPrimaries == "unknown" ? "?" : colorName(s.colorPrimaries);
                std::string tr = s.colorTransfer.empty() || s.colorTransfer == "unknown" ? "?" : colorName(s.colorTransfer);
                line("Colorimetry", pr + " / " + tr);
            }
            if (s.colorPrimaries != "unknown") line("Color primaries", colorName(s.colorPrimaries));
            if (s.colorTransfer != "unknown") line("Transfer characteristics", colorName(s.colorTransfer));
            if (s.colorSpace != "unknown") line("Matrix coefficients", colorName(s.colorSpace));
            if (s.chromaLocation != "unspecified") line("Chroma location", s.chromaLocation);
            line("HDR format", s.hdrFormat);
            if (s.hasBFrames > 0) line("B-frames", "Yes (reorder depth " + std::to_string(s.hasBFrames) + ")");
            if (s.refs > 0) line("Reference frames", std::to_string(s.refs) + (s.refs == 1 ? " frame" : " frames"));
            line("Time code", s.timecode);
            for (const auto& sd : s.sideData) line("Side data", sd);
        } else if (s.mediaType == "audio") {
            if (s.channels > 0) line("Channel(s)", std::to_string(s.channels) + (s.channels == 1 ? " channel" : " channels"));
            line("Channel layout", s.channelLayout);
            if (s.sampleRate > 0) line("Sampling rate", sprintf1("%.1f kHz", s.sampleRate / 1000.0));
            line("Sample format", s.sampleFmt);
            if (s.bitsPerSample > 0) line("Bit depth", std::to_string(s.bitsPerSample) + " bits");
            if (s.frameSize > 0) line("Samples per frame", std::to_string(s.frameSize));
            for (const auto& sd : s.sideData) line("Side data", sd);
        }
        line("Language", s.language);
        if (!s.disposition.empty()) {
            std::string d;
            for (const auto& x : s.disposition) d += (d.empty() ? "" : ", ") + x;
            line("Disposition", d);
        }
        meta(s.metadata);
    }
    return o.str();
}

} // namespace lp
