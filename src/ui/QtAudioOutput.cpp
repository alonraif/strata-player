#include "QtAudioOutput.h"
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QCoreApplication>
#include <QIODevice>
#include <QMediaDevices>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
extern "C" {
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

struct QtAudioRing {
    std::mutex m;
    std::condition_variable cv;
    std::vector<float> buf;
    size_t head = 0, count = 0;       // in floats
    int devChannels = 2, rate = 48000; // device format (what the ring holds)
    bool closed = true, paused = false;
    std::atomic<qint64> sinkBytes{0}; // bytes sitting in the sink's own buffer (estimated)

    void resize(size_t floats) { buf.assign(floats, 0.f); head = count = 0; }
    size_t space() const { return buf.size() - count; }
    void push(const float* d, size_t n) {
        size_t tail = (head + count) % buf.size();
        size_t first = std::min(n, buf.size() - tail);
        std::memcpy(&buf[tail], d, first * sizeof(float));
        if (n > first) std::memcpy(&buf[0], d + first, (n - first) * sizeof(float));
        count += n;
    }
    size_t pop(float* d, size_t n) {
        n = std::min(n, count);
        size_t first = std::min(n, buf.size() - head);
        std::memcpy(d, &buf[head], first * sizeof(float));
        if (n > first) std::memcpy(d + first, &buf[0], (n - first) * sizeof(float));
        head = (head + n) % buf.size();
        count -= n;
        return n;
    }
};

namespace {
class RingDevice : public QIODevice {
public:
    explicit RingDevice(std::shared_ptr<QtAudioRing> r) : m_r(std::move(r)) { open(QIODevice::ReadOnly); }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 1 << 20; }
    qint64 readData(char* data, qint64 maxlen) override {
        float* out = reinterpret_cast<float*>(data);
        size_t want = size_t(maxlen) / sizeof(float);
        size_t got;
        {
            std::lock_guard<std::mutex> l(m_r->m);
            got = m_r->pop(out, want);
        }
        if (got < want) std::memset(out + got, 0, (want - got) * sizeof(float));  // underrun -> silence
        m_r->cv.notify_all();
        return qint64(want * sizeof(float));
    }
    qint64 writeData(const char*, qint64) override { return -1; }
private:
    std::shared_ptr<QtAudioRing> m_r;
};
} // namespace

// Lives on the GUI thread.
class QtAudioWorker : public QObject {
public:
    explicit QtAudioWorker(std::shared_ptr<QtAudioRing> r) : m_ring(std::move(r)) {
        connect(&m_devices, &QMediaDevices::audioOutputsChanged, this, [this] {
            if (!m_sink) return;
            const QAudioDevice def = QMediaDevices::defaultAudioOutput();
            if (def.id() != m_deviceId) restartOnDefault("audio device list changed");
        });
    }
    ~QtAudioWorker() override { stop(); }

    // Opens the default device. Prefers the source format; otherwise the device's preferred
    // rate/channel count (the output resamples). Keeps a pause requested meanwhile.
    bool start(int rate, int srcCh) {
        stopSink();
        m_reqRate = rate;
        m_reqCh = srcCh;
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        if (dev.isNull()) return failClosed();
        QAudioFormat f;
        f.setSampleFormat(QAudioFormat::Float);
        f.setSampleRate(rate);
        f.setChannelCount(srcCh);
        if (!dev.isFormatSupported(f)) {
            f.setChannelCount(std::min(srcCh, 2));
            if (!dev.isFormatSupported(f)) {
                const QAudioFormat pref = dev.preferredFormat();
                f.setSampleRate(pref.sampleRate() > 0 ? pref.sampleRate() : 48000);
                f.setChannelCount(std::clamp(std::min(srcCh, pref.channelCount() > 0 ? pref.channelCount() : 2), 1, 8));
                if (!dev.isFormatSupported(f)) {
                    f.setChannelCount(2);
                    if (!dev.isFormatSupported(f)) return failClosed();
                }
            }
        }
        const int devRate = f.sampleRate(), devCh = f.channelCount();
        const size_t bytesPerSec = size_t(devRate) * devCh * sizeof(float);
        bool paused;
        {
            std::lock_guard<std::mutex> l(m_ring->m);
            m_ring->devChannels = devCh;
            m_ring->rate = devRate;
            m_ring->resize(bytesPerSec / sizeof(float) / 2);   // 500 ms
            m_ring->closed = false;
            paused = m_ring->paused;
        }
        m_sink = new QAudioSink(dev, f, this);
        m_sink->setBufferSize(int(bytesPerSec / 10));          // ~100 ms device buffer
        m_sink->setVolume(m_volume);
        m_dev = new RingDevice(m_ring);
        m_sink->start(m_dev);
        if (m_sink->error() != QAudio::NoError) {
            stopSink();
            return failClosed();
        }
        if (paused) m_sink->suspend();
        m_deviceId = dev.id();
        connect(m_sink, &QAudioSink::stateChanged, this, [this](QAudio::State s) {
            if (!m_sink) return;
            if (s == QAudio::StoppedState && m_sink->error() != QAudio::NoError)
                QTimer::singleShot(0, this, [this] { restartOnDefault("audio device error"); });
        });
        m_poll = new QTimer(this);
        m_poll->setInterval(20);
        connect(m_poll, &QTimer::timeout, this, [this] {
            if (m_sink) m_ring->sinkBytes = std::max<qint64>(0, qint64(m_sink->bufferSize()) - m_sink->bytesFree());
        });
        m_poll->start();
        return true;
    }
    void stop() {
        {
            std::lock_guard<std::mutex> l(m_ring->m);
            m_ring->closed = true;
            m_ring->count = 0;
        }
        m_ring->cv.notify_all();
        stopSink();
        m_reqRate = 0;
    }
    void setPaused(bool p) {
        if (!m_sink) return;
        if (p) m_sink->suspend(); else m_sink->resume();
    }
    void setVolume(float v) {
        m_volume = std::clamp(v, 0.f, 1.f);
        if (m_sink) m_sink->setVolume(m_volume);
    }

private:
    bool failClosed() {
        std::lock_guard<std::mutex> l(m_ring->m);
        m_ring->closed = true;
        m_ring->count = 0;
        m_ring->cv.notify_all();
        return false;
    }
    void stopSink() {
        if (m_poll) { delete m_poll; m_poll = nullptr; }
        if (m_sink) {
            m_sink->disconnect(this);
            m_sink->stop();
            delete m_sink;
            m_sink = nullptr;
        }
        delete m_dev; m_dev = nullptr;
        m_ring->sinkBytes = 0;
    }
    void restartOnDefault(const char* why) {
        if (m_reqRate <= 0) return;
        qWarning("QtAudioOutput: %s - reopening on the default device", why);
        if (!start(m_reqRate, m_reqCh)) qWarning("QtAudioOutput: no usable audio device");
    }

    std::shared_ptr<QtAudioRing> m_ring;
    QMediaDevices m_devices;
    QAudioSink* m_sink = nullptr;
    QIODevice* m_dev = nullptr;
    QTimer* m_poll = nullptr;
    QByteArray m_deviceId;
    int m_reqRate = 0, m_reqCh = 0;
    float m_volume = 1.f;
};

static bool onGuiThread() { return QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread(); }

struct QtAudioOutput::PendingOpen {
    std::mutex m;
    std::condition_variable cv;
    bool done = false, ok = false, cancelled = false;
};

QtAudioOutput::QtAudioOutput() : m_ring(std::make_shared<QtAudioRing>()) {
    auto make = [this] { m_worker = new QtAudioWorker(m_ring); };
    if (onGuiThread()) make();
    else QMetaObject::invokeMethod(QCoreApplication::instance(), make, Qt::BlockingQueuedConnection);
}

QtAudioOutput::~QtAudioOutput() {
    {
        std::lock_guard<std::mutex> l(m_ring->m);
        m_ring->closed = true;
    }
    m_ring->cv.notify_all();
    swr_free(&m_swr);
    if (m_worker) {
        QtAudioWorker* w = m_worker;
        if (onGuiThread()) delete w;
        else QMetaObject::invokeMethod(w, [w] { delete w; }, Qt::QueuedConnection);
    }
}

bool QtAudioOutput::open(int sampleRate, int channels) {
    if (!m_worker || channels <= 0 || sampleRate <= 0) return false;
    m_srcRate = sampleRate;
    m_srcCh = channels;
    if (onGuiThread()) return m_worker->start(sampleRate, channels);
    // Off-GUI-thread: hand over to the GUI thread and wait. close() (called by the core before it
    // joins this thread) cancels the wait, so shutting down never blocks on the GUI thread.
    auto sh = std::make_shared<PendingOpen>();
    {
        std::lock_guard<std::mutex> l(m_openMutex);
        m_pending = sh;
    }
    QtAudioWorker* w = m_worker;
    QMetaObject::invokeMethod(w, [sh, w, sampleRate, channels] {
        { std::lock_guard<std::mutex> l(sh->m); if (sh->cancelled) return; }
        bool ok = w->start(sampleRate, channels);
        std::lock_guard<std::mutex> l(sh->m);
        if (sh->cancelled) { w->stop(); return; }
        sh->ok = ok; sh->done = true; sh->cv.notify_all();
    }, Qt::QueuedConnection);
    bool ok = false;
    {
        std::unique_lock<std::mutex> l(sh->m);
        if (!sh->cv.wait_for(l, std::chrono::seconds(3), [&] { return sh->done || sh->cancelled; })) sh->cancelled = true;
        ok = sh->done && sh->ok && !sh->cancelled;
    }
    std::lock_guard<std::mutex> l(m_openMutex);
    if (m_pending == sh) m_pending.reset();
    return ok;
}

void QtAudioOutput::close() {
    {
        std::lock_guard<std::mutex> l(m_openMutex);
        if (m_pending) {
            std::lock_guard<std::mutex> pl(m_pending->m);
            m_pending->cancelled = true;
            m_pending->cv.notify_all();
        }
    }
    {
        std::lock_guard<std::mutex> l(m_ring->m);
        m_ring->closed = true;
        m_ring->count = 0;
    }
    m_ring->cv.notify_all();
    if (!m_worker) return;
    QtAudioWorker* w = m_worker;
    if (onGuiThread()) w->stop();
    else QMetaObject::invokeMethod(w, [w] { w->stop(); }, Qt::QueuedConnection);
}

size_t QtAudioOutput::write(const float* in, size_t frames) {
    QtAudioRing& r = *m_ring;
    int devRate, devCh;
    {
        std::lock_guard<std::mutex> l(r.m);
        if (r.closed || r.paused || r.buf.empty()) return 0;
        devRate = r.rate;
        devCh = r.devChannels;
    }
    const int sc = m_srcCh > 0 ? m_srcCh : devCh;
    const int sr = m_srcRate > 0 ? m_srcRate : devRate;
    const bool direct = sr == devRate && sc == devCh;
    if (!direct && (!m_swr || m_swrDevRate != devRate || m_swrDevCh != devCh)) {
        swr_free(&m_swr);
        AVChannelLayout inL{}, outL{};
        av_channel_layout_default(&inL, sc);
        av_channel_layout_default(&outL, devCh);
        if (swr_alloc_set_opts2(&m_swr, &outL, AV_SAMPLE_FMT_FLT, devRate, &inL, AV_SAMPLE_FMT_FLT, sr, 0, nullptr) < 0 || swr_init(m_swr) < 0)
            swr_free(&m_swr);
        av_channel_layout_uninit(&inL);
        av_channel_layout_uninit(&outL);
        m_swrDevRate = devRate;
        m_swrDevCh = devCh;
        if (!m_swr) return 0;
    }
    // Take at most ~40 ms of source per call so the converted block always fits the ring.
    const size_t take = std::min(frames, size_t(std::max(1, sr / 25)));
    const size_t outMax = direct ? take : size_t(swr_get_out_samples(m_swr, int(take)));
    std::unique_lock<std::mutex> l(r.m);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
    while (!r.closed && !r.paused && r.space() < outMax * size_t(devCh)) {
        if (r.cv.wait_until(l, deadline) == std::cv_status::timeout) return 0;
    }
    if (r.closed || r.paused || r.rate != devRate || r.devChannels != devCh) return 0;
    if (direct) {
        r.push(in, take * size_t(devCh));
        return take;
    }
    m_tmp.resize(outMax * size_t(devCh));
    uint8_t* outp[1] = {reinterpret_cast<uint8_t*>(m_tmp.data())};
    const uint8_t* inp[1] = {reinterpret_cast<const uint8_t*>(in)};
    const int got = swr_convert(m_swr, outp, int(outMax), inp, int(take));
    if (got > 0) r.push(m_tmp.data(), size_t(got) * size_t(devCh));
    return take;
}

double QtAudioOutput::buffered() const {
    QtAudioRing& r = *m_ring;
    std::lock_guard<std::mutex> l(r.m);
    if (r.closed || r.rate <= 0) return 0;
    double ring = double(r.count) / (double(r.devChannels) * r.rate);
    double sink = double(r.sinkBytes.load()) / (double(r.devChannels) * sizeof(float) * r.rate);
    return ring + sink; // (resampler delay is a few ms; not read here: m_swr belongs to the writer thread)
}

void QtAudioOutput::setPaused(bool paused) {
    {
        std::lock_guard<std::mutex> l(m_ring->m);
        m_ring->paused = paused;
    }
    m_ring->cv.notify_all();
    if (!m_worker) return;
    QtAudioWorker* w = m_worker;
    if (onGuiThread()) w->setPaused(paused);
    else QMetaObject::invokeMethod(w, [w, paused] { w->setPaused(paused); }, Qt::QueuedConnection);
}

void QtAudioOutput::flush() {
    {
        std::lock_guard<std::mutex> l(m_ring->m);
        m_ring->head = m_ring->count = 0;
    }
    m_ring->cv.notify_all();
}

void QtAudioOutput::setVolume(float v) {
    if (!m_worker) return;
    QtAudioWorker* w = m_worker;
    if (onGuiThread()) w->setVolume(v);
    else QMetaObject::invokeMethod(w, [w, v] { w->setVolume(v); }, Qt::QueuedConnection);
}
