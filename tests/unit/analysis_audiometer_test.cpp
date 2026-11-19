#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#include "AudioMeter.h"

using namespace lp;

namespace {

constexpr double kPi = 3.14159265358979323846;

// Interleaved sine; ampDb per channel (identical unless invertCh1).
void feedSine(AudioMeter& m, int sr, int ch, double hz, double ampDb, double seconds, bool invertCh1 = false,
              size_t block = 1024) {
    const double a = std::pow(10.0, ampDb / 20.0);
    const size_t total = size_t(seconds * sr);
    std::vector<float> buf(block * ch);
    size_t n = 0;
    while (n < total) {
        size_t f = std::min(block, total - n);
        for (size_t i = 0; i < f; ++i) {
            float v = float(a * std::sin(2.0 * kPi * hz * double(n + i) / sr));
            for (int c = 0; c < ch; ++c) buf[i * ch + c] = (c == 1 && invertCh1) ? -v : v;
        }
        m.push(buf.data(), f);
        n += f;
    }
}

} // namespace

TEST(AudioMeter, StereoSine1kHzMinus20) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 1000.0, -20.0, 10.0);
    auto s = m.snapshot();
    ASSERT_EQ(s.channels, 2);
    EXPECT_EQ(s.sampleRate, 48000);
    ASSERT_EQ(s.channelNames.size(), 2u);
    EXPECT_EQ(s.channelNames[0], "L"); EXPECT_EQ(s.channelNames[1], "R");
    for (int c = 0; c < 2; ++c) {
        EXPECT_NEAR(s.peakDb[c], -20.0, 0.1);
        EXPECT_NEAR(s.peakHoldDb[c], -20.0, 0.1);
        EXPECT_NEAR(s.rmsDb[c], -23.0, 0.1);
        EXPECT_GE(s.truePeakDb[c], s.peakDb[c] - 0.001f);
        EXPECT_NEAR(s.truePeakDb[c], -20.0, 0.2);
    }
    // Loudness: BS.1770 K-weighting is +0.691 dB at 1 kHz, which exactly cancels the -0.691 offset in
    // the LUFS formula. Two channels of mean-square 0.005 each sum to 0.01 -> -20.0 LUFS. (The brief's
    // "-23 LUFS" corresponds to a -23 dBFS stereo sine, EBU Tech 3341 case 1.)
    EXPECT_NEAR(s.integratedLufs, -20.0, 0.2);
    EXPECT_NEAR(s.momentaryLufs, -20.0, 0.2);
    EXPECT_NEAR(s.shortTermLufs, -20.0, 0.2);
    EXPECT_NEAR(s.lra, 0.0, 0.1);
    EXPECT_GT(s.phaseCorrelation, 0.99f);
}

TEST(AudioMeter, StereoSineMinus23GivesMinus23Lufs) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 1000.0, -23.0, 10.0);
    EXPECT_NEAR(m.snapshot().integratedLufs, -23.0, 0.2);
}

TEST(AudioMeter, PhaseCorrelation) {
    AudioMeter a, b;
    a.configure(48000, 2); b.configure(48000, 2);
    feedSine(a, 48000, 2, 440.0, -12.0, 2.0, false);
    feedSine(b, 48000, 2, 440.0, -12.0, 2.0, true);
    EXPECT_NEAR(a.snapshot().phaseCorrelation, 1.0f, 0.01);
    EXPECT_NEAR(b.snapshot().phaseCorrelation, -1.0f, 0.01);
}

TEST(AudioMeter, SpectrumPeakBandContains1kHz) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 1000.0, -6.0, 1.0);
    auto s = m.snapshot();
    ASSERT_EQ(s.spectrumDb.size(), 64u);
    int pk = int(std::max_element(s.spectrumDb.begin(), s.spectrumDb.end()) - s.spectrumDb.begin());
    double lo = 20.0 * std::pow(1000.0, pk / 64.0), hi = 20.0 * std::pow(1000.0, (pk + 1) / 64.0);
    EXPECT_LE(lo, 1000.0); EXPECT_GE(hi, 1000.0);
    // -6 dBFS sine reads -6 dB (Hann scalloping up to ~1.4 dB)
    EXPECT_NEAR(s.spectrumDb[pk], -6.0, 1.6);
    // far-away band is much lower
    EXPECT_LT(s.spectrumDb[5], -60.0f);
}

TEST(AudioMeter, SilenceAndEmpty) {
    AudioMeter m;
    auto s0 = m.snapshot();  // before configure
    EXPECT_EQ(s0.channels, 0);
    m.push(nullptr, 10);     // no crash
    m.configure(48000, 2);
    std::vector<float> z(48000 * 2 * 2, 0.f);
    m.push(z.data(), 48000 * 2);
    auto s = m.snapshot();
    for (int c = 0; c < 2; ++c) {
        EXPECT_FLOAT_EQ(s.peakDb[c], -120.f); EXPECT_FLOAT_EQ(s.rmsDb[c], -120.f);
        EXPECT_FLOAT_EQ(s.peakHoldDb[c], -120.f); EXPECT_FLOAT_EQ(s.truePeakDb[c], -120.f);
    }
    EXPECT_FLOAT_EQ(s.momentaryLufs, -120.f);
    EXPECT_FLOAT_EQ(s.shortTermLufs, -120.f);
    EXPECT_FLOAT_EQ(s.integratedLufs, -120.f);
    EXPECT_FLOAT_EQ(s.phaseCorrelation, 0.f);
    for (float v : s.spectrumDb) EXPECT_FLOAT_EQ(v, -120.f);
}

TEST(AudioMeter, ReconfigureTo6ChannelsAndMono) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 1000.0, -20.0, 1.0);
    m.configure(48000, 6);
    auto s = m.snapshot();
    ASSERT_EQ(s.channels, 6);
    std::vector<std::string> expect{"L", "R", "C", "LFE", "Ls", "Rs"};
    EXPECT_EQ(s.channelNames, expect);
    EXPECT_FLOAT_EQ(s.integratedLufs, -120.f);  // state is fresh
    feedSine(m, 48000, 6, 1000.0, -20.0, 5.0);
    s = m.snapshot();
    ASSERT_EQ(s.peakDb.size(), 6u);
    for (int c = 0; c < 6; ++c) EXPECT_NEAR(s.peakDb[c], -20.0, 0.1);
    // L+R+C at 0.005 each + Ls,Rs at 1.41x weight (LFE excluded): 0.005*(3 + 2*1.41254)=0.0291 -> ~-15.4 LUFS
    EXPECT_NEAR(s.integratedLufs, -15.36, 0.3);

    m.configure(44100, 1);
    feedSine(m, 44100, 1, 1000.0, -20.0, 5.0);
    s = m.snapshot();
    ASSERT_EQ(s.channels, 1);
    EXPECT_EQ(s.channelNames[0], "M");
    EXPECT_NEAR(s.peakDb[0], -20.0, 0.1);
    EXPECT_NEAR(s.rmsDb[0], -23.0, 0.1);
    EXPECT_EQ(s.phaseCorrelation, 0.f);
    EXPECT_GT(s.integratedLufs, -30.f);

    m.configure(48000, 3);
    EXPECT_EQ(m.snapshot().channelNames[2], "Ch3");
    m.configure(48000, 8);
    EXPECT_EQ(m.snapshot().channelNames[7], "Rb");
    m.configure(48000, 2, {"A", "B"});
    EXPECT_EQ(m.snapshot().channelNames[1], "B");
}

TEST(AudioMeter, PeakDecaysButHoldKeeps) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 1000.0, -6.0, 0.5);
    feedSine(m, 48000, 2, 1000.0, -40.0, 0.5);  // loud part now 0.5 s old
    auto s = m.snapshot();
    EXPECT_NEAR(s.peakDb[0], -40.0, 0.3);
    EXPECT_NEAR(s.peakHoldDb[0], -6.0, 0.1);
}

TEST(AudioMeter, TruePeakAboveSamplePeakForIntersamplePeaks) {
    // fs/4 sine with 45 degree phase: samples hit 0.707 of amplitude, true peak = amplitude.
    AudioMeter m;
    m.configure(48000, 1);
    std::vector<float> b(48000);
    for (size_t i = 0; i < b.size(); ++i) b[i] = float(0.9 * std::sin(2 * kPi * 12000.0 * i / 48000 + kPi / 4));
    m.push(b.data(), b.size());
    auto s = m.snapshot();
    EXPECT_GT(s.truePeakDb[0], s.peakDb[0] + 1.5f);
    EXPECT_NEAR(s.truePeakDb[0], 20 * std::log10(0.9), 0.3);
    m.resetLoudness();
    EXPECT_FLOAT_EQ(m.snapshot().truePeakDb[0] > -119.f ? 0.f : 1.f, 1.f);
}

TEST(AudioMeter, GoniometerPoints) {
    AudioMeter m;
    m.configure(48000, 2);
    feedSine(m, 48000, 2, 440.0, -6.0, 0.5);          // L == R
    auto s = m.snapshot();
    ASSERT_EQ(s.goniometer.size(), 512u);
    for (size_t i = 0; i < s.goniometer.size(); i += 2) {
        EXPECT_NEAR(s.goniometer[i], 0.f, 1e-5);       // side = 0
        EXPECT_LE(std::fabs(s.goniometer[i + 1]), 1.f);
    }
    AudioMeter n;
    n.configure(48000, 2);
    feedSine(n, 48000, 2, 440.0, -6.0, 0.5, true);     // L == -R: only x
    auto t = n.snapshot();
    for (size_t i = 0; i < t.goniometer.size(); i += 2) EXPECT_NEAR(t.goniometer[i + 1], 0.f, 1e-5);
}

TEST(AudioMeter, TimingPushCost) {
    AudioMeter m;
    m.configure(48000, 8);
    std::vector<float> buf(1024 * 8, 0.1f);
    auto t0 = std::chrono::steady_clock::now();
    const int calls = 48000 * 10 / 1024;
    for (int i = 0; i < calls; ++i) m.push(buf.data(), 1024);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) (void)m.snapshot();
    double sn = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / 100;
    std::printf("[timing] push 10 s of 8ch audio: %.2f ms total (%.3f ms/call); snapshot %.3f ms\n", ms, ms / calls, sn);
}
