#pragma once
// Platform hwaccel selection (the only platform-specific code in lpcore). Private.
#include <string>
#include <vector>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
}

struct AVCodec;
struct AVCodecContext;

namespace lp::detail {

// Ordered by preference for this platform: videotoolbox (macOS), vaapi/cuda (Linux),
// d3d11va/cuda/dxva2 (Windows).
std::vector<AVHWDeviceType> preferredHwDeviceTypes();

struct HwSetup {
    AVBufferRef* device = nullptr;
    AVPixelFormat hwPixFmt = AV_PIX_FMT_NONE;
    std::string name = "none";
};

// Tries the preferred device types the codec supports. On success, attaches the device to ctx,
// installs a get_format callback (falls back to software formats automatically) and returns true.
// ctx->opaque is used to hold the selected hw pixel format, so don't use opaque for anything else.
bool setupHwDecoder(const AVCodec* codec, AVCodecContext* ctx, HwSetup& out);
void releaseHw(HwSetup& hw);

} // namespace lp::detail
