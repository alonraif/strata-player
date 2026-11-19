#pragma once
// Audio metering: per-channel sample peak / RMS, true peak (4x oversampled), EBU R128 loudness
// (libebur128: momentary, short-term, integrated, LRA), phase correlation for ch0/ch1,
// and a log-spaced spectrum. Thread-safe: push() from decoder thread, snapshot() from UI.
#include <memory>
#include <string>
#include <vector>

namespace lp {

struct MeterSnapshot {
    int channels = 0;
    int sampleRate = 0;
    std::vector<std::string> channelNames; // "L","R","C",...
    std::vector<float> peakDb;      // sample peak over last ~100 ms, dBFS (-inf => -120)
    std::vector<float> rmsDb;       // RMS over last ~300 ms
    std::vector<float> peakHoldDb;  // 2 s hold
    std::vector<float> truePeakDb;  // max true peak since reset, dBTP
    float momentaryLufs = -120, shortTermLufs = -120, integratedLufs = -120, lra = 0;
    float phaseCorrelation = 0;     // -1..+1 for channels 0/1 (0 if mono)
    std::vector<float> spectrumDb;  // 64 log-spaced bands 20 Hz..20 kHz, mixdown, dBFS
    std::vector<float> goniometer;  // up to 512 interleaved (x,y) points from the latest block, -1..1
};

class AudioMeter {
public:
    AudioMeter();
    ~AudioMeter();
    void configure(int sampleRate, int channels, std::vector<std::string> channelNames = {});
    void push(const float* interleaved, size_t frames);
    MeterSnapshot snapshot() const;
    void resetLoudness();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace lp
