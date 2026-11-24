#pragma once
// Decoded output handed from the core pipeline to the UI / headless consumers.
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "../analysis/Scopes.h"

namespace lp {

struct HdrMetadata {
    // Mastering display (SMPTE ST 2086)
    bool hasMastering = false;
    double primaries[3][2] = {};   // R,G,B (x,y)
    double whitePoint[2] = {};
    double minLuminance = 0, maxLuminance = 0; // cd/m2
    // Content light level
    bool hasCll = false;
    unsigned maxCll = 0, maxFall = 0;
    bool dolbyVision = false;
    bool hdr10Plus = false;
};

struct VideoFrame {
    double pts = NAN;              // seconds, stream timeline
    int width = 0, height = 0;     // display buffer size (RGBA)
    std::vector<uint8_t> rgba;     // width*height*4, stride = width*4, RGBA8888
    std::shared_ptr<YuvImage> scope; // downscaled (<= 640 wide) 8-bit 4:4:4 copy for scopes; may be null
    int codedWidth = 0, codedHeight = 0;
    double sar = 1.0;              // sample (pixel) aspect ratio; display aspect = width * sar / height
    char pictType = '?';           // 'I','P','B','S','?'
    bool keyframe = false;
    bool interlaced = false, topFieldFirst = false;
    bool deinterlaced = false;     // rgba went through the deinterlacer (OpenOptions::deinterlace)
    int64_t packetSize = 0;        // bytes of the coded frame
    std::string timecode;          // "HH:MM:SS:FF" (";" for drop-frame) from SEI/GOP/tmcd/NDI, may be empty
    // NDI only: whether the sender stamped a timecode on the video / the latest audio frame
    // (1 stamped, 0 missing = synthesized by NDI, -1 not NDI / no audio) and the latest audio timecode.
    int8_t videoTcStamped = -1, audioTcStamped = -1;
    std::string audioTimecode;
    std::string captionText;       // current CC1 caption text (rolled-up lines joined by '\n'), may be empty
    std::optional<HdrMetadata> hdr;
    int afd = -1;                  // active format description code, -1 if none
    std::string pixFmt;            // source pixel format
    bool hwDecoded = false;
};

struct AudioBlock {
    double pts = NAN;
    int sampleRate = 0;
    int channels = 0;
    std::vector<std::string> channelNames;
    std::vector<float> samples;    // interleaved float, frames = samples.size()/channels
};

// One entry per demuxed packet - feeds bitrate / GOP graphs.
struct PacketStat {
    int streamIndex = 0;
    char mediaType = 'v';          // 'v','a','s','d'
    double pts = NAN, dts = NAN;   // seconds
    double wallclock = 0;          // seconds since open
    int size = 0;
    bool keyframe = false;
};

} // namespace lp
