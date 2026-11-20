#include "Deinterlacer.h"
extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}
#include <cstdio>

namespace lp::detail {

Deinterlacer::~Deinterlacer() { reset(); }

void Deinterlacer::reset() {
    avfilter_graph_free(&graph_);
    src_ = sink_ = nullptr;
    w_ = h_ = 0;
    fmt_ = -1;
}

bool Deinterlacer::build(const AVFrame* f, AVRational tb, bool onlyInterlaced) {
    reset();
    graph_ = avfilter_graph_alloc();
    if (!graph_) return false;
    graph_->nb_threads = 2;
    char args[256];
    const AVRational sar = f->sample_aspect_ratio.num > 0 ? f->sample_aspect_ratio : AVRational{1, 1};
    snprintf(args, sizeof(args), "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d", f->width, f->height, f->format,
             tb.num > 0 ? tb.num : 1, tb.den > 0 ? tb.den : 90000, sar.num, sar.den);
    int r = avfilter_graph_create_filter(&src_, avfilter_get_by_name("buffer"), "in", args, nullptr, graph_);
    if (r >= 0) r = avfilter_graph_create_filter(&sink_, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, graph_);
    AVFilterContext* bw = nullptr;
    if (r >= 0) {
        const char* opts = onlyInterlaced ? "mode=send_frame:parity=auto:deint=interlaced" : "mode=send_frame:parity=auto:deint=all";
        const AVFilter* bwdif = avfilter_get_by_name("bwdif");
        if (!bwdif) bwdif = avfilter_get_by_name("yadif");
        if (!bwdif) r = AVERROR_FILTER_NOT_FOUND;
        else r = avfilter_graph_create_filter(&bw, bwdif, "deint", opts, nullptr, graph_);
    }
    // bwdif needs planar YUV; the graph auto-inserts a converter for NV12/P010 (hw transfers)
    if (r >= 0) r = avfilter_link(src_, 0, bw, 0);
    if (r >= 0) r = avfilter_link(bw, 0, sink_, 0);
    if (r >= 0) r = avfilter_graph_config(graph_, nullptr);
    if (r < 0) {
        error_ = "deinterlacer init failed: " + avErr(r);
        reset();
        return false;
    }
    w_ = f->width;
    h_ = f->height;
    fmt_ = f->format;
    onlyInterlaced_ = onlyInterlaced;
    return true;
}

bool Deinterlacer::push(const AVFrame* f, AVRational tb, bool onlyInterlaced) {
    if (!graph_ || f->width != w_ || f->height != h_ || f->format != fmt_ || onlyInterlaced != onlyInterlaced_)
        if (!build(f, tb, onlyInterlaced)) return false;
    AVFrame* ref = av_frame_clone(f);
    if (!ref) return false;
    ref->pts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    const int r = av_buffersrc_add_frame_flags(src_, ref, AV_BUFFERSRC_FLAG_KEEP_REF);
    av_frame_free(&ref);
    if (r < 0) {
        error_ = "deinterlacer: " + avErr(r);
        return false;
    }
    return true;
}

bool Deinterlacer::pull(AVFrame* out) {
    if (!graph_) return false;
    return av_buffersink_get_frame(sink_, out) >= 0;
}

void Deinterlacer::flush() {
    if (graph_) {
        const int r = av_buffersrc_add_frame(src_, nullptr);
        (void)r;
    }
}

} // namespace lp::detail
