#include "HwAccel.h"
#include <cstdint>
#include "FFUtil.h"

namespace lp::detail {

std::vector<AVHWDeviceType> preferredHwDeviceTypes() {
#if defined(__APPLE__)
    return {AV_HWDEVICE_TYPE_VIDEOTOOLBOX};
#elif defined(_WIN32)
    return {AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_DXVA2};
#else
    return {AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA};
#endif
}

static AVPixelFormat getHwFormat(AVCodecContext* ctx, const AVPixelFormat* fmts) {
    const auto want = (AVPixelFormat)(intptr_t)ctx->opaque;
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == want) return *p;
    // hw format not offered (or hwaccel init failed): pick the first software format
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return fmts[0];
}

bool setupHwDecoder(const AVCodec* codec, AVCodecContext* ctx, HwSetup& out) {
    for (AVHWDeviceType type : preferredHwDeviceTypes()) {
        AVPixelFormat pf = AV_PIX_FMT_NONE;
        for (int i = 0;; ++i) {
            const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
            if (!cfg) break;
            if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == type) {
                pf = cfg->pix_fmt;
                break;
            }
        }
        if (pf == AV_PIX_FMT_NONE) continue;
        AVBufferRef* dev = nullptr;
        if (av_hwdevice_ctx_create(&dev, type, nullptr, nullptr, 0) < 0) continue;
        out.device = dev;
        out.hwPixFmt = pf;
        const char* n = av_hwdevice_get_type_name(type);
        out.name = n ? n : "hw";
        ctx->hw_device_ctx = av_buffer_ref(dev);
        ctx->opaque = (void*)(intptr_t)pf;
        ctx->get_format = getHwFormat;
        return true;
    }
    return false;
}

void releaseHw(HwSetup& hw) {
    av_buffer_unref(&hw.device);
    hw.hwPixFmt = AV_PIX_FMT_NONE;
    hw.name = "none";
}

} // namespace lp::detail
