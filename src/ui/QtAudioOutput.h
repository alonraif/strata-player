#pragma once
#include <QPointer>
#include <atomic>
#include <memory>
#include "core/AudioOutput.h"

class QtAudioWorker;
struct QtAudioRing;

// lp::IAudioOutput on top of QAudioSink. The QAudioSink lives in a worker QObject on the GUI thread
// and pulls from a thread-safe ring buffer; the core thread only touches the ring (+ queued calls).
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
    std::shared_ptr<QtAudioRing> m_ring;
    QtAudioWorker* m_worker = nullptr;   // GUI-thread object, deleted via deleteLater
};
