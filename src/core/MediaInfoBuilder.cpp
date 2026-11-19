#include "MediaInfoBuilder.h"
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include "FFUtil.h"

namespace lp::detail {

static std::map<std::string, std::string> dictToMap(const AVDictionary* d) {
    std::map<std::string, std::string> m;
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_get(d, "", e, AV_DICT_IGNORE_SUFFIX))) m[e->key] = e->value ? e->value : "";
    return m;
}

static std::string ratioText(int num, int den) {
    if (num <= 0 || den <= 0) return "";
    return std::to_string(num) + ":" + std::to_string(den);
}

static std::string trimDouble(double v, int prec) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.*f", prec, v);
    std::string s = buf;
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

std::string formatFrameRate(int num, int den) {
    if (num <= 0 || den <= 0) return "";
    std::string s = trimDouble((double)num / den, 3);
    return s + " (" + std::to_string(num) + "/" + std::to_string(den) + ")";
}

std::string formatLevel(int codecId, int level) {
    if (level < 0 || level == AV_LEVEL_UNKNOWN) return "";
    char buf[32];
    switch ((AVCodecID)codecId) {
    case AV_CODEC_ID_H264:
        if (level == 9) return "1b";
        snprintf(buf, sizeof(buf), "%d.%d", level / 10, level % 10);
        return buf;
    case AV_CODEC_ID_HEVC:
        snprintf(buf, sizeof(buf), "%d.%d", level / 30, (level % 30) / 3);
        return buf;
    case AV_CODEC_ID_VVC:
        snprintf(buf, sizeof(buf), "%d.%d", level / 16, (level % 16) / 3);
        return buf;
    case AV_CODEC_ID_AV1:
        snprintf(buf, sizeof(buf), "%d.%d", 2 + (level >> 2), level & 3);
        return buf;
    case AV_CODEC_ID_VP9:
        snprintf(buf, sizeof(buf), "%d.%d", level / 10, level % 10);
        return buf;
    case AV_CODEC_ID_MPEG2VIDEO:
        switch (level) {
        case 2: return "High";      // 4:2:2 profile escape (0x82 = 422@HL)
        case 4: return "High";
        case 5: return "Main";      // 0x85 = 422@ML
        case 6: return "High 1440";
        case 8: return "Main";
        case 10: return "Low";
        default: break;
        }
        break;
    default: break;
    }
    if (level == 0) return "";
    return std::to_string(level);
}

static const AVPacketSideData* streamSideData(const AVStream* st, AVPacketSideDataType type) {
    return av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, type);
}

std::string deriveHdrFormat(const AVStream* st) {
    const AVCodecParameters* cp = st->codecpar;
    if (cp->codec_type != AVMEDIA_TYPE_VIDEO) return "";
    if (streamSideData(st, AV_PKT_DATA_DOVI_CONF)) return "Dolby Vision";
    if (cp->color_trc == AVCOL_TRC_SMPTE2084) return "HDR10";
    if (cp->color_trc == AVCOL_TRC_ARIB_STD_B67) return "HLG";
    return "SDR";
}

static std::string chromaText(const AVPixFmtDescriptor* desc) {
    if (!desc) return "";
    if (desc->flags & AV_PIX_FMT_FLAG_RGB) return "RGB";
    if (desc->nb_components <= 2) return "4:0:0";
    const int w = desc->log2_chroma_w, h = desc->log2_chroma_h;
    if (w == 0 && h == 0) return "4:4:4";
    if (w == 1 && h == 0) return "4:2:2";
    if (w == 1 && h == 1) return "4:2:0";
    if (w == 2 && h == 0) return "4:1:1";
    if (w == 2 && h == 2) return "4:1:0";
    return "";
}

static std::string fieldOrderText(AVFieldOrder fo) {
    switch (fo) {
    case AV_FIELD_PROGRESSIVE: return "progressive";
    case AV_FIELD_TT:
    case AV_FIELD_TB: return "tff";
    case AV_FIELD_BB:
    case AV_FIELD_BT: return "bff";
    default: return "unknown";
    }
}

static std::string nz(const char* s) { return s ? s : ""; }

MediaInfo buildMediaInfo(AVFormatContext* fmt, const std::string& url, bool isLive) {
    MediaInfo mi;
    if (!fmt) return mi;
    ContainerInfo& c = mi.container;
    c.url = url;
    if (fmt->iformat) {
        c.formatName = nz(fmt->iformat->name);
        c.formatLongName = nz(fmt->iformat->long_name);
    }
    c.isLive = isLive;
    if (!isLive && fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) c.duration = fmt->duration / (double)AV_TIME_BASE;
    if (fmt->start_time != AV_NOPTS_VALUE) c.startTime = fmt->start_time / (double)AV_TIME_BASE;
    c.bitRate = fmt->bit_rate;
    if (fmt->pb && !isLive && (fmt->pb->seekable & AVIO_SEEKABLE_NORMAL)) {
        const int64_t sz = avio_size(fmt->pb);
        if (sz > 0) c.sizeBytes = sz;
    }
    c.metadata = dictToMap(fmt->metadata);
    for (unsigned i = 0; i < fmt->nb_programs; ++i) {
        const AVProgram* p = fmt->programs[i];
        ProgramInfo pi;
        pi.id = p->program_num;
        pi.pmtPid = p->pmt_pid;
        pi.pcrPid = p->pcr_pid;
        for (unsigned k = 0; k < p->nb_stream_indexes; ++k) pi.streamIndices.push_back((int)p->stream_index[k]);
        pi.metadata = dictToMap(p->metadata);
        c.programs.push_back(std::move(pi));
    }

    // Start timecode from a tmcd/data track (MOV) or the container (MXF), applied to video streams.
    std::string globalTc;
    if (auto* e = av_dict_get(fmt->metadata, "timecode", nullptr, 0)) globalTc = e->value;
    for (unsigned i = 0; i < fmt->nb_streams && globalTc.empty(); ++i)
        if (auto* e = av_dict_get(fmt->streams[i]->metadata, "timecode", nullptr, 0)) globalTc = e->value;

    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* st = fmt->streams[i];
        const AVCodecParameters* cp = st->codecpar;
        StreamInfo s;
        s.index = st->index;
        s.id = st->id ? st->id : -1;
        const char* mt = av_get_media_type_string(cp->codec_type);
        s.mediaType = mt ? mt : "unknown";
        s.codecName = nz(avcodec_get_name(cp->codec_id));
        if (const AVCodecDescriptor* cd = avcodec_descriptor_get(cp->codec_id)) s.codecLongName = nz(cd->long_name);
        if (cp->profile != AV_PROFILE_UNKNOWN) s.profile = nz(avcodec_profile_name(cp->codec_id, cp->profile));
        s.level = formatLevel(cp->codec_id, cp->level);
        if (cp->codec_tag) {
            char tag[AV_FOURCC_MAX_STRING_SIZE] = {};
            av_fourcc_make_string(tag, cp->codec_tag);
            s.codecTag = tag;
        }
        s.bitRate = cp->bit_rate;
        if (!s.bitRate) {
            if (auto* e = av_dict_get(st->metadata, "BPS", nullptr, 0)) s.bitRate = std::atoll(e->value);
        }
        s.timeBase = std::to_string(st->time_base.num) + "/" + std::to_string(st->time_base.den);
        s.startTime = tsToSec(st->start_time, st->time_base);
        s.duration = tsToSec(st->duration, st->time_base);
        s.nbFrames = st->nb_frames;
        s.metadata = dictToMap(st->metadata);
        if (auto it = s.metadata.find("language"); it != s.metadata.end()) s.language = it->second;
        for (int b = 0; b < 31; ++b) {
            if (st->disposition & (1 << b))
                if (const char* n = av_disposition_to_string(1 << b)) s.disposition.push_back(n);
        }
        for (int k = 0; k < cp->nb_coded_side_data; ++k)
            if (const char* n = av_packet_side_data_name(cp->coded_side_data[k].type)) s.sideData.push_back(n);

        if (cp->codec_type == AVMEDIA_TYPE_VIDEO) {
            s.width = cp->width;
            s.height = cp->height;
            AVRational sar = st->sample_aspect_ratio.num ? st->sample_aspect_ratio : cp->sample_aspect_ratio;
            if (sar.num > 0 && sar.den > 0) {
                s.sar = ratioText(sar.num, sar.den);
                if (cp->width > 0 && cp->height > 0) {
                    int dn = 0, dd = 0;
                    av_reduce(&dn, &dd, (int64_t)cp->width * sar.num, (int64_t)cp->height * sar.den, 1024 * 1024);
                    s.dar = ratioText(dn, dd);
                }
            } else if (cp->width > 0 && cp->height > 0) {
                s.sar = "1:1";
                int dn = 0, dd = 0;
                av_reduce(&dn, &dd, cp->width, cp->height, 1024 * 1024);
                s.dar = ratioText(dn, dd);
            }
            s.fieldOrder = fieldOrderText(cp->field_order);
            AVRational afr = st->avg_frame_rate;
            if (afr.num <= 0 || afr.den <= 0) afr = cp->framerate;
            if (afr.num > 0 && afr.den > 0) s.avgFrameRate = av_q2d(afr);
            if (st->r_frame_rate.num > 0 && st->r_frame_rate.den > 0) s.realFrameRate = av_q2d(st->r_frame_rate);
            if (afr.num > 0 && afr.den > 0) s.frameRateText = formatFrameRate(afr.num, afr.den);
            else s.frameRateText = formatFrameRate(st->r_frame_rate.num, st->r_frame_rate.den);
            const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get((AVPixelFormat)cp->format);
            if (desc) {
                s.pixFmt = nz(desc->name);
                s.chroma = chromaText(desc);
                s.bitDepth = desc->comp[0].depth;
            }
            if (cp->bits_per_raw_sample > 0 && cp->bits_per_raw_sample <= 16 && !desc) s.bitDepth = cp->bits_per_raw_sample;
            s.colorRange = nz(av_color_range_name(cp->color_range));
            s.colorPrimaries = nz(av_color_primaries_name(cp->color_primaries));
            s.colorTransfer = nz(av_color_transfer_name(cp->color_trc));
            s.colorSpace = nz(av_color_space_name(cp->color_space));
            s.chromaLocation = nz(av_chroma_location_name(cp->chroma_location));
            s.hdrFormat = deriveHdrFormat(st);
            s.hasBFrames = cp->video_delay;
            if (auto it = s.metadata.find("timecode"); it != s.metadata.end()) s.timecode = it->second;
            else s.timecode = globalTc;
        } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            s.sampleRate = cp->sample_rate;
            s.channels = cp->ch_layout.nb_channels;
            char lay[128] = {};
            if (av_channel_layout_describe(&cp->ch_layout, lay, sizeof(lay)) > 0) s.channelLayout = lay;
            s.sampleFmt = nz(av_get_sample_fmt_name((AVSampleFormat)cp->format));
            s.bitsPerSample = cp->bits_per_raw_sample > 0 ? cp->bits_per_raw_sample : av_get_bits_per_sample(cp->codec_id);
            if (!s.bitsPerSample && cp->format >= 0) s.bitsPerSample = av_get_bytes_per_sample((AVSampleFormat)cp->format) * 8;
            s.frameSize = cp->frame_size;
        } else if (cp->codec_type == AVMEDIA_TYPE_DATA) {
            if (auto it = s.metadata.find("timecode"); it != s.metadata.end()) s.timecode = it->second;
        }
        mi.streams.push_back(std::move(s));
    }
    return mi;
}

std::string streamSignature(AVFormatContext* fmt) {
    std::ostringstream os;
    if (!fmt) return "";
    os << fmt->nb_streams << ';' << fmt->nb_programs << ';';
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVCodecParameters* cp = fmt->streams[i]->codecpar;
        os << fmt->streams[i]->id << ',' << cp->codec_id << ',' << cp->width << 'x' << cp->height << ',' << cp->format << ','
           << cp->sample_rate << ',' << cp->ch_layout.nb_channels << ',' << cp->profile << ';';
    }
    for (unsigned i = 0; i < fmt->nb_programs; ++i) os << fmt->programs[i]->program_num << ':' << fmt->programs[i]->pmt_pid << ';';
    return os.str();
}

} // namespace lp::detail
