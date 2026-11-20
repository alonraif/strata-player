#pragma once
#include <QMainWindow>
#include <QByteArray>
#include <QStringList>
#include <QMap>
#include <vector>
#include "core/Player.h"

class AudioMetersPanel;
class EventLogView;
class GraphsView;
class InspectorPanel;
class OpenSourceDialog;
class PlayerBridge;
class QAction;
class QComboBox;
class QDockWidget;
class QLabel;
class QMenu;
struct SessionData;
class QSlider;
class QTabWidget;
class QToolButton;
class RecorderPanel;
class ReportView;
class ScopesPanel;
class TimelineWidget;
class TsAnalyzerView;
class VideoWidget;
class MultiviewWindow;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    void openSource(const QString& url, const lp::OpenOptions* opts = nullptr);
    void setCurrentTab(int i);
    void startRecordingTo(const QString& dir);   // used by --record-dir (automated testing)
    bool snapshot(bool toClipboard);             // S / toolbar; also used by self tests
    bool saveSessionTo(const QString& path, QString* err = nullptr);
    bool loadSessionFrom(const QString& path, QString* err = nullptr);
    void showShortcuts();
    MainWindow* newWindow();
    MultiviewWindow* openMultiviewer();          // File > Multiviewer (Ctrl+M)                     // independent window with its own Player

protected:
    void closeEvent(QCloseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    void showScteBadge(const lp::AnalysisEvent& ev);
    std::vector<lp::AnalysisEvent> m_pendingScte; // cues read ahead of playback, shown at their splice pts
    void buildUi();
    void buildMenus();
    void buildToolbar();
    void buildDocks();
    void applyStyle();

    void openFileDialog();
    void openUrlDialog();
    void openFromCombo();
    void togglePlay();
    void stopPlayback();
    void seekRelative(double dt);
    void toggleRecord();
    void toggleFullscreen();
    void resetLayout();
    void showAbout();
    void exportReport();
    void refreshReport();
    void saveLayout();
    void restoreLayout();
    void addHistory(const QString& s);
    void rebuildRecentMenu();
    void updateTransportUi();
    void applySettings();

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
    void onSeekReleased();

    PlayerBridge* m_bridge = nullptr;
    VideoWidget* m_video = nullptr;
    QString comboUrl() const;
    QTabWidget* m_tabs = nullptr;
    TsAnalyzerView* m_ts = nullptr;
    GraphsView* m_graphs = nullptr;
    ReportView* m_report = nullptr;
    InspectorPanel* m_inspector = nullptr;
    TimelineWidget* m_timeline = nullptr;
    ScopesPanel* m_scopes = nullptr;
    AudioMetersPanel* m_meters = nullptr;
    EventLogView* m_events = nullptr;
    RecorderPanel* m_recorder = nullptr;
    QDockWidget *m_dInspector, *m_dTimeline, *m_dScopes, *m_dMeters, *m_dEvents, *m_dRecorder;
    std::vector<QDockWidget*> m_docks;

    QComboBox* m_src = nullptr;
    QAction *m_actPlay, *m_actStop, *m_actRec, *m_actOpen;
    QLabel *m_liveBadge, *m_recBadge;
    QSlider *m_volume, *m_seek;
    QLabel *m_posLabel, *m_durLabel;
    QMenu* m_recentMenu = nullptr;
    QLabel *m_stBitrate, *m_stFrames, *m_stSync, *m_stHw, *m_stMsg;

    QAction *m_actSnap = nullptr, *m_actCopyFrame = nullptr, *m_actBurnIn = nullptr, *m_actReopen = nullptr;
    QMap<QString, QAction*> m_overlayActs;   // stable id -> View menu toggle
    QString m_formatLine;                    // "1920x1080 25 fps | h264 ..." (also used by snapshot burn-in)
    bool m_openHwaccel = true;

    QByteArray m_defaultState;
    bool m_fullscreenVideo = false;
    QByteArray m_preFsState;
    bool m_preFsMaximized = false;

    lp::MediaInfo m_info;
    lp::PlayerStats m_stats;
    lp::PlayerState m_state = lp::PlayerState::Idle;
    bool m_paused = false;
    bool m_live = true;
    double m_duration = NAN;
    bool m_seeking = false;
    QString m_currentUrl;
    QString m_userStopped;
    bool m_wasRecording = false;
};
