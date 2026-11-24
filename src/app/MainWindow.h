#pragma once
#include <QByteArray>
#include <QMainWindow>
#include <QMap>
#include <QPointer>
#include <QStringList>
#include <vector>
#include "core/Player.h"

class AudioMetersPanel;
class CommandPalette;
class EventLogView;
class GraphsView;
class HealthStrip;
class InspectorPanel;
class MultiviewWindow;
class PlayerBridge;
class QAction;
class QDockWidget;
class QMenu;
class QActionGroup;
class QStackedWidget;
class QTimer;
class QToolButton;
class RecorderPanel;
class ReportView;
class ScopesPanel;
class Segmented;
class SourcePill;
class TimelineWidget;
class TransportHud;
class TsAnalyzerView;
class VideoWidget;
class WorkspaceManager;
struct SessionData;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    // Central pages (QStackedWidget); also the values of the legacy --tab N option.
    enum Page { PagePlayer = 0, PageTs = 1, PageGraphs = 2, PageReport = 3 };

    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    void openSource(const QString& url, const lp::OpenOptions* opts = nullptr);
    void setCurrentTab(int i);                   // --tab N: 0 player, 1 TS (TS workspace), 2 graphs, 3 report
    void setWorkspace(const QString& id);        // "watch" | "analyze" | "audio" | "ts" | "multiview" | custom id
    QString workspace() const;
    void resetWorkspace();                       // View > Reset workspace (rebuild the preset)
    void setHudPinned(bool pinned);              // --hud-visible: transport HUD never auto-hides
    void startRecordingTo(const QString& dir);   // used by --record-dir (automated testing)
    bool snapshot(bool toClipboard);             // S / toolbar; also used by self tests
    bool saveSessionTo(const QString& path, QString* err = nullptr);
    bool loadSessionFrom(const QString& path, QString* err = nullptr);
    void showShortcuts();
    MainWindow* newWindow();
    MultiviewWindow* openMultiviewer();          // File > Multiviewer (Ctrl+M): opens or focuses this window's multiviewer

protected:
    void closeEvent(QCloseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void buildUi();
    void buildDocks();
    void buildActions();
    void buildToolbar();
    void buildMenus();
    void buildWorkspaces();
    void rebuildWorkspaceMenu();

    void openFileDialog();
    void openUrlDialog(const QString& prefill = {});
    void togglePlay();
    void stopPlayback();
    void seekRelative(double dt);
    void stepFrame(int dir);
    void seekTo(double relSec);
    void changeVolume(double delta);
    void setMuted(bool muted);
    void applyVolume();
    void toggleRecord();
    void toggleFullscreen();
    void showAbout();
    void exportReport();
    void refreshReport();
    void saveLayout();
    void addHistory(const QString& s);
    void rebuildRecentMenu();
    void clearHistory();
    void updateTransportUi();
    void updateRecButton(const lp::RecordingStatus& r);
    void applySettings();
    void setupCommandPalette();
    void setPage(int page);
    int page() const;
    void updatePageBar();
    void showScteBadge(const lp::AnalysisEvent& ev);
    double timeOffset();
    void addScteMark(const lp::AnalysisEvent& ev);
    void replayMarks();                         // stream pts of "0:00" (source start), 0 if unknown

    // polish: snapshots, sessions, help
    void chooseSnapshotDir();
    void saveSession();
    void openSession();
    void applySession(const SessionData& d);
    void reopenLastSource();

    // bridge slots
    void onState(int state, const QString& msg);
    void onInfo(const lp::MediaInfo& info);
    void onFrame(std::shared_ptr<const lp::VideoFrame> f);
    void onEvent(const lp::AnalysisEvent& ev);
    void onPackets(const std::vector<lp::PacketStat>& b);
    void onStats(const lp::PlayerStats& s);
    void onRecording(const lp::RecordingStatus& r);
    void onTsSnapshot(const lp::TsSnapshot& s);

    PlayerBridge* m_bridge = nullptr;
    VideoWidget* m_video = nullptr;
    TransportHud* m_hud = nullptr;
    QStackedWidget* m_pages = nullptr;
    QWidget* m_pageBar = nullptr;
    Segmented* m_pageSeg = nullptr;
    TsAnalyzerView* m_ts = nullptr;
    GraphsView* m_graphs = nullptr;
    ReportView* m_report = nullptr;
    InspectorPanel* m_inspector = nullptr;
    TimelineWidget* m_timeline = nullptr;
    ScopesPanel* m_scopes = nullptr;
    AudioMetersPanel* m_meters = nullptr;
    EventLogView* m_events = nullptr;
    RecorderPanel* m_recorder = nullptr;
    QDockWidget *m_dInspector = nullptr, *m_dTimeline = nullptr, *m_dScopes = nullptr, *m_dMeters = nullptr,
                *m_dEvents = nullptr, *m_dRecorder = nullptr;
    std::vector<QDockWidget*> m_docks;
    QWidget* m_dropOverlay = nullptr;

    // toolbar
    SourcePill* m_pill = nullptr;
    Segmented* m_wsSeg = nullptr;
    QStringList m_wsSegIds;                      // segment index -> workspace id ("multiview" is an action)
    QToolButton* m_recBtn = nullptr;
    HealthStrip* m_health = nullptr;
    QTimer* m_msgTimer = nullptr;
    // Remote display (X11 forwarding): throttled picture, see setupRemoteDisplay()
    void setupRemoteDisplay();
    bool m_remote = false;
    int m_remoteFps = 15;
    int m_remoteW = 0;
    qint64 m_remoteLastMs = 0;

    WorkspaceManager* m_ws = nullptr;
    QMenu* m_wsMenu = nullptr;
    QList<QAction*> m_wsBuiltinActs;
    QPointer<QActionGroup> m_wsGroup;   // rebuilt with the workspace menu
    QPointer<QMenu> m_wsDeleteMenu;
    QPointer<MultiviewWindow> m_mv;

    QAction *m_actOpen = nullptr, *m_actOpenUrl = nullptr, *m_actOpenAdvanced = nullptr, *m_actPlay = nullptr,
            *m_actStop = nullptr, *m_actRec = nullptr, *m_actSnap = nullptr, *m_actCopyFrame = nullptr,
            *m_actBurnIn = nullptr, *m_actReopen = nullptr, *m_actFullscreen = nullptr, *m_actExitFs = nullptr,
            *m_actMute = nullptr, *m_actVolUp = nullptr, *m_actVolDown = nullptr, *m_actBack = nullptr,
            *m_actFwd = nullptr, *m_actShuttleJ = nullptr, *m_actShuttleK = nullptr, *m_actShuttleL = nullptr,
            *m_actFrameBack = nullptr, *m_actFrameFwd = nullptr, *m_actSettings = nullptr, *m_actMultiview = nullptr;
    QMenu* m_recentMenu = nullptr;       // under the toolbar Open button
    QMenu* m_recentMenuFile = nullptr;   // File menu (a QMenu cannot live in two native menus on macOS)
    QMenu* m_deintMenu = nullptr;
    CommandPalette* m_palette = nullptr;
    QAction* m_actPalette = nullptr;
    QMenu* m_overlayMenu = nullptr;
    QMenu* m_hudMenu = nullptr;
    QMap<QString, QAction*> m_overlayActs;   // stable id -> overlay toggle
    QString m_formatLine;                    // "1920x1080 25 fps | h264 ..." (also used by snapshot burn-in)
    bool m_openHwaccel = true;

    bool m_fullscreenVideo = false;
    QByteArray m_preFsState;
    bool m_preFsMaximized = false;
    int m_preFsPage = 0;

    lp::MediaInfo m_info;
    lp::PlayerStats m_stats;
    lp::PlayerState m_state = lp::PlayerState::Idle;
    std::vector<double> m_keyPts;                 // keyframe pts seen so far (HUD ticks, replayed once info arrives)
    std::vector<lp::AnalysisEvent> m_scteEvts;    // SCTE-35 cues seen so far (HUD ticks)
    std::vector<lp::AnalysisEvent> m_pendingScte; // cues read ahead of playback, shown at their splice pts
    bool m_paused = false;
    int m_stepOsd = 0;                  // frame step in flight: OSD shown when its frame arrives (-1 / +1)
    bool m_live = true;
    bool m_reconnecting = false;
    double m_duration = NAN;
    double m_offset = NAN;
    double m_volume = 0.8;
    QString m_trDetail1, m_trDetail2;   // TR 101 290 tooltips for the health strip
    double m_loudTarget = -23.0;   // cached SettingsDialog::loudnessTargetLufs()
    bool m_muted = false;
    QString m_currentUrl;
};
