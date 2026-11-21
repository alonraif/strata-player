#include "MultiviewWindow.h"
#include "WindowFit.h"
#include <QApplication>
#include <QAbstractSpinBox>
#include <QAction>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QOpenGLWidget>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "MultiviewTile.h"
#include "PlayerBridge.h"
#include "VideoWidget.h"
#include "panel_common.h"
#include "theme/Theme.h"
#include "widgets/Chip.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"
#include "widgets/TransportHud.h"
#if !defined(_WIN32)
#include <sys/resource.h>
#endif

namespace {
double steadySec() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
bool looksLive(const QString& url) {
    const QString s = url.section("://", 0, 0).toLower();
    if (!url.contains("://")) return false;
    static const QStringList live = {"udp", "srt", "rtp", "rist", "tcp", "rtmp", "rtmps", "rtsp", "rtsps", "ndi"};
    return live.contains(s);
}
double cpuSeconds() {
#if !defined(_WIN32)
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    return ru.ru_utime.tv_sec + ru.ru_utime.tv_usec / 1e6 + ru.ru_stime.tv_sec + ru.ru_stime.tv_usec / 1e6;
#else
    return NAN;
#endif
}
} // namespace


MultiviewWindow::MultiviewWindow(QWidget* parent) : QWidget(parent, Qt::Window) {
    setWindowTitle(tr("Strata Player - Multiviewer"));
    setAccessibleName(tr("Multiviewer"));
    resize(WindowFit::defaultSize(screen(), QSize(1600, 960)));
    WindowFit::install(this);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    // ---- toolbar (same tokens / widgets as the main shell)
    auto* bar = new QWidget;
    bar->setObjectName("mvToolbar");
    auto* top = new QHBoxLayout(bar);
    top->setContentsMargins(Theme::s3, Theme::s2, Theme::s3, Theme::s2);
    top->setSpacing(Theme::s2);

    m_layoutSeg = new Segmented;
    m_layoutSeg->setAccessibleName(tr("Layout"));
    m_layoutSeg->addItem("1", "square", tr("Single tile (1\u00d71)"));
    m_layoutSeg->addItem("1\u00d72", "columns-2", tr("Two tiles side by side (1\u00d72)"));
    m_layoutSeg->addItem("2\u00d72", "grid-2x2", tr("Four tiles (2\u00d72)"));
    m_layoutSeg->setCurrentIndex(2);

    m_modeSeg = new Segmented;
    m_modeSeg->setAccessibleName(tr("Sync mode"));
    m_modeSeg->addItem(tr("Unsynced"), {}, tr("Every tile runs on its own clock"));
    m_modeSeg->addItem(tr("Start"), {}, tr("Synced on a shared clock, aligned by the first frame of each source"));
    m_modeSeg->addItem(tr("Timecode"), {}, tr("Synced on a shared clock, aligned by embedded timecode"));
    m_modeSeg->setCurrentIndex(1);

    m_syncChip = new Chip;
    m_syncChip->setAccessibleName(tr("Sync status"));

    m_takeBtn = new QPushButton(tr("Take"));
    m_takeBtn->setProperty("variant", "primary");
    m_takeBtn->setToolTip(IconButton::tooltipWithShortcut(tr("Take: make the PVW tile PGM"), QKeySequence(Qt::Key_Return)));
    m_takeBtn->setAccessibleName(tr("Take"));
    m_takeBtn->setEnabled(false);
    m_takeBtn->hide();

    m_tallyBtn = new IconButton("radio", tr("Tally mode: click assigns PVW (green), Take makes it PGM (red)"));
    m_tallyBtn->setCheckable(true);
    m_tallyBtn->setAccessibleName(tr("PGM/PVW tally mode"));
    m_infoBtn = new IconButton("info", tr("Multiviewer controls"));
    m_infoBtn->setAccessibleName(tr("Multiviewer help"));
    m_infoBtn->setToolTip(tr("Click = select (audible)\nDouble-click = solo\nRight-click = more\n1\u20134 = select tile\nF = fullscreen\nEsc = exit solo / fullscreen"));
    m_fsBtn = new IconButton("maximize", tr("Fullscreen"));
    m_fsBtn->setShortcutHint(QKeySequence(Qt::Key_F));
    m_fsBtn->setToolTip(IconButton::tooltipWithShortcut(tr("Fullscreen"), QKeySequence(Qt::Key_F)));

    top->addWidget(m_layoutSeg);
    top->addSpacing(Theme::s2);
    top->addWidget(m_modeSeg);
    top->addWidget(m_syncChip);
    top->addStretch(1);
    top->addWidget(m_takeBtn);
    top->addWidget(m_tallyBtn);
    top->addWidget(m_infoBtn);
    top->addWidget(m_fsBtn);
    v->addWidget(bar);

    // ---- tile grid (+ the transport HUD floating over its bottom edge)
    m_stage = new QWidget;
    m_grid = new QGridLayout(m_stage);
    m_grid->setContentsMargins(Theme::s2, 0, Theme::s2, Theme::s2);
    m_grid->setSpacing(Theme::s2);
    for (int i = 0; i < 4; ++i) {
        auto* t = new MultiviewTile(i, this);
        m_tiles[size_t(i)] = t;
        connect(t, &MultiviewTile::clicked, this, &MultiviewWindow::onTileClicked);
        connect(t, &MultiviewTile::soloRequested, this, &MultiviewWindow::toggleSolo);
        connect(t, &MultiviewTile::openRequested, this, [this](MultiviewTile* tile, const QString& u) { openTile(tile->index(), u); });
        connect(t, &MultiviewTile::openInPlayerRequested, this, &MultiviewWindow::openInPlayerRequested);
        connect(t, &MultiviewTile::manualOffsetChanged, this, [this](MultiviewTile*) { applySync(true); });
        connect(t, &MultiviewTile::stateChanged, this, [this](MultiviewTile*) { updateTransport(); });
    }
    v->addWidget(m_stage, 1);

    m_selected = m_tiles[0];
    m_tiles[0]->setSelected(true);
    relayout();
    for (auto* t : m_tiles) t->setSyncControlsVisible(m_mode != Unsynced);

    m_hud = new TransportHud(m_stage);
    {
        const QSettings st;
        m_volume = std::clamp(st.value("multiview/volume", 100).toInt() / 100.0, 0.0, 1.0);   // own key: not the player's
    }
    m_hud->setVolume(m_volume);
    m_hud->setMuted(m_muted);
    for (QWidget* w : m_stage->findChildren<QWidget*>())
        if (w != m_hud && !m_hud->isAncestorOf(w)) m_hud->watch(w);
    m_hudMenu = new QMenu(this);
    {
        QAction* tally = m_hudMenu->addAction(Icons::get("radio"), tr("PGM/PVW tally mode"));
        tally->setCheckable(true);
        connect(tally, &QAction::triggered, this, &MultiviewWindow::setTallyMode);
        connect(m_hudMenu, &QMenu::aboutToShow, tally, [this, tally] { tally->setChecked(m_tallyMode); });
        QAction* reset = m_hudMenu->addAction(Icons::get("rotate-ccw-clock"), tr("Reset all sync offsets"));
        connect(reset, &QAction::triggered, this, [this] {
            for (auto* t : m_tiles) t->setManualOffsetMs(0);
        });
    }
    m_hud->setOptionsMenu(m_hudMenu);
    applyHudMode();
    connect(m_hud, &TransportHud::playPauseClicked, this, &MultiviewWindow::togglePlay);
    connect(m_hud, &TransportHud::seekRequested, this, &MultiviewWindow::seekTo);
    connect(m_hud, &TransportHud::stepRequested, this, [this](double d) { seekTo(std::max(0.0, m_lastPos + d)); });
    connect(m_hud, &TransportHud::fullscreenClicked, this, &MultiviewWindow::toggleFullscreen);
    connect(m_hud, &TransportHud::volumeChanged, this, [this](double vv) {
        m_volume = vv;
        QSettings().setValue("multiview/volume", int(std::round(vv * 100)));
        applyVolume();
    });
    connect(m_hud, &TransportHud::muteToggled, this, [this](bool m) { m_muted = m; applyVolume(); });
    connect(m_hud, &TransportHud::jumpToLiveClicked, this, [this] {
        // live sources cannot seek: "jump to live" means resume playback (the player catches up to the edge)
        if (m_paused) togglePlay();
    });

    connect(m_layoutSeg, &Segmented::currentChanged, this, [this](int i) { setTileCount(i == 0 ? 1 : i == 1 ? 2 : 4); });
    connect(m_modeSeg, &Segmented::currentChanged, this, [this](int i) { setSyncMode(SyncMode(std::clamp(i, 0, 2))); });
    connect(m_tallyBtn, &QToolButton::toggled, this, &MultiviewWindow::setTallyMode);
    connect(m_takeBtn, &QPushButton::clicked, this, &MultiviewWindow::take);
    connect(m_infoBtn, &QToolButton::clicked, this, &MultiviewWindow::showInfoPopover);
    connect(m_fsBtn, &QToolButton::clicked, this, &MultiviewWindow::toggleFullscreen);
    connect(&Theme::instance(), &Theme::changed, this, [this] { updateTransport(); });

    new QShortcut(QKeySequence(Qt::Key_Space), this, [this] { togglePlay(); });
    new QShortcut(QKeySequence(Qt::Key_F), this, [this] { toggleFullscreen(); });
    new QShortcut(QKeySequence(Qt::Key_Escape), this, [this] { escape(); });
    for (int key : {int(Qt::Key_Return), int(Qt::Key_Enter)})
        new QShortcut(QKeySequence(key), this, [this] {
            QWidget* f = QApplication::focusWidget();
            if (qobject_cast<QLineEdit*>(f) || qobject_cast<QAbstractSpinBox*>(f)) return;
            take();
        });
    for (int i = 0; i < 4; ++i) new QShortcut(QKeySequence(Qt::Key_1 + i), this, [this, i] { onTileClicked(m_tiles[size_t(i)]); });

    auto* timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, &MultiviewWindow::tick);
    timer->start();

    setTallyMode(QSettings().value("multiview/tallyMode", false).toBool());
    updateTransport();
}

MultiviewWindow::~MultiviewWindow() {
    for (auto* t : m_tiles) t->closeSource();
}

bool MultiviewWindow::tileSynced(const MultiviewTile* t) const {
    return t && m_mode != Unsynced && t->isOpen() && !t->isLive() && !looksLive(t->url());
}

double MultiviewWindow::tileOffset(const MultiviewTile* t) const {
    double off = t->startTime();
    if (std::isnan(off)) off = 0;
    if (m_mode == SyncTimecode && t->hasTimecode()) {
        // shared t corresponds to timecode (T0 + t): T0 = earliest first timecode among the tiles
        double t0 = INFINITY;
        for (auto* o : m_tiles)
            if (tileSynced(o) && o->hasTimecode() && !std::isnan(o->firstTcSeconds())) t0 = std::min(t0, o->firstTcSeconds());
        const double tc = t->firstTcSeconds();
        if (std::isfinite(t0) && !std::isnan(tc)) off = t->firstTcPts() - tc + t0;
    }
    return off + t->manualOffsetSec();
}

void MultiviewWindow::setTileCount(int n) {
    m_count = n == 1 || n == 2 ? n : 4;
    for (int i = m_count; i < 4; ++i) m_tiles[size_t(i)]->closeSource(); // hidden tiles stop decoding
    if (m_solo && m_solo->index() >= m_count) m_solo = nullptr;
    if (m_selected && m_selected->index() >= m_count) selectTile(m_tiles[0]);
    const int idx = m_count == 1 ? 0 : m_count == 2 ? 1 : 2;
    if (idx != m_layoutSeg->currentIndex()) m_layoutSeg->setCurrentIndex(idx);
    relayout();
    if (m_hud) applyTally();
}

void MultiviewWindow::relayout() {
    for (auto* t : m_tiles) {
        m_grid->removeWidget(t);
        t->hide();
    }
    if (m_solo) {
        m_grid->addWidget(m_solo, 0, 0);
        m_solo->show();
        return;
    }
    for (int i = 0; i < m_count; ++i) {
        auto* t = m_tiles[size_t(i)];
        const int r = m_count == 4 ? i / 2 : 0, c = m_count == 4 ? i % 2 : i;
        m_grid->addWidget(t, r, c);
        t->show();
    }
}

void MultiviewWindow::toggleSolo(MultiviewTile* t) {
    m_solo = m_solo == t ? nullptr : t;
    selectTile(t);
    relayout();
}

void MultiviewWindow::selectTile(MultiviewTile* t) {
    if (!t) return;
    m_selected = t;
    for (auto* o : m_tiles) {
        o->setSelected(o == t);
        o->setAudible(o == t); // only the selected tile holds the audio device (and drives the clock)
    }
    applyVolume();
}

void MultiviewWindow::openTile(int index, const QString& url) {
    if (index < 0 || index >= 4) return;
    if (index >= m_count) setTileCount(4);
    auto* t = m_tiles[size_t(index)];
    const bool synced = m_mode != Unsynced && !looksLive(url);
    t->openSource(url, synced ? m_clock : nullptr, t == m_selected);
    applyVolume();
    t->setProperty("aligned", false);
    if (!m_armed) m_armWaitStart = steadySec();
}

void MultiviewWindow::setSyncMode(SyncMode m) {
    m_mode = m;
    if (int(m) != m_modeSeg->currentIndex()) m_modeSeg->setCurrentIndex(int(m));
    for (auto* t : m_tiles) t->setSyncControlsVisible(m != Unsynced);
    if (m == Unsynced) {
        for (auto* t : m_tiles)
            if (t->isOpen()) t->player().setSharedClock(nullptr);
        m_armed = false;
        updateTransport();
        return;
    }
    // (re)sync: a fresh clock; tiles hold their picture until tick() arms it at the aligned start
    m_clock = std::make_shared<lp::SharedClock>();
    m_armed = false;
    m_armWaitStart = steadySec();
    for (auto* t : m_tiles) {
        t->setProperty("aligned", false);
        if (tileSynced(t)) t->player().setSharedClock(m_clock);
    }
}

void MultiviewWindow::applySync(bool reseek) {
    if (m_mode == Unsynced) return;
    const double now = m_clock->now();
    for (auto* t : m_tiles) {
        if (!tileSynced(t)) continue;
        t->player().setSharedClock(m_clock);
        const double off = tileOffset(t);
        t->player().setClockOffset(off);
        if (reseek && m_armed && !std::isnan(now)) t->player().seekPts(now + off);
    }
}

void MultiviewWindow::seekShared(double t) {
    if (m_mode == Unsynced) return;
    m_clock->seek(std::max(0.0, t));
    for (auto* tile : m_tiles)
        if (tileSynced(tile)) tile->player().seekPts(std::max(0.0, t) + tileOffset(tile));
}

void MultiviewWindow::togglePlay() {
    m_paused = !m_paused;
    if (m_mode != Unsynced && m_armed) {
        if (m_paused) m_clock->pause();
        else m_clock->play();
    }
    for (auto* t : m_tiles)
        if (t->isOpen()) t->player().setPaused(m_paused);
    updateTransport();
    m_hud->wake();
}

void MultiviewWindow::tick() {
    if (m_mode != Unsynced) {
        std::vector<MultiviewTile*> synced;
        for (auto* t : m_tiles)
            if (tileSynced(t)) synced.push_back(t);
        // live tiles never follow the shared clock
        for (auto* t : m_tiles)
            if (t->isOpen() && (t->isLive() || looksLive(t->url()))) t->player().setSharedClock(nullptr);
        if (!m_armed && !synced.empty()) {
            const double waited = steadySec() - m_armWaitStart;
            bool allReady = true, anyReady = false;
            for (auto* t : synced) {
                const bool ready = t->isReady() && (m_mode != SyncTimecode || t->hasTimecode() || waited > 3.0);
                allReady &= ready;
                anyReady |= ready;
            }
            if ((allReady || (anyReady && waited > 6.0)) && waited > 0.2) {
                for (auto* t : synced) t->setProperty("aligned", t->isReady());
                applySync(false);
                // tiles that already played (mode switch / reopen) go back to the aligned start; freshly
                // opened ones are holding their first frame there already
                for (auto* t : synced)
                    if (t->isReady() && t->lastStats().videoFramesPresented > 2) t->player().seekPts(tileOffset(t));
                m_clock->seek(0);
                if (!m_paused) m_clock->play();
                m_armed = true;
            }
        } else if (m_armed) {
            for (auto* t : synced) {
                if (t->property("aligned").toBool() || !t->isReady()) continue;
                const double off = tileOffset(t); // late joiner: jump to the shared position
                t->player().setSharedClock(m_clock);
                t->player().setClockOffset(off);
                const double now = m_clock->now();
                if (!std::isnan(now)) t->player().seekPts(now + off);
                t->setProperty("aligned", true);
            }
            if (synced.empty()) m_armed = false;
        }
    }
    updateTransport();
}

double MultiviewWindow::spreadSec() const {
    if (m_mode == Unsynced || !m_armed) return NAN;
    double lo = INFINITY, hi = -INFINITY;
    int n = 0;
    for (auto* t : m_tiles) {
        if (!tileSynced(t)) continue;
        const lp::PlayerStats s = t->player().stats();
        if (std::isnan(s.position) || t->player().state() != lp::PlayerState::Playing) continue;
        const double shared = s.position - tileOffset(t);
        if (shared > m_clock->now() + 0.1) continue; // still holding its first frame
        lo = std::min(lo, shared);
        hi = std::max(hi, shared);
        ++n;
    }
    return n >= 2 ? hi - lo : NAN;
}

void MultiviewWindow::updateTransport() {
    double pos = NAN, maxEnd = 0;
    QStringList offs;
    if (m_mode != Unsynced) {
        pos = m_clock->now();
        for (auto* t : m_tiles) {
            if (!tileSynced(t)) continue;
            const double off = tileOffset(t);
            if (!std::isnan(t->duration())) maxEnd = std::max(maxEnd, t->startTime() + t->duration() - off);
            offs << QString("%1: %2 s").arg(t->index() + 1).arg(off - (std::isnan(t->startTime()) ? 0 : t->startTime()), 0, 'f', 3);
        }
        const char* word = m_mode == SyncTimecode ? "timecode" : "start";
        if (!m_armed) {
            m_syncChip->setKind(Chip::Kind::Info);
            m_syncChip->setGlyph(Theme::statusGlyph(Theme::Status::Info));
            m_syncChip->setText(tr("Aligning\u2026"));
            m_syncChip->setToolTip(tr("Waiting for the sources to become ready before starting the shared clock"));
        } else {
            const double sp = spreadSec();
            const bool ok = std::isnan(sp) || sp <= 0.040;
            m_syncChip->setKind(ok ? Chip::Kind::Ok : Chip::Kind::Warn);
            m_syncChip->setGlyph(Theme::statusGlyph(ok ? Theme::Status::Ok : Theme::Status::Warn));
            m_syncChip->setText(tr("Synced \u00b7 %1 \u00b7 spread %2").arg(tr(word)).arg(std::isnan(sp) ? QString("\u2014") : tr("%1 ms").arg(int(std::lround(sp * 1000)))));
            m_syncChip->setToolTip(tr("Shared clock, driven by tile %1.\nOffsets vs start: %2").arg(m_selected ? m_selected->index() + 1 : 0).arg(offs.join("   ")));
        }
    } else {
        if (m_selected && m_selected->isOpen()) {
            pos = m_selected->lastStats().position - (std::isnan(m_selected->startTime()) ? 0 : m_selected->startTime());
            maxEnd = std::isnan(m_selected->duration()) ? 0 : m_selected->duration();
        }
        m_syncChip->setKind(Chip::Kind::Neutral);
        m_syncChip->setGlyph({});
        m_syncChip->setText(tr("Unsynced"));
        m_syncChip->setToolTip(tr("Every tile runs on its own clock"));
    }
    bool anyOpen = false;
    for (auto* t : m_tiles) anyOpen |= t->isVisible() && t->isOpen();
    const bool live = m_selected && m_selected->isOpen() && m_selected->isLive();
    m_hud->setOpen(anyOpen);
    m_hud->setPlaying(!m_paused);
    m_hud->setLive(live);
    m_hud->setAtLiveEdge(!m_paused);
    m_hud->setDuration(maxEnd > 0 ? maxEnd : NAN);
    if (!std::isnan(pos)) {
        m_lastPos = std::max(0.0, pos);
        m_hud->setPosition(m_lastPos);
    }
    if (m_selected) {
        if (const auto& f = m_selected->video()->frame()) m_hud->setTimecode(QString::fromStdString(f->timecode));
        for (const auto& s : m_selected->info().streams)
            if (s.mediaType == "video" && s.avgFrameRate > 0) { m_hud->setFrameRate(s.avgFrameRate); break; }
    }
    m_takeBtn->setEnabled(m_tallyMode && m_pvw != nullptr);
}

void MultiviewWindow::seekTo(double sec) {
    if (m_mode != Unsynced) {
        seekShared(sec);
    } else if (m_selected && m_selected->isOpen() && !m_selected->isLive() && !std::isnan(m_selected->duration())) {
        // the HUD shows the position relative to the tile's start time (see updateTransport): seek in pts
        const double st = std::isnan(m_selected->startTime()) ? 0.0 : m_selected->startTime();
        m_selected->player().seekPts(std::clamp(sec, 0.0, std::max(0.0, m_selected->duration() - 0.1)) + st);
    }
}

void MultiviewWindow::applyVolume() {
    for (auto* t : m_tiles)
        if (t->isOpen()) t->bridge()->setVolume(m_muted ? 0.f : float(m_volume));
}

void MultiviewWindow::onTileClicked(MultiviewTile* t) {
    if (!t) return;
    selectTile(t);
    if (m_tallyMode && t != m_pgm && t->isVisible()) {
        m_pvw = t;
        applyTally();
    }
}

void MultiviewWindow::applyTally() {
    if (m_pgm && m_pgm->index() >= m_count) m_pgm = nullptr;
    if (m_pvw && m_pvw->index() >= m_count) m_pvw = nullptr;
    for (auto* t : m_tiles)
        t->setTally(!m_tallyMode ? MultiviewTile::Tally::None : t == m_pgm ? MultiviewTile::Tally::Pgm : t == m_pvw ? MultiviewTile::Tally::Pvw : MultiviewTile::Tally::None);
    m_takeBtn->setEnabled(m_tallyMode && m_pvw != nullptr);
}

void MultiviewWindow::setTallyMode(bool on) {
    m_tallyMode = on;
    QSettings().setValue("multiview/tallyMode", on);
    if (m_tallyBtn->isChecked() != on) {
        const QSignalBlocker b(m_tallyBtn);
        m_tallyBtn->setChecked(on);
    }
    m_takeBtn->setVisible(on);
    if (!on) m_pgm = m_pvw = nullptr;
    applyTally();
}

void MultiviewWindow::take() {
    if (!m_tallyMode || !m_pvw) return;
    MultiviewTile* old = m_pgm;
    m_pgm = m_pvw;
    m_pvw = old; // the previous programme becomes the preview, like a switcher's A/B swap
    applyTally();
    selectTile(m_pgm); // audio follows programme
}

void MultiviewWindow::toggleFullscreen() {
    if (isFullScreen()) showNormal();
    else showFullScreen();
}

void MultiviewWindow::escape() {
    if (m_solo) toggleSolo(m_solo);
    else if (isFullScreen()) showNormal();
}

void MultiviewWindow::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange && m_fsBtn) {
        const bool fs = isFullScreen();
        m_fsBtn->setIconName(fs ? "minimize" : "maximize");
        m_fsBtn->setToolTip(IconButton::tooltipWithShortcut(fs ? tr("Exit fullscreen") : tr("Fullscreen"), QKeySequence(Qt::Key_F)));
        m_hud->setFullscreen(fs);
        applyHudMode();
    }
}

// Windowed: the transport sits in a reserved strip below the grid (always visible, never covers tile footers or
// offset spinboxes). Fullscreen: it floats over the grid and auto-hides, like the player.
void MultiviewWindow::applyHudMode() {
    const bool fs = isFullScreen();
    const int strip = fs ? Theme::s2 : m_hud->sizeHint().height() + 2 * Theme::s4 - Theme::s2;
    m_grid->setContentsMargins(Theme::s2, 0, Theme::s2, strip);
    m_hud->setAutoHide(fs);
    m_hud->wake();
}

void MultiviewWindow::pinHud() {
    m_hud->setAutoHide(false);
    m_hud->wake();
}

void MultiviewWindow::showInfoPopover() {
    auto* pop = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint);
    pop->setAttribute(Qt::WA_DeleteOnClose);
    pop->setProperty("surface", "raised");
    pop->setFrameShape(QFrame::StyledPanel);
    auto* g = new QGridLayout(pop);
    g->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    g->setHorizontalSpacing(Theme::s3);
    g->setVerticalSpacing(Theme::s1 + 2);
    auto* title = new QLabel(tr("Multiviewer"));
    title->setFont(Theme::font(Theme::FontRole::BodyStrong));
    g->addWidget(title, 0, 0, 1, 2);
    const std::pair<QString, QString> rows[] = {
        {tr("Click"), tr("Select tile (audible, drives the clock)")},
        {tr("Double-click"), tr("Solo / back to grid")},
        {tr("Right-click"), tr("More: record, inspector, change source")},
        {"1 \u2013 4", tr("Select tile")},
        {"Space", tr("Play / pause all")},
        {"F", tr("Fullscreen")},
        {"Esc", tr("Exit solo, then fullscreen")},
        {"Enter", tr("Take PVW to PGM (tally mode)")},
    };
    int r = 1;
    for (const auto& row : rows) {
        auto* k = new QLabel(row.first);
        k->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
        k->setProperty("role", "muted");
        g->addWidget(k, r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        g->addWidget(new QLabel(row.second), r, 1);
        ++r;
    }
    pop->adjustSize();
    pop->move(m_infoBtn->mapToGlobal(QPoint(m_infoBtn->width() - pop->width(), m_infoBtn->height() + 4)));
    pop->show();
}

QImage MultiviewWindow::grabComposite() {
    QImage img = grab().toImage();
    QPainter p(&img);
    for (auto* t : m_tiles) {
        if (!t->isVisible()) continue;
        if (auto* gl = t->findChild<QOpenGLWidget*>(); gl && gl->isVisible()) { // window grabs miss GL content: paint it in
            const QImage fb = gl->grabFramebuffer();
            p.drawImage(QRect(gl->mapTo(this, QPoint(0, 0)), gl->size()), fb);
        }
    }
    // the GL framebuffer paint above covers the tile overlays and the HUD: draw them again on top
    for (auto* t : m_tiles)
        if (t->isVisible()) t->paintOverlaysInto(p, this);
    if (m_hud->isVisible()) m_hud->render(&p, m_hud->mapTo(this, QPoint(0, 0)), QRegion(), QWidget::DrawChildren);
    return img;
}

void MultiviewWindow::runSelfTest(const QStringList& urls, SyncMode mode, double seconds, const QString& outPng) {
    setTileCount(urls.size() <= 1 ? 1 : urls.size() == 2 ? 2 : 4);
    setSyncMode(mode);
    for (int i = 0; i < urls.size() && i < 4; ++i) openTile(i, urls[i]);
    pinHud();
    struct State {
        double t0 = 0, cpu0 = 0, maxSpread = 0;
        int samples = 0;
        bool started = false;
    };
    auto st = std::make_shared<State>();
    auto* timer = new QTimer(this);
    timer->setInterval(100);
    const double startWall = steadySec();
    connect(timer, &QTimer::timeout, this, [this, st, seconds, outPng, timer, startWall] {
        const double now = steadySec();
        bool ready = m_mode == Unsynced ? true : m_armed;
        if (m_mode == Unsynced) {
            ready = true;
            for (auto* t : m_tiles)
                if (t->isVisible() && t->isOpen() && t->lastStats().videoFramesPresented == 0) ready = false;
        }
        if (!st->started) {
            if (!ready && now - startWall < 15.0) return;
            st->started = true;
            st->t0 = now;
            st->cpu0 = cpuSeconds();
            return;
        }
        // inter-tile spread on the shared timeline (synced tiles only, after 0.5 s settling)
        if (m_mode != Unsynced && now - st->t0 > 0.5) {
            double lo = INFINITY, hi = -INFINITY;
            int n = 0;
            for (auto* t : m_tiles) {
                if (!tileSynced(t)) continue;
                const lp::PlayerStats s = t->player().stats();
                if (std::isnan(s.position) || t->player().state() != lp::PlayerState::Playing) continue;
                const double shared = s.position - tileOffset(t);
                if (shared > m_clock->now() + 0.1) continue; // holding its first frame until its aligned start
                lo = std::min(lo, shared);
                hi = std::max(hi, shared);
                ++n;
            }
            if (n >= 2) {
                if (qEnvironmentVariableIsSet("LP_MV_DEBUG")) {
                    std::printf("  t=%.2f spread=%.1fms", now - st->t0, (hi - lo) * 1000);
                    for (auto* t : m_tiles)
                        if (tileSynced(t)) std::printf(" [%d]%.3f", t->index() + 1, t->player().stats().position - tileOffset(t));
                    std::printf("\n");
                }
                st->maxSpread = std::max(st->maxSpread, hi - lo);
                ++st->samples;
            }
        }
        if (now - st->t0 < seconds) return;
        timer->stop();
        const double cpu = (cpuSeconds() - st->cpu0) / (now - st->t0) * 100.0;
        const QImage img = grabComposite();
        const bool saved = !outPng.isEmpty() && img.save(outPng);
        std::printf("selftest-multiview: mode=%s seconds=%.1f cpu=%.0f%% (of one core) screenshot=%s\n",
                    m_mode == Unsynced ? "unsynced" : m_mode == SyncStart ? "start" : "timecode", now - st->t0, cpu,
                    saved ? qPrintable(outPng) : "-");
        for (auto* t : m_tiles) {
            if (!t->isVisible() || !t->isOpen()) continue;
            const lp::PlayerStats s = t->player().stats();
            std::printf("  tile %d: %-28s %s presented=%llu dropped=%llu decoded=%llu hw=%s offset=%.3f state=%s\n", t->index() + 1,
                        qPrintable(QString::fromStdString(lp::redactUrl(t->url().toStdString())).right(28)),
                        tileSynced(t) ? "synced" : (t->isLive() ? "live  " : "free  "), (unsigned long long)s.videoFramesPresented,
                        (unsigned long long)s.videoFramesDropped, (unsigned long long)s.videoFramesDecoded, s.hwaccel.c_str(),
                        tileSynced(t) ? tileOffset(t) : 0.0, lp::toString(t->player().state()));
        }
        if (m_mode != Unsynced) std::printf("  max inter-tile spread: %.1f ms over %d samples\n", st->maxSpread * 1000, st->samples);
        std::fflush(stdout);
        QTimer::singleShot(0, qApp, [] { QApplication::quit(); });
    });
    timer->start();
}
