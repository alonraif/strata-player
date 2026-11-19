#pragma once
// Audio device abstraction. The core decodes + resamples to interleaved float and writes here;
// the audio clock (master clock for A/V sync) is derived from write position minus buffered().
// Implementations: NullAudioOutput (headless, paces in real time or not at all),
// QtAudioOutput (src/app, QAudioSink).
#include <cstddef>
#include <memory>

namespace lp {

class IAudioOutput {
public:
    virtual ~IAudioOutput() = default;
    // Open with the given format; returns false if unsupported (core then plays video-only on system clock).
    virtual bool open(int sampleRate, int channels) = 0;
    virtual void close() = 0;
    // Write interleaved float frames. May block until there is room (natural pacing) up to ~50 ms
    // per call; returns frames accepted. Must return promptly (0) after close() or setPaused(true).
    virtual size_t write(const float* interleaved, size_t frames) = 0;
    // Seconds of audio written but not yet played.
    virtual double buffered() const = 0;
    virtual void setPaused(bool paused) = 0;
    virtual void flush() = 0;          // drop buffered audio (seek)
    virtual void setVolume(float v) = 0; // 0..1
};

// realtime=true: write() consumes at real-time rate (simulated device). false: consumes instantly.
std::unique_ptr<IAudioOutput> makeNullAudioOutput(bool realtime);

} // namespace lp
