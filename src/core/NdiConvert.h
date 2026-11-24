#pragma once
// NDI frame -> AVFrame conversion, NDI MediaInfo and probe. Private to lpcore.
#include <cstdint>
#include <string>
#include "../analysis/MediaInfo.h"
#include "FFUtil.h"

namespace lp::detail {

// What the receiver currently delivers (for MediaInfo and change detection).
struct NdiVideoDesc {
    bool valid = false;
    int width = 0, height = 0;          // full frame (woven fields)
    int frN = 0, frD = 0;
    uint32_t fourcc = 0;
    int formatType = 1;                 // NDIlib_frame_format_type_e of the received frames
    float aspect = 0;                   // picture aspect ratio, 0 = square pixels
    int pixFmt = -1;                    // AVPixelFormat of the converted frame
    std::string matrix;                 // "bt709", "bt601", "bt2020"
    bool operator==(const NdiVideoDesc& o) const {
        return valid == o.valid && width == o.width && height == o.height && frN == o.frN && frD == o.frD && fourcc == o.fourcc &&
               formatType == o.formatType && aspect == o.aspect && pixFmt == o.pixFmt && matrix == o.matrix;
    }
    bool operator!=(const NdiVideoDesc& o) const { return !(*this == o); }
};

struct NdiAudioDesc {
    bool valid = false;
    int sampleRate = 0, channels = 0;
    bool operator==(const NdiAudioDesc& o) const { return valid == o.valid && sampleRate == o.sampleRate && channels == o.channels; }
    bool operator!=(const NdiAudioDesc& o) const { return !(*this == o); }
};

std::string ndiFourccText(uint32_t fourcc);
// Decodes %XX escapes in the part after ndi:// (URLs pasted from elsewhere).
std::string ndiSourceNameFromUrlPart(const std::string& rest);

MediaInfo buildNdiMediaInfo(const std::string& url, const std::string& sourceName, const std::string& urlAddress, const NdiVideoDesc& v,
                            const NdiAudioDesc& a);

// Connects to the source, waits for the first video frame (and audio within ~1 s of it), fills out.
bool probeNdi(const std::string& url, const std::string& sourceName, MediaInfo& out, std::string* error, double timeoutSec);

} // namespace lp::detail

#if defined(LP_HAVE_NDI)
#include "NdiApi.h"

namespace lp::detail {

// Converts one NDI video frame into a newly allocated AVFrame (own buffers, pts/timestamps not set).
// Field frames (field_0 / field_1) are woven: field_0 is held in `pendingField` and nullptr is
// returned; the matching field_1 yields one interlaced (top field first) frame. desc is filled.
// Returns nullptr with *err set for unsupported FourCCs.
AVFrame* ndiVideoToAVFrame(const NDIlib_video_frame_v2_t& v, AVFrame*& pendingField, NdiVideoDesc& desc, std::string* err);

// NDI planar float audio -> AV_SAMPLE_FMT_FLTP AVFrame (default channel layout).
AVFrame* ndiAudioToAVFrame(const NDIlib_audio_frame_v3_t& a, std::string* err);

// Pick the NDI timestamp (100 ns units) for a frame: timestamp, else timecode; INT64_MIN if neither.
int64_t ndiFrameTime(int64_t timestamp, int64_t timecode);

// S12M side data (AV_FRAME_DATA_S12M_TIMECODE) from an NDI timecode (100 ns units, time of day mod 24 h).
void attachNdiTimecode(AVFrame* f, int64_t timecode, int frN, int frD);

// RAII receiver for probe / player.
NDIlib_recv_instance_t ndiCreateReceiver(const std::string& sourceName, bool video, std::string* err);

} // namespace lp::detail
#endif
