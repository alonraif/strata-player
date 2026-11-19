#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

#include "Scopes.h"
#include "dsp_scope_geom.h"

using namespace lp;

namespace {

YuvImage makeFlat(int w, int h, int y, int u = 128, int v = 128, bool full = false, int matrix = 709) {
    YuvImage im;
    im.width = w; im.height = h; im.fullRange = full; im.matrix = matrix;
    im.y.assign(size_t(w) * h, uint8_t(y));
    im.u.assign(size_t(w) * h, uint8_t(u));
    im.v.assign(size_t(w) * h, uint8_t(v));
    return im;
}

void setPixelRgb(YuvImage& im, size_t i, double r, double g, double b) {
    auto mc = dsp::matrixCoeffs(im.matrix);
    double yn, cb, cr;
    dsp::rgbToNorm(r, g, b, mc, yn, cb, cr);
    if (im.fullRange) {
        im.y[i] = dsp::clamp8(yn * 255); im.u[i] = dsp::clamp8(128 + cb * 255); im.v[i] = dsp::clamp8(128 + cr * 255);
    } else {
        im.y[i] = dsp::clamp8(16 + yn * 219); im.u[i] = dsp::clamp8(128 + cb * 224); im.v[i] = dsp::clamp8(128 + cr * 224);
    }
}

// 8 vertical bars: white, yellow, cyan, green, magenta, red, blue, black at given amplitude.
YuvImage makeBars(int w, int h, double amp, int matrix = 709) {
    YuvImage im = makeFlat(w, h, 16, 128, 128, false, matrix);
    static const double c[8][3] = {{1,1,1},{1,1,0},{0,1,1},{0,1,0},{1,0,1},{1,0,0},{0,0,1},{0,0,0}};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int bar = x * 8 / w;
            setPixelRgb(im, size_t(y) * w + x, c[bar][0] * amp, c[bar][1] * amp, c[bar][2] * amp);
        }
    return im;
}

int g(uint32_t p) { return (p >> 8) & 0xFF; }
int mx(uint32_t p) { return std::max({int((p >> 16) & 0xFF), int((p >> 8) & 0xFF), int(p & 0xFF)}); }

// Count "phosphor" pixels (brightest channel >= 200; graticule never exceeds ~110) in a row.
int brightInRow(const ScopeImage& s, int row, int x0 = 0, int x1 = -1) {
    if (x1 < 0) x1 = s.width;
    int n = 0;
    for (int x = x0; x < x1; ++x) n += mx(s.argb[size_t(row) * s.width + x]) >= 200;
    return n;
}

} // namespace

TEST(Scopes, EmptyAndInvalidInputsAreSafe) {
    YuvImage empty;
    EXPECT_EQ(computeWaveform(empty, WaveformMode::Luma).argb.size(), 0u);
    EXPECT_EQ(computeWaveform(empty, WaveformMode::RgbParade).width, 0);
    EXPECT_EQ(computeVectorscope(empty).argb.size(), 0u);
    EXPECT_EQ(computeFalseColor(empty).argb.size(), 0u);
    auto h = computeHistogram(empty);
    EXPECT_EQ(h.y[0], 0u);
    YuvImage bad = makeFlat(4, 4, 100);
    bad.u.clear();  // inconsistent planes
    EXPECT_EQ(computeVectorscope(bad).argb.size(), 0u);
    EXPECT_EQ(computeWaveform(makeFlat(4, 4, 100), WaveformMode::Luma, 0, 0).argb.size(), 0u);
    // tiny image / tiny output
    auto w = computeWaveform(makeFlat(1, 1, 100), WaveformMode::YuvParade, 3, 2);
    EXPECT_EQ(w.argb.size(), 6u);
    auto v = computeVectorscope(makeFlat(1, 1, 100), 1);
    EXPECT_EQ(v.argb.size(), 1u);
}

TEST(Scopes, SizesAreAsRequested) {
    auto im = makeFlat(64, 36, 100);
    auto w = computeWaveform(im, WaveformMode::Luma, 300, 200);
    EXPECT_EQ(w.width, 300); EXPECT_EQ(w.height, 200); EXPECT_EQ(w.argb.size(), 60000u);
    auto v = computeVectorscope(im, 200);
    EXPECT_EQ(v.width, 200); EXPECT_EQ(v.height, 200);
    auto f = computeFalseColor(im);
    EXPECT_EQ(f.width, 64); EXPECT_EQ(f.height, 36);
    EXPECT_EQ(w.argb[0] >> 24, 0xFFu);
}

TEST(Scopes, FlatGrayLimitedWaveformEnergyOnlyAtItsRow) {
    // 50% limited = code ~126 -> row 255-126 = 129 on a 256-high waveform.
    auto im = makeFlat(160, 90, 126);
    auto w = computeWaveform(im, WaveformMode::Luma, 512, 256);
    EXPECT_EQ(brightInRow(w, 129), 512);
    int other = 0;
    for (int y = 0; y < 256; ++y) if (y != 129) other += brightInRow(w, y);
    EXPECT_EQ(other, 0);
    // Graticule present (dim, non-black) at the 100% row (code 235 -> row 20) but not bright
    uint32_t p = w.argb[size_t(20) * 512 + 100];
    EXPECT_GT(g(p), 40); EXPECT_LT(g(p), 200);
    // 0% row (code 16 -> row 239)
    EXPECT_GT(g(w.argb[size_t(239) * 512 + 100]), 40);
}

TEST(Scopes, FullRangeVsLimitedGraticule) {
    auto lim = computeWaveform(makeFlat(32, 32, 126), WaveformMode::Luma, 64, 256);
    auto full = computeWaveform(makeFlat(32, 32, 128, 128, 128, true), WaveformMode::Luma, 64, 256);
    // full range: 0% at row 255, 100% at row 0; 50% at row ~128
    EXPECT_GT(g(full.argb[size_t(255) * 64 + 5]), 40);
    EXPECT_GT(g(full.argb[size_t(0) * 64 + 5]), 40);
    EXPECT_EQ(g(full.argb[size_t(239) * 64 + 5]), 0);   // no limited-range 0% line
    EXPECT_GT(g(lim.argb[size_t(239) * 64 + 5]), 40);
    EXPECT_EQ(brightInRow(full, 127), 64);
}

TEST(Scopes, ParadeSections) {
    // Pure red 100% (limited, 709): R=255, G=0, B=0.
    YuvImage im = makeFlat(60, 30, 16);
    for (size_t i = 0; i < im.y.size(); ++i) setPixelRgb(im, i, 1, 0, 0);
    auto w = computeWaveform(im, WaveformMode::RgbParade, 300, 256);
    auto sec = [&](int s, int row) { return brightInRow(w, row, s * 100 + 2, s * 100 + 98); };
    EXPECT_EQ(sec(0, 0), 96);    // R at 255 -> top row
    EXPECT_EQ(sec(1, 255) + sec(1, 254), 96);  // G at ~0 -> bottom
    EXPECT_EQ(sec(2, 255) + sec(2, 254), 96);  // B at ~0 -> bottom
    EXPECT_EQ(sec(1, 0), 0);
    // red section tinted red, not green
    uint32_t p = w.argb[size_t(0) * 300 + 50];
    EXPECT_GT((p >> 16) & 0xFF, 200u);
    EXPECT_LT(g(p), 200);

    // YUV parade: Y=126 flat, chroma neutral
    auto yp = computeWaveform(makeFlat(60, 30, 126), WaveformMode::YuvParade, 300, 256);
    EXPECT_GT(brightInRow(yp, 255 - 126, 2, 98), 90);     // Y section
    EXPECT_GT(brightInRow(yp, 255 - 128, 102, 198), 90);  // Cb section
    EXPECT_GT(brightInRow(yp, 255 - 128, 202, 298), 90);  // Cr section
}

TEST(Scopes, HistogramOfGradient) {
    YuvImage im = makeFlat(256, 4, 0);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 256; ++x) im.y[size_t(y) * 256 + x] = uint8_t(x);
    auto h = computeHistogram(im);
    for (int i = 0; i < 256; ++i) EXPECT_EQ(h.y[i], 4u) << i;
    uint32_t sum = 0;
    for (auto v : h.r) sum += v;
    EXPECT_EQ(sum, 1024u);
    // full-range neutral gradient: R==G==B==Y
    YuvImage fr = im; fr.fullRange = true;
    auto hf = computeHistogram(fr);
    for (int i = 0; i < 256; ++i) { EXPECT_EQ(hf.r[i], 4u); EXPECT_EQ(hf.g[i], 4u); EXPECT_EQ(hf.b[i], 4u); }
    // limited: Y=16 -> RGB 0 (and below clamps to 0), Y=235 -> 255
    auto hl = computeHistogram(makeFlat(2, 2, 235));
    EXPECT_EQ(hl.r[255], 4u); EXPECT_EQ(hl.b[255], 4u);
    auto hb = computeHistogram(makeFlat(2, 2, 16));
    EXPECT_EQ(hb.g[0], 4u);
}

TEST(Scopes, VectorscopeBars75LandInTargetBoxes) {
    for (int matrix : {601, 709, 2020}) {
        auto im = makeBars(640, 360, 0.75, matrix);
        const int S = 256;
        auto vs = computeVectorscope(im, S);
        ASSERT_EQ(vs.width, S);
        const auto mc = dsp::matrixCoeffs(matrix);
        const int bh = dsp::vectorscopeBoxHalf(S);
        struct Pt { double x, y; };
        std::vector<Pt> centers;
        static const double c[6][3] = {{1,0,0},{1,0,1},{0,0,1},{0,1,1},{0,1,0},{1,1,0}};
        for (auto& col : c) {
            double yn, cb, cr, x, y;
            dsp::rgbToNorm(col[0] * .75, col[1] * .75, col[2] * .75, mc, yn, cb, cr);
            dsp::vectorscopePos(cb, cr, S, x, y);
            centers.push_back({x, y});
            // a phosphor pixel at the expected position (+-1 px for 8-bit quantisation)
            bool hit = false;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    hit |= g(vs.argb[size_t(int(std::lround(y)) + dy) * S + int(std::lround(x)) + dx]) >= 200;
            EXPECT_TRUE(hit) << "matrix " << matrix << " colour " << col[0] << col[1] << col[2];
        }
        // every phosphor pixel is inside a 75% box or at the centre (white/black bars)
        const double ctr = (S - 1) / 2.0;
        int bright = 0;
        for (int y = 0; y < S; ++y)
            for (int x = 0; x < S; ++x) {
                if (mx(vs.argb[size_t(y) * S + x]) < 200) continue;
                if (x==33&&y==106) std::printf("px %08x\n", vs.argb[size_t(y) * S + x]);
                ++bright;
                bool ok = std::abs(x - ctr) <= 2 && std::abs(y - ctr) <= 2;
                for (auto& p : centers) ok |= std::abs(x - p.x) <= bh + 1 && std::abs(y - p.y) <= bh + 1;
                EXPECT_TRUE(ok) << "stray hit at " << x << "," << y << " matrix " << matrix;
            }
        EXPECT_GE(bright, 6);
    }
}

TEST(Scopes, VectorscopeNeutralHitsCentre) {
    auto vs = computeVectorscope(makeFlat(64, 36, 100), 256);
    EXPECT_GE(g(vs.argb[127 * 256 + 127]) + g(vs.argb[128 * 256 + 128]), 200);
    // Cb up / Cr: red pixel plotted in the upper half (Cr positive), right of centre is Cb positive
    YuvImage im = makeFlat(8, 8, 100, 128, 200);
    auto v2 = computeVectorscope(im, 256);
    int rows = 0;
    for (int y = 0; y < 128; ++y) for (int x = 0; x < 256; ++x) rows += g(v2.argb[size_t(y) * 256 + x]) >= 200;
    EXPECT_GT(rows, 0);
}

TEST(Scopes, FalseColorZones) {
    auto at = [](int y, bool full = false) {
        return computeFalseColor(makeFlat(2, 2, y, 128, 128, full)).argb[0];
    };
    EXPECT_EQ(at(10), 0xFF8000C0u);           // sub-black
    EXPECT_EQ(at(16), 0xFF0030FFu);           // 0 IRE
    EXPECT_EQ(at(25), 0xFF00A0A0u);           // ~4 IRE
    uint32_t mid = at(60);                    // ~20 IRE passthrough gray
    EXPECT_EQ(mid & 0xFF, (mid >> 8) & 0xFF);
    EXPECT_EQ(at(110), 0xFF20C040u);          // ~43 IRE
    EXPECT_EQ(at(235), 0xFFFF8000u);          // 100 IRE
    EXPECT_EQ(at(250), 0xFFFF0000u);          // super-white
    EXPECT_EQ(at(255, true), 0xFFFF8000u);    // full range 100%
    EXPECT_EQ(at(0, true), 0xFF0030FFu);
}

TEST(Scopes, TimingOn640x360) {
    YuvImage im = makeFlat(640, 360, 0);
    std::mt19937 rng(1);
    for (size_t i = 0; i < im.y.size(); ++i) {
        im.y[i] = uint8_t(16 + rng() % 220); im.u[i] = uint8_t(100 + rng() % 56); im.v[i] = uint8_t(100 + rng() % 56);
    }
    auto bench = [&](const char* name, auto fn) {
        fn();
        auto t0 = std::chrono::steady_clock::now();
        const int N = 20;
        for (int i = 0; i < N; ++i) fn();
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / N;
        std::printf("[timing] %-22s %.3f ms\n", name, ms);
        return ms;
    };
    double a = bench("waveform luma", [&] { computeWaveform(im, WaveformMode::Luma); });
    double b = bench("waveform rgb parade", [&] { computeWaveform(im, WaveformMode::RgbParade); });
    double c = bench("vectorscope 256", [&] { computeVectorscope(im, 256); });
    bench("histogram", [&] { computeHistogram(im); });
    bench("false color", [&] { computeFalseColor(im); });
#ifdef NDEBUG
    EXPECT_LT(a, 10.0); EXPECT_LT(b, 10.0); EXPECT_LT(c, 10.0);  // generous CI bound; target < 3 ms
#else
    (void)a; (void)b; (void)c;
#endif
}
