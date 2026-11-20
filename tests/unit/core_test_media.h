#pragma once
// Test media generator for core tests: encodes synthetic video (+ optional audio) with libavcodec,
// so the unit tests don't depend on the ffmpeg command line tool.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}
#include <chrono>
#include <cmath>
#include <random>
#include <filesystem>
#include <string>

namespace lptest {

struct MediaSpec {
    std::string path;
    std::string videoCodec = "mpeg2video";  // any encoder name
    int width = 1280, height = 720;
    AVRational fps{25, 1};
    double seconds = 2.0;
    int audioChannels = 2;                  // 0 = no audio
    std::string audioCodec = "mp2";
    std::string timecode;                   // e.g. "10:00:00:00"
    int gop = 12;
    bool interlaced = false;                // TFF interlaced coding + frame flags
};

// Unique per process: ctest -j runs every test case in its own process, concurrently.
inline std::filesystem::path tempDir() {
    static const std::filesystem::path d = [] {
        std::random_device rd;
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        auto p = std::filesystem::temp_directory_path() /
                 ("lp_core_tests_" + std::to_string(rd()) + "_" + std::to_string(tick & 0xFFFFFF));
        std::filesystem::create_directories(p);
        return p;
    }();
    return d;
}

// Returns empty string on success, else an error message.
inline std::string makeMedia(const MediaSpec& s) {
    AVFormatContext* oc = nullptr;
    if (avformat_alloc_output_context2(&oc, nullptr, nullptr, s.path.c_str()) < 0 || !oc) return "alloc output";
    const AVCodec* venc = avcodec_find_encoder_by_name(s.videoCodec.c_str());
    if (!venc) return "no encoder " + s.videoCodec;
    AVCodecContext* vc = avcodec_alloc_context3(venc);
    vc->width = s.width;
    vc->height = s.height;
    vc->pix_fmt = venc->id == AV_CODEC_ID_PRORES ? AV_PIX_FMT_YUV422P10LE : AV_PIX_FMT_YUV420P;
    vc->time_base = av_inv_q(s.fps);
    vc->framerate = s.fps;
    vc->gop_size = s.gop;
    vc->max_b_frames = venc->id == AV_CODEC_ID_PRORES ? 0 : 2;
    vc->bit_rate = 4000000;
    vc->color_primaries = AVCOL_PRI_BT709;
    vc->color_trc = AVCOL_TRC_BT709;
    vc->colorspace = AVCOL_SPC_BT709;
    vc->color_range = AVCOL_RANGE_MPEG;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) vc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (s.interlaced) {
        vc->flags |= AV_CODEC_FLAG_INTERLACED_DCT | AV_CODEC_FLAG_INTERLACED_ME;
        vc->field_order = AV_FIELD_TT;
    }
    if (!s.timecode.empty() && venc->id == AV_CODEC_ID_MPEG2VIDEO) av_opt_set(vc->priv_data, "gop_timecode", s.timecode.c_str(), 0);
    if (avcodec_open2(vc, venc, nullptr) < 0) return "open video encoder";
    AVStream* vs = avformat_new_stream(oc, nullptr);
    avcodec_parameters_from_context(vs->codecpar, vc);
    vs->time_base = vc->time_base;
    vs->avg_frame_rate = s.fps;
    if (!s.timecode.empty()) av_dict_set(&vs->metadata, "timecode", s.timecode.c_str(), 0);

    AVCodecContext* ac = nullptr;
    AVStream* as = nullptr;
    if (s.audioChannels > 0) {
        const AVCodec* aenc = avcodec_find_encoder_by_name(s.audioCodec.c_str());
        if (!aenc) return "no encoder " + s.audioCodec;
        ac = avcodec_alloc_context3(aenc);
        ac->sample_rate = 48000;
        ac->sample_fmt = (aenc->id == AV_CODEC_ID_AAC || aenc->id == AV_CODEC_ID_AC3) ? AV_SAMPLE_FMT_FLTP : AV_SAMPLE_FMT_S16;
        av_channel_layout_default(&ac->ch_layout, s.audioChannels);
        ac->bit_rate = 192000;
        ac->time_base = AVRational{1, 48000};
        if (oc->oformat->flags & AVFMT_GLOBALHEADER) ac->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (avcodec_open2(ac, aenc, nullptr) < 0) return "open audio encoder";
        as = avformat_new_stream(oc, nullptr);
        avcodec_parameters_from_context(as->codecpar, ac);
        as->time_base = ac->time_base;
    }
    if (!(oc->oformat->flags & AVFMT_NOFILE) && avio_open(&oc->pb, s.path.c_str(), AVIO_FLAG_WRITE) < 0) return "open file";
    if (avformat_write_header(oc, nullptr) < 0) return "write header";

    AVPacket* pkt = av_packet_alloc();
    auto drain = [&](AVCodecContext* c, AVStream* st) {
        while (avcodec_receive_packet(c, pkt) == 0) {
            av_packet_rescale_ts(pkt, c->time_base, st->time_base);
            pkt->stream_index = st->index;
            av_interleaved_write_frame(oc, pkt);
        }
    };
    AVFrame* vf = av_frame_alloc();
    vf->format = vc->pix_fmt;
    vf->width = s.width;
    vf->height = s.height;
    av_frame_get_buffer(vf, 0);
    AVFrame* af = nullptr;
    if (ac) {
        af = av_frame_alloc();
        af->format = ac->sample_fmt;
        af->sample_rate = 48000;
        av_channel_layout_copy(&af->ch_layout, &ac->ch_layout);
        af->nb_samples = ac->frame_size > 0 ? ac->frame_size : 1152;
        av_frame_get_buffer(af, 0);
    }
    const int n = (int)std::lround(s.seconds * av_q2d(s.fps));
    int64_t apts = 0;
    for (int i = 0; i < n; ++i) {
        av_frame_make_writable(vf);
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)vf->format);
        const int bps = d->comp[0].depth > 8 ? 2 : 1;
        for (int p = 0; p < 3; ++p) {
            const int ph = p ? AV_CEIL_RSHIFT(s.height, d->log2_chroma_h) : s.height;
            const int pw = p ? AV_CEIL_RSHIFT(s.width, d->log2_chroma_w) : s.width;
            for (int y = 0; y < ph; ++y) {
                uint8_t* row = vf->data[p] + y * vf->linesize[p];
                for (int x = 0; x < pw; ++x) {
                    const int v = p == 0 ? 16 + ((x + i * 4) % pw) * 219 / pw : 128;
                    if (bps == 2) reinterpret_cast<uint16_t*>(row)[x] = (uint16_t)(v << 2);
                    else row[x] = (uint8_t)v;
                }
            }
        }
        vf->pts = i;
        if (s.interlaced) vf->flags |= AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST;
        avcodec_send_frame(vc, vf);
        drain(vc, vs);
        if (ac) {
            const double vt = (i + 1) / av_q2d(s.fps);
            while (apts < vt * 48000) {
                av_frame_make_writable(af);
                for (int ch = 0; ch < s.audioChannels; ++ch) {
                    for (int k = 0; k < af->nb_samples; ++k) {
                        const double v = 0.3 * std::sin(2 * M_PI * 1000.0 * (apts + k) / 48000.0);
                        if (af->format == AV_SAMPLE_FMT_FLTP) reinterpret_cast<float*>(af->data[ch])[k] = (float)v;
                        else if (af->format == AV_SAMPLE_FMT_S16) reinterpret_cast<int16_t*>(af->data[0])[k * s.audioChannels + ch] = (int16_t)(v * 32767);
                        else if (af->format == AV_SAMPLE_FMT_S16P) reinterpret_cast<int16_t*>(af->data[ch])[k] = (int16_t)(v * 32767);
                    }
                }
                af->pts = apts;
                apts += af->nb_samples;
                avcodec_send_frame(ac, af);
                drain(ac, as);
            }
        }
    }
    avcodec_send_frame(vc, nullptr);
    drain(vc, vs);
    if (ac) {
        avcodec_send_frame(ac, nullptr);
        drain(ac, as);
    }
    av_write_trailer(oc);
    if (!(oc->oformat->flags & AVFMT_NOFILE)) avio_closep(&oc->pb);
    av_frame_free(&vf);
    av_frame_free(&af);
    av_packet_free(&pkt);
    avcodec_free_context(&vc);
    avcodec_free_context(&ac);
    avformat_free_context(oc);
    return "";
}

} // namespace lptest
