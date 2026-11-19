#include "PlayerBridge.h"
#include <QCoreApplication>
#include <QMutexLocker>
#include <cmath>
#include "QtAudioOutput.h"

PlayerBridge::PlayerBridge(QObject* parent) : QObject(parent) {
    qRegisterMetaType<lp::PlayerStats>();
    qRegisterMetaType<lp::MediaInfo>();
    qRegisterMetaType<lp::AnalysisEvent>();
    qRegisterMetaType<lp::TsSnapshot>();
    qRegisterMetaType<lp::MeterSnapshot>();
    qRegisterMetaType<lp::RecordingStatus>();
    qRegisterMetaType<std::shared_ptr<const lp::VideoFrame>>();
    qRegisterMetaType<std::vector<lp::PacketStat>>();

    m_player = std::make_unique<lp::Player>(this, std::make_unique<QtAudioOutput>());

    m_pktTimer.setInterval(100);
    connect(&m_pktTimer, &QTimer::timeout, this, &PlayerBridge::flushPackets);
    m_pktTimer.start();

    m_statsTimer.setInterval(100);   // 10 Hz
    connect(&m_statsTimer, &QTimer::timeout, this, [this] {
        if (!m_open) return;
        emit statsUpdated(m_player->stats());
        emit metersUpdated(m_player->audioMeters());
        emit recordingUpdated(m_player->recordingStatus());
    });
    m_statsTimer.start();

    m_tsTimer.setInterval(200);      // 5 Hz
    connect(&m_tsTimer, &QTimer::timeout, this, [this] {
        if (m_open && m_player->isTsSource()) emit tsSnapshotUpdated(m_player->tsSnapshot());
    });
    m_tsTimer.start();
}

PlayerBridge::~PlayerBridge() {
    m_alive = false;
    m_pktTimer.stop(); m_statsTimer.stop(); m_tsTimer.stop();
    m_player.reset();   // joins core threads
}

bool PlayerBridge::open(const lp::OpenOptions& o) {
    close();
    {
        QMutexLocker l(&m_mutex);
        m_latest.reset(); m_framePending = false; m_packets.clear();
    }
    ++m_generation;
    m_open = true;
    bool ok = m_player->open(o);
    if (!ok) m_open = false;
    return ok;
}

void PlayerBridge::close() {
    if (!m_open) return;
    ++m_generation;
    m_player->close();
    m_open = false;
    QMutexLocker l(&m_mutex);
    m_latest.reset(); m_packets.clear();
}

void PlayerBridge::setPaused(bool p) { m_player->setPaused(p); }
bool PlayerBridge::seek(double s) { return m_player->seek(s); }
void PlayerBridge::setVolume(float v) { m_player->setVolume(v); }
bool PlayerBridge::startRecording(const lp::RecordOptions& o, std::string* err) { return m_player->startRecording(o, err); }
void PlayerBridge::stopRecording() { m_player->stopRecording(); }
lp::RecordingStatus PlayerBridge::recordingStatus() const { return m_player->recordingStatus(); }
bool PlayerBridge::isLive() const { return m_player->isLive(); }
double PlayerBridge::duration() const { return m_player->duration(); }

// ---- core-thread callbacks -------------------------------------------------------------------

void PlayerBridge::onState(lp::PlayerState s, const std::string& msg) {
    m_state = s;
    const int gen = m_generation.load();
    QString m = QString::fromStdString(msg);
    QMetaObject::invokeMethod(this, [this, s, m, gen] {
        if (gen != m_generation.load() && s != lp::PlayerState::Idle) return;
        emit stateChanged(int(s), m);
    }, Qt::QueuedConnection);
}

void PlayerBridge::onInfo(const lp::MediaInfo& info) {
    const int gen = m_generation.load();
    QMetaObject::invokeMethod(this, [this, info, gen] {
        if (gen == m_generation.load()) emit infoChanged(info);
    }, Qt::QueuedConnection);
}

void PlayerBridge::onVideoFrame(std::shared_ptr<const lp::VideoFrame> f) {
    {
        QMutexLocker l(&m_mutex);
        m_latest = std::move(f);
        if (m_framePending) return;
        m_framePending = true;
    }
    QMetaObject::invokeMethod(this, [this] { deliverFrame(); }, Qt::QueuedConnection);
}

void PlayerBridge::deliverFrame() {
    std::shared_ptr<const lp::VideoFrame> f;
    {
        QMutexLocker l(&m_mutex);
        f = std::move(m_latest);
        m_latest.reset();
        m_framePending = false;
    }
    if (f) emit frameReady(f);
}

void PlayerBridge::onEvent(const lp::AnalysisEvent& ev) {
    const int gen = m_generation.load();
    QMetaObject::invokeMethod(this, [this, ev, gen] {
        if (gen == m_generation.load()) emit eventReceived(ev);
    }, Qt::QueuedConnection);
}

void PlayerBridge::onPacket(const lp::PacketStat& p) {
    QMutexLocker l(&m_mutex);
    if (m_packets.size() < 200000) m_packets.push_back(p);
}

void PlayerBridge::flushPackets() {
    std::vector<lp::PacketStat> batch;
    {
        QMutexLocker l(&m_mutex);
        if (m_packets.empty()) return;
        batch.swap(m_packets);
    }
    emit packetsReady(batch);
}
