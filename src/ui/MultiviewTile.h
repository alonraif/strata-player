#pragma once
// One multiviewer tile: its own PlayerBridge/Player and a VideoWidget with painted overlays (lower-third
// source label, state chip, tally / SCTE-35 OUT / audible / REC badges, mini audio bars), hover-only
// controls (more menu, sync offset), an empty-tile drop target and a slim footer info line
// (TC | codec res fps | bitrate | drops | REC).
// Border: accent = selected (audible), red = SCTE-35 OUT or PGM, green = PVW (tally mode).
#include <QElapsedTimer>
#include <QFrame>
#include <QString>
#include <memory>
#include "core/Player.h"

class PlayerBridge;
class VideoWidget;
class QLabel;
class QMenu;
class QPainter;
class QDoubleSpinBox;
class QTimer;
class IconButton;
class EmptyState;
class PaintProxy;

class MultiviewTile : public QFrame {
    Q_OBJECT
public:
    enum class Tally { None, Pvw, Pgm };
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
    void setTally(Tally t);
    Tally tally() const { return m_tally; }
    // Re-paint the overlay widgets (and hover controls) of this tile into `p`, positioned relative to `ref`
    // (used to compose screenshots, because grabbing a GL framebuffer covers child widgets).
    void paintOverlaysInto(QPainter& p, QWidget* ref);
    QString displayName() const;       // short source name ("clip.ts", "srt://host:port"), empty if none
    bool hasScteOut() const { return m_scteOut; }
    void showOpenUrlPopover();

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
    bool eventFilter(QObject* o, QEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    void onState(int state, const QString& msg);
    void onInfo(const lp::MediaInfo& info);
    void onEvent(const lp::AnalysisEvent& ev);
    void onStats(const lp::PlayerStats& s);
    void updateBorder();
    void updateInfoLine();
    void layoutStage();
    void updateHover();
    void paintOverlay(QPainter& p, const QRectF& r);
    void showMenu(const QPoint& globalPos);
    QMenu* buildMenu();
    void updateOffsetVisibility();
    void browse();
    void toggleRecord();
    void showInspector();
    void applyOutputWidth();

    int m_index;
    PlayerBridge* m_bridge = nullptr;
    VideoWidget* m_video = nullptr;
    QWidget* m_stage = nullptr;
    PaintProxy* m_overlay = nullptr;
    EmptyState* m_empty = nullptr;
    IconButton* m_more = nullptr;
    QLabel* m_infoLine = nullptr;
    QDoubleSpinBox* m_offset = nullptr;
    QTimer* m_hoverTimer = nullptr;
    std::vector<float> m_peakDb;
    QString m_infoFull;
    QString m_tooltipUrl;
    Tally m_tally = Tally::None;
    bool m_hover = false, m_syncVisible = false, m_menuOpen = false, m_haveFrame = false;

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
