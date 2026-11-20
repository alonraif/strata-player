#pragma once
// Per-frame ancillary data extraction (captions, timecode, HDR, AFD). Private to lpcore.
#include <optional>
#include <string>
#include "../analysis/Events.h"
#include "FFUtil.h"
#include "Frames.h"

namespace lp::detail {

// CEA-608 decoding of A53 cc_data triplets via FFmpeg's cc_dec (AV_CODEC_ID_EIA_608).
class CaptionDecoder {
public:
    CaptionDecoder() = default;
    ~CaptionDecoder();
    CaptionDecoder(const CaptionDecoder&) = delete;
    CaptionDecoder& operator=(const CaptionDecoder&) = delete;
    // Feeds cc_data (3-byte triplets). Returns true if the displayed CC1 text changed.
    bool feed(const uint8_t* ccData, size_t len, double pts);
    const std::string& text() const { return text_; }
    void reset();
private:
    bool open();
    AVCodecContext* ctx_ = nullptr;
    bool failed_ = false;
    std::string text_;
    int64_t fallbackPts_ = 0;
};

// Strip an ASS dialogue line (as produced by FFmpeg subtitle decoders) to plain text.
std::string assToPlainText(const std::string& ass);

class TimecodeTracker {
public:
    void configure(AVRational frameRate, const std::string& startTag, double startPts);
    struct Result {
        std::string timecode;
        bool first = false;         // first timecode seen
        bool discontinuity = false; // jump vs. expected continuation
        std::string expected;       // what we expected on discontinuity
        std::string source;         // "S12M", "GOP", "tag"
    };
    Result update(const AVFrame* f, double pts);
    void reset();
private:
    bool fromString(const std::string& s, int64_t& frameNum, bool& drop);
    std::string toString(int64_t frameNum) const;
    AVRational rate_{25, 1};
    double fps_ = 25;
    std::string startTag_;
    double startPts_ = NAN;
    bool haveAnchor_ = false;
    bool drop_ = false;
    int64_t anchorFrame_ = 0;
    double anchorPts_ = NAN;
    int64_t lastFrame_ = -1;
    double lastPts_ = NAN;
    bool emittedFirst_ = false;
    std::string source_;
};

// Builds HdrMetadata from frame side data (falls back to stream-level coded side data).
std::optional<HdrMetadata> extractHdr(const AVFrame* f, const AVCodecParameters* streamPar);
bool hdrEqual(const std::optional<HdrMetadata>& a, const std::optional<HdrMetadata>& b);
nlohmann::json hdrToJson(const HdrMetadata& h);
int extractAfd(const AVFrame* f);

} // namespace lp::detail
