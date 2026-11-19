#include "Scopes.h"
#include "dsp_scope_geom.h"

#include <algorithm>
#include <cmath>

namespace lp {
namespace {

using namespace dsp;

constexpr uint32_t kOpaqueBlack = 0xFF000000u;

bool validImage(const YuvImage& img) {
    if (img.width <= 0 || img.height <= 0) return false;
    const size_t n = size_t(img.width) * size_t(img.height);
    return img.y.size() >= n && img.u.size() >= n && img.v.size() >= n;
}

struct Rgb { float r, g, b; };

void blendPixel(ScopeImage& im, int x, int y, Rgb c, float a) {
    if (x < 0 || y < 0 || x >= im.width || y >= im.height) return;
    uint32_t& p = im.argb[size_t(y) * im.width + x];
    auto mix = [&](int shift, float s) {
        float d = float((p >> shift) & 0xFF);
        return uint32_t(std::clamp(d + (s * 255.f - d) * a, 0.f, 255.f) + 0.5f);
    };
    p = 0xFF000000u | (mix(16, c.r) << 16) | (mix(8, c.g) << 8) | mix(0, c.b);
}

void addPixel(ScopeImage& im, size_t idx, Rgb c, float k) {
    uint32_t& p = im.argb[idx];
    auto add = [&](int shift, float s) {
        float d = float((p >> shift) & 0xFF) + s * k * 255.f;
        return uint32_t(std::min(d, 255.f) + 0.5f);
    };
    p = 0xFF000000u | (add(16, c.r) << 16) | (add(8, c.g) << 8) | add(0, c.b);
}

void hline(ScopeImage& im, int y, int x0, int x1, Rgb c, float a) {
    for (int x = x0; x < x1; ++x) blendPixel(im, x, y, c, a);
}
void line(ScopeImage& im, double x0, double y0, double x1, double y1, Rgb c, float a) {
    const int n = std::max(1, int(std::ceil(std::max(std::abs(x1 - x0), std::abs(y1 - y0)))));
    for (int i = 0; i <= n; ++i) {
        double t = double(i) / n;
        blendPixel(im, int(std::lround(x0 + (x1 - x0) * t)), int(std::lround(y0 + (y1 - y0) * t)), c, a);
    }
}
void box(ScopeImage& im, int cx, int cy, int h, Rgb c, float a) {
    line(im, cx - h, cy - h, cx + h, cy - h, c, a);
    line(im, cx - h, cy + h, cx + h, cy + h, c, a);
    line(im, cx - h, cy - h, cx - h, cy + h, c, a);
    line(im, cx + h, cy - h, cx + h, cy + h, c, a);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Waveform
//   Output is opaque ARGB32 on a black background. Row 0 = top = highest level (code 255),
//   row height-1 = code 0. Graticule (white, semi-transparent) at 0/25/50/75/100 % of the nominal
//   range (limited: code 16..235, full: 0..255), plus faint lines at code 0 and 255 for limited
//   range (sub-black / super-white). The signal is additive phosphor; intensity = sqrt(hits).
//   Luma: green phosphor. RgbParade: R,G,B sections tinted red/green/blue (levels are 8-bit RGB
//   codes 0..255). YuvParade: Y (white), Cb (blue-ish), Cr (red-ish), raw 8-bit codes.
// ---------------------------------------------------------------------------------------------
ScopeImage computeWaveform(const YuvImage& img, WaveformMode mode, int outWidth, int outHeight) {
    ScopeImage out;
    if (!validImage(img) || outWidth <= 0 || outHeight <= 0) return out;
    const int W = outWidth, H = outHeight;
    out.width = W; out.height = H;
    out.argb.assign(size_t(W) * H, kOpaqueBlack);

    const int nsec = mode == WaveformMode::Luma ? 1 : 3;
    auto rowOfCode = [&](double code) { return int(std::lround((H - 1) - code * (H - 1) / 255.0)); };

    // Graticule
    {
        const bool nominalFull = img.fullRange || mode == WaveformMode::RgbParade;  // RGB codes are always 0..255
        const double lo = nominalFull ? 0.0 : 16.0, hi = nominalFull ? 255.0 : 235.0;
        for (int i = 0; i <= 4; ++i) {
            double code = lo + (hi - lo) * i / 4.0;
            hline(out, rowOfCode(code), 0, W, {1, 1, 1}, (i == 0 || i == 4) ? 0.40f : 0.28f);
        }
        if (!nominalFull) {
            hline(out, rowOfCode(0), 0, W, {1, 1, 1}, 0.10f);
            hline(out, rowOfCode(255), 0, W, {1, 1, 1}, 0.10f);
        }
        for (int s = 1; s < nsec; ++s)
            for (int y = 0; y < H; ++y) blendPixel(out, s * W / nsec, y, {1, 1, 1}, 0.2f);
    }

    static const Rgb tintLuma[1] = {{0.35f, 1.0f, 0.45f}};
    static const Rgb tintRgb[3] = {{1.0f, 0.25f, 0.25f}, {0.25f, 1.0f, 0.3f}, {0.35f, 0.5f, 1.0f}};
    static const Rgb tintYuv[3] = {{0.9f, 0.9f, 0.9f}, {0.4f, 0.6f, 1.0f}, {1.0f, 0.4f, 0.4f}};

    const size_t npix = size_t(img.width) * img.height;
    // Per-pixel channel codes for the parade modes.
    std::vector<uint8_t> chan[3];
    const uint8_t* planes[3] = {img.y.data(), img.u.data(), img.v.data()};
    if (mode == WaveformMode::RgbParade) {
        const MatrixCoeffs mc = matrixCoeffs(img.matrix);
        for (auto& c : chan) c.resize(npix);
        for (size_t i = 0; i < npix; ++i) {
            double yn, cb, cr, r, g, b;
            codesToNorm(img.y[i], img.u[i], img.v[i], img.fullRange, yn, cb, cr);
            normToRgb(yn, cb, cr, mc, r, g, b);
            chan[0][i] = clamp8(r * 255.0);
            chan[1][i] = clamp8(g * 255.0);
            chan[2][i] = clamp8(b * 255.0);
        }
        for (int c = 0; c < 3; ++c) planes[c] = chan[c].data();
    }

    std::vector<uint32_t> cnt(H);
    std::vector<int> rowMap(256);
    for (int c = 0; c < 256; ++c) rowMap[c] = rowOfCode(c);
    for (int s = 0; s < nsec; ++s) {
        const int x0 = s * W / nsec, x1 = (s + 1) * W / nsec, sw = x1 - x0;
        const uint8_t* pl = planes[s];
        const Rgb tint = mode == WaveformMode::Luma ? tintLuma[0]
                       : mode == WaveformMode::RgbParade ? tintRgb[s] : tintYuv[s];
        for (int ox = 0; ox < sw; ++ox) {
            // Source image columns feeding this output column (at least one, so up-scaling has no gaps).
            const int xs0 = int(int64_t(ox) * img.width / sw);
            const int xs1 = std::min(img.width, std::max(xs0 + 1, int(int64_t(ox + 1) * img.width / sw)));
            std::fill(cnt.begin(), cnt.end(), 0u);
            for (int y = 0; y < img.height; ++y) {
                const uint8_t* row = pl + size_t(y) * img.width;
                for (int x = xs0; x < xs1; ++x) ++cnt[rowMap[row[x]]];
            }
            // Brightness = sqrt(hits / (8% of the column's samples)), floor 0.15 for any hit.
            const float inv = float(1.0 / std::max(1.0, 0.08 * double(xs1 - xs0) * img.height));
            for (int y = 0; y < H; ++y) {
                if (!cnt[y]) continue;
                float b = std::max(0.15f, std::min(1.f, std::sqrt(float(cnt[y]) * inv)));
                addPixel(out, size_t(y) * W + x0 + ox, tint, b);
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Vectorscope: see dsp_scope_geom.h vectorscopePos() for geometry. Hits are phosphor green-white
// (alpha-additive, sqrt scaling relative to N/2000). Graticule: outer circle (radius 0.53 units),
// crosshair, 75% target boxes (bright) and 100% target boxes (dim) for R, Mg, B, Cy, G, Yl in the
// image's matrix, and the skin-tone (I) line at 123 degrees counter-clockwise from +Cb.
// ---------------------------------------------------------------------------------------------
ScopeImage computeVectorscope(const YuvImage& img, int size) {
    ScopeImage out;
    if (!validImage(img) || size <= 0) return out;
    out.width = out.height = size;
    out.argb.assign(size_t(size) * size, kOpaqueBlack);

    const MatrixCoeffs mc = matrixCoeffs(img.matrix);
    const double ctr = (size - 1) / 2.0, scale = 0.92 * (size - 1);

    // Graticule
    const double rad = 0.53 * scale;
    const int steps = std::max(64, int(rad * 6.3));
    for (int i = 0; i < steps; ++i) {
        double a = 6.283185307179586 * i / steps;
        blendPixel(out, int(std::lround(ctr + rad * std::cos(a))), int(std::lround(ctr - rad * std::sin(a))), {1, 1, 1}, 0.30f);
    }
    line(out, 0, ctr, size - 1, ctr, {1, 1, 1}, 0.18f);
    line(out, ctr, 0, ctr, size - 1, {1, 1, 1}, 0.18f);
    {
        const double a = 123.0 * 3.14159265358979323846 / 180.0;
        line(out, ctr, ctr, ctr + rad * std::cos(a), ctr - rad * std::sin(a), {1.0f, 0.65f, 0.3f}, 0.55f);
    }
    static const double cols[6][3] = {{1, 0, 0}, {1, 0, 1}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {1, 1, 0}};
    static const Rgb colTint[6] = {{1, .3f, .3f}, {1, .3f, 1}, {.4f, .5f, 1}, {.3f, 1, 1}, {.3f, 1, .3f}, {1, 1, .3f}};
    const int bh = vectorscopeBoxHalf(size);
    for (int i = 0; i < 6; ++i) {
        for (double amp : {1.0, 0.75}) {
            double yn, cb, cr, x, y;
            rgbToNorm(cols[i][0] * amp, cols[i][1] * amp, cols[i][2] * amp, mc, yn, cb, cr);
            vectorscopePos(cb, cr, size, x, y);
            box(out, int(std::lround(x)), int(std::lround(y)), amp == 1.0 ? std::max(2, bh - 2) : bh,
                colTint[i], amp == 1.0 ? 0.30f : 0.55f);
        }
    }

    // Hits
    std::vector<uint32_t> cnt(size_t(size) * size, 0);
    const size_t npix = size_t(img.width) * img.height;
    // Precompute position LUTs for the 256 U and V codes.
    std::vector<int> px(256), py(256);
    for (int c = 0; c < 256; ++c) {
        double yn, cb, cr, x, y;
        codesToNorm(128, c, 128, img.fullRange, yn, cb, cr);
        vectorscopePos(cb, 0, size, x, y);
        px[c] = int(std::lround(x));
        codesToNorm(128, 128, c, img.fullRange, yn, cb, cr);
        vectorscopePos(0, cr, size, x, y);
        py[c] = int(std::lround(y));
    }
    for (size_t i = 0; i < npix; ++i) {
        int x = px[img.u[i]], y = py[img.v[i]];
        if (x >= 0 && y >= 0 && x < size && y < size) ++cnt[size_t(y) * size + x];
    }
    const float inv = float(1.0 / std::max(1.0, double(npix) / 2000.0));
    for (size_t i = 0; i < cnt.size(); ++i) {
        if (!cnt[i]) continue;
        float b = std::max(0.2f, std::min(1.f, std::sqrt(float(cnt[i]) * inv)));
        addPixel(out, i, {0.55f, 1.0f, 0.75f}, b);
    }
    return out;
}

Histogram computeHistogram(const YuvImage& img) {
    Histogram h;
    if (!validImage(img)) return h;
    const MatrixCoeffs mc = matrixCoeffs(img.matrix);
    const size_t n = size_t(img.width) * img.height;
    for (size_t i = 0; i < n; ++i) {
        ++h.y[img.y[i]];
        double yn, cb, cr, r, g, b;
        codesToNorm(img.y[i], img.u[i], img.v[i], img.fullRange, yn, cb, cr);
        normToRgb(yn, cb, cr, mc, r, g, b);
        ++h.r[clamp8(r * 255.0)];
        ++h.g[clamp8(g * 255.0)];
        ++h.b[clamp8(b * 255.0)];
    }
    return h;
}

// ---------------------------------------------------------------------------------------------
// False color. Level = luma IRE: limited (Y-16)/219*100, full Y/255*100. Zones (opaque ARGB):
//   IRE <   0          purple  (0x8000C0)  sub-black / crushed
//   0   <= IRE <   2   blue    (0x0030FF)  near black clip
//   2   <= IRE <  10   teal    (0x00A0A0)  deep shadows
//   10  <= IRE <  42   gray    (luma passthrough)
//   42  <= IRE <= 52   green   (0x20C040)  skin-tone / mid exposure target
//   52  <  IRE <  90   gray    (luma passthrough)
//   90  <= IRE <= 100  orange  (0xFF8000)  highlights nearing clip
//   IRE > 100          red     (0xFF0000)  clipped / super-white
// ---------------------------------------------------------------------------------------------
ScopeImage computeFalseColor(const YuvImage& img) {
    ScopeImage out;
    if (!validImage(img)) return out;
    out.width = img.width; out.height = img.height;
    const size_t n = size_t(img.width) * img.height;
    out.argb.resize(n);
    // LUT over the 256 luma codes.
    uint32_t lut[256];
    for (int c = 0; c < 256; ++c) {
        const double ire = img.fullRange ? c / 255.0 * 100.0 : (c - 16) / 219.0 * 100.0;
        const double gray = img.fullRange ? c : std::clamp((c - 16) * 255.0 / 219.0, 0.0, 255.0);
        const uint32_t gv = clamp8(gray);
        const uint32_t g32 = 0xFF000000u | (gv << 16) | (gv << 8) | gv;
        uint32_t col;
        if (ire < 0) col = 0xFF8000C0u;
        else if (ire < 2) col = 0xFF0030FFu;
        else if (ire < 10) col = 0xFF00A0A0u;
        else if (ire < 42) col = g32;
        else if (ire <= 52) col = 0xFF20C040u;
        else if (ire < 90) col = g32;
        else if (ire <= 100) col = 0xFFFF8000u;
        else col = 0xFFFF0000u;
        lut[c] = col;
    }
    for (size_t i = 0; i < n; ++i) out.argb[i] = lut[img.y[i]];
    return out;
}

} // namespace lp
