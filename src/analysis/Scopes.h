#pragma once
// Video scope computation on a downscaled 8-bit YUV 4:4:4 image. Pure C++ (CPU), designed to run
// at ~10-15 Hz on <= 640x360 input on a worker thread. Output images are ARGB32 (0xAARRGGBB),
// premultiplied-free, ready to wrap in a QImage(Format_ARGB32).
#include <array>
#include <cstdint>
#include <vector>

namespace lp {

struct YuvImage {
    int width = 0, height = 0;
    std::vector<uint8_t> y, u, v;  // planar 4:4:4, 8-bit, size width*height each
    bool fullRange = false;        // false = limited (16-235)
    int matrix = 709;              // 601, 709 or 2020 (for RGB conversion in parade / false color)
};

struct ScopeImage {
    int width = 0, height = 0;
    std::vector<uint32_t> argb;
};

enum class WaveformMode { Luma, RgbParade, YuvParade };

// Waveform: x = image column (resampled to outWidth), y = level. Height 256 maps code 0..255 with
// graticule lines at 0/25/50/75/100 IRE (limited range: 16 -> 0%, 235 -> 100%).
ScopeImage computeWaveform(const YuvImage& img, WaveformMode mode, int outWidth = 512, int outHeight = 256);

// Vectorscope: Cb on x, Cr on y, size x size, with graticule circle and 75% color targets.
ScopeImage computeVectorscope(const YuvImage& img, int size = 256);

struct Histogram {
    std::array<uint32_t, 256> y{}, r{}, g{}, b{};
};
Histogram computeHistogram(const YuvImage& img);

// False color overlay at the input resolution (exposure zones by IRE).
ScopeImage computeFalseColor(const YuvImage& img);

} // namespace lp
