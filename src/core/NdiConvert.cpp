// NDI frame conversion, MediaInfo and probe. See NdiConvert.h.
#include "NdiConvert.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include "MediaInfoBuilder.h"
#include "NdiLib.h"

namespace lp::detail {

bool ndiTimecodeStamped(int64_t timecode, int64_t timestamp) {
    constexpr int64_t kUndefined = INT64_MAX;      // NDIlib_send_timecode_synthesize / NDIlib_recv_timestamp_undefined
    constexpr int64_t kDay = 864000000000LL;      // 24 h in 100 ns
    if (timecode == kUndefined || timecode < 0) return false;
    if (timecode < kDay) return true;             // time of day: stamped by the sender
    if (timestamp == kUndefined || timestamp <= 0) return true; // can't tell: give the sender the benefit of the doubt
    const int64_t d = timecode > timestamp ? timecode - timestamp : timestamp - timecode;
    return d > 20000000LL;                        // synthesized timecodes stay within ~2 s of the send time
}

std::string ndiTimecodeText(int64_t timecode, int frN, int frD) {
    if (timecode == INT64_MAX || timecode < 0 || frN <= 0 || frD <= 0) return {};
    const int64_t day = 864000000000LL;
    const int64_t t = timecode % day;
    const int64_t secs = t / 10000000;
    const int nominal = std::max(1, (int)std::lround((double)frN / frD));
    const int ff = std::clamp((int)((t % 10000000) * nominal / 10000000), 0, nominal - 1);
    char b[32];
    std::snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(secs / 3600), (int)(secs / 60 % 60), (int)(secs % 60), ff);
    return b;
}

std::string ndiFourccText(uint32_t fourcc) {
    std::string s;
    for (int i = 0; i < 4; ++i) {
        const char c = (char)((fourcc >> (8 * i)) & 0xff);
        s += (c >= 32 && c < 127) ? c : '?';
    }
    return s;
}

std::string ndiSourceNameFromUrlPart(const std::string& rest) {
    std::string out;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < rest.size(); ++i) {
        if (rest[i] == '%' && i + 2 < rest.size() && hex(rest[i + 1]) >= 0 && hex(rest[i + 2]) >= 0) {
            out += (char)(hex(rest[i + 1]) * 16 + hex(rest[i + 2]));
            i += 2;
        } else {
            out += rest[i];
        }
    }
    while (!out.empty() && (out.back() == '/' || out.back() == ' ')) out.pop_back();
    return out;
}

namespace {

struct PixInfo {
    const char* chroma;
    int depth;
};

PixInfo pixInfo(int pf) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)pf);
    if (!d) return {"", 0};
    const int depth = d->comp[0].depth;
    if (d->flags & AV_PIX_FMT_FLAG_RGB) return {"4:4:4", depth};
    if (d->log2_chroma_w == 1 && d->log2_chroma_h == 1) return {"4:2:0", depth};
    if (d->log2_chroma_w == 1 && d->log2_chroma_h == 0) return {"4:2:2", depth};
    if (d->log2_chroma_w == 0 && d->log2_chroma_h == 0) return {"4:4:4", depth};
    return {"", depth};
}

} // namespace

MediaInfo buildNdiMediaInfo(const std::string& url, const std::string& sourceName, const std::string& urlAddress, const NdiVideoDesc& v,
                            const NdiAudioDesc& a) {
    MediaInfo mi;
    mi.container.url = url;
    mi.container.formatName = "NDI";
    mi.container.formatLongName = "NDI\xC2\xAE (Network Device Interface)";
    mi.container.isLive = true;
    mi.container.metadata["ndi_source"] = sourceName;
    if (!urlAddress.empty()) mi.container.metadata["ndi_url_address"] = urlAddress;
    const std::string ver = ndiVersion();
    if (!ver.empty()) mi.container.metadata["ndi_runtime"] = ver;
    int idx = 0;
    if (v.valid) {
        StreamInfo s;
        s.index = idx++;
        s.mediaType = "video";
        s.codecName = "ndi";
        s.codecLongName = "NDI video (" + ndiFourccText(v.fourcc) + ", decoded by the NDI runtime)";
        s.codecTag = ndiFourccText(v.fourcc);
        s.timeBase = "1/10000000";
        s.width = v.width;
        s.height = v.height;
        const double dar = v.aspect > 0 ? v.aspect : (v.height > 0 ? (double)v.width / v.height : 0);
        if (v.width > 0 && v.height > 0 && dar > 0) {
            AVRational d = av_d2q(dar, 100);
            AVRational sar = av_d2q(dar * v.height / v.width, 1000);
            s.dar = std::to_string(d.num) + ":" + std::to_string(d.den);
            s.sar = std::to_string(sar.num) + ":" + std::to_string(sar.den);
        }
        const bool fields = v.formatType != 1; // not progressive
        s.fieldOrder = fields ? "tff" : "progressive";
        if (v.frN > 0 && v.frD > 0) {
            s.avgFrameRate = (double)v.frN / v.frD;
            s.realFrameRate = s.avgFrameRate;
            s.frameRateText = formatFrameRate(v.frN, v.frD);
        }
        if (v.pixFmt >= 0) {
            const char* n = av_get_pix_fmt_name((AVPixelFormat)v.pixFmt);
            s.pixFmt = n ? n : "";
            const PixInfo pi = pixInfo(v.pixFmt);
            s.chroma = pi.chroma;
            s.bitDepth = pi.depth;
            const bool rgb = (av_pix_fmt_desc_get((AVPixelFormat)v.pixFmt)->flags & AV_PIX_FMT_FLAG_RGB) != 0;
            s.colorRange = rgb ? "pc" : "tv";
        }
        s.colorSpace = v.matrix == "bt2020" ? "bt2020nc" : v.matrix == "bt601" ? "smpte170m" : "bt709";
        s.colorPrimaries = v.matrix == "bt2020" ? "bt2020" : v.matrix == "bt601" ? "smpte170m" : "bt709";
        s.colorTransfer = v.matrix == "bt2020" ? "bt2020-10" : "bt709";
        s.hdrFormat = "SDR";
        s.metadata["ndi_fourcc"] = ndiFourccText(v.fourcc);
        s.metadata["ndi_frame_format"] = v.formatType == 1 ? "progressive" : v.formatType == 0 ? "interleaved" : "fields";
        if (v.tcStamped >= 0) s.metadata["ndi_timecode"] = v.tcStamped ? "stamped by the sender" : "MISSING (synthesized by NDI from the sender clock)";
        mi.streams.push_back(std::move(s));
    }
    if (a.valid) {
        StreamInfo s;
        s.index = idx++;
        s.mediaType = "audio";
        s.codecName = "ndi";
        s.codecLongName = "NDI audio (32-bit float planar, decoded by the NDI runtime)";
        s.codecTag = "FLTp";
        s.timeBase = "1/10000000";
        s.sampleRate = a.sampleRate;
        s.channels = a.channels;
        AVChannelLayout l{};
        av_channel_layout_default(&l, a.channels);
        char buf[128] = {};
        if (av_channel_layout_describe(&l, buf, sizeof(buf)) > 0) s.channelLayout = buf;
        av_channel_layout_uninit(&l);
        s.sampleFmt = "fltp";
        s.bitsPerSample = 32;
        s.bitRate = (int64_t)a.sampleRate * a.channels * 32;
        if (a.tcStamped >= 0) s.metadata["ndi_timecode"] = a.tcStamped ? "stamped by the sender" : "MISSING (synthesized by NDI from the sender clock)";
        mi.streams.push_back(std::move(s));
    }
    return mi;
}

#if defined(LP_HAVE_NDI)

namespace {

void copyPlane(uint8_t* dst, int dstStride, const uint8_t* src, int srcStride, int rowBytes, int rows) {
    for (int r = 0; r < rows; ++r) memcpy(dst + (size_t)r * dstStride, src + (size_t)r * srcStride, (size_t)rowBytes);
}

std::string matrixFromMetadata(const char* md, int height) {
    if (md) {
        const std::string m = md;
        if (m.find("color") != std::string::npos || m.find("colour") != std::string::npos) {
            if (m.find("2020") != std::string::npos) return "bt2020";
            if (m.find("601") != std::string::npos) return "bt601";
            if (m.find("709") != std::string::npos) return "bt709";
        }
    }
    return height >= 720 ? "bt709" : "bt601";
}

// One NDI picture (progressive frame, interleaved frame or a single field) -> AVFrame.
AVFrame* toFrame(const NDIlib_video_frame_v2_t& v, int& pfOut, std::string* err) {
    const int w = v.xres, h = v.yres;
    const int s = v.line_stride_in_bytes;
    const uint8_t* p = v.p_data;
    if (w <= 0 || h <= 0 || !p) {
        if (err) *err = "empty NDI video frame";
        return nullptr;
    }
    AVPixelFormat pf = AV_PIX_FMT_NONE;
    switch (v.FourCC) {
    case NDIlib_FourCC_video_type_UYVY: pf = AV_PIX_FMT_UYVY422; break;
    case NDIlib_FourCC_video_type_UYVA: pf = AV_PIX_FMT_YUVA422P; break;
    case NDIlib_FourCC_video_type_P216: pf = AV_PIX_FMT_P216LE; break;
    case NDIlib_FourCC_video_type_PA16: pf = AV_PIX_FMT_YUVA422P16LE; break;
    case NDIlib_FourCC_video_type_YV12:
    case NDIlib_FourCC_video_type_I420: pf = AV_PIX_FMT_YUV420P; break;
    case NDIlib_FourCC_video_type_NV12: pf = AV_PIX_FMT_NV12; break;
    case NDIlib_FourCC_video_type_BGRA: pf = AV_PIX_FMT_BGRA; break;
    case NDIlib_FourCC_video_type_BGRX: pf = AV_PIX_FMT_BGR0; break;
    case NDIlib_FourCC_video_type_RGBA: pf = AV_PIX_FMT_RGBA; break;
    case NDIlib_FourCC_video_type_RGBX: pf = AV_PIX_FMT_RGB0; break;
    case NDIlib_FourCC_video_type_NA48: pf = AV_PIX_FMT_YUV444P; break;
    case NDIlib_FourCC_video_type_NB48: pf = AV_PIX_FMT_YUVA444P; break;
    case NDIlib_FourCC_video_type_NA4G: pf = AV_PIX_FMT_YUV444P16LE; break;
    case NDIlib_FourCC_video_type_NB4G: pf = AV_PIX_FMT_YUVA444P16LE; break;
    default: break;
    }
    if (pf == AV_PIX_FMT_NONE) {
        if (err) *err = "unsupported NDI video format " + ndiFourccText((uint32_t)v.FourCC);
        return nullptr;
    }
    AVFrame* f = av_frame_alloc();
    f->format = pf;
    f->width = w;
    f->height = h;
    if (av_frame_get_buffer(f, 32) < 0) {
        av_frame_free(&f);
        if (err) *err = "out of memory";
        return nullptr;
    }
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    switch (v.FourCC) {
    case NDIlib_FourCC_video_type_UYVY: copyPlane(f->data[0], f->linesize[0], p, s, w * 2, h); break;
    case NDIlib_FourCC_video_type_BGRA:
    case NDIlib_FourCC_video_type_BGRX:
    case NDIlib_FourCC_video_type_RGBA:
    case NDIlib_FourCC_video_type_RGBX: copyPlane(f->data[0], f->linesize[0], p, s, w * 4, h); break;
    case NDIlib_FourCC_video_type_NV12:
        copyPlane(f->data[0], f->linesize[0], p, s, w, h);
        copyPlane(f->data[1], f->linesize[1], p + (size_t)s * h, s, cw * 2, ch);
        break;
    case NDIlib_FourCC_video_type_I420:
    case NDIlib_FourCC_video_type_YV12: {
        const int cs = s / 2;
        const uint8_t* first = p + (size_t)s * h;
        const uint8_t* second = first + (size_t)cs * ch;
        const bool yv12 = v.FourCC == NDIlib_FourCC_video_type_YV12; // Y, Cr, Cb
        copyPlane(f->data[0], f->linesize[0], p, s, w, h);
        copyPlane(f->data[1], f->linesize[1], yv12 ? second : first, cs, cw, ch);
        copyPlane(f->data[2], f->linesize[2], yv12 ? first : second, cs, cw, ch);
        break;
    }
    case NDIlib_FourCC_video_type_P216:
        copyPlane(f->data[0], f->linesize[0], p, s, w * 2, h);
        copyPlane(f->data[1], f->linesize[1], p + (size_t)s * h, s, cw * 4, h);
        break;
    case NDIlib_FourCC_video_type_UYVA: {
        const uint8_t* alpha = p + (size_t)s * h; // alpha plane: xres stride
        for (int r = 0; r < h; ++r) {
            const uint8_t* src = p + (size_t)r * s;
            uint8_t* y = f->data[0] + (size_t)r * f->linesize[0];
            uint8_t* u = f->data[1] + (size_t)r * f->linesize[1];
            uint8_t* vv = f->data[2] + (size_t)r * f->linesize[2];
            for (int i = 0; i < w / 2; ++i) {
                u[i] = src[4 * i];
                y[2 * i] = src[4 * i + 1];
                vv[i] = src[4 * i + 2];
                y[2 * i + 1] = src[4 * i + 3];
            }
            if (w & 1) { // odd width: last luma sample
                u[w / 2] = src[4 * (w / 2)];
                y[w - 1] = src[4 * (w / 2) + 1];
                vv[w / 2] = src[4 * (w / 2) + 2];
            }
        }
        copyPlane(f->data[3], f->linesize[3], alpha, w, w, h);
        break;
    }
    case NDIlib_FourCC_video_type_PA16: {
        const uint8_t* uv = p + (size_t)s * h;
        const uint8_t* alpha = uv + (size_t)s * h;
        copyPlane(f->data[0], f->linesize[0], p, s, w * 2, h);
        for (int r = 0; r < h; ++r) {
            const uint16_t* src = reinterpret_cast<const uint16_t*>(uv + (size_t)r * s);
            auto* u = reinterpret_cast<uint16_t*>(f->data[1] + (size_t)r * f->linesize[1]);
            auto* vv = reinterpret_cast<uint16_t*>(f->data[2] + (size_t)r * f->linesize[2]);
            for (int i = 0; i < cw; ++i) {
                u[i] = src[2 * i];
                vv[i] = src[2 * i + 1];
            }
        }
        copyPlane(f->data[3], f->linesize[3], alpha, s, w * 2, h);
        break;
    }
    case NDIlib_FourCC_video_type_NA48:
    case NDIlib_FourCC_video_type_NB48:
    case NDIlib_FourCC_video_type_NA4G:
    case NDIlib_FourCC_video_type_NB4G: {
        const bool wide = v.FourCC == NDIlib_FourCC_video_type_NA4G || v.FourCC == NDIlib_FourCC_video_type_NB4G;
        const bool alpha = v.FourCC == NDIlib_FourCC_video_type_NB48 || v.FourCC == NDIlib_FourCC_video_type_NB4G;
        const int planes = alpha ? 4 : 3;
        for (int i = 0; i < planes; ++i) copyPlane(f->data[i], f->linesize[i], p + (size_t)s * h * i, s, w * (wide ? 2 : 1), h);
        break;
    }
    default: break;
    }
    pfOut = pf;
    return f;
}

// Interleave two fields (same size / format) into one frame of twice the height.
AVFrame* weave(const AVFrame* f0, const AVFrame* f1) {
    AVFrame* out = av_frame_alloc();
    out->format = f0->format;
    out->width = f0->width;
    out->height = f0->height * 2;
    if (av_frame_get_buffer(out, 32) < 0) {
        av_frame_free(&out);
        return nullptr;
    }
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)f0->format);
    const int planes = av_pix_fmt_count_planes((AVPixelFormat)f0->format);
    for (int p = 0; p < planes; ++p) {
        const bool chromaPlane = !(d->flags & AV_PIX_FMT_FLAG_RGB) && (p == 1 || p == 2) && !(planes == 4 && p == 3);
        const int rows = chromaPlane ? AV_CEIL_RSHIFT(f0->height, d->log2_chroma_h) : f0->height;
        const int bytes = av_image_get_linesize((AVPixelFormat)f0->format, f0->width, p);
        for (int r = 0; r < rows; ++r) {
            memcpy(out->data[p] + (size_t)(2 * r) * out->linesize[p], f0->data[p] + (size_t)r * f0->linesize[p], (size_t)bytes);
            memcpy(out->data[p] + (size_t)(2 * r + 1) * out->linesize[p], f1->data[p] + (size_t)r * f1->linesize[p], (size_t)bytes);
        }
    }
    return out;
}

void setColorProps(AVFrame* f, const std::string& matrix) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)f->format);
    const bool rgb = d && (d->flags & AV_PIX_FMT_FLAG_RGB);
    f->color_range = rgb ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    if (matrix == "bt2020") {
        f->colorspace = AVCOL_SPC_BT2020_NCL;
        f->color_primaries = AVCOL_PRI_BT2020;
        f->color_trc = AVCOL_TRC_BT2020_10;
    } else if (matrix == "bt601") {
        f->colorspace = AVCOL_SPC_SMPTE170M;
        f->color_primaries = AVCOL_PRI_SMPTE170M;
        f->color_trc = AVCOL_TRC_BT709;
    } else {
        f->colorspace = AVCOL_SPC_BT709;
        f->color_primaries = AVCOL_PRI_BT709;
        f->color_trc = AVCOL_TRC_BT709;
    }
    f->pict_type = AV_PICTURE_TYPE_I;
    f->flags |= AV_FRAME_FLAG_KEY;
}

} // namespace

AVFrame* ndiVideoToAVFrame(const NDIlib_video_frame_v2_t& v, AVFrame*& pendingField, NdiVideoDesc& desc, std::string* err) {
    int pf = -1;
    AVFrame* f = toFrame(v, pf, err);
    if (!f) return nullptr;
    const int type = (int)v.frame_format_type;
    desc.valid = true;
    desc.fourcc = (uint32_t)v.FourCC;
    desc.frN = v.frame_rate_N;
    desc.frD = v.frame_rate_D;
    // field_0 / field_1 alternate on every field: report both as "fields" so the description stays stable
    desc.formatType = type == NDIlib_frame_format_type_field_1 ? NDIlib_frame_format_type_field_0 : type;
    desc.aspect = v.picture_aspect_ratio;
    desc.pixFmt = pf;
    desc.width = v.xres;
    desc.height = type == NDIlib_frame_format_type_field_0 || type == NDIlib_frame_format_type_field_1 ? v.yres * 2 : v.yres;
    desc.matrix = matrixFromMetadata(v.p_metadata, desc.height);

    if (type == NDIlib_frame_format_type_field_0) {
        av_frame_free(&pendingField);
        pendingField = f;
        return nullptr;
    }
    if (type == NDIlib_frame_format_type_field_1) {
        AVFrame* f0 = pendingField;
        pendingField = nullptr;
        if (!f0 || f0->width != f->width || f0->height != f->height || f0->format != f->format) {
            av_frame_free(&f0);
            av_frame_free(&f); // unpaired field: wait for the next field_0
            return nullptr;
        }
        AVFrame* w = weave(f0, f);
        av_frame_free(&f0);
        av_frame_free(&f);
        if (!w) return nullptr;
        f = w;
    } else {
        av_frame_free(&pendingField);
    }
    if (type != NDIlib_frame_format_type_progressive) f->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
    setColorProps(f, desc.matrix);
    if (v.picture_aspect_ratio > 0 && f->width > 0 && f->height > 0)
        f->sample_aspect_ratio = av_d2q((double)v.picture_aspect_ratio * f->height / f->width, 1000);
    else
        f->sample_aspect_ratio = AVRational{1, 1};
    return f;
}

AVFrame* ndiAudioToAVFrame(const NDIlib_audio_frame_v3_t& a, std::string* err) {
    if (a.sample_rate <= 0 || a.no_channels <= 0 || a.no_samples <= 0 || !a.p_data) {
        if (err) *err = "empty NDI audio frame";
        return nullptr;
    }
    if (a.FourCC != NDIlib_FourCC_audio_type_FLTP) {
        if (err) *err = "unsupported NDI audio format " + ndiFourccText((uint32_t)a.FourCC);
        return nullptr;
    }
    AVFrame* f = av_frame_alloc();
    f->format = AV_SAMPLE_FMT_FLTP;
    f->sample_rate = a.sample_rate;
    f->nb_samples = a.no_samples;
    av_channel_layout_default(&f->ch_layout, a.no_channels);
    if (av_frame_get_buffer(f, 0) < 0) {
        av_frame_free(&f);
        if (err) *err = "out of memory";
        return nullptr;
    }
    const int stride = a.channel_stride_in_bytes > 0 ? a.channel_stride_in_bytes : a.no_samples * (int)sizeof(float);
    for (int c = 0; c < a.no_channels; ++c)
        memcpy(f->extended_data[c], a.p_data + (size_t)c * stride, (size_t)a.no_samples * sizeof(float));
    return f;
}

int64_t ndiFrameTime(int64_t timestamp, int64_t timecode) {
    if (timestamp != NDIlib_recv_timestamp_undefined && timestamp != 0) return timestamp;
    if (timecode != NDIlib_send_timecode_synthesize) return timecode;
    return INT64_MIN;
}

void attachNdiTimecode(AVFrame* f, int64_t timecode, int frN, int frD) {
    if (timecode == NDIlib_send_timecode_synthesize || timecode < 0 || frN <= 0 || frD <= 0) return;
    const int64_t day = 864000000000LL; // 24 h in 100 ns
    const int64_t t = timecode % day;
    const int64_t secs = t / 10000000;
    const int nominal = std::max(1, (int)std::lround((double)frN / frD));
    int ff = (int)((t % 10000000) * nominal / 10000000);
    ff = std::clamp(ff, 0, nominal - 1);
    const AVRational rate{frN, frD};
    const uint32_t tc = av_timecode_get_smpte(rate, 0, (int)(secs / 3600), (int)(secs / 60 % 60), (int)(secs % 60), ff);
    AVFrameSideData* sd = av_frame_new_side_data(f, AV_FRAME_DATA_S12M_TIMECODE, sizeof(uint32_t) * 4);
    if (!sd) return;
    auto* d = reinterpret_cast<uint32_t*>(sd->data);
    d[0] = 1;
    d[1] = tc;
    d[2] = d[3] = 0;
}

NDIlib_recv_instance_t ndiCreateReceiver(const std::string& sourceName, bool video, std::string* err) {
    const NDIlib_v6* api = ndiApi();
    if (!api) {
        if (err) *err = ndiStatus();
        return nullptr;
    }
    NDIlib_recv_create_v3_t rc;
    rc.source_to_connect_to.p_ndi_name = sourceName.c_str();
    rc.source_to_connect_to.p_url_address = nullptr;
    rc.color_format = NDIlib_recv_color_format_fastest;
    rc.bandwidth = video ? NDIlib_recv_bandwidth_highest : NDIlib_recv_bandwidth_audio_only;
    rc.allow_video_fields = true;
    rc.p_ndi_recv_name = "Strata Player";
    NDIlib_recv_instance_t r = api->recv_create_v3(&rc);
    if (!r && err) *err = "cannot create NDI receiver";
    return r;
}

bool probeNdi(const std::string& url, const std::string& sourceName, MediaInfo& out, std::string* error, double timeoutSec) {
    const NDIlib_v6* api = ndiApi();
    if (!api) {
        if (error) *error = ndiStatus();
        return false;
    }
    if (sourceName.empty()) {
        if (error) *error = "no NDI source name in " + url;
        return false;
    }
    std::string err;
    NDIlib_recv_instance_t recv = ndiCreateReceiver(sourceName, true, &err);
    if (!recv) {
        if (error) *error = err;
        return false;
    }
    const double deadline = steadyNow() + (timeoutSec > 0 ? timeoutSec : 10.0);
    NdiVideoDesc vdesc;
    NdiAudioDesc adesc;
    AVFrame* pending = nullptr;
    double videoAt = 0;
    while (steadyNow() < deadline) {
        if (vdesc.valid && adesc.valid) break;
        if (vdesc.valid && steadyNow() - videoAt > 1.0) break; // no audio within 1 s of video
        NDIlib_video_frame_v2_t v;
        NDIlib_audio_frame_v3_t a;
        const NDIlib_frame_type_e t = api->recv_capture_v3(recv, &v, &a, nullptr, 100);
        if (t == NDIlib_frame_type_video) {
            if (!vdesc.valid) {
                std::string e;
                NdiVideoDesc d;
                AVFrame* f = ndiVideoToAVFrame(v, pending, d, &e);
                av_frame_free(&f);
                if (d.valid) vdesc = d, videoAt = steadyNow();
            }
            api->recv_free_video_v2(recv, &v);
        } else if (t == NDIlib_frame_type_audio) {
            adesc.valid = true;
            adesc.sampleRate = a.sample_rate;
            adesc.channels = a.no_channels;
            api->recv_free_audio_v3(recv, &a);
        } else if (t == NDIlib_frame_type_error) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    av_frame_free(&pending);
    api->recv_destroy(recv);
    if (!vdesc.valid && !adesc.valid) {
        if (error) *error = "NDI source \"" + sourceName + "\" not found or sending nothing (timeout)";
        return false;
    }
    // url_address is only known from discovery
    std::string addr;
    if (NdiDiscovery::shared().running())
        for (const auto& s : NdiDiscovery::shared().sources())
            if (s.name == sourceName) addr = s.urlAddress;
    out = buildNdiMediaInfo(url, sourceName, addr, vdesc, adesc);
    return true;
}

#else

bool probeNdi(const std::string&, const std::string&, MediaInfo&, std::string* error, double) {
    if (error) *error = "NDI support not built (NDI SDK missing)";
    return false;
}

#endif

} // namespace lp::detail
