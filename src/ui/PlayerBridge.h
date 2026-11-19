#pragma once
#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QTimer>
#include <memory>
#include <vector>
#include "core/Player.h"

Q_DECLARE_METATYPE(lp::PlayerStats)
Q_DECLARE_METATYPE(lp::MediaInfo)
Q_DECLARE_METATYPE(lp::AnalysisEvent)
Q_DECLARE_METATYPE(lp::TsSnapshot)
Q_DECLARE_METATYPE(lp::MeterSnapshot)
Q_DECLARE_METATYPE(lp::RecordingStatus)
Q_DECLARE_METATYPE(std::shared_ptr<const lp::VideoFrame>)
Q_DECLARE_METATYPE(std::vector<lp::PacketStat>)

// Owns the lp::Player and marshals its (internal-thread) callbacks onto the GUI thread.
// - latest video frame wins (coalesced), packets are batched every ~100 ms, events are queued,
//   stats / TS snapshot / audio meters are polled by timers.
class PlayerBridge : public QObject, public lp::IPlayerListener {
    Q_OBJECT
public:
    explicit PlayerBridge(QObject* parent = nullptr);
    ~PlayerBridge() override;

    bool open(const lp::OpenOptions& o);
    void close();
    void setPaused(bool p);
    bool seek(double s);
    void setVolume(float v);
    bool startRecording(const lp::RecordOptions& o, std::string* err = nullptr);
    void stopRecording();
    lp::RecordingStatus recordingStatus() const;

    lp::Player& player() { return *m_player; }
    lp::PlayerState state() const { return m_state; }
    bool isLive() const;
    double duration() const;
    bool isOpen() const { return m_open; }

    // IPlayerListener (called on core threads)
    void onState(lp::PlayerState s, const std::string& msg) override;
    void onInfo(const lp::MediaInfo& info) override;
    void onVideoFrame(std::shared_ptr<const lp::VideoFrame> f) override;
    void onEvent(const lp::AnalysisEvent& ev) override;
    void onPacket(const lp::PacketStat& p) override;

signals:
    void stateChanged(int state, const QString& message);
    void infoChanged(const lp::MediaInfo& info);
    void frameReady(std::shared_ptr<const lp::VideoFrame> f);
    void eventReceived(const lp::AnalysisEvent& ev);
    void packetsReady(const std::vector<lp::PacketStat>& batch);
    void statsUpdated(const lp::PlayerStats& s);
    void tsSnapshotUpdated(const lp::TsSnapshot& s);
    void metersUpdated(const lp::MeterSnapshot& m);
    void recordingUpdated(const lp::RecordingStatus& r);

private:
    void deliverFrame();
    void flushPackets();

    std::unique_ptr<lp::Player> m_player;
    std::atomic<bool> m_alive{true};
    bool m_open = false;
    std::atomic<lp::PlayerState> m_state{lp::PlayerState::Idle};
    // Bumped on every open()/close() so late callbacks from an old session are dropped.
    std::atomic<int> m_generation{0};

    QMutex m_mutex;
    std::shared_ptr<const lp::VideoFrame> m_latest;
    bool m_framePending = false;
    std::vector<lp::PacketStat> m_packets;

    QTimer m_pktTimer, m_statsTimer, m_tsTimer;
};
