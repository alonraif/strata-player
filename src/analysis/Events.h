#pragma once
// Shared event type emitted by every analyzer (TS, SCTE-35, ancillary, recorder).
// Pure C++ - no FFmpeg or Qt dependency.
#include <cmath>
#include <string>
#include <nlohmann/json.hpp>

namespace lp {

enum class EventType {
    Info,
    Warning,
    Error,
    Scte35,       // decoded splice_info_section; data = full decoded tree
    Timecode,     // timecode discontinuity / first timecode seen
    Caption,      // caption text change (CC1..CC4 / 708 service)
    Hdr,          // HDR metadata seen or changed
    Afd,          // AFD / bar data change
    TsError,      // TR 101 290 error; data = {"check": "...", "priority": 1|2, "pid": n}
    StreamChange, // PMT / codec parameters changed
    Recording,    // recorder started/stopped/split
};

inline const char* toString(EventType t) {
    switch (t) {
    case EventType::Info: return "info";
    case EventType::Warning: return "warning";
    case EventType::Error: return "error";
    case EventType::Scte35: return "scte35";
    case EventType::Timecode: return "timecode";
    case EventType::Caption: return "caption";
    case EventType::Hdr: return "hdr";
    case EventType::Afd: return "afd";
    case EventType::TsError: return "ts_error";
    case EventType::StreamChange: return "stream_change";
    case EventType::Recording: return "recording";
    }
    return "unknown";
}

struct AnalysisEvent {
    EventType type = EventType::Info;
    double pts = NAN;        // presentation time in seconds (stream timeline), NaN if unknown
    double wallclock = 0.0;  // seconds since the source was opened
    std::string title;       // short one-line text, e.g. "splice_insert out 30.0s"
    std::string detail;      // optional longer text
    nlohmann::json data;     // structured payload (decoded tree etc.)

    nlohmann::json toJson() const {
        nlohmann::json j;
        j["type"] = toString(type);
        j["pts"] = std::isnan(pts) ? nlohmann::json(nullptr) : nlohmann::json(pts);
        j["wallclock"] = wallclock;
        j["title"] = title;
        if (!detail.empty()) j["detail"] = detail;
        if (!data.is_null()) j["data"] = data;
        return j;
    }
};

} // namespace lp
