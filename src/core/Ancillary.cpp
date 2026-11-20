#include "Ancillary.h"
#include <cstdlib>
#include <cstring>

namespace lp::detail {

// ---------------------------------------------------------------- captions

CaptionDecoder::~CaptionDecoder() { avcodec_free_context(&ctx_); }

void CaptionDecoder::reset() {
    if (ctx_) avcodec_flush_buffers(ctx_);
    text_.clear();
}

bool CaptionDecoder::open() {
    if (ctx_) return true;
    if (failed_) return false;
    const AVCodec* dec = avcodec_find_decoder(AV_CODEC_ID_EIA_608);
    if (!dec) { failed_ = true; return false; }
    ctx_ = avcodec_alloc_context3(dec);
    if (!ctx_) { failed_ = true; return false; }
    ctx_->time_base = AVRational{1, 1000};
    ctx_->pkt_timebase = AVRational{1, 1000};
    AVDictGuard opts;
    av_dict_set(&opts.d, "real_time", "1", 0);
    av_dict_set(&opts.d, "real_time_latency_msec", "0", 0);
    if (avcodec_open2(ctx_, dec, &opts.d) < 0) {
        avcodec_free_context(&ctx_);
        failed_ = true;
        return false;
    }
    return true;
}

std::string assToPlainText(const std::string& ass) {
    // ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text
    size_t pos = 0;
    std::string body = ass;
    if (ass.rfind("Dialogue:", 0) == 0) {
        // legacy format: Dialogue: Layer,Start,End,Style,Name,MarginL,MarginR,MarginV,Effect,Text
        int commas = 0;
        for (pos = 0; pos < ass.size() && commas < 9; ++pos)
            if (ass[pos] == ',') ++commas;
        body = ass.substr(pos);
    } else {
        int commas = 0;
        for (pos = 0; pos < ass.size() && commas < 8; ++pos)
            if (ass[pos] == ',') ++commas;
        if (commas == 8) body = ass.substr(pos);
    }
    std::string out;
    for (size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '{') {
            const size_t e = body.find('}', i);
            if (e == std::string::npos) break;
            i = e;
            continue;
        }
        if (c == '\\' && i + 1 < body.size()) {
            const char n = body[i + 1];
            if (n == 'N' || n == 'n') { out += '\n'; ++i; continue; }
            if (n == 'h') { out += ' '; ++i; continue; }
        }
        if (c == '\r') continue;
        out += c;
    }
    // trim trailing whitespace / newlines per line ends
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    size_t s = 0;
    while (s < out.size() && (out[s] == '\n' || out[s] == ' ')) ++s;
    return out.substr(s);
}

bool CaptionDecoder::feed(const uint8_t* cc, size_t len, double pts) {
    if (!len || !open()) return false;
    AVPacket* pkt = av_packet_alloc();
    if (!pkt) return false;
    if (av_new_packet(pkt, (int)len) < 0) { av_packet_free(&pkt); return false; }
    memcpy(pkt->data, cc, len);
    int64_t p = std::isnan(pts) ? (fallbackPts_ += 33) : (int64_t)llround(pts * 1000.0);
    pkt->pts = pkt->dts = p;
    AVSubtitle sub;
    memset(&sub, 0, sizeof(sub));
    int got = 0;
    bool changed = false;
    if (avcodec_decode_subtitle2(ctx_, &sub, &got, pkt) >= 0 && got) {
        std::string t;
        for (unsigned i = 0; i < sub.num_rects; ++i) {
            const AVSubtitleRect* r = sub.rects[i];
            std::string piece;
            if (r->ass) piece = assToPlainText(r->ass);
            else if (r->text) piece = r->text;
            if (piece.empty()) continue;
            if (!t.empty()) t += '\n';
            t += piece;
        }
        if (t != text_) {
            text_ = t;
            changed = true;
        }
        avsubtitle_free(&sub);
    }
    av_packet_free(&pkt);
    return changed;
}

// ---------------------------------------------------------------- timecode

void TimecodeTracker::configure(AVRational frameRate, const std::string& startTag, double startPts) {
    reset();
    if (frameRate.num > 0 && frameRate.den > 0) rate_ = frameRate;
    fps_ = av_q2d(rate_);
    startTag_ = startTag;
    startPts_ = startPts;
}

void TimecodeTracker::reset() {
    haveAnchor_ = false;
    lastFrame_ = -1;
    lastPts_ = NAN;
    anchorPts_ = NAN;
    emittedFirst_ = false;
    source_.clear();
}

bool TimecodeTracker::fromString(const std::string& s, int64_t& frameNum, bool& drop) {
    AVTimecode tc;
    if (av_timecode_init_from_string(&tc, rate_, s.c_str(), nullptr) < 0) return false;
    frameNum = tc.start;
    drop = (tc.flags & AV_TIMECODE_FLAG_DROPFRAME) != 0;
    return true;
}

std::string TimecodeTracker::toString(int64_t frameNum) const {
    AVTimecode tc;
    const int flags = (drop_ ? AV_TIMECODE_FLAG_DROPFRAME : 0) | AV_TIMECODE_FLAG_24HOURSMAX;
    if (av_timecode_init(&tc, rate_, flags, 0, nullptr) < 0) return "";
    char buf[AV_TIMECODE_STR_SIZE] = {};
    av_timecode_make_string(&tc, buf, (int)frameNum);
    return buf;
}

TimecodeTracker::Result TimecodeTracker::update(const AVFrame* f, double pts) {
    Result r;
    std::string sdTc;
    std::string src;
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_S12M_TIMECODE)) {
        if (sd->size >= (int)(sizeof(uint32_t) * 2)) {
            const uint32_t* t = reinterpret_cast<const uint32_t*>(sd->data);
            if (t[0] >= 1) {
                char buf[AV_TIMECODE_STR_SIZE] = {};
                av_timecode_make_smpte_tc_string2(buf, rate_, t[1], 0, 0);
                sdTc = buf;
                src = "S12M";
            }
        }
    }
    if (sdTc.empty()) {
        if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_GOP_TIMECODE)) {
            if (sd->size >= (int)sizeof(int64_t)) {
                int64_t v;
                memcpy(&v, sd->data, sizeof(v));
                char buf[AV_TIMECODE_STR_SIZE] = {};
                av_timecode_make_mpeg_tc_string(buf, (uint32_t)v);
                sdTc = buf;
                src = "GOP";
            }
        }
    }

    auto expectedFrame = [&]() -> int64_t {
        if (!std::isnan(pts) && !std::isnan(anchorPts_)) return anchorFrame_ + (int64_t)llround((pts - anchorPts_) * fps_);
        return lastFrame_ + 1;
    };
    // Priority: per-frame S12M (SEI pic_timing / container) > container start timecode (tmcd, MXF)
    // extrapolated by pts > MPEG-2 GOP timecode. GOP timecodes refer to the first *displayed* picture
    // of the GOP but FFmpeg attaches them to the I picture, so they get a +-3 frame tolerance and only
    // re-anchor on a real jump.
    auto anchor = [&](int64_t fn, bool drop, const std::string& source) {
        drop_ = drop;
        haveAnchor_ = true;
        source_ = source;
        anchorFrame_ = fn;
        anchorPts_ = pts;
    };
    // Timestamp jump (live source restart, wrap, splice) while extrapolating: keep counting from the
    // last frame instead of producing a timecode from the bogus pts delta.
    if (haveAnchor_ && source_ != "S12M" && !std::isnan(pts) && !std::isnan(lastPts_) && lastFrame_ >= 0 &&
        (pts < lastPts_ - 1.0 || pts > lastPts_ + 10.0)) {
        anchorFrame_ = lastFrame_ + 1;
        anchorPts_ = pts;
        if (source_ == "tag") startTag_.clear(); // don't snap back to the container start timecode
    }
    if (!std::isnan(pts)) lastPts_ = pts;
    int64_t frameNum = -1;
    if (src == "S12M") {
        bool drop = false;
        int64_t fn = 0;
        if (fromString(sdTc, fn, drop)) {
            if (haveAnchor_ && source_ == "S12M") {
                const int64_t exp = expectedFrame();
                if (fn - exp > 1 || fn - exp < -1) {
                    r.discontinuity = true;
                    r.expected = toString(exp);
                }
            }
            anchor(fn, drop, "S12M");
            frameNum = fn;
        }
    }
    if (frameNum < 0 && source_ != "S12M" && !startTag_.empty() && (!haveAnchor_ || source_ != "tag")) {
        bool drop = false;
        int64_t fn = 0;
        if (fromString(startTag_, fn, drop)) {
            anchor(fn, drop, "tag");
            if (!std::isnan(startPts_)) anchorPts_ = startPts_;
        } else {
            startTag_.clear();
        }
    }
    if (frameNum < 0 && src == "GOP" && source_ != "tag" && source_ != "S12M") {
        bool drop = false;
        int64_t fn = 0;
        if (fromString(sdTc, fn, drop)) {
            if (!haveAnchor_ || source_ != "GOP") {
                anchor(fn, drop, "GOP");
                frameNum = fn;
            } else {
                const int64_t exp = expectedFrame();
                if (fn - exp > 3 || fn - exp < -3) {
                    r.discontinuity = true;
                    drop_ = drop;
                    r.expected = toString(exp);
                    anchor(fn, drop, "GOP");
                    frameNum = fn;
                }
            }
        }
    }
    if (frameNum < 0 && haveAnchor_) {
        frameNum = expectedFrame();
        if (frameNum < anchorFrame_ && !std::isnan(pts) && pts < anchorPts_) frameNum = anchorFrame_;
    }
    if (frameNum < 0) return r;
    lastFrame_ = frameNum;
    r.timecode = toString(frameNum);
    r.source = source_;
    if (!emittedFirst_) {
        emittedFirst_ = true;
        r.first = true;
    }
    return r;
}

// ---------------------------------------------------------------- HDR / AFD

std::optional<HdrMetadata> extractHdr(const AVFrame* f, const AVCodecParameters* cp) {
    HdrMetadata h;
    bool any = false;
    const AVMasteringDisplayMetadata* md = nullptr;
    const AVContentLightMetadata* cll = nullptr;
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA))
        md = reinterpret_cast<const AVMasteringDisplayMetadata*>(sd->data);
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL))
        cll = reinterpret_cast<const AVContentLightMetadata*>(sd->data);
    if (!md && cp) {
        if (const AVPacketSideData* sd = av_packet_side_data_get(cp->coded_side_data, cp->nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA))
            md = reinterpret_cast<const AVMasteringDisplayMetadata*>(sd->data);
    }
    if (!cll && cp) {
        if (const AVPacketSideData* sd = av_packet_side_data_get(cp->coded_side_data, cp->nb_coded_side_data, AV_PKT_DATA_CONTENT_LIGHT_LEVEL))
            cll = reinterpret_cast<const AVContentLightMetadata*>(sd->data);
    }
    if (md && (md->has_primaries || md->has_luminance)) {
        h.hasMastering = true;
        any = true;
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 2; ++k) h.primaries[i][k] = md->has_primaries ? av_q2d(md->display_primaries[i][k]) : 0;
        if (md->has_primaries) {
            h.whitePoint[0] = av_q2d(md->white_point[0]);
            h.whitePoint[1] = av_q2d(md->white_point[1]);
        }
        if (md->has_luminance) {
            h.minLuminance = av_q2d(md->min_luminance);
            h.maxLuminance = av_q2d(md->max_luminance);
        }
    }
    if (cll) {
        h.hasCll = true;
        h.maxCll = cll->MaxCLL;
        h.maxFall = cll->MaxFALL;
        any = true;
    }
    if (av_frame_get_side_data(f, AV_FRAME_DATA_DOVI_METADATA) || av_frame_get_side_data(f, AV_FRAME_DATA_DOVI_RPU_BUFFER) ||
        (cp && av_packet_side_data_get(cp->coded_side_data, cp->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF))) {
        h.dolbyVision = true;
        any = true;
    }
    if (av_frame_get_side_data(f, AV_FRAME_DATA_DYNAMIC_HDR_PLUS)) {
        h.hdr10Plus = true;
        any = true;
    }
    if (!any) return std::nullopt;
    return h;
}

bool hdrEqual(const std::optional<HdrMetadata>& a, const std::optional<HdrMetadata>& b) {
    if (a.has_value() != b.has_value()) return false;
    if (!a) return true;
    const HdrMetadata &x = *a, &y = *b;
    if (x.hasMastering != y.hasMastering || x.hasCll != y.hasCll || x.dolbyVision != y.dolbyVision || x.hdr10Plus != y.hdr10Plus) return false;
    if (x.maxCll != y.maxCll || x.maxFall != y.maxFall) return false;
    if (x.minLuminance != y.minLuminance || x.maxLuminance != y.maxLuminance) return false;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 2; ++k)
            if (x.primaries[i][k] != y.primaries[i][k]) return false;
    return x.whitePoint[0] == y.whitePoint[0] && x.whitePoint[1] == y.whitePoint[1];
}

nlohmann::json hdrToJson(const HdrMetadata& h) {
    nlohmann::json j;
    if (h.hasMastering) {
        j["mastering"] = {
            {"r", {h.primaries[0][0], h.primaries[0][1]}},
            {"g", {h.primaries[1][0], h.primaries[1][1]}},
            {"b", {h.primaries[2][0], h.primaries[2][1]}},
            {"white_point", {h.whitePoint[0], h.whitePoint[1]}},
            {"min_luminance", h.minLuminance},
            {"max_luminance", h.maxLuminance},
        };
    }
    if (h.hasCll) j["content_light_level"] = {{"max_cll", h.maxCll}, {"max_fall", h.maxFall}};
    j["dolby_vision"] = h.dolbyVision;
    j["hdr10plus"] = h.hdr10Plus;
    return j;
}

int extractAfd(const AVFrame* f) {
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_AFD))
        if (sd->size >= 1) return sd->data[0];
    return -1;
}

} // namespace lp::detail
