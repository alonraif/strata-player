#pragma once
#include <QPointer>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include "core/AudioOutput.h"

class QtAudioWorker;
struct QtAudioRing;
struct SwrContext;

// lp::IAudioOutput on top of QAudioSink. The QAudioSink lives in a worker QObject on the GUI thread
// and pulls from a thread-safe ring buffer; the core thread only touches the ring (+ queued calls).
// - The device format is negotiated: the source rate/channels if supported, else the device's
//   preferred rate/channels; write() resamples/remixes with libswresample.
// - Device loss (unplug, default device change, sink error) re-opens on the current default device;
//   if that fails the output marks itself closed, write() returns 0 and the core falls back to the
//   system clock (and retries open() periodically).
class QtAudioOutput : public lp::IAudioOutput {
public:
    QtAudioOutput();
    ~QtAudioOutput() override;
    bool open(int sampleRate, int channels) override;
    void close() override;
    size_t write(const float* interleaved, size_t frames) override;
    double buffered() const override;
    void setPaused(bool paused) override;
    void flush() override;
    void setVolume(float v) override;

private:
    struct PendingOpen;
    std::shared_ptr<QtAudioRing> m_ring;
    QtAudioWorker* m_worker = nullptr;   // GUI-thread object
    std::mutex m_openMutex;
    std::shared_ptr<PendingOpen> m_pending; // open() waiting for the GUI thread; close() cancels it
    // resampler (core audio thread only)
    SwrContext* m_swr = nullptr;
    int m_srcRate = 0, m_srcCh = 0, m_swrDevRate = 0, m_swrDevCh = 0;
    std::vector<float> m_tmp;
};
