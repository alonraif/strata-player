// gen_cc: generates an H.264 (+AAC) TS/MP4 with CEA-608 CC1 pop-on captions carried as A53 cc_data
// (ATSC A/53 SEI user data written by libx264 from AV_FRAME_DATA_A53_CC side data).
//
// usage: gen_cc <output.ts|output.mp4> [seconds=12] [--no-audio]
//
// Caption schedule (repeats every 4 s so any excerpt contains captions):
//   t=0.0 s  pop-on "LIVEU TEST CAPTION"
//   t=2.0 s  pop-on "SECOND CAPTION 2" (replaces the first on EOC)
//   t=3.5 s  erase displayed memory
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace {

uint8_t oddParity(uint8_t b) {
    b &= 0x7F;
    int ones = 0;
    for (int i = 0; i < 7; ++i) ones += (b >> i) & 1;
    return (ones % 2 == 0) ? (uint8_t)(b | 0x80) : b;
}

using Pair = std::pair<uint8_t, uint8_t>;

// CC1 (field 1, data channel 1) control codes
const Pair RCL{0x14, 0x20}, ENM{0x14, 0x2E}, EOC{0x14, 0x2F}, EDM{0x14, 0x2C};
const Pair PAC_ROW15{0x14, 0x60}; // row 15, column 0, white
const Pair PAC_ROW14{0x14, 0x40}; // row 14, column 0, white

void addControl(std::deque<Pair>& q, Pair c) {
    q.push_back(c); // control codes are transmitted twice
    q.push_back(c);
}

void addText(std::deque<Pair>& q, const std::string& text) {
    for (size_t i = 0; i < text.size(); i += 2) {
        const uint8_t a = (uint8_t)text[i];
        const uint8_t b = i + 1 < text.size() ? (uint8_t)text[i + 1] : 0x00;
        q.push_back({a, b});
    }
}

void popOn(std::deque<Pair>& q, const std::string& text, Pair pac) {
    addControl(q, RCL);
    addControl(q, ENM);
    addControl(q, pac);
    addText(q, text);
    addControl(q, EOC);
}

int fail(const char* what, int err = 0) {
    char buf[256] = {};
    if (err) av_strerror(err, buf, sizeof(buf));
    std::fprintf(stderr, "gen_cc: %s %s\n", what, buf);
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: gen_cc <output.ts|output.mp4> [seconds=12] [--no-audio]\n");
        return 1;
    }
    av_log_set_level(AV_LOG_ERROR);
    const char* out = argv[1];
    double seconds = 12;
    bool withAudio = true;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-audio") == 0) withAudio = false;
        else seconds = std::atof(argv[i]);
    }
    const int W = 1280, H = 720;
    const AVRational fps{30000, 1001};
    const int nFrames = (int)std::lround(seconds * av_q2d(fps));

    AVFormatContext* oc = nullptr;
    int r = avformat_alloc_output_context2(&oc, nullptr, nullptr, out);
    if (r < 0 || !oc) return fail("cannot create output", r);

    // ---- video encoder
    const AVCodec* venc = avcodec_find_encoder_by_name("libx264");
    if (!venc) return fail("libx264 encoder not available");
    AVCodecContext* vc = avcodec_alloc_context3(venc);
    vc->width = W;
    vc->height = H;
    vc->pix_fmt = AV_PIX_FMT_YUV420P;
    vc->time_base = av_inv_q(fps);
    vc->framerate = fps;
    vc->gop_size = 30;
    vc->max_b_frames = 2;
    vc->bit_rate = 3000000;
    vc->color_primaries = AVCOL_PRI_BT709;
    vc->color_trc = AVCOL_TRC_BT709;
    vc->colorspace = AVCOL_SPC_BT709;
    vc->color_range = AVCOL_RANGE_MPEG;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) vc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    av_opt_set(vc->priv_data, "preset", "veryfast", 0);
    av_opt_set_int(vc->priv_data, "a53cc", 1, 0);
    if ((r = avcodec_open2(vc, venc, nullptr)) < 0) return fail("cannot open libx264", r);
    AVStream* vs = avformat_new_stream(oc, nullptr);
    avcodec_parameters_from_context(vs->codecpar, vc);
    vs->time_base = vc->time_base;
    vs->avg_frame_rate = fps;

    // ---- audio encoder (AAC 48 kHz stereo, 1 kHz tone)
    AVCodecContext* ac = nullptr;
    AVStream* as = nullptr;
    if (withAudio) {
        const AVCodec* aenc = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (aenc) {
            ac = avcodec_alloc_context3(aenc);
            ac->sample_rate = 48000;
            ac->sample_fmt = AV_SAMPLE_FMT_FLTP;
            av_channel_layout_default(&ac->ch_layout, 2);
            ac->bit_rate = 128000;
            ac->time_base = AVRational{1, 48000};
            if (oc->oformat->flags & AVFMT_GLOBALHEADER) ac->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            if (avcodec_open2(ac, aenc, nullptr) < 0) {
                avcodec_free_context(&ac);
            } else {
                as = avformat_new_stream(oc, nullptr);
                avcodec_parameters_from_context(as->codecpar, ac);
                as->time_base = ac->time_base;
            }
        }
    }

    if (!(oc->oformat->flags & AVFMT_NOFILE) && (r = avio_open(&oc->pb, out, AVIO_FLAG_WRITE)) < 0) return fail("cannot open output file", r);
    if ((r = avformat_write_header(oc, nullptr)) < 0) return fail("cannot write header", r);

    AVPacket* pkt = av_packet_alloc();
    auto drain = [&](AVCodecContext* c, AVStream* s) {
        while (avcodec_receive_packet(c, pkt) == 0) {
            av_packet_rescale_ts(pkt, c->time_base, s->time_base);
            pkt->stream_index = s->index;
            av_interleaved_write_frame(oc, pkt);
        }
    };

    // caption byte-pair schedule
    std::deque<Pair> cc;
    const int cycle = (int)std::lround(4.0 * av_q2d(fps));

    AVFrame* vf = av_frame_alloc();
    vf->format = AV_PIX_FMT_YUV420P;
    vf->width = W;
    vf->height = H;
    av_frame_get_buffer(vf, 0);
    AVFrame* af = nullptr;
    int64_t audioPts = 0;
    if (ac) {
        af = av_frame_alloc();
        af->format = AV_SAMPLE_FMT_FLTP;
        af->sample_rate = 48000;
        av_channel_layout_copy(&af->ch_layout, &ac->ch_layout);
        af->nb_samples = ac->frame_size > 0 ? ac->frame_size : 1024;
        av_frame_get_buffer(af, 0);
    }

    for (int n = 0; n < nFrames; ++n) {
        const int inCycle = n % cycle;
        if (inCycle == 0) popOn(cc, "LIVEU TEST CAPTION", PAC_ROW15);
        if (inCycle == (int)std::lround(2.0 * av_q2d(fps))) popOn(cc, "SECOND CAPTION 2", PAC_ROW14);
        if (inCycle == (int)std::lround(3.5 * av_q2d(fps))) addControl(cc, EDM);

        av_frame_make_writable(vf);
        // gradient + moving bar
        for (int y = 0; y < H; ++y) {
            uint8_t* row = vf->data[0] + y * vf->linesize[0];
            for (int x = 0; x < W; ++x) row[x] = (uint8_t)(16 + (x * 219) / W);
            const int bar = (n * 8) % W;
            for (int x = bar; x < std::min(W, bar + 40); ++x) row[x] = 235;
        }
        for (int y = 0; y < H / 2; ++y) {
            uint8_t* u = vf->data[1] + y * vf->linesize[1];
            uint8_t* v = vf->data[2] + y * vf->linesize[2];
            for (int x = 0; x < W / 2; ++x) {
                u[x] = (uint8_t)(64 + (y * 128) / (H / 2));
                v[x] = (uint8_t)(192 - (x * 128) / (W / 2));
            }
        }
        vf->pts = n;

        // cc_data for this frame: one field-1 triplet (CC1) + one field-2 padding triplet
        uint8_t ccData[6];
        Pair p{0x80, 0x80};
        bool real = false;
        if (!cc.empty()) {
            p = cc.front();
            cc.pop_front();
            real = true;
        }
        ccData[0] = 0xFC; // marker bits 11111, cc_valid=1, cc_type=0 (NTSC field 1)
        ccData[1] = real ? oddParity(p.first) : 0x80;
        ccData[2] = real ? oddParity(p.second) : 0x80;
        ccData[3] = 0xFD; // field 2, padding
        ccData[4] = 0x80;
        ccData[5] = 0x80;
        av_frame_remove_side_data(vf, AV_FRAME_DATA_A53_CC);
        AVFrameSideData* sd = av_frame_new_side_data(vf, AV_FRAME_DATA_A53_CC, sizeof(ccData));
        if (sd) std::memcpy(sd->data, ccData, sizeof(ccData));

        if ((r = avcodec_send_frame(vc, vf)) < 0) return fail("video encode failed", r);
        drain(vc, vs);

        // audio up to the current video time
        if (ac) {
            const double vt = (n + 1) / av_q2d(fps);
            while (audioPts < vt * 48000) {
                av_frame_make_writable(af);
                for (int ch = 0; ch < 2; ++ch) {
                    float* s = reinterpret_cast<float*>(af->data[ch]);
                    for (int i = 0; i < af->nb_samples; ++i) s[i] = 0.25f * (float)std::sin(2 * M_PI * 1000.0 * (audioPts + i) / 48000.0);
                }
                af->pts = audioPts;
                audioPts += af->nb_samples;
                if (avcodec_send_frame(ac, af) >= 0) drain(ac, as);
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
    std::printf("gen_cc: wrote %s (%d frames)\n", out, nFrames);
    return 0;
}
