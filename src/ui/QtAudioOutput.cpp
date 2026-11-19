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
#include <mutex>
#include <vector>

struct QtAudioRing {
    std::mutex m;
    std::condition_variable cv;
    std::vector<float> buf;
    size_t head = 0, count = 0;       // in floats
    int srcChannels = 2, devChannels = 2, rate = 48000;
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
    explicit QtAudioWorker(std::shared_ptr<QtAudioRing> r) : m_ring(std::move(r)) {}
    ~QtAudioWorker() override { stop(); }

    bool start(int rate, int srcCh, int& devChOut) {
        stop();
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        if (dev.isNull()) return false;
        QAudioFormat f;
        f.setSampleRate(rate);
        f.setSampleFormat(QAudioFormat::Float);
        int ch = srcCh;
        f.setChannelCount(ch);
        if (!dev.isFormatSupported(f)) {
            ch = 2;
            f.setChannelCount(2);
            if (srcCh == 2 || !dev.isFormatSupported(f)) return false;
        }
        devChOut = ch;
        const size_t bytesPerSec = size_t(rate) * ch * sizeof(float);
        {
            std::lock_guard<std::mutex> l(m_ring->m);
            m_ring->devChannels = ch;
            m_ring->srcChannels = srcCh;
            m_ring->rate = rate;
            m_ring->resize(bytesPerSec / sizeof(float) / 2);   // 500 ms
            m_ring->closed = false;
            m_ring->paused = false;
        }
        m_sink = new QAudioSink(dev, f, this);
        m_sink->setBufferSize(int(bytesPerSec / 10));          // ~100 ms device buffer
        m_dev = new RingDevice(m_ring);
        m_sink->start(m_dev);
        if (m_sink->error() != QAudio::NoError) { stop(); return false; }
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
        if (m_poll) { delete m_poll; m_poll = nullptr; }
        if (m_sink) { m_sink->stop(); delete m_sink; m_sink = nullptr; }
        delete m_dev; m_dev = nullptr;
        m_ring->sinkBytes = 0;
    }
    void setPaused(bool p) {
        if (!m_sink) return;
        if (p) m_sink->suspend(); else m_sink->resume();
    }
    void setVolume(float v) { if (m_sink) m_sink->setVolume(std::clamp(v, 0.f, 1.f)); }

private:
    std::shared_ptr<QtAudioRing> m_ring;
    QAudioSink* m_sink = nullptr;
    QIODevice* m_dev = nullptr;
    QTimer* m_poll = nullptr;
};

static bool onGuiThread() { return QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread(); }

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
    if (m_worker) {
        QtAudioWorker* w = m_worker;
        if (onGuiThread()) delete w;
        else QMetaObject::invokeMethod(w, [w] { delete w; }, Qt::QueuedConnection);
    }
}

bool QtAudioOutput::open(int sampleRate, int channels) {
    if (!m_worker || channels <= 0 || sampleRate <= 0) return false;
    int devCh = 0;
    if (onGuiThread()) return m_worker->start(sampleRate, channels, devCh);
    // Off-GUI-thread: hand over to the GUI thread and wait, but never indefinitely (the GUI thread may be
    // blocked joining the very thread that is calling us; a timeout avoids that deadlock).
    struct Shared { std::mutex m; std::condition_variable cv; bool done = false, ok = false, cancelled = false; };
    auto sh = std::make_shared<Shared>();
    QtAudioWorker* w = m_worker;
    QMetaObject::invokeMethod(w, [sh, w, sampleRate, channels] {
        { std::lock_guard<std::mutex> l(sh->m); if (sh->cancelled) return; }
        int dc = 0;
        bool ok = w->start(sampleRate, channels, dc);
        std::lock_guard<std::mutex> l(sh->m);
        if (sh->cancelled) { w->stop(); return; }
        sh->ok = ok; sh->done = true; sh->cv.notify_all();
    }, Qt::QueuedConnection);
    std::unique_lock<std::mutex> l(sh->m);
    if (!sh->cv.wait_for(l, std::chrono::seconds(3), [&] { return sh->done; })) { sh->cancelled = true; return false; }
    return sh->ok;
}

void QtAudioOutput::close() {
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
    std::unique_lock<std::mutex> l(r.m);
    if (r.closed || r.paused || r.buf.empty()) return 0;
    const int sc = r.srcChannels, dc = r.devChannels;
    size_t done = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
    std::vector<float> tmp;
    while (done < frames) {
        size_t freeFrames = r.space() / size_t(dc);
        if (freeFrames == 0) {
            if (r.cv.wait_until(l, deadline) == std::cv_status::timeout) break;
            if (r.closed || r.paused) break;
            continue;
        }
        size_t n = std::min(freeFrames, frames - done);
        const float* src = in + done * sc;
        if (sc == dc) {
            r.push(src, n * dc);
        } else {   // downmix/upmix to stereo
            tmp.resize(n * 2);
            for (size_t i = 0; i < n; ++i) {
                const float* f = src + i * sc;
                if (sc == 1) { tmp[2 * i] = tmp[2 * i + 1] = f[0]; continue; }
                float lsum = 0, rsum = 0; int ln = 0, rn = 0;
                for (int c = 0; c < sc; ++c) { if (c & 1) { rsum += f[c]; ++rn; } else { lsum += f[c]; ++ln; } }
                tmp[2 * i] = ln ? lsum / ln : 0.f;
                tmp[2 * i + 1] = rn ? rsum / rn : tmp[2 * i];
            }
            r.push(tmp.data(), n * 2);
        }
        done += n;
    }
    return done;
}

double QtAudioOutput::buffered() const {
    QtAudioRing& r = *m_ring;
    std::lock_guard<std::mutex> l(r.m);
    if (r.closed || r.rate <= 0) return 0;
    double ring = double(r.count) / (double(r.devChannels) * r.rate);
    double sink = double(r.sinkBytes.load()) / (double(r.devChannels) * sizeof(float) * r.rate);
    return ring + sink;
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
