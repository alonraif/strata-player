#include "AudioMeter.h"
#include "dsp_fft.h"

#include <ebur128.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <mutex>

namespace lp {
namespace {

constexpr float kFloorDb = -120.f;
constexpr int kFftSize = 4096;
constexpr int kBands = 64;
constexpr int kRing = 200;      // 10 ms chunks -> 2 s
constexpr int kPeakChunks = 10; // 100 ms
constexpr int kRmsChunks = 30;  // 300 ms
constexpr int kGonioHistory = 1024;
constexpr int kGonioPoints = 256;

float toDb(double x) {
    if (!(x > 1e-6)) return kFloorDb;
    return std::max(kFloorDb, float(20.0 * std::log10(x)));
}
float clampLoud(double v) {
    if (!std::isfinite(v)) return kFloorDb;
    return std::max(kFloorDb, float(v));
}

std::vector<std::string> defaultNames(int ch) {
    switch (ch) {
    case 1: return {"M"};
    case 2: return {"L", "R"};
    case 6: return {"L", "R", "C", "LFE", "Ls", "Rs"};
    case 8: return {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb"};
    default: {
        std::vector<std::string> n;
        for (int i = 0; i < ch; ++i) n.push_back("Ch" + std::to_string(i + 1));
        return n;
    }
    }
}

} // namespace

struct AudioMeter::Impl {
    mutable std::mutex m;
    int sr = 0, ch = 0;
    std::vector<std::string> names;
    ebur128_state* st = nullptr;

    // 10 ms chunk ring buffers
    int chunkFrames = 480, chunkPos = 0, head = 0;
    std::vector<float> peakRing;    // ch * kRing
    std::vector<double> sqRing;     // ch * kRing
    std::vector<double> cntRing, llRing, rrRing, lrRing; // kRing
    std::vector<float> spPeak;      // max sample peak since reset (fallback for TP)

    // spectrum
    std::vector<float> mono;        // kFftSize circular
    int monoPos = 0;
    int sinceFft = 0;
    std::vector<float> spectrum;
    std::unique_ptr<dsp::Fft> fft;
    std::vector<double> window;
    std::vector<std::complex<double>> fbuf;

    // goniometer history (L,R interleaved circular)
    std::vector<float> gonio;
    int gonioPos = 0, gonioCount = 0;

    ~Impl() { if (st) ebur128_destroy(&st); }

    void initEbur() {
        if (st) ebur128_destroy(&st);
        st = nullptr;
        if (sr < 16 || ch < 1) return;
        st = ebur128_init(unsigned(ch), unsigned(sr),
                          EBUR128_MODE_M | EBUR128_MODE_S | EBUR128_MODE_I | EBUR128_MODE_LRA |
                          EBUR128_MODE_TRUE_PEAK | EBUR128_MODE_SAMPLE_PEAK);
        if (!st) return;
        if (ch == 6 || ch == 8) {
            ebur128_set_channel(st, 0, EBUR128_LEFT);
            ebur128_set_channel(st, 1, EBUR128_RIGHT);
            ebur128_set_channel(st, 2, EBUR128_CENTER);
            ebur128_set_channel(st, 3, EBUR128_UNUSED);
            ebur128_set_channel(st, 4, EBUR128_LEFT_SURROUND);
            ebur128_set_channel(st, 5, EBUR128_RIGHT_SURROUND);
            if (ch == 8) {
                ebur128_set_channel(st, 6, EBUR128_LEFT_SURROUND);
                ebur128_set_channel(st, 7, EBUR128_RIGHT_SURROUND);
            }
        }
    }

    void clearRings() {
        peakRing.assign(size_t(ch) * kRing, 0.f);
        sqRing.assign(size_t(ch) * kRing, 0.0);
        cntRing.assign(kRing, 0.0);
        llRing.assign(kRing, 0.0);
        rrRing.assign(kRing, 0.0);
        lrRing.assign(kRing, 0.0);
        spPeak.assign(size_t(ch), 0.f);
        chunkPos = 0; head = 0;
        mono.assign(kFftSize, 0.f); monoPos = 0; sinceFft = 0;
        spectrum.assign(kBands, kFloorDb);
        gonio.assign(size_t(kGonioHistory) * 2, 0.f); gonioPos = 0; gonioCount = 0;
    }

    void advanceChunk() {
        head = (head + 1) % kRing;
        for (int c = 0; c < ch; ++c) { peakRing[size_t(c) * kRing + head] = 0.f; sqRing[size_t(c) * kRing + head] = 0.0; }
        cntRing[head] = llRing[head] = rrRing[head] = lrRing[head] = 0.0;
        chunkPos = 0;
    }

    void computeSpectrum() {
        for (int i = 0; i < kFftSize; ++i)
            fbuf[i] = {double(mono[(monoPos + i) % kFftSize]) * window[i], 0.0};
        fft->forward(fbuf);
        // Magnitude normalised so a full-scale sine centred on a bin reads 0 dB: |X| / (N/4) (Hann).
        const double norm = 4.0 / kFftSize;
        const double binHz = double(sr) / kFftSize;
        const int nb = kFftSize / 2;
        auto mag = [&](int k) { return std::abs(fbuf[k]) * norm; };
        for (int b = 0; b < kBands; ++b) {
            const double lo = 20.0 * std::pow(1000.0, double(b) / kBands);
            const double hi = 20.0 * std::pow(1000.0, double(b + 1) / kBands);
            int k0 = int(std::ceil(lo / binHz)), k1 = int(std::ceil(hi / binHz)) - 1;
            k0 = std::max(k0, 1); k1 = std::min(k1, nb - 1);
            double m = 0.0;
            if (k0 <= k1) {
                for (int k = k0; k <= k1; ++k) m = std::max(m, mag(k));
            } else {
                // band narrower than a bin: interpolate at the geometric centre
                const double f = std::sqrt(lo * hi) / binHz;
                int k = std::clamp(int(std::floor(f)), 1, nb - 2);
                double t = std::clamp(f - k, 0.0, 1.0);
                m = mag(k) * (1 - t) + mag(k + 1) * t;
            }
            spectrum[b] = toDb(m);
        }
    }
};

AudioMeter::AudioMeter() : d(std::make_unique<Impl>()) {}
AudioMeter::~AudioMeter() = default;

void AudioMeter::configure(int sampleRate, int channels, std::vector<std::string> channelNames) {
    std::lock_guard<std::mutex> lk(d->m);
    d->sr = std::max(0, sampleRate);
    d->ch = std::max(0, channels);
    if (int(channelNames.size()) != d->ch) channelNames = defaultNames(d->ch);
    d->names = std::move(channelNames);
    d->chunkFrames = std::max(1, d->sr / 100);
    d->initEbur();
    d->clearRings();
    if (!d->fft) {
        d->fft = std::make_unique<dsp::Fft>(kFftSize);
        d->window.resize(kFftSize);
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < kFftSize; ++i) d->window[i] = 0.5 - 0.5 * std::cos(2.0 * pi * i / kFftSize);
        d->fbuf.resize(kFftSize);
    }
}

void AudioMeter::resetLoudness() {
    std::lock_guard<std::mutex> lk(d->m);
    if (d->ch < 1) return;
    d->initEbur();               // also clears true peak
    std::fill(d->spPeak.begin(), d->spPeak.end(), 0.f);
}

void AudioMeter::push(const float* x, size_t frames) {
    if (!x || frames == 0) return;
    std::lock_guard<std::mutex> lk(d->m);
    Impl& s = *d;
    if (s.ch < 1 || s.sr < 1) return;
    const int ch = s.ch;
    if (s.st) ebur128_add_frames_float(s.st, x, frames);

    for (size_t f = 0; f < frames; ++f) {
        const float* fr = x + f * size_t(ch);
        double sum = 0.0;
        for (int c = 0; c < ch; ++c) {
            const float v = fr[c];
            const float a = std::fabs(v);
            float& pk = s.peakRing[size_t(c) * kRing + s.head];
            if (a > pk) pk = a;
            if (a > s.spPeak[c]) s.spPeak[c] = a;
            s.sqRing[size_t(c) * kRing + s.head] += double(v) * v;
            sum += v;
        }
        const double L = fr[0], R = ch > 1 ? fr[1] : fr[0];
        s.llRing[s.head] += L * L; s.rrRing[s.head] += R * R; s.lrRing[s.head] += L * R;
        s.cntRing[s.head] += 1.0;
        s.mono[s.monoPos] = float(sum / ch);
        s.monoPos = (s.monoPos + 1) % kFftSize;
        s.gonio[size_t(s.gonioPos) * 2] = float(L);
        s.gonio[size_t(s.gonioPos) * 2 + 1] = float(R);
        s.gonioPos = (s.gonioPos + 1) % kGonioHistory;
        if (++s.chunkPos >= s.chunkFrames) s.advanceChunk();
    }
    s.gonioCount = std::min(kGonioHistory, s.gonioCount + int(std::min<size_t>(frames, kGonioHistory)));

    s.sinceFft += int(std::min<size_t>(frames, 1u << 30));
    if (s.sinceFft >= s.sr / 20) {
        s.sinceFft = 0;
        s.computeSpectrum();
    }
}

MeterSnapshot AudioMeter::snapshot() const {
    std::lock_guard<std::mutex> lk(d->m);
    const Impl& s = *d;
    MeterSnapshot o;
    o.channels = s.ch;
    o.sampleRate = s.sr;
    o.channelNames = s.names;
    o.spectrumDb = s.spectrum;
    if (s.ch < 1) return o;
    const int ch = s.ch;
    auto slot = [&](int back) { return (s.head - back + kRing) % kRing; };

    o.peakDb.resize(ch); o.rmsDb.resize(ch); o.peakHoldDb.resize(ch); o.truePeakDb.resize(ch);
    double frames = 0;
    for (int i = 0; i < kRmsChunks; ++i) frames += s.cntRing[slot(i)];
    for (int c = 0; c < ch; ++c) {
        float pk = 0, hold = 0;
        double sq = 0;
        for (int i = 0; i < kRing; ++i) {
            float v = s.peakRing[size_t(c) * kRing + slot(i)];
            if (i < kPeakChunks) pk = std::max(pk, v);
            hold = std::max(hold, v);
            if (i < kRmsChunks) sq += s.sqRing[size_t(c) * kRing + slot(i)];
        }
        o.peakDb[c] = toDb(pk);
        o.peakHoldDb[c] = toDb(hold);
        o.rmsDb[c] = frames > 0 ? toDb(std::sqrt(sq / frames)) : kFloorDb;
        double tp = s.spPeak[c];
        if (s.st) {
            double v = 0;
            if (ebur128_true_peak(s.st, unsigned(c), &v) == EBUR128_SUCCESS) tp = std::max(tp, v);
        }
        o.truePeakDb[c] = toDb(tp);
    }

    if (s.st) {
        double v;
        o.momentaryLufs = ebur128_loudness_momentary(s.st, &v) == EBUR128_SUCCESS ? clampLoud(v) : kFloorDb;
        o.shortTermLufs = ebur128_loudness_shortterm(s.st, &v) == EBUR128_SUCCESS ? clampLoud(v) : kFloorDb;
        o.integratedLufs = ebur128_loudness_global(s.st, &v) == EBUR128_SUCCESS ? clampLoud(v) : kFloorDb;
        o.lra = ebur128_loudness_range(s.st, &v) == EBUR128_SUCCESS && std::isfinite(v) ? float(std::max(0.0, v)) : 0.f;
    }

    if (ch > 1) {
        double ll = 0, rr = 0, lr = 0;
        for (int i = 0; i < kRmsChunks; ++i) { int k = slot(i); ll += s.llRing[k]; rr += s.rrRing[k]; lr += s.lrRing[k]; }
        const double den = std::sqrt(ll * rr);
        o.phaseCorrelation = den > 1e-12 ? float(std::clamp(lr / den, -1.0, 1.0)) : 0.f;
    }

    // Goniometer: mid/side rotation, k = 1, clamped to +-1. Mono input plots on the vertical axis.
    const int n = std::min(kGonioPoints, s.gonioCount);
    if (n > 0) {
        const int stride = std::max(1, s.gonioCount / kGonioPoints);
        const float r2 = 0.70710678f;
        o.goniometer.reserve(size_t(n) * 2);
        int idx = (s.gonioPos - 1 - (n - 1) * stride + 2 * kGonioHistory) % kGonioHistory;
        for (int i = 0; i < n; ++i) {
            float L = s.gonio[size_t(idx) * 2], R = s.gonio[size_t(idx) * 2 + 1];
            o.goniometer.push_back(std::clamp((L - R) * r2, -1.f, 1.f));
            o.goniometer.push_back(std::clamp((L + R) * r2, -1.f, 1.f));
            idx = (idx + stride) % kGonioHistory;
        }
    }
    return o;
}

} // namespace lp
