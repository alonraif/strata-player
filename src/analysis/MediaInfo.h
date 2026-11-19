#pragma once
// Wrapper (container) + essence (stream) description. Filled by lp::probe / Player from FFmpeg.
// Pure C++ data; JSON + text rendering implemented in MediaInfo.cpp.
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace lp {

struct ProgramInfo {
    int id = 0;               // program_number
    int pmtPid = -1;
    int pcrPid = -1;
    std::vector<int> streamIndices;
    std::map<std::string, std::string> metadata; // service_name, service_provider...
};

struct StreamInfo {
    int index = 0;
    int id = -1;                 // PID for MPEG-TS, track id for MP4/MOV, -1 if none
    std::string mediaType;       // "video" | "audio" | "subtitle" | "data" | "attachment" | "unknown"
    std::string codecName;       // "hevc"
    std::string codecLongName;   // "H.265 / HEVC (High Efficiency Video Coding)"
    std::string profile;         // "Main 10"
    std::string level;           // "4.1" (human readable)
    std::string codecTag;        // fourcc / stream_type text, e.g. "hvc1" or "[36][0][0][0]"
    int64_t bitRate = 0;         // bits/s, 0 if unknown
    std::string timeBase;        // "1/90000"
    double startTime = NAN;      // seconds
    double duration = NAN;       // seconds
    int64_t nbFrames = 0;
    std::string language;
    std::vector<std::string> disposition; // "default", "forced", "hearing_impaired", ...
    std::map<std::string, std::string> metadata;

    // video
    int width = 0, height = 0;
    std::string sar, dar;        // "1:1", "16:9"
    std::string fieldOrder;      // "progressive" | "tff" | "bff" | "unknown"
    double avgFrameRate = 0;     // fps
    double realFrameRate = 0;    // r_frame_rate
    std::string frameRateText;   // "29.97 (30000/1001)"
    std::string pixFmt;          // "yuv420p10le"
    std::string chroma;          // "4:2:0"
    int bitDepth = 0;
    std::string colorRange;      // "tv" | "pc" | "unknown"
    std::string colorPrimaries;  // "bt709", "bt2020"
    std::string colorTransfer;   // "bt709", "smpte2084", "arib-std-b67"
    std::string colorSpace;      // matrix "bt709", "bt2020nc"
    std::string chromaLocation;
    std::string hdrFormat;       // "SDR" | "HDR10" | "HDR10+" | "HLG" | "Dolby Vision" | ""
    int hasBFrames = 0;
    int refs = 0;
    std::string timecode;        // start timecode if present (stream/format tag or GOP)
    std::vector<std::string> sideData; // e.g. "Mastering display metadata", "DOVI configuration"

    // audio
    int sampleRate = 0;
    int channels = 0;
    std::string channelLayout;   // "stereo", "5.1(side)"
    std::string sampleFmt;       // "fltp"
    int bitsPerSample = 0;
    int frameSize = 0;
};

struct ContainerInfo {
    std::string url;
    std::string formatName;      // "mpegts"
    std::string formatLongName;  // "MPEG-TS (MPEG-2 Transport Stream)"
    double duration = NAN;       // seconds; NaN for live
    double startTime = NAN;
    int64_t bitRate = 0;         // overall bits/s
    int64_t sizeBytes = -1;      // file size if known
    bool isLive = false;
    std::map<std::string, std::string> metadata;
    std::vector<ProgramInfo> programs;
};

struct MediaInfo {
    ContainerInfo container;
    std::vector<StreamInfo> streams;

    nlohmann::json toJson() const;   // stable keys = snake_case of field names
    std::string toText() const;      // human readable report (for tickets)
};

} // namespace lp
