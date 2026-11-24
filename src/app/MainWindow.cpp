#include "MainWindow.h"
#include "WindowFit.h"
#include "panel_common.h"
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QPalette>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QSet>
#include <QSettings>
#include <functional>
#include <tuple>
#include <QStackedWidget>
#include <QScrollArea>
#include <QStatusBar>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include "AudioMetersPanel.h"
#include "EventLogView.h"
#include "GraphsView.h"
#include "InspectorPanel.h"
#include "MultiviewWindow.h"
#include "AboutDialog.h"
#include "OpenSourceDialog.h"
#include "PlayerBridge.h"
#include "RecorderPanel.h"
#include "ReportView.h"
#include "ScopesPanel.h"
#include "SessionManager.h"
#include "SettingsDialog.h"
#include "ShortcutsDialog.h"
#include "SnapshotExporter.h"
#include "TimelineWidget.h"
#include "TsAnalyzerView.h"
#include "VideoWidget.h"
#include "RemoteDisplay.h"
#include <QDateTime>
#include "WorkspaceManager.h"
#include "theme/Format.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/DockTitleBar.h"
#include "widgets/HealthStrip.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"
#include "widgets/SourcePill.h"
#include "widgets/CommandPalette.h"
#include "widgets/Toast.h"
#include "widgets/TransportHud.h"

namespace {
const int kLayoutVersion = 4;

// Credentials (SRT passphrase, RTMP stream key, user:pass@...) never reach the screen/report.
QString redacted(const QString& url) { return QString::fromStdString(lp::redactUrl(url.toStdString())); }

// Tooltip "Text (Shortcut)" for an action, from its text and shortcut.
void decorate(QAction* a, const QString& icon, const QString& tip = {}) {
    if (!icon.isEmpty()) a->setIcon(Icons::get(icon));
    a->setToolTip(IconButton::tooltipWithShortcut(tip.isEmpty() ? a->text() : tip, a->shortcut()));
}

// Window-wide drop highlight shown while a file/URL is dragged over the window.
class DropOverlay : public QWidget {
public:
    explicit DropOverlay(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        const Theme::Tokens& t = Theme::tok();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor wash = t.bg0;
        wash.setAlphaF(0.55f);
        p.fillRect(rect(), wash);
        const QRectF r = QRectF(rect()).adjusted(12.5, 12.5, -12.5, -12.5);
        QColor fill = t.accent;
        fill.setAlphaF(0.10f);
        p.setBrush(fill);
        p.setPen(QPen(t.accent, 2, Qt::DashLine));
        p.drawRoundedRect(r, Theme::rLg + 6, Theme::rLg + 6);
        const int ip = 56;
        const QPointF c = r.center();
        p.drawPixmap(QPointF(c.x() - ip / 2.0, c.y() - ip - 4), Icons::pixmap(QStringLiteral("download"), ip, Theme::onVideo(), devicePixelRatioF()));
        p.setPen(Theme::onVideo());
        p.setFont(Theme::font(Theme::FontRole::Display));
        p.drawText(QRectF(r.left(), c.y() + 8, r.width(), 32), Qt::AlignCenter, MainWindow::tr("Drop to open"));
        p.setFont(Theme::font(Theme::FontRole::Body));
        p.setPen(Theme::onVideo(0.75));
        p.drawText(QRectF(r.left(), c.y() + 44, r.width(), 22), Qt::AlignCenter, MainWindow::tr("Media file, folder item or stream URL"));
    }
};

bool isTextOrTable(QWidget* f) {
    if (!f) return false;
    if (qobject_cast<QLineEdit*>(f) || qobject_cast<QTextEdit*>(f) || qobject_cast<QPlainTextEdit*>(f) ||
        qobject_cast<QAbstractSpinBox*>(f) || qobject_cast<QAbstractItemView*>(f))
        return true;
    if (auto* cb = qobject_cast<QComboBox*>(f)) return cb->isEditable();
    return false;
}

QString trDetail(const lp::Tr101290Counters& c, bool p1) {
    QStringList l;
    auto add = [&l](const char* n, uint64_t v) { if (v) l << QStringLiteral("%1: %2").arg(QLatin1String(n)).arg(v); };
    if (p1) {
        add("TS sync loss", c.tsSyncLoss); add("Sync byte error", c.syncByteError); add("PAT error", c.patError);
        add("Continuity count error", c.continuityCountError); add("PMT error", c.pmtError); add("PID error", c.pidError);
    } else {
        add("Transport error", c.transportError); add("CRC error", c.crcError); add("PCR repetition", c.pcrRepetitionError);
        add("PCR discontinuity", c.pcrDiscontinuityError); add("PCR accuracy", c.pcrAccuracyError); add("PTS error", c.ptsError);
        add("CAT error", c.catError);
    }
    return l.join('\n');
}
} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("Strata Player"));
    setAcceptDrops(true);
    resize(WindowFit::defaultSize(screen(), QSize(1500, 920)));
#ifdef Q_OS_MACOS
    setUnifiedTitleAndToolBarOnMac(true);
#endif
    m_bridge = new PlayerBridge(this);
    {
        QSettings st;
        m_volume = std::clamp(st.value("volume", 80).toInt(), 0, 100) / 100.0;
        m_muted = st.value("muted", false).toBool();
    }
    buildUi();
    buildDocks();
    buildActions();
    buildToolbar();
    buildMenus();
    buildWorkspaces();

    connect(m_bridge, &PlayerBridge::stateChanged, this, &MainWindow::onState);
    connect(m_bridge, &PlayerBridge::infoChanged, this, &MainWindow::onInfo);
    connect(m_bridge, &PlayerBridge::frameReady, this, &MainWindow::onFrame);
    connect(m_bridge, &PlayerBridge::eventReceived, this, &MainWindow::onEvent);
    connect(m_bridge, &PlayerBridge::packetsReady, this, &MainWindow::onPackets);
    connect(m_bridge, &PlayerBridge::statsUpdated, this, &MainWindow::onStats);
    connect(m_bridge, &PlayerBridge::recordingUpdated, this, &MainWindow::onRecording);
    connect(m_bridge, &PlayerBridge::tsSnapshotUpdated, this, &MainWindow::onTsSnapshot);
    connect(m_bridge, &PlayerBridge::metersUpdated, this, [this](const lp::MeterSnapshot& m) {
        if (m_dMeters->isVisible()) m_meters->setSnapshot(m);
        m_health->setLoudness(m.integratedLufs, m_loudTarget);
    });
    // Timeline / TS analyzer / event log all speak stream-timeline pts.
    auto seekPts = [this](double pts) { if (m_bridge->isOpen() && !m_live) m_bridge->player().seekPts(pts); };
    connect(m_timeline, &TimelineWidget::seekRequested, this, seekPts);
    connect(m_ts, &TsAnalyzerView::seekRequested, this, seekPts);
    connect(m_ts, &TsAnalyzerView::checksAcknowledged, this, [this] {
        m_health->setTr101290(m_ts->acknowledgedCount(1), m_ts->acknowledgedCount(2), true, m_trDetail1, m_trDetail2);
    });
    connect(m_events, &EventLogView::seekRequested, this, seekPts);
    connect(m_ts, &TsAnalyzerView::checkActivated, this, [this](const QString& check) {
        m_events->setCheckFilter(check);
        m_dEvents->show();
        m_dEvents->raise();
    });
    connect(m_recorder, &RecorderPanel::startRequested, this, &MainWindow::toggleRecord);
    connect(m_recorder, &RecorderPanel::stopRequested, this, &MainWindow::toggleRecord);
    connect(m_report, &ReportView::refreshRequested, this, &MainWindow::refreshReport);
    connect(m_meters, &AudioMetersPanel::resetLoudnessRequested, this, [this] { m_bridge->player().resetLoudness(); });

    QSettings s;
    const bool restored = s.contains("window/geometry") && restoreGeometry(s.value("window/geometry").toByteArray());
    const QString saved = m_ws->savedCurrent();
    setWorkspace(m_ws->contains(saved) ? saved : QStringLiteral("watch"));
    // Geometry may come from another (bigger) display, or the default may exceed a small laptop screen:
    // keep the whole window, title bar to bottom edge, inside the area not covered by menu bar / Dock / taskbar.
    WindowFit::clampToScreen(this, !restored);
    WindowFit::install(this);
    {   // preferences window: every change applies immediately
        auto& nb = SettingsDialog::notifier();
        connect(&nb, &SettingsNotifier::changed, this, &MainWindow::applySettings);
        connect(&nb, &SettingsNotifier::overlayChanged, this, [this](const QString& id, bool on) {
            if (QAction* a = m_overlayActs.value(id)) a->setChecked(on);
        });
        connect(&nb, &SettingsNotifier::deinterlaceChanged, this, [this](int mode) {
            for (QAction* a : m_deintMenu->actions()) a->setChecked(a->data().isValid() && a->data().toInt() == mode);
            if (m_bridge->isOpen()) m_bridge->player().setDeinterlace(mode);
        });
        connect(&nb, &SettingsNotifier::recorderChanged, this, [this] {
            m_recorder->applySettings(SettingsDialog::recordDir(), SettingsDialog::recordSplitMB(), m_recorder->preroll());
        });
        m_loudTarget = SettingsDialog::loudnessTargetLufs();
        connect(&nb, &SettingsNotifier::audioChanged, this, [this] {
            m_loudTarget = SettingsDialog::loudnessTargetLufs();   // cached: the meters signal arrives at 10 Hz
            m_meters->reloadSettings();
        });
    }
    setupCommandPalette();
    applySettings();
    applyVolume();
    updateTransportUi();
    qApp->installEventFilter(this);
    m_video->setFocus(Qt::OtherFocusReason);   // keep focus rings off toolbar controls at start
}

MainWindow::~MainWindow() {
    // PlayerBridge (child) joins the core threads in its destructor.
}

// ---- construction -------------------------------------------------------------------------------

namespace {
// A stack whose size hints follow the visible page only. QStackedWidget reports the largest minimum of ALL
// pages, so the dense TS analyzer / Graphs pages would force a huge window even in the Watch workspace.
class CurrentPageStack : public QStackedWidget {
public:
    CurrentPageStack() {
        connect(this, &QStackedWidget::currentChanged, this, [this] { updateGeometry(); });
    }
    QSize sizeHint() const override { return currentWidget() ? currentWidget()->sizeHint() : QStackedWidget::sizeHint(); }
    QSize minimumSizeHint() const override {
        return currentWidget() ? currentWidget()->minimumSizeHint() : QStackedWidget::minimumSizeHint();
    }
};

// Dense pages scroll instead of imposing their full minimum on the window (small laptop screens).
QScrollArea* scrollPage(QWidget* page) {
    auto* sa = new QScrollArea;
    sa->setWidget(page);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->setAutoFillBackground(true);
    sa->setBackgroundRole(QPalette::Window);
    sa->viewport()->setAutoFillBackground(true);
    sa->viewport()->setBackgroundRole(QPalette::Window);
    sa->setMinimumSize(320, 200);
    return sa;
}
} // namespace

void MainWindow::buildUi() {
    m_pages = new CurrentPageStack;
    // Player page: the video surface with the transport HUD floating over it.
    m_video = new VideoWidget;
    m_video->setAcceptDrops(false);          // the window handles drops (with the drop overlay)
    m_video->setEmptyStateEnabled(true);
    m_video->setMinimumSize(320, 180);   // docks may squeeze the video, but never make it vanish
    m_video->setRecentSources(QSettings().value("history").toStringList());
    m_hud = new TransportHud(m_video);
    m_hud->setVolume(m_volume);
    m_hud->setMuted(m_muted);
    m_pages->addWidget(m_video);
    m_ts = new TsAnalyzerView;
    m_graphs = new GraphsView;
    m_report = new ReportView;
    m_pages->addWidget(scrollPage(m_ts));
    m_pages->addWidget(scrollPage(m_graphs));
    m_pages->addWidget(m_report);
    for (QWidget* pg : {static_cast<QWidget*>(m_ts), static_cast<QWidget*>(m_graphs)}) {   // opaque gutters (see buildDocks)
        pg->setAutoFillBackground(true);
        pg->setBackgroundRole(QPalette::Window);
    }

    // Secondary page selector (Analyze / TS workspaces): replaces the old tab bar.
    m_pageBar = new QWidget;
    m_pageBar->setObjectName(QStringLiteral("pageBar"));
    m_pageBar->setAttribute(Qt::WA_StyledBackground);
    auto* pb = new QHBoxLayout(m_pageBar);
    pb->setContentsMargins(Theme::s2, Theme::s1 + 2, Theme::s2, Theme::s1 + 2);
    m_pageSeg = new Segmented;
    m_pageSeg->setAccessibleName(tr("Central view"));
    m_pageSeg->addItem(tr("Video"), QStringLiteral("monitor-play"));
    m_pageSeg->addItem(tr("TS analyzer"), QStringLiteral("layout-grid"));
    m_pageSeg->addItem(tr("Graphs"), QStringLiteral("chart-column"));
    m_pageSeg->addItem(tr("Report"), QStringLiteral("file-text"));
    m_pageSeg->setCurrentIndex(0);
    pb->addWidget(m_pageSeg);
    pb->addStretch(1);
    auto restylePageBar = [this] {
        m_pageBar->setStyleSheet(QStringLiteral("#pageBar { background: %1; border-bottom: 1px solid %2; }")
                                     .arg(Theme::tok().bg1.name(), Theme::tok().stroke.name()));
    };
    restylePageBar();
    connect(&Theme::instance(), &Theme::changed, this, restylePageBar);
    connect(m_pageSeg, &Segmented::currentChanged, this, [this](int i) { setPage(i); });

    auto* central = new QWidget;
    auto* cl = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);
    cl->addWidget(m_pageBar);
    cl->addWidget(m_pages, 1);
    setCentralWidget(central);

    connect(m_video, &VideoWidget::doubleClicked, this, &MainWindow::toggleFullscreen);
    connect(m_video, &VideoWidget::openFileRequested, this, &MainWindow::openFileDialog);
    connect(m_video, &VideoWidget::openStreamRequested, this, [this] { m_pill->showPopover(); });
    connect(m_video, &VideoWidget::recentSourceActivated, this, [this](const QString& u) { openSource(u); });

    connect(m_hud, &TransportHud::playPauseClicked, this, &MainWindow::togglePlay);
    connect(m_hud, &TransportHud::stepRequested, this, &MainWindow::seekRelative);
    connect(m_hud, &TransportHud::frameStepRequested, this, &MainWindow::stepFrame);
    m_hud->setFrameStepAvailable(true);
    connect(m_hud, &TransportHud::seekRequested, this, &MainWindow::seekTo);
    connect(m_hud, &TransportHud::fullscreenClicked, this, &MainWindow::toggleFullscreen);
    connect(m_hud, &TransportHud::jumpToLiveClicked, this, [this] {
        if (m_paused) togglePlay();
        else m_video->showOsd(QStringLiteral("radio"), tr("Live"));
    });
    connect(m_hud, &TransportHud::volumeChanged, this, [this](double v) {
        m_volume = v;
        QSettings().setValue("volume", int(std::round(v * 100)));
        applyVolume();
    });
    connect(m_hud, &TransportHud::muteToggled, this, [this](bool m) { setMuted(m); });
    {
        const int tm = QSettings().value("hud/timeMode", 0).toInt();
        m_hud->setTimeMode(TransportHud::TimeMode(std::clamp(tm, 0, 2)));
        connect(m_hud, &TransportHud::timeModeChanged, this, [](TransportHud::TimeMode m) { QSettings().setValue("hud/timeMode", int(m)); });
    }

    // Health strip replaces the status bar text.
    m_health = new HealthStrip;
    statusBar()->setSizeGripEnabled(false);
    statusBar()->setContentsMargins(0, 0, 0, 0);
    statusBar()->setStyleSheet(QStringLiteral("QStatusBar { border: none; padding: 0; } QStatusBar::item { border: none; }"));
    statusBar()->addWidget(m_health, 1);
    connect(m_health, &HealthStrip::itemClicked, this, [this](HealthStrip::Item it) {
        if (it == HealthStrip::Item::P1 || it == HealthStrip::Item::P2) setWorkspace(QStringLiteral("ts"));
        else if (it == HealthStrip::Item::Loudness) setWorkspace(QStringLiteral("audio"));
        else if (it == HealthStrip::Item::Signal) { m_dEvents->show(); m_dEvents->raise(); }
    });
    m_msgTimer = new QTimer(this);
    m_msgTimer->setSingleShot(true);
    connect(m_msgTimer, &QTimer::timeout, this, [this] { m_health->setMessage(m_formatLine); });

    m_dropOverlay = new DropOverlay(this);
    setupRemoteDisplay();
}

// Remote display (ssh -X): "Remote display" chip, display fps cap, decoder output capped to the video width.
void MainWindow::setupRemoteDisplay() {
    m_remote = remotedisplay::active();
    if (!m_remote) return;
    auto* chip = new Chip(tr("Remote display"), Chip::Kind::Info);
    chip->setIconName(QStringLiteral("radio"));
    chip->setToolTip(tr("This window is shown over a remote display (SSH / X11 forwarding).\n"
                        "To keep it responsive the picture is limited to the window size and a maximum frame rate "
                        "(Settings > Playback > Remote display max fps). Audio meters and analysis are not affected.\n"
                        "Set LP_REMOTE_DISPLAY=0 to turn this off."));
    statusBar()->addPermanentWidget(chip);
    auto* t = new QTimer(this);   // follows docks / window resizes
    t->setInterval(700);
    connect(t, &QTimer::timeout, this, [this] {
        const int w = remotedisplay::outputWidthFor(int(m_video->width() * devicePixelRatioF()));
        if (w == m_remoteW) return;
        m_remoteW = w;
        if (m_bridge->isOpen()) m_bridge->player().setMaxOutputWidth(w);
    });
    t->start();
}

void MainWindow::buildDocks() {
    auto mk = [this](const QString& title, const QString& name, const QString& icon, QWidget* w, Qt::DockWidgetArea area) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        // Opaque content: a dock's unpainted gaps otherwise show through as black (seen in light theme and in
        // widget grabs, since the GL video surface makes the window composite through RHI).
        w->setAutoFillBackground(true);
        w->setBackgroundRole(QPalette::Window);
        d->setWidget(w);
        addDockWidget(area, d);
        DockTitleBar::install(d);
        QAction* ta = d->toggleViewAction();
        ta->setIcon(Icons::get(icon));
        m_docks.push_back(d);
        return d;
    };
    m_inspector = new InspectorPanel;
    m_timeline = new TimelineWidget;
    m_scopes = new ScopesPanel;
    m_meters = new AudioMetersPanel;
    m_events = new EventLogView;
    m_recorder = new RecorderPanel;
    m_dInspector = mk(tr("Inspector"), "dock.inspector", "info", m_inspector, Qt::RightDockWidgetArea);
    m_dMeters = mk(tr("Audio meters"), "dock.meters", "audio-lines", m_meters, Qt::RightDockWidgetArea);
    m_dRecorder = mk(tr("Recorder"), "dock.recorder", "circle-dot", m_recorder, Qt::RightDockWidgetArea);
    m_dTimeline = mk(tr("Timeline"), "dock.timeline", "chart-column", m_timeline, Qt::BottomDockWidgetArea);
    m_dScopes = mk(tr("Scopes"), "dock.scopes", "activity", m_scopes, Qt::BottomDockWidgetArea);
    m_dEvents = mk(tr("Event log"), "dock.events", "list", m_events, Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    setDockOptions(QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AnimatedDocks);
    for (auto* d : m_docks) d->hide();   // the workspace decides what is visible
}

void MainWindow::buildActions() {
    m_actOpen = new QAction(tr("Open file…"), this);
    m_actOpen->setShortcut(QKeySequence::Open);
    decorate(m_actOpen, "folder-open", tr("Open file"));
    connect(m_actOpen, &QAction::triggered, this, &MainWindow::openFileDialog);

    m_actOpenUrl = new QAction(tr("Open stream URL…"), this);
    m_actOpenUrl->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
    decorate(m_actOpenUrl, "link", tr("Open stream URL"));
    connect(m_actOpenUrl, &QAction::triggered, this, [this] { m_pill->showPopover(); });

    m_actOpenAdvanced = new QAction(tr("Open stream (advanced)…"), this);
    m_actOpenAdvanced->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
    decorate(m_actOpenAdvanced, "sliders-horizontal");
    connect(m_actOpenAdvanced, &QAction::triggered, this, [this] { openUrlDialog(m_currentUrl); });

    m_actPlay = new QAction(tr("Play"), this);
    m_actPlay->setShortcut(Qt::Key_Space);
    decorate(m_actPlay, "play");
    connect(m_actPlay, &QAction::triggered, this, &MainWindow::togglePlay);

    m_actStop = new QAction(tr("Stop"), this);
    m_actStop->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Period));
    decorate(m_actStop, "square");
    connect(m_actStop, &QAction::triggered, this, &MainWindow::stopPlayback);

    m_actBack = new QAction(tr("Back 5 s"), this);
    m_actBack->setShortcut(Qt::Key_Left);
    decorate(m_actBack, "rewind");
    connect(m_actBack, &QAction::triggered, this, [this] { seekRelative(-5); });
    m_actFwd = new QAction(tr("Forward 5 s"), this);
    m_actFwd->setShortcut(Qt::Key_Right);
    decorate(m_actFwd, "fast-forward");
    connect(m_actFwd, &QAction::triggered, this, [this] { seekRelative(5); });
    m_actFrameBack = new QAction(tr("Previous frame"), this);
    m_actFrameBack->setShortcut(Qt::Key_Comma);
    decorate(m_actFrameBack, "step-back");
    connect(m_actFrameBack, &QAction::triggered, this, [this] { stepFrame(-1); });
    m_actFrameFwd = new QAction(tr("Next frame"), this);
    m_actFrameFwd->setShortcut(Qt::Key_Period);
    decorate(m_actFrameFwd, "step-forward");
    connect(m_actFrameFwd, &QAction::triggered, this, [this] { stepFrame(1); });

    // J / K / L: shuttle back / pause / play (L while playing = forward 5 s; the core has no reverse play)
    m_actShuttleJ = new QAction(tr("Shuttle back (5 s)"), this);
    m_actShuttleJ->setShortcut(Qt::Key_J);
    decorate(m_actShuttleJ, "rewind");
    connect(m_actShuttleJ, &QAction::triggered, this, [this] { seekRelative(-5); });
    m_actShuttleK = new QAction(tr("Pause / play"), this);
    m_actShuttleK->setShortcut(Qt::Key_K);
    decorate(m_actShuttleK, "pause");
    connect(m_actShuttleK, &QAction::triggered, this, &MainWindow::togglePlay);
    m_actShuttleL = new QAction(tr("Play / shuttle forward (5 s)"), this);
    m_actShuttleL->setShortcut(Qt::Key_L);
    decorate(m_actShuttleL, "fast-forward");
    connect(m_actShuttleL, &QAction::triggered, this, [this] {
        if (!m_bridge->isOpen() || m_paused) togglePlay();
        else seekRelative(5);
    });

    m_actVolUp = new QAction(tr("Volume up"), this);
    m_actVolUp->setShortcut(Qt::Key_Up);
    decorate(m_actVolUp, "volume-2");
    connect(m_actVolUp, &QAction::triggered, this, [this] { changeVolume(0.05); });
    m_actVolDown = new QAction(tr("Volume down"), this);
    m_actVolDown->setShortcut(Qt::Key_Down);
    decorate(m_actVolDown, "volume-1");
    connect(m_actVolDown, &QAction::triggered, this, [this] { changeVolume(-0.05); });
    m_actMute = new QAction(tr("Mute"), this);
    m_actMute->setShortcut(Qt::Key_M);
    m_actMute->setCheckable(true);
    m_actMute->setChecked(m_muted);
    decorate(m_actMute, "volume-x");
    connect(m_actMute, &QAction::triggered, this, [this](bool on) { setMuted(on); });

    m_actFullscreen = new QAction(tr("Fullscreen video"), this);
    m_actFullscreen->setShortcut(Qt::Key_F);
    decorate(m_actFullscreen, "maximize");
    connect(m_actFullscreen, &QAction::triggered, this, &MainWindow::toggleFullscreen);
    m_actExitFs = new QAction(tr("Exit fullscreen"), this);
    m_actExitFs->setShortcut(Qt::Key_Escape);
    m_actExitFs->setEnabled(false);
    decorate(m_actExitFs, "minimize");
    connect(m_actExitFs, &QAction::triggered, this, [this] { if (m_fullscreenVideo) toggleFullscreen(); });

    m_actRec = new QAction(tr("Start recording"), this);
    m_actRec->setShortcut(Qt::Key_R);
    m_actRec->setCheckable(true);
    m_actRec->setIcon(Icons::get(QStringLiteral("circle"), Icons::Role::Err));
    m_actRec->setToolTip(IconButton::tooltipWithShortcut(tr("Start / stop recording"), m_actRec->shortcut()));
    connect(m_actRec, &QAction::triggered, this, [this] { toggleRecord(); });

    m_actSnap = new QAction(tr("Snapshot"), this);
    m_actSnap->setShortcut(Qt::Key_S);
    decorate(m_actSnap, "camera", tr("Save current frame as PNG"));
    connect(m_actSnap, &QAction::triggered, this, [this] { snapshot(false); });
    m_actCopyFrame = new QAction(tr("Copy frame to clipboard"), this);
    m_actCopyFrame->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    decorate(m_actCopyFrame, "clipboard-copy");
    connect(m_actCopyFrame, &QAction::triggered, this, [this] { snapshot(true); });
    m_actBurnIn = new QAction(tr("Snapshot with info burn-in"), this);
    m_actBurnIn->setCheckable(true);
    m_actBurnIn->setChecked(QSettings().value("snapshot/burnIn", true).toBool());
    connect(m_actBurnIn, &QAction::toggled, this, [](bool b) { QSettings().setValue("snapshot/burnIn", b); });

    m_actSettings = new QAction(tr("Settings…"), this);
    m_actSettings->setShortcut(QKeySequence::Preferences);
    m_actSettings->setMenuRole(QAction::PreferencesRole);
    decorate(m_actSettings, "settings", tr("Settings"));
    connect(m_actSettings, &QAction::triggered, this, [this] {
        SettingsDialog::showSettings(this, [this] { showShortcuts(); });
    });

    m_actMultiview = new QAction(tr("Multiviewer…"), this);
    m_actMultiview->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    decorate(m_actMultiview, "grid-2x2", tr("Multiviewer"));
    connect(m_actMultiview, &QAction::triggered, this, [this] { openMultiviewer(); });

    QAction* insp = m_dInspector->toggleViewAction();
    insp->setShortcut(Qt::Key_I);
    insp->setIcon(Icons::get(QStringLiteral("panel-right")));
    insp->setToolTip(IconButton::tooltipWithShortcut(tr("Inspector"), insp->shortcut()));
    for (auto* d : m_docks) {
        QAction* ta = d->toggleViewAction();
        if (ta != insp) ta->setToolTip(IconButton::tooltipWithShortcut(d->windowTitle(), ta->shortcut()));
    }

    // Deinterlace (Playback menu + HUD options)
    m_deintMenu = new QMenu(tr("Deinterlace"), this);
    m_deintMenu->setIcon(Icons::get(QStringLiteral("scan")));
    auto* grp = new QActionGroup(this);
    const int cur = SettingsDialog::deinterlace();
    const std::pair<QString, int> modes[] = {{tr("Auto (interlaced frames only)"), -1}, {tr("Off"), 0}, {tr("Always"), 1}};
    for (const auto& [label, mode] : modes) {
        QAction* a = m_deintMenu->addAction(label);
        a->setCheckable(true);
        a->setChecked(mode == cur);
        a->setData(mode);
        grp->addAction(a);
        const int md = mode;
        connect(a, &QAction::triggered, this, [this, md] {
            SettingsDialog::setDeinterlace(md);
            if (m_bridge->isOpen()) m_bridge->player().setDeinterlace(md);   // applies live
        });
    }

    // Overlay toggles, stored under stable ids ("overlay/<id>"), never translated labels.
    m_overlayMenu = new QMenu(tr("Overlays"), this);
    m_overlayMenu->setIcon(Icons::get(QStringLiteral("eye")));
    auto addTog = [this](const QString& id, const QString& text, const char* legacyLabel, bool on, auto setter) {
        QAction* x = m_overlayMenu->addAction(text);
        m_overlayActs[id] = x;
        x->setCheckable(true);
        QSettings s;
        const QString key = QStringLiteral("overlay/") + id;
        if (!s.contains(key) && s.contains(QStringLiteral("overlay/") + QLatin1String(legacyLabel)))   // pre-4 builds
            s.setValue(key, s.value(QStringLiteral("overlay/") + QLatin1String(legacyLabel)));
        const bool v = s.value(key, on).toBool();
        x->setChecked(v);
        setter(v);
        connect(x, &QAction::toggled, this, [setter, key](bool b) { QSettings().setValue(key, b); setter(b); });
    };
    addTog("timecode", tr("Timecode"), "Overlay: timecode", true, [this](bool b) { m_video->setShowTimecode(b); });
    addTog("scte", tr("SCTE-35 badge"), "Overlay: SCTE-35 badge", true, [this](bool b) { m_video->setShowScte(b); });
    addTog("captions", tr("Captions"), "Overlay: captions", true, [this](bool b) { m_video->setShowCaptions(b); });
    addTog("format", tr("Format"), "Overlay: format", true, [this](bool b) { m_video->setShowFormat(b); });
    m_overlayMenu->addSeparator();
    addTog("safeAreas", tr("Safe areas"), "Safe areas", false, [this](bool b) { m_video->setSafeArea(b); });
    addTog("centerCross", tr("Center cross"), "Center cross", false, [this](bool b) { m_video->setCenterCross(b); });

    m_hudMenu = new QMenu(this);
    m_hudMenu->addMenu(m_deintMenu);
    m_hudMenu->addMenu(m_overlayMenu);
    m_hudMenu->addSeparator();
    m_hudMenu->addAction(m_actSnap);
    m_hudMenu->addAction(m_actCopyFrame);
    m_hud->setOptionsMenu(m_hudMenu);

    // Window-scoped shortcuts that also work in fullscreen (menu bar hidden)
    for (QAction* a : {m_actPlay, m_actStop, m_actBack, m_actFwd, m_actFrameBack, m_actFrameFwd, m_actShuttleJ, m_actShuttleK, m_actShuttleL, m_actVolUp,
                       m_actVolDown, m_actMute, m_actFullscreen, m_actExitFs, m_actRec, m_actSnap, m_actCopyFrame})
        addAction(a);
}

void MainWindow::buildToolbar() {
    auto* tb = addToolBar(tr("Main"));
    tb->setObjectName("toolbar.main");
    tb->setMovable(false);
    tb->setFloatable(false);
    tb->setIconSize(QSize(Theme::iconMd, Theme::iconMd));
    tb->toggleViewAction()->setVisible(false);

    auto* bar = new QWidget;
    bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* grid = new QGridLayout(bar);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(Theme::s3);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(2, 1);

    // left: Open ▾ + source pill
    auto* left = new QHBoxLayout;
    left->setSpacing(Theme::s2);
    auto* openBtn = new QToolButton;
    openBtn->setDefaultAction(m_actOpen);
    openBtn->setText(tr("Open"));
    openBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    openBtn->setPopupMode(QToolButton::MenuButtonPopup);
    openBtn->setToolTip(m_actOpen->toolTip());
    openBtn->setFont(Theme::font(Theme::FontRole::Body));
    auto* openMenu = new QMenu(openBtn);
    openMenu->addAction(m_actOpen);
    openMenu->addAction(m_actOpenUrl);
    openMenu->addAction(m_actOpenAdvanced);
    openMenu->addSeparator();
    m_recentMenu = openMenu->addMenu(Icons::get(QStringLiteral("history")), tr("Recent"));
    openBtn->setMenu(openMenu);
    connect(m_actOpen, &QAction::changed, openBtn, [openBtn] { openBtn->setText(MainWindow::tr("Open")); });
    left->addWidget(openBtn);
    m_pill = new SourcePill;
    m_pill->setHistory(QSettings().value("history").toStringList());
    connect(m_pill, &SourcePill::openRequested, this, [this](const QString& u) { openSource(u); });
    connect(m_pill, &SourcePill::moreOptionsRequested, this, [this](const QString& u) { openUrlDialog(u); });
    connect(m_pill, &SourcePill::browseRequested, this, &MainWindow::openFileDialog);
    connect(m_pill, &SourcePill::clearHistoryRequested, this, &MainWindow::clearHistory);
    left->addWidget(m_pill, 1);
    left->addStretch(0);
    grid->addLayout(left, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);

    // centre: workspace switcher
    m_wsSeg = new Segmented;
    m_wsSeg->setAccessibleName(tr("Workspace"));
    m_wsSegIds = {QStringLiteral("watch"), QStringLiteral("analyze"), QStringLiteral("audio"), QStringLiteral("ts"), QStringLiteral("multiview")};
    m_wsSeg->addItem(tr("Watch"), QStringLiteral("monitor-play"), IconButton::tooltipWithShortcut(tr("Watch workspace"), QKeySequence(Qt::CTRL | Qt::Key_1)));
    m_wsSeg->addItem(tr("Analyze"), QStringLiteral("activity"), IconButton::tooltipWithShortcut(tr("Analyze workspace"), QKeySequence(Qt::CTRL | Qt::Key_2)));
    m_wsSeg->addItem(tr("Audio"), QStringLiteral("audio-lines"), IconButton::tooltipWithShortcut(tr("Audio workspace"), QKeySequence(Qt::CTRL | Qt::Key_3)));
    m_wsSeg->addItem(tr("TS"), QStringLiteral("layout-grid"), IconButton::tooltipWithShortcut(tr("Transport stream workspace"), QKeySequence(Qt::CTRL | Qt::Key_4)));
    m_wsSeg->addItem(tr("Multiview"), QStringLiteral("grid-2x2"), IconButton::tooltipWithShortcut(tr("Open the multiviewer"), QKeySequence(Qt::CTRL | Qt::Key_5)));
    connect(m_wsSeg, &Segmented::currentChanged, this, [this](int i) {
        const QString id = m_wsSegIds.value(i);
        if (!id.isEmpty() && m_ws && id != m_ws->current()) setWorkspace(id);
    });
    grid->addWidget(m_wsSeg, 0, 1, Qt::AlignCenter);

    // right: REC, snapshot, inspector, settings
    auto* right = new QHBoxLayout;
    right->setSpacing(Theme::s1);
    m_recBtn = new QToolButton;
    m_recBtn->setObjectName(QStringLiteral("recButton"));
    m_recBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_recBtn->setIcon(Icons::get(QStringLiteral("circle"), Icons::Role::Err));
    m_recBtn->setText(tr("REC"));
    m_recBtn->setFont(Theme::font(Theme::FontRole::MonoNum));
    m_recBtn->setToolTip(m_actRec->toolTip());
    m_recBtn->setAccessibleName(tr("Record"));
    m_recBtn->setCursor(Qt::PointingHandCursor);
    connect(m_recBtn, &QToolButton::clicked, this, &MainWindow::toggleRecord);
    auto restyleRec = [this] {
        const Theme::Tokens& t = Theme::tok();
        m_recBtn->setStyleSheet(QStringLiteral(
            "QToolButton#recButton { padding: 4px 10px; font-weight: 600; }"
            "QToolButton#recButton[recording=\"true\"] { background: %1; color: %3; border-color: %1; }"
            "QToolButton#recButton[recording=\"true\"][warn=\"true\"] { background: %2; color: %4; border-color: %2; }")
                                    .arg(t.rec.name(), t.warn.name(), t.onAccent.name(), Theme::scrim(1).name()));
    };
    restyleRec();
    connect(&Theme::instance(), &Theme::changed, this, restyleRec);
    right->addWidget(m_recBtn);
    auto* sep = new QWidget;
    sep->setFixedSize(Theme::s2, 1);
    right->addWidget(sep);
    auto* snapBtn = new IconButton(QStringLiteral("camera"), {});
    snapBtn->setAction(m_actSnap);
    right->addWidget(snapBtn);
    auto* inspBtn = new IconButton(QStringLiteral("panel-right"), {});
    inspBtn->setAction(m_dInspector->toggleViewAction());
    right->addWidget(inspBtn);
    auto* setBtn = new IconButton(QStringLiteral("settings"), {});
    setBtn->setAction(m_actSettings);
    right->addWidget(setBtn);
    grid->addLayout(right, 0, 2, Qt::AlignRight | Qt::AlignVCenter);

    tb->addWidget(bar);
}

void MainWindow::buildMenus() {
    auto* mf = menuBar()->addMenu(tr("&File"));
    mf->addAction(m_actOpen);
    mf->addAction(m_actOpenUrl);
    mf->addAction(m_actOpenAdvanced);
    mf->addAction(m_actMultiview);
    m_recentMenuFile = mf->addMenu(Icons::get(QStringLiteral("history")), tr("Recent"));
    rebuildRecentMenu();
    m_actReopen = mf->addAction(Icons::get(QStringLiteral("history")), tr("Reopen last source"), this, &MainWindow::reopenLastSource);
    {
        QString u; bool hw;
        m_actReopen->setEnabled(SessionManager::lastSource(u, hw));
    }
    mf->addSeparator();
    mf->addAction(Icons::get(QStringLiteral("plus")), tr("New window"), QKeySequence::New, this, [this] { newWindow(); });
    mf->addAction(Icons::get(QStringLiteral("save")), tr("Save session…"), QKeySequence(Qt::CTRL | Qt::Key_S), this, &MainWindow::saveSession);
    mf->addAction(Icons::get(QStringLiteral("folder")), tr("Open session…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), this, &MainWindow::openSession);
    mf->addSeparator();
    mf->addAction(Icons::get(QStringLiteral("file-text")), tr("Export report…"), this, &MainWindow::exportReport);
    mf->addSeparator();
    mf->addAction(m_actSettings);
    mf->addAction(tr("Quit"), QKeySequence::Quit, this, &QWidget::close)->setMenuRole(QAction::QuitRole);

    auto* mp = menuBar()->addMenu(tr("&Playback"));
    mp->addAction(m_actPlay);
    mp->addAction(m_actStop);
    mp->addSeparator();
    mp->addAction(m_actBack);
    mp->addAction(m_actFwd);
    mp->addAction(m_actFrameBack);
    mp->addAction(m_actFrameFwd);
    mp->addAction(m_actShuttleJ);
    mp->addAction(m_actShuttleK);
    mp->addAction(m_actShuttleL);
    mp->addSeparator();
    mp->addAction(m_actVolUp);
    mp->addAction(m_actVolDown);
    mp->addAction(m_actMute);
    mp->addSeparator();
    mp->addAction(m_actFullscreen);
    mp->addAction(m_actExitFs);
    mp->addMenu(m_deintMenu);
    mp->addSeparator();
    mp->addAction(m_actSnap);
    mp->addAction(m_actCopyFrame);
    mp->addAction(m_actBurnIn);
    mp->addAction(Icons::get(QStringLiteral("folder")), tr("Snapshot folder…"), this, &MainWindow::chooseSnapshotDir);

    auto* mr = menuBar()->addMenu(tr("&Record"));
    mr->addAction(m_actRec);
    mr->addAction(Icons::get(QStringLiteral("circle-dot")), tr("Show recorder panel"), this, [this] { m_dRecorder->show(); m_dRecorder->raise(); });

    auto* mv = menuBar()->addMenu(tr("&View"));
    m_wsMenu = mv->addMenu(Icons::get(QStringLiteral("layout-dashboard")), tr("Workspaces"));
    mv->addAction(Icons::get(QStringLiteral("rotate-ccw-clock")), tr("Reset workspace"), this, [this] {
        resetWorkspace();
        Toast::show(this, tr("Workspace “%1” reset").arg(m_ws->name(m_ws->current())), Chip::Kind::Info);
    });
    mv->addAction(Icons::get(QStringLiteral("save")), tr("Save workspace as…"), this, [this] {
        bool ok = false;
        const QString n = QInputDialog::getText(this, tr("Save workspace"), tr("Name:"), QLineEdit::Normal, {}, &ok);
        if (!ok || n.trimmed().isEmpty()) return;
        m_ws->saveAs(n);
        Toast::show(this, tr("Workspace “%1” saved").arg(n.trimmed()), Chip::Kind::Ok);
    });
    mv->addSeparator();
    auto* pages = mv->addMenu(Icons::get(QStringLiteral("columns-2")), tr("Central view"));
    const char* names[] = {QT_TR_NOOP("Video"), QT_TR_NOOP("TS analyzer"), QT_TR_NOOP("Graphs"), QT_TR_NOOP("Report")};
    const char* icons[] = {"monitor-play", "layout-grid", "chart-column", "file-text"};
    for (int i = 0; i < 4; ++i)
        pages->addAction(Icons::get(QLatin1String(icons[i])), tr(names[i]), this, [this, i] { setPage(i); });
    auto* panels = mv->addMenu(Icons::get(QStringLiteral("panel-bottom")), tr("Panels"));
    for (auto* d : m_docks) panels->addAction(d->toggleViewAction());
    mv->addMenu(m_overlayMenu);

    auto* mh = menuBar()->addMenu(tr("&Help"));
    m_actPalette = mh->addAction(Icons::get(QStringLiteral("command")), tr("Command palette…"), QKeySequence(Qt::CTRL | Qt::Key_K), this, [this] { if (m_palette) m_palette->popup(this); });
    addAction(m_actPalette);   // also works in fullscreen (menu bar hidden)
    mh->addSeparator();
    mh->addAction(Icons::get(QStringLiteral("keyboard")), tr("Keyboard shortcuts"), QKeySequence(Qt::Key_F1), this, &MainWindow::showShortcuts);
    mh->addAction(Icons::get(QStringLiteral("info")), tr("About Strata Player"), this, &MainWindow::showAbout)->setMenuRole(QAction::AboutRole);
}

void MainWindow::buildWorkspaces() {
    m_ws = new WorkspaceManager(this, kLayoutVersion, this);
    m_ws->setDocks(QList<QDockWidget*>(m_docks.begin(), m_docks.end()));
    m_ws->setPageAccess([this] { return page(); }, [this](int p) { setPage(p); });
    // Resize steps run once the window has real geometry; skipped if the user moved on to another workspace.
    auto later = [this](const QString& id, std::function<void()> fn) {
        m_ws->afterLayout([this, id, fn] { if (m_ws->current() == id) fn(); });
    };
    m_ws->addBuiltin(QStringLiteral("watch"), tr("Watch"), QStringLiteral("monitor-play"), PagePlayer, [this, later] {
        m_ws->resetDocks();
        m_ws->show(m_dInspector, Qt::RightDockWidgetArea);
        later(QStringLiteral("watch"), [this] { resizeDocks({m_dInspector}, {340}, Qt::Horizontal); });
    });
    m_ws->addBuiltin(QStringLiteral("analyze"), tr("Analyze"), QStringLiteral("activity"), PagePlayer, [this, later] {
        m_ws->resetDocks();
        m_ws->show(m_dTimeline, Qt::BottomDockWidgetArea);
        splitDockWidget(m_dTimeline, m_dScopes, Qt::Vertical);
        m_dScopes->show();
        splitDockWidget(m_dScopes, m_dEvents, Qt::Horizontal);
        m_dEvents->show();
        later(QStringLiteral("analyze"), [this] {
            resizeDocks({m_dTimeline, m_dScopes}, {172, std::max(240, height() / 3)}, Qt::Vertical);
            resizeDocks({m_dScopes, m_dEvents}, {width() * 55 / 100, width() * 45 / 100}, Qt::Horizontal);
        });
    });
    m_ws->addBuiltin(QStringLiteral("audio"), tr("Audio"), QStringLiteral("audio-lines"), PagePlayer, [this, later] {
        m_ws->resetDocks();
        m_ws->show(m_dMeters, Qt::RightDockWidgetArea);
        later(QStringLiteral("audio"), [this] { resizeDocks({m_dMeters}, {std::max(440, width() * 36 / 100)}, Qt::Horizontal); });
    });
    m_ws->addBuiltin(QStringLiteral("ts"), tr("TS"), QStringLiteral("layout-grid"), PageTs, [this, later] {
        m_ws->resetDocks();
        m_ws->show(m_dInspector, Qt::RightDockWidgetArea);
        m_ws->show(m_dEvents, Qt::BottomDockWidgetArea);
        later(QStringLiteral("ts"), [this] {
            resizeDocks({m_dInspector}, {340}, Qt::Horizontal);
            resizeDocks({m_dEvents}, {230}, Qt::Vertical);
        });
    });
    connect(m_ws, &WorkspaceManager::currentChanged, this, [this](const QString& id) {
        const int i = m_wsSegIds.indexOf(id);
        if (i >= 0 && m_wsSeg->currentIndex() != i) m_wsSeg->setCurrentIndex(i);
        for (QAction* a : m_wsBuiltinActs) a->setChecked(a->data().toString() == id);
        updatePageBar();
    });
    rebuildWorkspaceMenu();
    connect(m_ws, &WorkspaceManager::workspacesChanged, this, &MainWindow::rebuildWorkspaceMenu);
}

void MainWindow::rebuildWorkspaceMenu() {
    if (!m_wsMenu || !m_ws) return;
    m_wsMenu->clear();
    qDeleteAll(m_wsBuiltinActs);
    m_wsBuiltinActs.clear();
    // clear() does not delete the group or the submenu (children of the menu): drop the previous ones
    delete m_wsGroup;
    delete m_wsDeleteMenu;
    m_wsDeleteMenu = nullptr;
    auto* grp = new QActionGroup(m_wsMenu);
    m_wsGroup = grp;
    int n = 0;
    for (const QString& id : m_ws->builtinIds()) {
        QAction* a = new QAction(Icons::get(m_ws->icon(id)), m_ws->name(id), this);
        a->setData(id);
        a->setCheckable(true);
        a->setChecked(id == m_ws->current());
        a->setShortcut(QKeySequence(Qt::CTRL | (Qt::Key_1 + n++)));
        grp->addAction(a);
        connect(a, &QAction::triggered, this, [this, id] { setWorkspace(id); });
        m_wsMenu->addAction(a);
        m_wsBuiltinActs << a;
    }
    QAction* mvA = new QAction(Icons::get(QStringLiteral("grid-2x2")), tr("Multiview"), this);
    mvA->setShortcut(QKeySequence(Qt::CTRL | (Qt::Key_1 + n)));
    connect(mvA, &QAction::triggered, this, [this] { openMultiviewer(); });
    m_wsMenu->addAction(mvA);
    m_wsBuiltinActs << mvA;
    const QStringList custom = m_ws->customIds();
    if (!custom.isEmpty()) {
        m_wsMenu->addSeparator();
        for (const QString& id : custom) {
            QAction* a = new QAction(Icons::get(QStringLiteral("layout-dashboard")), m_ws->name(id), this);
            a->setData(id);
            a->setCheckable(true);
            a->setChecked(id == m_ws->current());
            grp->addAction(a);
            connect(a, &QAction::triggered, this, [this, id] { setWorkspace(id); });
            m_wsMenu->addAction(a);
            m_wsBuiltinActs << a;
        }
        auto* del = m_wsMenu->addMenu(tr("Delete workspace"));
        m_wsDeleteMenu = del;
        for (const QString& id : custom)
            del->addAction(m_ws->name(id), this, [this, id] { m_ws->removeCustom(id); });
    }
    for (QAction* a : m_wsBuiltinActs) addAction(a);   // shortcuts work in fullscreen too
}

// ---- workspaces & pages -------------------------------------------------------------------------

void MainWindow::setWorkspace(const QString& idIn) {
    const QString id = idIn.trimmed().toLower() == QLatin1String("multiview") ? QStringLiteral("multiview") : idIn.trimmed();
    if (id == QLatin1String("multiview")) {
        openMultiviewer();
        // the switcher stays on the current workspace
        const int i = m_wsSegIds.indexOf(m_ws->current());
        if (i >= 0) QTimer::singleShot(0, this, [this, i] { m_wsSeg->setCurrentIndex(i); });
        return;
    }
    QString target = id;
    if (!m_ws->contains(target)) target = target.toLower();
    if (!m_ws->contains(target)) { qWarning("unknown workspace '%s'", qPrintable(id)); return; }
    if (m_fullscreenVideo) toggleFullscreen();
    m_ws->activate(target);
}

void MainWindow::resetWorkspace() {
    if (m_fullscreenVideo) toggleFullscreen();
    m_ws->resetCurrent();
}

QString MainWindow::workspace() const { return m_ws ? m_ws->current() : QString(); }

void MainWindow::setHudPinned(bool pinned) { m_hud->setAutoHide(!pinned); }

int MainWindow::page() const { return m_pages->currentIndex(); }

void MainWindow::setPage(int p) {
    p = std::clamp(p, 0, m_pages->count() - 1);
    if (m_pages->currentIndex() != p) m_pages->setCurrentIndex(p);
    if (m_pageSeg->currentIndex() != p) m_pageSeg->setCurrentIndex(p);
    updatePageBar();   // the report re-pulls its data in showEvent (one render per show)
}

void MainWindow::updatePageBar() {
    if (!m_ws) return;
    const QString ws = m_ws->current();
    const bool show = !m_fullscreenVideo &&
                      (ws == QLatin1String("analyze") || ws == QLatin1String("ts") || !m_ws->isBuiltin(ws) || page() != PagePlayer);
    m_pageBar->setVisible(show);
}

void MainWindow::setCurrentTab(int i) {
    switch (i) {
    case PageTs: setWorkspace(QStringLiteral("ts")); setPage(PageTs); break;
    case PageGraphs: setWorkspace(QStringLiteral("analyze")); setPage(PageGraphs); break;
    case PageReport: setWorkspace(QStringLiteral("analyze")); setPage(PageReport); break;
    default: setPage(PagePlayer); break;
    }
}

// ---- settings / history ---------------------------------------------------------------------------

void MainWindow::applySettings() {
    m_video->setSmooth(SettingsDialog::smoothScaling());
    m_recorder->setPrerollSeconds(SettingsDialog::prerollSeconds());
}

void MainWindow::addHistory(const QString& s) {
    QSettings st;
    QStringList h = st.value("history").toStringList();
    h.removeAll(s);
    h.prepend(s);
    while (h.size() > 20) h.removeLast();
    st.setValue("history", h);
    m_pill->setHistory(h);
    m_video->setRecentSources(h);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    const QStringList h = QSettings().value("history").toStringList();
    for (QMenu* m : {m_recentMenu, m_recentMenuFile}) {
        if (!m) continue;
        m->clear();
        m->setToolTipsVisible(true);
        for (const auto& s : h) {
            const bool file = SourcePill::protocol(s) == QLatin1String("FILE");
            QString label = SourcePill::shortName(s);
            label.replace(QLatin1Char('&'), QStringLiteral("&&"));   // file names with '&' aren't mnemonics
            QAction* a = m->addAction(Icons::get(file ? QStringLiteral("file-video") : QStringLiteral("radio")), label, this,
                                      [this, s] { openSource(s); });
            a->setToolTip(redacted(s));
        }
        if (!h.isEmpty()) {
            m->addSeparator();
            m->addAction(Icons::get(QStringLiteral("x")), tr("Clear history"), this, &MainWindow::clearHistory);
        }
        m->setEnabled(!h.isEmpty());
    }
}

void MainWindow::clearHistory() {
    QSettings().remove("history");
    m_pill->setHistory({});
    m_video->setRecentSources({});
    rebuildRecentMenu();
}

// ---- open -----------------------------------------------------------------------------------------

void MainWindow::openFileDialog() {
    QSettings st;
    QString f = QFileDialog::getOpenFileName(this, tr("Open media file"), st.value("lastDir").toString(),
        tr("Media (*.ts *.m2ts *.mts *.mp4 *.mov *.mxf *.mkv *.webm *.avi *.flv *.m3u8 *.mp3 *.aac *.wav);;All files (*)"));
    if (f.isEmpty()) return;
    st.setValue("lastDir", QFileInfo(f).absolutePath());
    openSource(f);
}

void MainWindow::openUrlDialog(const QString& prefill) {
    OpenSourceDialog d(this, prefill);
    if (d.exec() != QDialog::Accepted || d.url().isEmpty()) return;
    lp::OpenOptions o = d.options();
    openSource(d.url(), &o);
}

void MainWindow::openSource(const QString& urlIn, const lp::OpenOptions* optsIn) {
    QString url = urlIn.trimmed();
    if (url.startsWith("file://")) url = QUrl(url).toLocalFile();
    if (url.isEmpty()) return;
    lp::OpenOptions o;
    if (optsIn) o = *optsIn;
    else {
        o.hwaccel = SettingsDialog::hwaccel();
        o.prerollSeconds = SettingsDialog::prerollSeconds();
        o.openTimeoutSec = SettingsDialog::openTimeout();
        o.deinterlace = SettingsDialog::deinterlace();
    }
    o.url = url.toStdString();
    if (m_remote) {
        m_remoteW = remotedisplay::outputWidthFor(int(m_video->width() * devicePixelRatioF()));
        o.maxOutputWidth = m_remoteW;
    }
    // Fresh session: clear every view.
    m_video->clear();
    m_inspector->clear();
    m_timeline->clear();
    m_pendingScte.clear();
    m_scopes->clear();
    m_meters->clear();
    m_events->clear();
    m_ts->clear();
    m_ts->setSourceState(TsAnalyzerView::SourceState::NoSource);
    m_graphs->clear();
    m_report->invalidate();
    m_hud->clearMarks();
    m_keyPts.clear();
    m_scteEvts.clear();
    m_health->reset();
    m_info = {};
    m_stats = {};
    m_duration = NAN;
    m_offset = NAN;
    m_live = true;
    m_paused = false;
    m_reconnecting = false;
    m_currentUrl = url;
    m_openHwaccel = o.hwaccel;
    m_formatLine.clear();
    m_video->setMessage(tr("Opening %1 …").arg(SourcePill::shortName(url)));
    m_video->setFormatText({});
    addHistory(url);
    m_pill->setSource(url);
    setWindowTitle(QStringLiteral("%1 — Strata Player").arg(SourcePill::shortName(url)));
    m_hud->setDuration(NAN);
    m_hud->setLive(false);
    m_hud->setOpen(true);
    if (!m_bridge->open(o)) {
        m_video->setMessage(tr("Failed to open %1").arg(redacted(url)));
        Toast::show(this, tr("Could not start opening %1").arg(SourcePill::shortName(url)), Chip::Kind::Err, 6000);
    }
    m_recorder->setSourceActive(true);
    updateTransportUi();
}

// ---- transport ------------------------------------------------------------------------------------

void MainWindow::togglePlay() {
    if (!m_bridge->isOpen()) {
        if (!m_currentUrl.isEmpty()) openSource(m_currentUrl);
        else m_pill->showPopover();
        return;
    }
    if (m_state == lp::PlayerState::Ended && !m_live) { openSource(m_currentUrl); return; }
    m_paused = !m_paused;
    m_bridge->setPaused(m_paused);
    m_video->showOsd(m_paused ? QStringLiteral("pause") : QStringLiteral("play"), {});
    updateTransportUi();
}

void MainWindow::stopPlayback() {
    if (m_actRec->isChecked() || m_recorder->isRecording()) m_bridge->stopRecording();
    m_bridge->close();
    m_paused = false;
    m_state = lp::PlayerState::Idle;
    m_video->clear();
    m_video->setMessage({});
    m_recorder->setSourceActive(false);
    m_recorder->setStatus({});
    m_actRec->setChecked(false);
    updateRecButton({});
    m_meters->clear();
    m_scopes->clear();
    m_hud->setOpen(false);
    m_ts->setSourceState(TsAnalyzerView::SourceState::NoSource);
    m_health->reset();
    m_health->setSignal(tr("Stopped"), Chip::Kind::Neutral, QStringLiteral("■"));
    updateTransportUi();
}

double MainWindow::timeOffset() {
    if (std::isnan(m_offset) && m_bridge->isOpen()) {
        const double st = m_bridge->player().startTime();
        if (!std::isnan(st)) m_offset = st;
    }
    return std::isnan(m_offset) ? 0.0 : m_offset;
}

void MainWindow::seekTo(double rel) {
    if (!m_bridge->isOpen() || m_live || std::isnan(m_duration)) return;
    rel = std::clamp(rel, 0.0, std::max(0.0, m_duration - 0.1));
    m_bridge->player().seekPts(rel + timeOffset());
}

void MainWindow::seekRelative(double dt) {
    if (!m_bridge->isOpen() || m_live || std::isnan(m_stats.position)) {
        if (m_bridge->isOpen() && m_live) m_video->showOsd(QStringLiteral("radio"), tr("Live: seeking unavailable"));
        return;
    }
    seekTo(m_stats.position - timeOffset() + dt);
    m_video->showOsd(dt < 0 ? QStringLiteral("rewind") : QStringLiteral("fast-forward"),
                     QStringLiteral("%1%2 s").arg(dt < 0 ? QStringLiteral("−") : QStringLiteral("+")).arg(std::abs(dt), 0, 'f', 0));
    m_hud->wake();
}

void MainWindow::stepFrame(int dir) {
    if (!m_bridge->isOpen() || m_live) {
        if (m_bridge->isOpen() && m_live) m_video->showOsd(QStringLiteral("radio"), tr("Live: frame stepping unavailable"));
        return;
    }
    if (!m_bridge->player().stepFrame(dir)) return;
    m_paused = true; // the core pauses; onState confirms
    m_stepOsd = dir < 0 ? -1 : 1;
    updateTransportUi();
    m_hud->wake();
}

void MainWindow::applyVolume() {
    m_bridge->setVolume(m_muted ? 0.f : float(m_volume));
}

void MainWindow::changeVolume(double delta) {
    m_volume = std::clamp(m_volume + delta, 0.0, 1.0);
    QSettings().setValue("volume", int(std::round(m_volume * 100)));
    if (m_muted && delta > 0) setMuted(false);
    m_hud->setVolume(m_volume);
    applyVolume();
    const int pct = int(std::round(m_volume * 100));
    m_video->showOsd(pct == 0 ? QStringLiteral("volume-x") : pct < 50 ? QStringLiteral("volume-1") : QStringLiteral("volume-2"),
                     tr("Volume %1%").arg(pct));
}

void MainWindow::setMuted(bool muted) {
    m_muted = muted;
    QSettings().setValue("muted", muted);
    m_hud->setMuted(muted);
    if (m_actMute->isChecked() != muted) m_actMute->setChecked(muted);
    applyVolume();
    m_video->showOsd(muted ? QStringLiteral("volume-x") : QStringLiteral("volume-2"), muted ? tr("Muted") : tr("Sound on"));
}

void MainWindow::toggleRecord() {
    if (!m_bridge->isOpen()) {
        m_actRec->setChecked(false);
        Toast::show(this, tr("Open a source before recording"), Chip::Kind::Info);
        return;
    }
    if (m_bridge->recordingStatus().active) {
        m_bridge->stopRecording();
        const lp::RecordingStatus st = m_bridge->recordingStatus();
        m_actRec->setChecked(false);
        m_recorder->setStatus(st);
        updateRecButton({});
        const QString dir = m_recorder->dir();
        Toast::show(this, tr("Recording stopped"), Chip::Kind::Neutral, 5000, tr("Show folder"),
                    [dir] { QDesktopServices::openUrl(QUrl::fromLocalFile(dir)); });
        return;
    }
    std::string err;
    if (!m_bridge->startRecording(m_recorder->options(), &err)) {
        m_actRec->setChecked(false);
        Toast::show(this, tr("Could not start recording: %1").arg(QString::fromStdString(err)), Chip::Kind::Err, 8000);
        return;
    }
    m_actRec->setChecked(true);
    m_recorder->setStatus(m_bridge->recordingStatus());
    updateRecButton(m_bridge->recordingStatus());
}

void MainWindow::updateRecButton(const lp::RecordingStatus& r) {
    const bool on = r.active;
    QString text = tr("REC");
    if (on) text = QStringLiteral("%1 · %2").arg(Format::hms(r.seconds), Format::bytes(qint64(r.bytesWritten)));
    if (m_recBtn->text() != text) m_recBtn->setText(text);
    const bool warn = on && r.droppedBytes > 0;
    const bool changed = m_recBtn->property("recording").toBool() != on || m_recBtn->property("warn").toBool() != warn;
    if (changed) {
        m_recBtn->setProperty("recording", on);
        m_recBtn->setProperty("warn", warn);
        m_recBtn->setIcon(Icons::get(QStringLiteral("circle"), on ? Icons::Role::OnVideo : Icons::Role::Err));
        Theme::repolish(m_recBtn);
    }
    if (warn)
        m_recBtn->setToolTip(tr("Recording INCOMPLETE: %1 (%2 packets) dropped because the disk could not keep up")
                                 .arg(Format::bytes(qint64(r.droppedBytes))).arg(r.droppedPackets));
    else
        m_recBtn->setToolTip(on ? IconButton::tooltipWithShortcut(tr("Stop recording"), m_actRec->shortcut()) : m_actRec->toolTip());
    m_actRec->setText(on ? tr("Stop recording") : tr("Start recording"));
}

void MainWindow::updateTransportUi() {
    const bool open = m_bridge->isOpen();
    const bool playing = open && !m_paused && m_state != lp::PlayerState::Ended && m_state != lp::PlayerState::Error;
    m_actPlay->setIcon(Icons::get(playing ? QStringLiteral("pause") : QStringLiteral("play")));
    m_actPlay->setText(playing ? tr("Pause") : tr("Play"));
    m_actPlay->setToolTip(IconButton::tooltipWithShortcut(m_actPlay->text(), m_actPlay->shortcut()));
    m_actStop->setEnabled(open);
    m_actRec->setEnabled(open);
    m_recBtn->setEnabled(open);
    m_actSnap->setEnabled(open);
    m_actCopyFrame->setEnabled(open);
    const bool seekable = open && !m_live;
    for (QAction* a : {m_actBack, m_actFwd, m_actFrameBack, m_actFrameFwd, m_actShuttleJ}) a->setEnabled(seekable);
    m_hud->setPlaying(playing);
    m_hud->setLive(open && m_live && m_state != lp::PlayerState::Opening);
    m_hud->setAtLiveEdge(playing);

    // source pill state chip
    if (!open && m_currentUrl.isEmpty()) m_pill->setState({}, Chip::Kind::Neutral);
    else if (!open) m_pill->setState(tr("STOPPED"), Chip::Kind::Neutral, QStringLiteral("■"));
    else if (m_state == lp::PlayerState::Opening) m_pill->setState(tr("OPENING"), Chip::Kind::Warn, QStringLiteral("◌"));
    else if (m_state == lp::PlayerState::Error) m_pill->setState(tr("ERROR"), Chip::Kind::Err, QStringLiteral("✕"));
    else if (m_live) m_pill->setState(tr("LIVE"), Chip::Kind::Live, QStringLiteral("●"));
    else m_pill->setState(tr("FILE"), Chip::Kind::Accent);

    // health strip: signal chip
    if (!open) return;
    switch (m_state) {
    case lp::PlayerState::Opening: m_health->setSignal(tr("Opening"), Chip::Kind::Warn, QStringLiteral("◌")); break;
    case lp::PlayerState::Playing:
        if (m_live) m_health->setSignal(tr("Live"), Chip::Kind::Ok, QStringLiteral("●"), tr("Receiving the live signal"));
        else m_health->setSignal(tr("Playing"), Chip::Kind::Ok, QStringLiteral("▶"));
        break;
    case lp::PlayerState::Paused: m_health->setSignal(tr("Paused"), Chip::Kind::Neutral, QStringLiteral("❙❙")); break;
    case lp::PlayerState::Buffering:
        m_health->setSignal(m_reconnecting ? tr("Reconnecting") : tr("Buffering"), Chip::Kind::Warn, QStringLiteral("▲"));
        break;
    case lp::PlayerState::Ended: m_health->setSignal(tr("Ended"), Chip::Kind::Neutral, QStringLiteral("■")); break;
    case lp::PlayerState::Error: m_health->setSignal(tr("Error"), Chip::Kind::Err, QStringLiteral("✕")); break;
    case lp::PlayerState::Idle: break;
    }
}

// ---- bridge slots ---------------------------------------------------------------------------------

void MainWindow::onState(int s, const QString& msg) {
    const lp::PlayerState prev = m_state;
    m_state = lp::PlayerState(s);
    m_paused = (m_state == lp::PlayerState::Paused);
    if (m_state == lp::PlayerState::Error) {
        m_video->clear();
        m_video->setMessage(tr("Error: %1").arg(msg.isEmpty() ? tr("could not open source") : msg));
        Toast::show(this, tr("%1: %2").arg(SourcePill::shortName(m_currentUrl), msg.isEmpty() ? tr("could not open source") : msg),
                    Chip::Kind::Err, 7000);
    } else if (m_state == lp::PlayerState::Ended) {
        m_video->setMessage(tr("End of stream"));
    } else if (m_state == lp::PlayerState::Buffering && msg.contains(QLatin1String("reconnect"))) {
        if (!m_reconnecting) Toast::show(this, tr("Input lost — reconnecting…"), Chip::Kind::Warn, 5000);
        m_reconnecting = true;
    } else if (m_state == lp::PlayerState::Playing && prev == lp::PlayerState::Buffering && m_reconnecting) {
        m_reconnecting = false;
        Toast::show(this, tr("Reconnected"), Chip::Kind::Ok);
    }
    if (!msg.isEmpty() && m_state != lp::PlayerState::Playing) m_health->chip(HealthStrip::Item::Signal)->setToolTip(msg);
    updateTransportUi();
}

void MainWindow::onInfo(const lp::MediaInfo& info) {
    m_info = info;
    m_inspector->setMediaInfo(info);
    m_live = info.container.isLive || std::isnan(info.container.duration);
    m_duration = m_live ? NAN : info.container.duration;
    m_timeline->setDuration(m_duration);
    m_hud->setDuration(m_duration);
    replayMarks();
    const bool ts = QString::fromStdString(info.container.formatName).contains(QLatin1String("mpegts"));
    m_ts->setSourceState(ts ? TsAnalyzerView::SourceState::TransportStream : TsAnalyzerView::SourceState::NotTransportStream);
    if (!ts) m_health->setTr101290(0, 0, false);
    // format string for the overlay / snapshot burn-in / health strip
    for (const auto& s : info.streams) {
        if (s.mediaType != "video") continue;
        QString f = QString("%1×%2").arg(s.width).arg(s.height);
        if (!s.fieldOrder.empty() && s.fieldOrder != "progressive" && s.fieldOrder != "unknown") f += "i";
        if (s.avgFrameRate > 0) f += QString(" %1").arg(Format::rate(s.avgFrameRate));
        f += QStringLiteral(" · ") + QString::fromStdString(s.codecName);
        if (!s.profile.empty()) f += " " + QString::fromStdString(s.profile);
        if (!s.pixFmt.empty()) f += QStringLiteral(" · ") + QString::fromStdString(s.pixFmt);
        if (!s.hdrFormat.empty() && s.hdrFormat != "SDR") f += QStringLiteral(" · ") + QString::fromStdString(s.hdrFormat);
        for (const auto& a : info.streams)
            if (a.mediaType == "audio") {
                f += QString(" · %1 %2ch %3 kHz").arg(QString::fromStdString(a.codecName)).arg(a.channels).arg(a.sampleRate / 1000.0, 0, 'f', 1);
                break;
            }
        m_formatLine = f;
        m_video->setFormatText(f);
        m_hud->setFrameRate(s.avgFrameRate);
        break;
    }
    if (!m_msgTimer->isActive()) m_health->setMessage(m_formatLine);
    updateTransportUi();
    m_report->invalidate();
}

void MainWindow::onFrame(std::shared_ptr<const lp::VideoFrame> f) {
    if (m_video->frame() == nullptr && !f->timecode.empty()) m_hud->setTimecode(QString::fromStdString(f->timecode));
    // Remote display: drop excess frames at the UI (scopes / graphs below still get every one).
    // A frame-step result is always shown.
    bool show = true;
    if (m_remote && m_stepOsd == 0) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const int minGap = 1000 / std::max(1, SettingsDialog::remoteMaxFps()) - 2;
        if (m_video->frame() != nullptr && now - m_remoteLastMs < minGap) show = false;
        else m_remoteLastMs = now;
    }
    if (show) m_video->setFrame(f);
    if (m_stepOsd != 0) {
        QString text = tr("Frame %1").arg(Format::time(f->pts - timeOffset(), 3));
        if (!f->timecode.empty()) text += QStringLiteral("  ·  ") + QString::fromStdString(f->timecode);
        else if (const double fd = m_bridge->player().frameDuration(); fd > 0)
            text += QStringLiteral("  ·  ") + Format::timecode(f->pts - timeOffset(), 1.0 / fd);
        m_video->showOsd(m_stepOsd < 0 ? QStringLiteral("step-back") : QStringLiteral("step-forward"), text);
        if (!f->timecode.empty()) m_hud->setTimecode(QString::fromStdString(f->timecode));
        m_stepOsd = 0;
    }
    if (m_dScopes->isVisible()) m_scopes->updateFrame(f);
    m_graphs->addVideoFrameInfo(f->pts, f->pictType, f->packetSize);
}

void MainWindow::onPackets(const std::vector<lp::PacketStat>& b) {
    const bool marks = !m_live && !std::isnan(m_duration);
    const double off = marks ? timeOffset() : 0;
    for (const auto& p : b) {
        m_timeline->addPacket(p);
        m_graphs->addPacket(p);
        if (p.keyframe && p.mediaType == 'v' && !std::isnan(p.pts)) {
            if (m_keyPts.size() < 50000) m_keyPts.push_back(p.pts);
            if (marks) m_hud->addMark(p.pts - off, TransportHud::MarkKind::Keyframe);
        }
    }
}

void MainWindow::onEvent(const lp::AnalysisEvent& ev) {
    m_events->addEvent(ev);
    m_timeline->addEvent(ev);
    m_ts->addEvent(ev);
    if (ev.type == lp::EventType::Scte35) {
        if (!std::isnan(ev.pts)) {
            m_scteEvts.push_back(ev);
            if (!m_live && !std::isnan(m_duration)) addScteMark(ev);
        }
        // Files are read ahead of playback: hold the badge until the playhead reaches the splice time.
        const double pos = m_stats.position;
        if (!std::isnan(ev.pts) && (std::isnan(pos) || (ev.pts > pos + 0.1 && ev.pts - pos < 600))) m_pendingScte.push_back(ev);
        else showScteBadge(ev);
    } else if (ev.type == lp::EventType::Error) {
        m_health->setMessage(QStringLiteral("✕ ") + QString::fromStdString(ev.title));
        m_msgTimer->start(5000);
    } else if (ev.type == lp::EventType::Recording && ev.title.find("error") != std::string::npos) {
        Toast::show(this, QString::fromStdString(ev.title), Chip::Kind::Err, 8000);
    }
}

void MainWindow::addScteMark(const lp::AnalysisEvent& ev) {
    const panel::ScteInfo si = panel::parseScte(ev);
    QString label = QStringLiteral("SCTE-35 ") + si.command;
    if (!si.eventId.isEmpty()) label += QStringLiteral(" #") + si.eventId;
    if (!si.segType.isEmpty()) label += QStringLiteral(" \u00B7 ") + si.segType;
    m_hud->addMark(ev.pts - timeOffset(),
                   si.dir == panel::ScteInfo::Out ? TransportHud::MarkKind::ScteOut
                   : si.dir == panel::ScteInfo::In ? TransportHud::MarkKind::ScteIn : TransportHud::MarkKind::Scte,
                   label);
}

// Packets/cues read before the media info arrived (or before the start pts was known) become ticks now.
void MainWindow::replayMarks() {
    m_hud->clearMarks();
    if (m_live || std::isnan(m_duration)) return;
    const double off = timeOffset();
    for (double t : m_keyPts) m_hud->addMark(t - off, TransportHud::MarkKind::Keyframe);
    for (const auto& ev : m_scteEvts) addScteMark(ev);
}

void MainWindow::showScteBadge(const lp::AnalysisEvent& ev) {
    const panel::ScteInfo si = panel::parseScte(ev);
    QString label = si.command;
    if (!si.eventId.isEmpty()) label += "  " + si.eventId;
    if (!si.segType.isEmpty()) label += "  " + si.segType;
    if (si.dir == panel::ScteInfo::Out) m_video->scte35Event(true, std::isnan(si.dur) ? 0 : si.dur, label);
    else m_video->scte35Event(false, 0, si.dir == panel::ScteInfo::In ? tr("IN / RETURN  ") + si.eventId : label);
}

void MainWindow::onStats(const lp::PlayerStats& s) {
    m_stats = s;
    if (m_report->isVisible()) m_report->setStats(s);
    m_inspector->setStats(s);
    m_health->setStats(s);
    if (!std::isnan(s.position)) {
        m_timeline->setPosition(s.position);
        for (auto it = m_pendingScte.begin(); it != m_pendingScte.end();) {
            if (it->pts <= s.position || it->pts - s.position > 600) { showScteBadge(*it); it = m_pendingScte.erase(it); }
            else ++it;
        }
        if (!m_live) m_hud->setPosition(std::max(0.0, s.position - timeOffset()));
    }
    if (m_live && !std::isnan(s.wallclock)) m_hud->setPosition(s.wallclock);
    if (const auto& f = m_video->frame()) m_hud->setTimecode(QString::fromStdString(f->timecode));
}

void MainWindow::onRecording(const lp::RecordingStatus& r) {
    m_recorder->setStatus(r);
    updateRecButton(r);
    if (m_actRec->isChecked() != r.active) m_actRec->setChecked(r.active);
}

void MainWindow::onTsSnapshot(const lp::TsSnapshot& s) {
    m_ts->setSnapshot(s);
    // counts since the last Ack in the TS view (shared baseline), so acknowledging clears both places
    m_trDetail1 = trDetail(s.tr, true);
    m_trDetail2 = trDetail(s.tr, false);
    m_health->setTr101290(m_ts->acknowledgedCount(1), m_ts->acknowledgedCount(2), true, m_trDetail1, m_trDetail2);
}

// ---- misc -----------------------------------------------------------------------------------------

void MainWindow::refreshReport() {
    m_report->setContent(m_info, m_bridge->isOpen() ? m_bridge->player().tsSnapshot() : lp::TsSnapshot{},
                         m_bridge->isOpen() && m_bridge->player().isTsSource(), m_stats, m_events->toCsv(), redacted(m_currentUrl));
}

void MainWindow::exportReport() {
    refreshReport();
    QString f = QFileDialog::getSaveFileName(this, tr("Export report"), "strata-report.txt", tr("Text (*.txt)"));
    if (f.isEmpty()) return;
    QFile file(f);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write(m_report->text().toUtf8());
        Toast::show(this, tr("Report exported: %1").arg(QFileInfo(f).fileName()), Chip::Kind::Ok, 5000, tr("Show"),
                    [f] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(f).absolutePath())); });
    } else {
        Toast::show(this, tr("Could not export report: %1").arg(file.errorString()), Chip::Kind::Err, 8000);
    }
}

void MainWindow::toggleFullscreen() {
    if (!m_fullscreenVideo) {
        m_preFsState = saveState(kLayoutVersion);
        m_preFsMaximized = isMaximized();
        m_preFsPage = page();
        m_fullscreenVideo = true;
        m_pages->setCurrentIndex(PagePlayer);
        for (auto* d : m_docks) d->hide();
        for (auto* tb : findChildren<QToolBar*>()) tb->hide();
        menuBar()->hide();
        statusBar()->hide();
        m_pageBar->hide();
        showFullScreen();
        m_actExitFs->setEnabled(true);
        m_hud->setFullscreen(true);
        m_hud->wake();
    } else {
        m_fullscreenVideo = false;
        showNormal();
        if (m_preFsMaximized) showMaximized();
        restoreState(m_preFsState, kLayoutVersion);
        for (auto* tb : findChildren<QToolBar*>()) tb->show();
        menuBar()->show();
        statusBar()->show();
        m_actExitFs->setEnabled(false);
        m_hud->setFullscreen(false);
        setPage(m_preFsPage);
    }
}

void MainWindow::startRecordingTo(const QString& dir) {
    if (!m_bridge->isOpen() || m_bridge->recordingStatus().active) return;
    lp::RecordOptions o = m_recorder->options();
    o.directory = dir.toStdString();
    std::string err;
    if (m_bridge->startRecording(o, &err)) m_actRec->setChecked(true);
    else Toast::show(this, tr("Recording failed: %1").arg(QString::fromStdString(err)), Chip::Kind::Err, 8000);
}

void MainWindow::saveLayout() {
    if (m_fullscreenVideo) {   // store the windowed layout, not the fullscreen one
        restoreState(m_preFsState, kLayoutVersion);
        m_fullscreenVideo = false;
    } else {
        QSettings().setValue("window/geometry", saveGeometry());
    }
    m_ws->saveCurrent();
}

void MainWindow::showAbout() {
    AboutDialog d(this);
    d.exec();
}

// Command palette (Ctrl/Cmd+K): menu actions, panels, workspaces, recent sources and theme switches. Everything
// is collected on open by the provider so renamed / rebuilt actions and the recent list are always current.
void MainWindow::setupCommandPalette() {
    m_palette = new CommandPalette(this);
    m_palette->setProvider([this](CommandPalette* pal) {
        QSet<QAction*> panelActs;
        for (auto* d : m_docks) panelActs.insert(d->toggleViewAction());
        QList<QAction*> actions, panels;
        std::function<void(QMenu*)> walk = [&](QMenu* m) {
            for (QAction* a : m->actions()) {
                if (a->isSeparator()) continue;
                if (QMenu* sub = a->menu()) { if (sub != m_wsMenu && sub != m_recentMenu && sub != m_recentMenuFile) walk(sub); continue; }
                if (a == m_actPalette) continue;
                (panelActs.contains(a) ? panels : actions) << a;
            }
        };
        for (QAction* top : menuBar()->actions()) if (top->menu()) walk(top->menu());
        // The HUD / toolbar-only actions (no menu entry) are reachable too
        for (QAction* a : {m_actPlay, m_actStop, m_actRec, m_actSnap, m_actMute, m_actFullscreen}) if (a && !actions.contains(a)) actions << a;
        pal->addActions(actions, tr("Actions"));
        pal->addActions(panels, tr("Panels"));

        if (m_ws) {
            for (const QString& id : m_ws->ids()) {
                QString sc;
                for (QAction* a : m_wsBuiltinActs)
                    if (a->data().toString() == id && !a->shortcut().isEmpty()) sc = a->shortcut().toString(QKeySequence::NativeText);
                pal->addCommand({QStringLiteral("workspace.") + id, tr("Workspace: %1").arg(m_ws->name(id)), tr("Workspaces"),
                                 Icons::get(m_ws->icon(id)), sc, [this, id] { setWorkspace(id); }, true});
            }
        }
        for (const QString& src : QSettings().value("history").toStringList()) {
            const bool file = SourcePill::protocol(src) == QLatin1String("FILE");
            pal->addCommand({QStringLiteral("recent.") + src, tr("%1  ·  %2").arg(SourcePill::shortName(src), SourcePill::protocol(src)), tr("Recent sources"),
                             Icons::get(file ? QStringLiteral("file-video") : QStringLiteral("radio")), {}, [this, src] { openSource(src); }, true});
        }
        const std::tuple<Theme::Mode, QString, QString> themes[] = {
            {Theme::Mode::Dark, tr("Theme: Dark"), QStringLiteral("moon")},
            {Theme::Mode::Light, tr("Theme: Light"), QStringLiteral("sun")},
            {Theme::Mode::System, tr("Theme: System"), QStringLiteral("monitor")}};
        for (const auto& [mode, label, icon] : themes) {
            if (mode == Theme::Mode::System && !Theme::systemModeSupported()) continue;
            pal->addCommand({QStringLiteral("theme.") + Theme::modeToString(mode), label, tr("Appearance"), Icons::get(icon), {},
                             [mode] { Theme::instance().setMode(mode); }, Theme::instance().mode() != mode});
        }
    });
}

void MainWindow::closeEvent(QCloseEvent* e) {
    saveLayout();
    if (!m_currentUrl.isEmpty()) SessionManager::rememberLastSource(m_currentUrl, m_openHwaccel);
    if (m_bridge->recordingStatus().active) m_bridge->stopRecording();
    m_bridge->close();
    QMainWindow::closeEvent(e);
}

void MainWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    if (m_dropOverlay && m_dropOverlay->isVisible()) m_dropOverlay->setGeometry(rect());
}

// Single-key shortcuts (Space, J/K/L, arrows, M, F, S, R, I) must not steal keys from text fields and tables:
// when one of those has focus, claim the key for the widget (accepting ShortcutOverride delivers it as a key
// press instead of triggering the shortcut). Ctrl/Cmd/Alt combinations still reach the shortcuts.
bool MainWindow::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::ShortcutOverride) {
        QWidget* f = QApplication::focusWidget();
        if (f && f->window() == this && isTextOrTable(f)) {
            auto* ke = static_cast<QKeyEvent*>(e);
            const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier);
            if (mods == Qt::NoModifier && ke->key() != Qt::Key_Escape && ke->key() != Qt::Key_F1) e->accept();
        }
    }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls() || e->mimeData()->hasText()) {
        e->acceptProposedAction();
        m_dropOverlay->setGeometry(rect());
        m_dropOverlay->raise();
        m_dropOverlay->show();
    }
}

void MainWindow::dragLeaveEvent(QDragLeaveEvent* e) {
    m_dropOverlay->hide();
    QMainWindow::dragLeaveEvent(e);
}

void MainWindow::dropEvent(QDropEvent* e) {
    m_dropOverlay->hide();
    if (e->mimeData()->hasUrls()) {
        const QUrl u = e->mimeData()->urls().value(0);
        openSource(u.isLocalFile() ? u.toLocalFile() : u.toString());
        e->acceptProposedAction();
    } else if (e->mimeData()->hasText()) {
        openSource(e->mimeData()->text().trimmed());
        e->acceptProposedAction();
    }
}

// ---- polish: snapshots ----------------------------------------------------------------------------

bool MainWindow::snapshot(bool toClipboard) {
    const std::shared_ptr<const lp::VideoFrame> f = m_video->frame();
    if (!f || f->width <= 0) {
        Toast::show(this, tr("No frame to capture"), Chip::Kind::Info);
        return false;
    }
    SnapshotInfo info;
    info.source = redacted(m_currentUrl);
    info.formatLine = m_formatLine;
    info.scteState = m_video->scteStateText();
    const bool burn = m_actBurnIn->isChecked();
    const QImage img = SnapshotExporter::render(*f, info, burn);
    if (img.isNull()) { Toast::show(this, tr("Snapshot failed"), Chip::Kind::Err); return false; }
    m_video->showOsd(QStringLiteral("camera"), {});
    if (toClipboard) {
        QApplication::clipboard()->setImage(img);
        Toast::show(this, tr("Frame copied to clipboard (%1×%2)").arg(img.width()).arg(img.height()), Chip::Kind::Ok);
        return true;
    }
    QSettings st;
    QString dir = st.value("snapshot/dir", SnapshotExporter::defaultDir()).toString();
    if (!QDir().mkpath(dir)) dir = SnapshotExporter::defaultDir();
    const QString path = SnapshotExporter::uniquePath(dir, SnapshotExporter::autoFileName(*f, redacted(m_currentUrl)));
    if (!img.save(path, "PNG")) {
        Toast::show(this, tr("Could not write %1").arg(QDir::toNativeSeparators(path)), Chip::Kind::Err, 8000);
        return false;
    }
    Toast::show(this, tr("Snapshot saved: %1").arg(QFileInfo(path).fileName()), Chip::Kind::Ok, 5000, tr("Show"),
                [dir] { QDesktopServices::openUrl(QUrl::fromLocalFile(dir)); });
    return true;
}

void MainWindow::chooseSnapshotDir() {
    QSettings st;
    const QString cur = st.value("snapshot/dir", SnapshotExporter::defaultDir()).toString();
    const QString d = QFileDialog::getExistingDirectory(this, tr("Snapshot folder"), cur);
    if (!d.isEmpty()) st.setValue("snapshot/dir", d);
}

// ---- polish: sessions -----------------------------------------------------------------------------

void MainWindow::saveSession() {
    QSettings st;
    const QString start = QDir(st.value("lastDir", QDir::homePath()).toString()).filePath("session.lpsession");
    QString f = QFileDialog::getSaveFileName(this, tr("Save session"), start, tr("Strata Player session (*.lpsession)"));
    if (f.isEmpty()) return;
    if (!f.endsWith(".lpsession", Qt::CaseInsensitive)) f += ".lpsession";
    QString err;
    if (saveSessionTo(f, &err)) Toast::show(this, tr("Session saved: %1").arg(QFileInfo(f).fileName()), Chip::Kind::Ok);
    else Toast::show(this, tr("Could not save session: %1").arg(err), Chip::Kind::Err, 8000);
}

bool MainWindow::saveSessionTo(const QString& f, QString* err) {
    SessionData d;
    d.source = m_currentUrl;
    d.hwaccel = m_openHwaccel;
    d.geometry = saveGeometry();
    d.dockState = m_fullscreenVideo ? m_preFsState : saveState(kLayoutVersion);
    d.layoutVersion = kLayoutVersion;
    d.tab = m_fullscreenVideo ? m_preFsPage : page();
    d.workspace = m_ws->current();
    for (auto it = m_overlayActs.begin(); it != m_overlayActs.end(); ++it) d.overlays[it.key()] = it.value()->isChecked();
    d.recorderDir = m_recorder->dir();
    d.recorderSplitMB = m_recorder->splitMB();
    d.recorderPreroll = m_recorder->preroll();
    return SessionManager::save(f, d, err);
}

bool MainWindow::loadSessionFrom(const QString& f, QString* err) {
    SessionData d;
    if (!SessionManager::load(f, d, err)) return false;
    applySession(d);
    return true;
}

void MainWindow::openSession() {
    QSettings st;
    const QString f = QFileDialog::getOpenFileName(this, tr("Open session"), st.value("lastDir").toString(),
                                                   tr("Strata Player session (*.lpsession);;All files (*)"));
    if (f.isEmpty()) return;
    QString err;
    if (!loadSessionFrom(f, &err)) {
        Toast::show(this, tr("Could not read session: %1").arg(err), Chip::Kind::Err, 8000);
        return;
    }
    Toast::show(this, tr("Session loaded: %1").arg(QFileInfo(f).fileName()), Chip::Kind::Ok);
}

void MainWindow::applySession(const SessionData& d) {
    if (m_fullscreenVideo) toggleFullscreen();
    if (!d.geometry.isEmpty()) restoreGeometry(d.geometry);
    if (!d.workspace.isEmpty() && m_ws->contains(d.workspace)) m_ws->activate(d.workspace);
    if (!d.dockState.isEmpty() && d.layoutVersion == kLayoutVersion) restoreState(d.dockState, kLayoutVersion);
    for (auto it = d.overlays.begin(); it != d.overlays.end(); ++it)
        if (QAction* a = m_overlayActs.value(it.key())) a->setChecked(it.value());
    m_recorder->applySettings(d.recorderDir, d.recorderSplitMB, d.recorderPreroll);
    setPage(d.tab);
    if (!d.source.isEmpty()) {
        lp::OpenOptions o;
        o.hwaccel = d.hwaccel;
        o.prerollSeconds = SettingsDialog::prerollSeconds();
        o.openTimeoutSec = SettingsDialog::openTimeout();
        openSource(d.source, &o);
    }
}

void MainWindow::reopenLastSource() {
    QString u; bool hw = true;
    if (!SessionManager::lastSource(u, hw)) return;
    lp::OpenOptions o;
    o.hwaccel = hw;
    o.prerollSeconds = SettingsDialog::prerollSeconds();
    o.openTimeoutSec = SettingsDialog::openTimeout();
    openSource(u, &o);
}

// ---- polish: multi-window / help ------------------------------------------------------------------

MultiviewWindow* MainWindow::openMultiviewer() {
    if (m_mv) {
        if (m_mv->isMinimized()) m_mv->showNormal();
        m_mv->raise();
        m_mv->activateWindow();
        return m_mv;
    }
    auto* mv = new MultiviewWindow;
    mv->setAttribute(Qt::WA_DeleteOnClose);
    // "Open in player window" from a tile: an independent full player on that source
    connect(mv, &MultiviewWindow::openInPlayerRequested, this, [](const QString& url) {
        auto* w = new MainWindow;
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->show();
        w->openSource(url);
    });
    mv->show();
    m_mv = mv;
    return mv;
}

MainWindow* MainWindow::newWindow() {
    // Each window owns its PlayerBridge/Player (child QObject); WA_DeleteOnClose joins its threads when closed.
    auto* w = new MainWindow;
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->move(pos() + QPoint(40, 40));
    w->show();
    return w;
}

void MainWindow::showShortcuts() {
    ShortcutsDialog d(this);
    d.exec();
}
