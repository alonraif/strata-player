#pragma once
// bwdif deinterlacer on libavfilter (buffer -> bwdif(send_frame) -> buffersink). Private to lpcore.
#include "FFUtil.h"

struct AVFilterGraph;
struct AVFilterContext;

namespace lp::detail {

class Deinterlacer {
public:
    Deinterlacer() = default;
    ~Deinterlacer();
    Deinterlacer(const Deinterlacer&) = delete;
    Deinterlacer& operator=(const Deinterlacer&) = delete;
    // onlyInterlaced: bwdif deint=interlaced (progressive frames pass through, still 1-frame delay).
    // Rebuilds the graph when size / format changes. Returns false on error.
    bool push(const AVFrame* f, AVRational tb, bool onlyInterlaced);
    bool pull(AVFrame* out);   // true if a frame was produced (caller unrefs)
    void flush();              // end of stream: the last frame becomes available via pull()
    void reset();
    bool active() const { return graph_ != nullptr; }
    const std::string& error() const { return error_; }

private:
    bool build(const AVFrame* f, AVRational tb, bool onlyInterlaced);
    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* src_ = nullptr;
    AVFilterContext* sink_ = nullptr;
    int w_ = 0, h_ = 0, fmt_ = -1;
    bool onlyInterlaced_ = true;
    std::string error_;
};

} // namespace lp::detail
