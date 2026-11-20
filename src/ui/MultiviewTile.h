#pragma once
// One multiviewer tile: its own PlayerBridge/Player, a VideoWidget, a small source bar, an info line
// (TC | codec res fps | bitrate | state), mini audio bars and a per-tile sync offset.
// Border: blue = selected (audible), red = SCTE-35 OUT (tally).
#include <QElapsedTimer>
#include <QFrame>
#include <QString>
#include <memory>
#include "core/Player.h"

class PlayerBridge;
class VideoWidget;
class QLabel;
class QLineEdit;
class QToolButton;
class QDoubleSpinBox;
class AudioBars;

class MultiviewTile : public QFrame {
    Q_OBJECT
public:
    explicit MultiviewTile(int index, QWidget* parent = nullptr);
    ~MultiviewTile() override;

    // clock: shared clock to present against (nullptr = free running). audible: open the audio device.
    void openSource(const QString& url, std::shared_ptr<lp::SharedClock> clock, bool audible);
    void closeSource();

    int index() const { return m_index; }
    bool isOpen() const;
    bool isLive() const;
    bool isReady() const;              // opened, playing/paused/ended and start time known
    QString url() const { return m_url; }
    PlayerBridge* bridge() const { return m_bridge; }
    lp::Player& player() const;
    VideoWidget* video() const { return m_video; }
    lp::PlayerStats lastStats() const { return m_stats; }
    const lp::MediaInfo& info() const { return m_info; }

    void setSelected(bool s);
    bool selected() const { return m_selected; }
    void setAudible(bool a);
    void setSyncControlsVisible(bool v);

    // sync alignment data
    double startTime() const;          // first video pts (stream timeline), NaN if unknown
    double duration() const;           // NaN for live
    bool hasTimecode() const { return m_tcSet; }
    double firstTcPts() const { return m_tcPts; }
    double firstTcSeconds() const;     // first timecode converted to seconds (drop-frame aware)
    double manualOffsetSec() const;    // user offset (spin box, ms)
    void setManualOffsetMs(double ms);

signals:
    void clicked(MultiviewTile* t);
    void soloRequested(MultiviewTile* t);
    void openRequested(MultiviewTile* t, const QString& url); // drop / source field / Open button
    void openInPlayerRequested(const QString& url);
    void manualOffsetChanged(MultiviewTile* t);
    void stateChanged(MultiviewTile* t);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void onState(int state, const QString& msg);
    void onInfo(const lp::MediaInfo& info);
    void onEvent(const lp::AnalysisEvent& ev);
    void onStats(const lp::PlayerStats& s);
    void updateBorder();
    void updateInfoLine();
    void browse();
    void toggleRecord();
    void showInspector();
    void applyOutputWidth();

    int m_index;
    PlayerBridge* m_bridge = nullptr;
    VideoWidget* m_video = nullptr;
    QLineEdit* m_src = nullptr;
    QToolButton* m_openBtn = nullptr;
    QLabel* m_name = nullptr;
    QLabel* m_stateTag = nullptr;
    QLabel* m_infoLine = nullptr;
    AudioBars* m_bars = nullptr;
    QDoubleSpinBox* m_offset = nullptr;
    QWidget* m_offsetBox = nullptr;

    QString m_url;
    lp::MediaInfo m_info;
    lp::PlayerStats m_stats;
    lp::PlayerState m_state = lp::PlayerState::Idle;
    QString m_stateText;
    bool m_selected = false, m_reconnecting = false;
    bool m_tcSet = false;
    QString m_tcText;
    double m_tcPts = NAN;
    QString m_lastTc;
    bool m_scteOut = false;
    double m_scteOutDur = 0;
    QElapsedTimer m_scteClock;
};
