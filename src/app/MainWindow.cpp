#include "MainWindow.h"
#include "panel_common.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QPointer>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QRegularExpression>
#include <QSettings>
#include <QSlider>
#include <QStatusBar>
#include <QStandardPaths>
#include <QStyle>
#include <QTabWidget>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include "AudioMetersPanel.h"
#include "EventLogView.h"
#include "GraphsView.h"
#include "InspectorPanel.h"
#include "OpenSourceDialog.h"
#include "MultiviewWindow.h"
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

namespace {
const int kLayoutVersion = 3;

QString fmtTime(double s, bool tenths = false) {
    if (std::isnan(s) || s < 0) return QStringLiteral("--:--");
    int64_t ms = int64_t(s * 1000);
    int h = int(ms / 3600000), m = int(ms / 60000 % 60), sec = int(ms / 1000 % 60);
    QString r = h ? QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 2, 10, QChar('0'))
                  : QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(sec, 2, 10, QChar('0'));
    if (tenths) r += QString(".%1").arg(int(ms % 1000) / 100);
    return r;
}
QString humanBytes(double b) {
    if (b >= 1e9) return QString("%1 GB").arg(b / 1e9, 0, 'f', 2);
    if (b >= 1e6) return QString("%1 MB").arg(b / 1e6, 0, 'f', 1);
    return QString("%1 kB").arg(b / 1e3, 0, 'f', 0);
}
}

// Credentials (SRT passphrase, RTMP stream key, user:pass@...) never reach the screen/report.
static QString redacted(const QString& url) { return QString::fromStdString(lp::redactUrl(url.toStdString())); }

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("LiveU Player");
    setAcceptDrops(true);
    resize(1500, 920);
    m_bridge = new PlayerBridge(this);
    buildUi();
    buildDocks();
    buildToolbar();
    buildMenus();
    applyStyle();

    connect(m_bridge, &PlayerBridge::stateChanged, this, &MainWindow::onState);
    connect(m_bridge, &PlayerBridge::infoChanged, this, &MainWindow::onInfo);
    connect(m_bridge, &PlayerBridge::frameReady, this, &MainWindow::onFrame);
    connect(m_bridge, &PlayerBridge::eventReceived, this, &MainWindow::onEvent);
    connect(m_bridge, &PlayerBridge::packetsReady, this, &MainWindow::onPackets);
    connect(m_bridge, &PlayerBridge::statsUpdated, this, &MainWindow::onStats);
    connect(m_bridge, &PlayerBridge::recordingUpdated, this, &MainWindow::onRecording);
    connect(m_bridge, &PlayerBridge::tsSnapshotUpdated, this, [this](const lp::TsSnapshot& s) {
        if (m_tabs->currentWidget() == m_ts || true) m_ts->setSnapshot(s);
    });
    connect(m_bridge, &PlayerBridge::metersUpdated, this, [this](const lp::MeterSnapshot& m) {
        if (m_dMeters->isVisible()) m_meters->setSnapshot(m);
    });
    connect(m_timeline, &TimelineWidget::seekRequested, this, [this](double s) { m_bridge->seek(s); });
    connect(m_recorder, &RecorderPanel::startRequested, this, &MainWindow::toggleRecord);
    connect(m_recorder, &RecorderPanel::stopRequested, this, &MainWindow::toggleRecord);
    connect(m_report, &ReportView::refreshRequested, this, &MainWindow::refreshReport);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) { if (m_tabs->currentWidget() == m_report) refreshReport(); });
    connect(m_meters, &AudioMetersPanel::resetLoudnessRequested, this, [this] { m_bridge->player().resetLoudness(); });

    m_defaultState = saveState(kLayoutVersion);
    restoreLayout();
    applySettings();
    updateTransportUi();
}

MainWindow::~MainWindow() {
    // PlayerBridge (child) joins the core threads in its destructor.
}

void MainWindow::buildUi() {
    m_tabs = new QTabWidget;
    m_tabs->setDocumentMode(true);
    // Player tab
    auto* player = new QWidget;
    auto* lay = new QVBoxLayout(player);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    m_video = new VideoWidget;
    lay->addWidget(m_video, 1);
    auto* bar = new QWidget;
    bar->setObjectName("seekBar");
    auto* bl = new QHBoxLayout(bar);
    bl->setContentsMargins(8, 3, 8, 3);
    m_posLabel = new QLabel("--:--");
    m_durLabel = new QLabel("--:--");
    m_posLabel->setMinimumWidth(60);
    m_durLabel->setMinimumWidth(60);
    m_posLabel->setStyleSheet("font-family: monospace");
    m_durLabel->setStyleSheet("font-family: monospace");
    m_seek = new QSlider(Qt::Horizontal);
    m_seek->setRange(0, 10000);
    m_seek->setFocusPolicy(Qt::NoFocus);
    bl->addWidget(m_posLabel);
    bl->addWidget(m_seek, 1);
    bl->addWidget(m_durLabel);
    lay->addWidget(bar);
    m_tabs->addTab(player, tr("Player"));
    m_ts = new TsAnalyzerView;
    m_graphs = new GraphsView;
    m_report = new ReportView;
    m_tabs->addTab(m_ts, tr("TS analyzer"));
    m_tabs->addTab(m_graphs, tr("Graphs"));
    m_tabs->addTab(m_report, tr("Report"));
    setCentralWidget(m_tabs);

    connect(m_seek, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_seek, &QSlider::sliderMoved, this, [this](int v) {
        if (!std::isnan(m_duration)) m_posLabel->setText(fmtTime(m_duration * v / 10000.0));
    });
    connect(m_seek, &QSlider::sliderReleased, this, &MainWindow::onSeekReleased);
    connect(m_video, &VideoWidget::doubleClicked, this, &MainWindow::toggleFullscreen);
    connect(m_video, &VideoWidget::fileDropped, this, [this](const QString& u) { openSource(u); });

    // status bar
    m_stMsg = new QLabel; m_stBitrate = new QLabel; m_stFrames = new QLabel; m_stSync = new QLabel; m_stHw = new QLabel;
    statusBar()->addWidget(m_stMsg, 1);
    for (auto* l : {m_stBitrate, m_stFrames, m_stSync, m_stHw}) { l->setMinimumWidth(110); statusBar()->addPermanentWidget(l); }
    m_stFrames->setMinimumWidth(190);
    m_stBitrate->setText(tr("Bitrate: -"));
    m_stFrames->setText(tr("Frames: - / dropped -"));
    m_stSync->setText(tr("A/V: -"));
    m_stHw->setText(tr("HW: -"));
}

void MainWindow::buildDocks() {
    auto mk = [this](const QString& title, const QString& name, QWidget* w, Qt::DockWidgetArea area) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        addDockWidget(area, d);
        m_docks.push_back(d);
        return d;
    };
    m_inspector = new InspectorPanel;
    m_timeline = new TimelineWidget;
    m_scopes = new ScopesPanel;
    m_meters = new AudioMetersPanel;
    m_events = new EventLogView;
    m_recorder = new RecorderPanel;
    m_dInspector = mk(tr("Inspector"), "dock.inspector", m_inspector, Qt::RightDockWidgetArea);
    m_dMeters = mk(tr("Audio meters"), "dock.meters", m_meters, Qt::RightDockWidgetArea);
    m_dRecorder = mk(tr("Recorder"), "dock.recorder", m_recorder, Qt::RightDockWidgetArea);
    m_dTimeline = mk(tr("Timeline"), "dock.timeline", m_timeline, Qt::BottomDockWidgetArea);
    m_dScopes = mk(tr("Scopes"), "dock.scopes", m_scopes, Qt::BottomDockWidgetArea);
    m_dEvents = mk(tr("Event log"), "dock.events", m_events, Qt::BottomDockWidgetArea);

    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    setCorner(Qt::BottomLeftCorner, Qt::BottomDockWidgetArea);
    splitDockWidget(m_dInspector, m_dMeters, Qt::Vertical);
    tabifyDockWidget(m_dMeters, m_dRecorder);
    m_dMeters->raise();
    splitDockWidget(m_dTimeline, m_dScopes, Qt::Vertical);
    splitDockWidget(m_dScopes, m_dEvents, Qt::Horizontal);
    resizeDocks({m_dInspector, m_dMeters}, {520, 320}, Qt::Vertical);
    resizeDocks({m_dInspector}, {380}, Qt::Horizontal);
    resizeDocks({m_dTimeline, m_dScopes}, {130, 230}, Qt::Vertical);
    resizeDocks({m_dScopes, m_dEvents}, {800, 500}, Qt::Horizontal);
    setDockOptions(QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AnimatedDocks);
}

void MainWindow::buildToolbar() {
    auto* tb = addToolBar(tr("Main"));
    tb->setObjectName("toolbar.main");
    tb->setMovable(false);
    tb->setIconSize(QSize(18, 18));
    m_actOpen = tb->addAction(style()->standardIcon(QStyle::SP_DirOpenIcon), tr("Open"), this, &MainWindow::openFileDialog);
    m_actOpen->setToolTip(tr("Open file (Ctrl+O)"));
    m_src = new QComboBox;
    m_src->setEditable(true);
    m_src->setInsertPolicy(QComboBox::NoInsert);
    m_src->setMinimumWidth(380);
    m_src->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_src->lineEdit()->setPlaceholderText(tr("file path or URL (srt://, udp://, rtmp://, https://...m3u8, rtsp://, ndi://) - Enter to open"));
    m_src->lineEdit()->setClearButtonEnabled(true);
    QSettings st;
    for (const auto& u : st.value("history").toStringList()) m_src->addItem(redacted(u), u);
    m_src->setCurrentIndex(-1);
    connect(m_src->lineEdit(), &QLineEdit::returnPressed, this, &MainWindow::openFromCombo);
    connect(m_src, qOverload<int>(&QComboBox::activated), this, [this](int) { openFromCombo(); });
    tb->addWidget(m_src);
    tb->addSeparator();
    m_actPlay = tb->addAction(style()->standardIcon(QStyle::SP_MediaPlay), tr("Play"), this, &MainWindow::togglePlay);
    m_actStop = tb->addAction(style()->standardIcon(QStyle::SP_MediaStop), tr("Stop"), this, &MainWindow::stopPlayback);
    m_liveBadge = new QLabel;
    m_liveBadge->setAlignment(Qt::AlignCenter);
    m_liveBadge->setMinimumWidth(78);
    tb->addWidget(m_liveBadge);
    tb->addSeparator();
    m_actRec = tb->addAction(tr("REC"), this, &MainWindow::toggleRecord);
    m_actRec->setCheckable(true);
    m_actRec->setToolTip(tr("Start/stop recording (R)"));
    m_recBadge = new QLabel;
    m_recBadge->setMinimumWidth(130);
    tb->addWidget(m_recBadge);
    tb->addSeparator();
    auto* vl = new QLabel(tr(" Vol "));
    tb->addWidget(vl);
    m_volume = new QSlider(Qt::Horizontal);
    m_volume->setRange(0, 100);
    m_volume->setFixedWidth(90);
    m_volume->setValue(QSettings().value("volume", 80).toInt());
    m_volume->setFocusPolicy(Qt::NoFocus);
    connect(m_volume, &QSlider::valueChanged, this, [this](int v) { m_bridge->setVolume(v / 100.f); QSettings().setValue("volume", v); });
    m_bridge->setVolume(m_volume->value() / 100.f);
    tb->addWidget(m_volume);
    tb->addSeparator();
    m_actSnap = tb->addAction(style()->standardIcon(QStyle::SP_DialogSaveButton), tr("Snapshot"), this, [this] { snapshot(false); });
    m_actSnap->setShortcut(Qt::Key_S);
    m_actSnap->setToolTip(tr("Save current frame as PNG (S)"));
    tb->addAction(style()->standardIcon(QStyle::SP_FileDialogDetailedView), tr("Settings"), this, [this] {
        SettingsDialog d(this);
        connect(&d, &SettingsDialog::changed, this, &MainWindow::applySettings);
        d.exec();
    });
}

void MainWindow::buildMenus() {
    auto* mf = menuBar()->addMenu(tr("&File"));
    auto* a = mf->addAction(tr("Open file..."), this, &MainWindow::openFileDialog, QKeySequence::Open);
    Q_UNUSED(a);
    mf->addAction(tr("Open URL..."), QKeySequence(Qt::CTRL | Qt::Key_L), this, &MainWindow::openUrlDialog);
    mf->addAction(tr("Multiviewer..."), QKeySequence(Qt::CTRL | Qt::Key_M), this, [this] { openMultiviewer(); });
    m_recentMenu = mf->addMenu(tr("Recent"));
    rebuildRecentMenu();
    m_actReopen = mf->addAction(tr("Reopen last source"), this, &MainWindow::reopenLastSource);
    {
        QString u; bool hw;
        m_actReopen->setEnabled(SessionManager::lastSource(u, hw));
    }
    mf->addSeparator();
    mf->addAction(tr("New window"), QKeySequence::New, this, [this] { newWindow(); });
    mf->addAction(tr("Save session..."), QKeySequence(Qt::CTRL | Qt::Key_S), this, &MainWindow::saveSession);
    mf->addAction(tr("Open session..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), this, &MainWindow::openSession);
    mf->addSeparator();
    mf->addAction(tr("Export report..."), this, &MainWindow::exportReport);
    mf->addSeparator();
    mf->addAction(tr("Quit"), QKeySequence::Quit, this, &QWidget::close)->setMenuRole(QAction::QuitRole);

    auto* mp = menuBar()->addMenu(tr("&Playback"));
    auto* pp = mp->addAction(tr("Play / Pause"), this, &MainWindow::togglePlay);
    pp->setShortcut(Qt::Key_Space);
    mp->addAction(tr("Stop"), this, &MainWindow::stopPlayback);
    mp->addSeparator();
    mp->addAction(tr("Seek back 5 s"), QKeySequence(Qt::Key_Left), this, [this] { seekRelative(-5); });
    mp->addAction(tr("Seek forward 5 s"), QKeySequence(Qt::Key_Right), this, [this] { seekRelative(5); });
    mp->addSeparator();
    mp->addAction(tr("Toggle video fullscreen"), QKeySequence(Qt::Key_F), this, &MainWindow::toggleFullscreen);
    {
        auto* dm = mp->addMenu(tr("Deinterlace"));
        auto* grp = new QActionGroup(this);
        const int cur = SettingsDialog::deinterlace();
        const std::pair<QString, int> modes[] = {{tr("Auto (interlaced frames only)"), -1}, {tr("Off"), 0}, {tr("Always"), 1}};
        for (const auto& [label, mode] : modes) {
            QAction* a = dm->addAction(label);
            a->setCheckable(true);
            a->setChecked(mode == cur);
            grp->addAction(a);
            const int md = mode;
            connect(a, &QAction::triggered, this, [this, md] {
                SettingsDialog::setDeinterlace(md);
                if (m_bridge->isOpen()) m_bridge->player().setDeinterlace(md); // applies live
            });
        }
    }
    mp->addSeparator();
    mp->addAction(m_actSnap);
    m_actCopyFrame = mp->addAction(tr("Copy frame to clipboard"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C), this, [this] { snapshot(true); });
    m_actBurnIn = mp->addAction(tr("Snapshot with info burn-in"));
    m_actBurnIn->setCheckable(true);
    m_actBurnIn->setChecked(QSettings().value("snapshot/burnIn", true).toBool());
    connect(m_actBurnIn, &QAction::toggled, this, [](bool b) { QSettings().setValue("snapshot/burnIn", b); });
    mp->addAction(tr("Snapshot folder..."), this, &MainWindow::chooseSnapshotDir);

    auto* mr = menuBar()->addMenu(tr("&Record"));
    mr->addAction(tr("Start / stop recording"), QKeySequence(Qt::Key_R), this, &MainWindow::toggleRecord);
    mr->addAction(tr("Show recorder panel"), this, [this] { m_dRecorder->show(); m_dRecorder->raise(); });

    auto* mv = menuBar()->addMenu(tr("&View"));
    for (auto* d : m_docks) {
        QAction* ta = d->toggleViewAction();
        if (d == m_dInspector) ta->setShortcut(Qt::Key_I);
        mv->addAction(ta);
    }
    mv->addSeparator();
    auto addTog = [&](const QString& id, const QString& t, bool on, auto setter) {
        QAction* x = mv->addAction(t);
        m_overlayActs[id] = x;
        x->setCheckable(true);
        QSettings s;
        bool v = s.value("overlay/" + t, on).toBool();
        x->setChecked(v);
        setter(v);
        connect(x, &QAction::toggled, this, [setter, t](bool b) { QSettings().setValue("overlay/" + t, b); setter(b); });
    };
    addTog("timecode", tr("Overlay: timecode"), true, [this](bool b) { m_video->setShowTimecode(b); });
    addTog("scte", tr("Overlay: SCTE-35 badge"), true, [this](bool b) { m_video->setShowScte(b); });
    addTog("captions", tr("Overlay: captions"), true, [this](bool b) { m_video->setShowCaptions(b); });
    addTog("format", tr("Overlay: format"), true, [this](bool b) { m_video->setShowFormat(b); });
    addTog("safeAreas", tr("Safe areas"), false, [this](bool b) { m_video->setSafeArea(b); });
    addTog("centerCross", tr("Center cross"), false, [this](bool b) { m_video->setCenterCross(b); });
    mv->addSeparator();
    const char* names[] = {"Player", "TS analyzer", "Graphs", "Report"};
    for (int i = 0; i < 4; ++i) {
        mv->addAction(tr(names[i]), QKeySequence(Qt::CTRL | (Qt::Key_1 + i)), this, [this, i] { m_tabs->setCurrentIndex(i); });
    }
    mv->addSeparator();
    mv->addAction(tr("Reset layout"), this, &MainWindow::resetLayout);

    auto* mh = menuBar()->addMenu(tr("&Help"));
    mh->addAction(tr("Keyboard shortcuts"), QKeySequence(Qt::Key_F1), this, &MainWindow::showShortcuts);
    mh->addAction(tr("About LiveU Player"), this, &MainWindow::showAbout)->setMenuRole(QAction::AboutRole);
}

void MainWindow::applyStyle() {
    setStyleSheet(R"(
        QToolBar { spacing: 4px; padding: 3px; border-bottom: 1px solid #2a2d33; }
        QToolBar QLabel { padding: 0 4px; }
        QDockWidget { font-weight: 600; }
        QDockWidget::title { background: #23262b; padding: 4px 8px; }
        QStatusBar QLabel { color: #aab0ba; padding: 0 6px; }
        QTabWidget::pane { border: 0; }
        QTabBar::tab { padding: 5px 14px; }
        QTreeView { alternate-background-color: #1f2227; }
        QSlider::groove:horizontal { height: 4px; background: #3a3e46; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #3d8bfd; border-radius: 2px; }
        QSlider::handle:horizontal { width: 12px; margin: -5px 0; border-radius: 6px; background: #d5d9e0; }
        #seekBar { background: #181a1e; }
    )");
}

void MainWindow::applySettings() {
    m_video->setSmooth(SettingsDialog::smoothScaling());
    m_recorder->setPrerollSeconds(SettingsDialog::prerollSeconds());
}

// ---- open / history ---------------------------------------------------------------------------

void MainWindow::addHistory(const QString& s) {
    QSettings st;
    QStringList h = st.value("history").toStringList();
    h.removeAll(s);
    h.prepend(s);
    while (h.size() > 20) h.removeLast();
    st.setValue("history", h);
    m_src->blockSignals(true);
    m_src->clear();
    for (const auto& u : h) m_src->addItem(redacted(u), u); // shown redacted, real URL as item data
    m_src->setCurrentIndex(0);
    m_src->blockSignals(false);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    const QStringList h = QSettings().value("history").toStringList();
    for (const auto& s : h) m_recentMenu->addAction(redacted(s), this, [this, s] { openSource(s); });
    if (!h.isEmpty()) {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction(tr("Clear history"), this, [this] {
            QSettings().remove("history");
            m_src->clear();
            rebuildRecentMenu();
        });
    }
    m_recentMenu->setEnabled(!h.isEmpty());
}

void MainWindow::openFileDialog() {
    QSettings st;
    QString f = QFileDialog::getOpenFileName(this, tr("Open media file"), st.value("lastDir").toString(),
        tr("Media (*.ts *.m2ts *.mts *.mp4 *.mov *.mxf *.mkv *.webm *.avi *.flv *.m3u8 *.mp3 *.aac *.wav);;All files (*)"));
    if (f.isEmpty()) return;
    st.setValue("lastDir", QFileInfo(f).absolutePath());
    openSource(f);
}

QString MainWindow::comboUrl() const {
    // the combo shows redacted URLs; map a displayed entry back to the real one
    const QString s = m_src->currentText().trimmed();
    const int i = m_src->findText(s);
    if (i >= 0 && m_src->itemData(i).isValid()) return m_src->itemData(i).toString();
    return s;
}

void MainWindow::openUrlDialog() {
    OpenSourceDialog d(this, comboUrl());
    if (d.exec() != QDialog::Accepted || d.url().isEmpty()) return;
    lp::OpenOptions o = d.options();
    openSource(d.url(), &o);
}

void MainWindow::openFromCombo() {
    const QString s = comboUrl();
    if (!s.isEmpty()) openSource(s);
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
    // Fresh session: clear every view.
    m_video->clear();
    m_inspector->clear();
    m_timeline->clear();
    m_pendingScte.clear();
    m_scopes->clear();
    m_meters->clear();
    m_events->clear();
    m_ts->clear();
    m_graphs->clear();
    m_info = {};
    m_stats = {};
    m_duration = NAN;
    m_live = true;
    m_paused = false;
    m_currentUrl = url;
    m_openHwaccel = o.hwaccel;
    m_formatLine.clear();
    m_video->setMessage(tr("Opening %1 ...").arg(redacted(url)));
    m_video->setFormatText({});
    addHistory(url);
    {
        const QString shown = redacted(url);
        const QString name = QFileInfo(url).exists() ? QFileInfo(url).fileName() : shown;
        setWindowTitle(QString("LiveU Player - %1").arg(name));
    }
    if (!m_bridge->open(o)) {
        m_video->setMessage(tr("Failed to open %1").arg(redacted(url)));
        statusBar()->showMessage(tr("Failed to start opening %1").arg(redacted(url)), 5000);
    }
    m_recorder->setSourceActive(true);
    updateTransportUi();
}

// ---- transport --------------------------------------------------------------------------------

void MainWindow::togglePlay() {
    if (!m_bridge->isOpen()) {
        if (!m_currentUrl.isEmpty()) openSource(m_currentUrl);
        else openFromCombo();
        return;
    }
    if (m_state == lp::PlayerState::Ended && !m_live) { openSource(m_currentUrl); return; }
    m_paused = !m_paused;
    m_bridge->setPaused(m_paused);
    updateTransportUi();
}

void MainWindow::stopPlayback() {
    if (m_actRec->isChecked() || m_recorder->isRecording()) { m_bridge->stopRecording(); }
    m_bridge->close();
    m_paused = false;
    m_state = lp::PlayerState::Idle;
    m_video->clear();
    m_video->setMessage({});
    m_recorder->setSourceActive(false);
    m_recorder->setStatus({});
    m_actRec->setChecked(false);
    m_recBadge->clear();
    m_meters->clear();
    m_scopes->clear();
    statusBar()->clearMessage();
    m_stMsg->setText(tr("Stopped"));
    updateTransportUi();
}

void MainWindow::seekRelative(double dt) {
    if (!m_bridge->isOpen() || m_live || std::isnan(m_stats.position)) return;
    double t = std::max(0.0, m_stats.position + dt);
    if (!std::isnan(m_duration)) t = std::min(t, std::max(0.0, m_duration - 0.1));
    m_bridge->seek(t);
}

void MainWindow::onSeekReleased() {
    m_seeking = false;
    if (std::isnan(m_duration) || !m_bridge->isOpen()) return;
    m_bridge->seek(m_duration * m_seek->value() / 10000.0);
}

void MainWindow::toggleRecord() {
    if (!m_bridge->isOpen()) { m_actRec->setChecked(false); return; }
    if (m_bridge->recordingStatus().active) {
        m_bridge->stopRecording();
        m_actRec->setChecked(false);
        m_recorder->setStatus(m_bridge->recordingStatus());
        m_recBadge->clear();
        return;
    }
    std::string err;
    if (!m_bridge->startRecording(m_recorder->options(), &err)) {
        m_actRec->setChecked(false);
        QMessageBox::warning(this, tr("Recording"), tr("Could not start recording: %1").arg(QString::fromStdString(err)));
        return;
    }
    m_actRec->setChecked(true);
    m_recorder->setStatus(m_bridge->recordingStatus());
}

void MainWindow::updateTransportUi() {
    const bool open = m_bridge->isOpen();
    const bool playing = open && !m_paused && m_state != lp::PlayerState::Ended && m_state != lp::PlayerState::Error;
    m_actPlay->setIcon(style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
    m_actPlay->setText(playing ? tr("Pause") : tr("Play"));
    m_actStop->setEnabled(open);
    m_seek->setEnabled(open && !m_live);
    m_seek->setVisible(true);
    QString badge, style;
    if (!open) { badge = tr("IDLE"); style = "background:#3a3e46;color:#aab0ba"; }
    else if (m_state == lp::PlayerState::Opening) { badge = tr("OPENING"); style = "background:#7a5a10;color:white"; }
    else if (m_state == lp::PlayerState::Error) { badge = tr("ERROR"); style = "background:#8a2020;color:white"; }
    else if (m_live) { badge = tr("LIVE"); style = "background:#c62828;color:white;font-weight:bold"; }
    else { badge = fmtTime(m_duration); style = "background:#2d4a73;color:white"; }
    m_liveBadge->setText(badge);
    m_liveBadge->setStyleSheet(style + ";border-radius:3px;padding:2px 6px");
    m_actRec->setEnabled(open);
    if (!open) { m_posLabel->setText("--:--"); m_durLabel->setText("--:--"); m_seek->setValue(0); }
}

// ---- bridge slots -----------------------------------------------------------------------------

void MainWindow::onState(int s, const QString& msg) {
    m_state = lp::PlayerState(s);
    m_paused = (m_state == lp::PlayerState::Paused);
    QString t = QString::fromLatin1(lp::toString(m_state));
    m_stMsg->setText(msg.isEmpty() ? t : QString("%1: %2").arg(t, msg));
    if (m_state == lp::PlayerState::Error) {
        m_video->clear();
        m_video->setMessage(tr("Error: %1").arg(msg.isEmpty() ? tr("could not open source") : msg));
    } else if (m_state == lp::PlayerState::Ended) {
        m_video->setMessage(tr("End of stream"));
    }
    updateTransportUi();
}

void MainWindow::onInfo(const lp::MediaInfo& info) {
    m_info = info;
    m_inspector->setMediaInfo(info);
    m_live = info.container.isLive || std::isnan(info.container.duration);
    m_duration = m_live ? NAN : info.container.duration;
    m_timeline->setDuration(m_duration);
    m_durLabel->setText(m_live ? tr("LIVE") : fmtTime(m_duration));
    // format string for the overlay
    for (const auto& s : info.streams) {
        if (s.mediaType != "video") continue;
        QString f = QString("%1x%2").arg(s.width).arg(s.height);
        if (!s.fieldOrder.empty() && s.fieldOrder != "progressive" && s.fieldOrder != "unknown") f += "i";
        if (s.avgFrameRate > 0) f += QString(" %1 fps").arg(s.avgFrameRate, 0, 'f', s.avgFrameRate == std::floor(s.avgFrameRate) ? 0 : 2);
        f += " | " + QString::fromStdString(s.codecName);
        if (!s.profile.empty()) f += " " + QString::fromStdString(s.profile);
        if (!s.pixFmt.empty()) f += " | " + QString::fromStdString(s.pixFmt);
        if (!s.hdrFormat.empty() && s.hdrFormat != "SDR") f += " | " + QString::fromStdString(s.hdrFormat);
        for (const auto& a : info.streams)
            if (a.mediaType == "audio") {
                f += QString(" | %1 %2ch %3k").arg(QString::fromStdString(a.codecName)).arg(a.channels).arg(a.sampleRate / 1000.0, 0, 'f', 1);
                break;
            }
        m_formatLine = f;
        m_video->setFormatText(f);
        break;
    }
    updateTransportUi();
}

void MainWindow::onFrame(std::shared_ptr<const lp::VideoFrame> f) {
    m_video->setFrame(f);
    if (m_dScopes->isVisible()) m_scopes->updateFrame(f);
    m_graphs->addVideoFrameInfo(f->pts, f->pictType, f->packetSize);
}

void MainWindow::onPackets(const std::vector<lp::PacketStat>& b) {
    for (const auto& p : b) {
        m_timeline->addPacket(p);
        m_graphs->addPacket(p);
    }
}

void MainWindow::onEvent(const lp::AnalysisEvent& ev) {
    m_events->addEvent(ev);
    m_timeline->addEvent(ev);
    m_ts->addEvent(ev);
    if (ev.type == lp::EventType::Scte35) {
        // Files are read ahead of playback: hold the badge until the playhead reaches the splice time.
        const double pos = m_stats.position;
        if (!std::isnan(ev.pts) && (std::isnan(pos) || (ev.pts > pos + 0.1 && ev.pts - pos < 600))) m_pendingScte.push_back(ev);
        else showScteBadge(ev);
    } else if (ev.type == lp::EventType::Error) {
        statusBar()->showMessage(QString::fromStdString(ev.title), 5000);
    }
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
    m_inspector->setStats(s);
    m_stBitrate->setText(tr("Bitrate: %1").arg(s.inputBitrateBps >= 1e6 ? QString("%1 Mb/s").arg(s.inputBitrateBps / 1e6, 0, 'f', 2)
                                                                       : QString("%1 kb/s").arg(s.inputBitrateBps / 1e3, 0, 'f', 0)));
    m_stFrames->setText(tr("Frames: %1 / dropped %2").arg(s.videoFramesPresented).arg(s.videoFramesDropped));
    m_stSync->setText(tr("A/V: %1 ms").arg(s.avSyncMs, 0, 'f', 0));
    m_stHw->setText(tr("HW: %1").arg(s.hwaccel.empty() ? tr("none") : QString::fromStdString(s.hwaccel)));
    if (!std::isnan(s.position)) {
        m_timeline->setPosition(s.position);
        for (auto it = m_pendingScte.begin(); it != m_pendingScte.end();) {
            if (it->pts <= s.position || it->pts - s.position > 600) { showScteBadge(*it); it = m_pendingScte.erase(it); }
            else ++it;
        }
        if (!m_seeking) {
            m_posLabel->setText(fmtTime(s.position, true));
            if (!m_live && !std::isnan(m_duration) && m_duration > 0)
                m_seek->setValue(int(std::clamp(s.position / m_duration, 0.0, 1.0) * 10000));
        }
    }
    if (m_live && !std::isnan(s.wallclock)) m_posLabel->setText(fmtTime(s.wallclock));
}

void MainWindow::onRecording(const lp::RecordingStatus& r) {
    m_recorder->setStatus(r);
    if (r.active) {
        QString t = QString("REC  %1  %2").arg(humanBytes(double(r.bytesWritten))).arg(fmtTime(r.seconds));
        if (r.droppedBytes > 0) {
            // disk could not keep up: the file has holes - make that impossible to miss
            t += tr("  INCOMPLETE: %1 dropped").arg(humanBytes(double(r.droppedBytes)));
            m_recBadge->setToolTip(tr("Recording incomplete: %1 bytes (%2 packets) dropped because the disk could not keep up")
                                       .arg(r.droppedBytes).arg(r.droppedPackets));
            m_recBadge->setStyleSheet("background:#ef6c00;color:white;font-weight:bold;border-radius:3px;padding:2px 6px");
        } else {
            m_recBadge->setToolTip({});
            m_recBadge->setStyleSheet("background:#c62828;color:white;font-weight:bold;border-radius:3px;padding:2px 6px");
        }
        m_recBadge->setText(t);
    } else m_recBadge->clear(), m_recBadge->setStyleSheet({});
    if (m_actRec->isChecked() != r.active) m_actRec->setChecked(r.active);
    m_wasRecording = r.active;
}

// ---- misc -------------------------------------------------------------------------------------

void MainWindow::refreshReport() {
    m_report->setContent(m_info, m_bridge->isOpen() ? m_bridge->player().tsSnapshot() : lp::TsSnapshot{},
                         m_bridge->isOpen() && m_bridge->player().isTsSource(), m_stats, m_events->toCsv(), redacted(m_currentUrl));
}

void MainWindow::exportReport() {
    refreshReport();
    m_tabs->setCurrentWidget(m_report);
    QString f = QFileDialog::getSaveFileName(this, tr("Export report"), "liveu-report.txt", tr("Text (*.txt)"));
    if (f.isEmpty()) return;
    QFile file(f);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) file.write(m_report->text().toUtf8());
    else QMessageBox::warning(this, tr("Export report"), file.errorString());
}

void MainWindow::toggleFullscreen() {
    if (!m_fullscreenVideo) {
        m_preFsState = saveState(kLayoutVersion);
        m_preFsMaximized = isMaximized();
        m_tabs->setCurrentIndex(0);
        for (auto* d : m_docks) d->hide();
        for (auto* tb : findChildren<QToolBar*>()) tb->hide();
        menuBar()->hide();
        statusBar()->hide();
        m_tabs->tabBar()->hide();
        findChild<QWidget*>("seekBar")->hide();
        showFullScreen();
        m_fullscreenVideo = true;
    } else {
        showNormal();
        if (m_preFsMaximized) showMaximized();
        restoreState(m_preFsState, kLayoutVersion);
        for (auto* tb : findChildren<QToolBar*>()) tb->show();
        menuBar()->show();
        statusBar()->show();
        m_tabs->tabBar()->show();
        findChild<QWidget*>("seekBar")->show();
        m_fullscreenVideo = false;
    }
}

void MainWindow::setCurrentTab(int i) { m_tabs->setCurrentIndex(i); }

void MainWindow::startRecordingTo(const QString& dir) {
    if (!m_bridge->isOpen() || m_bridge->recordingStatus().active) return;
    lp::RecordOptions o = m_recorder->options();
    o.directory = dir.toStdString();
    std::string err;
    if (m_bridge->startRecording(o, &err)) m_actRec->setChecked(true);
    else statusBar()->showMessage(tr("Recording failed: %1").arg(QString::fromStdString(err)), 8000);
}

void MainWindow::resetLayout() {
    restoreState(m_defaultState, kLayoutVersion);
    for (auto* d : m_docks) d->show();
}

void MainWindow::saveLayout() {
    if (m_fullscreenVideo) return;
    QSettings s;
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState(kLayoutVersion));
}

void MainWindow::restoreLayout() {
    QSettings s;
    if (s.contains("window/geometry")) restoreGeometry(s.value("window/geometry").toByteArray());
    if (s.contains("window/state")) restoreState(s.value("window/state").toByteArray(), kLayoutVersion);
}

void MainWindow::showAbout() {
    QMessageBox::about(this, tr("About LiveU Player"),
        tr("<h3>LiveU Player %1</h3><p>Video player and analyzer for LiveU support engineers.</p>"
           "<p><b>FFmpeg</b><br><small>%2</small></p><p>Qt %3</p>")
            .arg(QApplication::applicationVersion(),
                 QString::fromStdString(lp::ffmpegVersionInfo()).toHtmlEscaped().replace("\n", "<br>"),
                 QString::fromLatin1(qVersion())));
}

void MainWindow::closeEvent(QCloseEvent* e) {
    saveLayout();
    if (!m_currentUrl.isEmpty()) SessionManager::rememberLastSource(m_currentUrl, m_openHwaccel);
    if (m_bridge->recordingStatus().active) m_bridge->stopRecording();
    m_bridge->close();
    QMainWindow::closeEvent(e);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls() || e->mimeData()->hasText()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
    if (e->mimeData()->hasUrls()) {
        const QUrl u = e->mimeData()->urls().value(0);
        openSource(u.isLocalFile() ? u.toLocalFile() : u.toString());
        e->acceptProposedAction();
    } else if (e->mimeData()->hasText()) {
        openSource(e->mimeData()->text().trimmed());
        e->acceptProposedAction();
    }
}

// ---- polish: snapshots ------------------------------------------------------------------------

bool MainWindow::snapshot(bool toClipboard) {
    const std::shared_ptr<const lp::VideoFrame> f = m_video->frame();
    if (!f || f->width <= 0) {
        statusBar()->showMessage(tr("No frame to capture"), 4000);
        return false;
    }
    SnapshotInfo info;
    info.source = redacted(m_currentUrl);
    info.formatLine = m_formatLine;
    info.scteState = m_video->scteStateText();
    const bool burn = m_actBurnIn->isChecked();
    const QImage img = SnapshotExporter::render(*f, info, burn);
    if (img.isNull()) { statusBar()->showMessage(tr("Snapshot failed"), 4000); return false; }
    if (toClipboard) {
        QApplication::clipboard()->setImage(img);
        statusBar()->showMessage(tr("Frame copied to clipboard (%1x%2)").arg(img.width()).arg(img.height()), 5000);
        return true;
    }
    QSettings st;
    QString dir = st.value("snapshot/dir", SnapshotExporter::defaultDir()).toString();
    if (!QDir().mkpath(dir)) dir = SnapshotExporter::defaultDir();
    const QString path = SnapshotExporter::uniquePath(dir, SnapshotExporter::autoFileName(*f, redacted(m_currentUrl)));
    if (!img.save(path, "PNG")) {
        statusBar()->showMessage(tr("Could not write %1").arg(QDir::toNativeSeparators(path)), 8000);
        return false;
    }
    statusBar()->showMessage(tr("Snapshot saved: %1").arg(QDir::toNativeSeparators(path)), 8000);
    return true;
}

void MainWindow::chooseSnapshotDir() {
    QSettings st;
    const QString cur = st.value("snapshot/dir", SnapshotExporter::defaultDir()).toString();
    const QString d = QFileDialog::getExistingDirectory(this, tr("Snapshot folder"), cur);
    if (!d.isEmpty()) st.setValue("snapshot/dir", d);
}

// ---- polish: sessions -------------------------------------------------------------------------

void MainWindow::saveSession() {
    QSettings st;
    const QString start = QDir(st.value("lastDir", QDir::homePath()).toString()).filePath("session.lpsession");
    QString f = QFileDialog::getSaveFileName(this, tr("Save session"), start, tr("LiveU Player session (*.lpsession)"));
    if (f.isEmpty()) return;
    if (!f.endsWith(".lpsession", Qt::CaseInsensitive)) f += ".lpsession";
    QString err;
    if (saveSessionTo(f, &err)) statusBar()->showMessage(tr("Session saved: %1").arg(QDir::toNativeSeparators(f)), 6000);
    else QMessageBox::warning(this, tr("Save session"), err);
}

bool MainWindow::saveSessionTo(const QString& f, QString* err) {
    SessionData d;
    d.source = m_currentUrl;
    d.hwaccel = m_openHwaccel;
    d.geometry = saveGeometry();
    d.dockState = m_fullscreenVideo ? m_preFsState : saveState(kLayoutVersion);
    d.layoutVersion = kLayoutVersion;
    d.tab = m_tabs->currentIndex();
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
                                                   tr("LiveU Player session (*.lpsession);;All files (*)"));
    if (f.isEmpty()) return;
    QString err;
    if (!loadSessionFrom(f, &err)) {
        QMessageBox::warning(this, tr("Open session"), tr("Could not read session: %1").arg(err));
        return;
    }
    statusBar()->showMessage(tr("Session loaded: %1").arg(QDir::toNativeSeparators(f)), 6000);
}

void MainWindow::applySession(const SessionData& d) {
    if (m_fullscreenVideo) toggleFullscreen();
    if (!d.geometry.isEmpty()) restoreGeometry(d.geometry);
    if (!d.dockState.isEmpty() && d.layoutVersion == kLayoutVersion) restoreState(d.dockState, kLayoutVersion);
    for (auto it = d.overlays.begin(); it != d.overlays.end(); ++it)
        if (QAction* a = m_overlayActs.value(it.key())) a->setChecked(it.value());
    m_recorder->applySettings(d.recorderDir, d.recorderSplitMB, d.recorderPreroll);
    m_tabs->setCurrentIndex(std::clamp(d.tab, 0, m_tabs->count() - 1));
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

// ---- polish: multi-window / help --------------------------------------------------------------

MultiviewWindow* MainWindow::openMultiviewer() {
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
