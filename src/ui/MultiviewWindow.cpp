#include "MultiviewWindow.h"
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QOpenGLWidget>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "MultiviewTile.h"
#include "PlayerBridge.h"
#include "panel_common.h"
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
    setWindowTitle(tr("LiveU Player - Multiviewer"));
    resize(1600, 960);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);

    auto* top = new QHBoxLayout;
    m_layoutCombo = new QComboBox;
    m_layoutCombo->addItem(tr("1 x 1"), 1);
    m_layoutCombo->addItem(tr("1 x 2"), 2);
    m_layoutCombo->addItem(tr("2 x 2"), 4);
    m_layoutCombo->setCurrentIndex(2);
    m_modeCombo = new QComboBox;
    m_modeCombo->addItem(tr("Unsynced"), int(Unsynced));
    m_modeCombo->addItem(tr("Synced: start"), int(SyncStart));
    m_modeCombo->addItem(tr("Synced: timecode"), int(SyncTimecode));
    m_modeCombo->setCurrentIndex(1);
    m_syncInfo = new QLabel;
    m_syncInfo->setFont(panel::uiFont(-1));
    top->addWidget(new QLabel(tr("Layout")));
    top->addWidget(m_layoutCombo);
    top->addSpacing(12);
    top->addWidget(new QLabel(tr("Sync")));
    top->addWidget(m_modeCombo);
    top->addSpacing(12);
    top->addWidget(m_syncInfo, 1);
    auto* hint = new QLabel(tr("click = select (audible) · double-click = solo · right-click = more"));
    hint->setFont(panel::uiFont(-2));
    hint->setStyleSheet("color:#8b939e");
    top->addWidget(hint);
    v->addLayout(top);

    m_grid = new QGridLayout;
    m_grid->setSpacing(4);
    for (int i = 0; i < 4; ++i) {
        auto* t = new MultiviewTile(i, this);
        m_tiles[size_t(i)] = t;
        connect(t, &MultiviewTile::clicked, this, &MultiviewWindow::selectTile);
        connect(t, &MultiviewTile::soloRequested, this, &MultiviewWindow::toggleSolo);
        connect(t, &MultiviewTile::openRequested, this, [this](MultiviewTile* tile, const QString& u) { openTile(tile->index(), u); });
        connect(t, &MultiviewTile::openInPlayerRequested, this, &MultiviewWindow::openInPlayerRequested);
        connect(t, &MultiviewTile::manualOffsetChanged, this, [this](MultiviewTile*) { applySync(true); });
        connect(t, &MultiviewTile::stateChanged, this, [this](MultiviewTile*) { updateTransport(); });
    }
    v->addLayout(m_grid, 1);

    auto* tr_ = new QHBoxLayout;
    m_playBtn = new QToolButton;
    m_playBtn->setText(tr("Pause"));
    m_playBtn->setMinimumWidth(70);
    m_seek = new QSlider(Qt::Horizontal);
    m_seek->setRange(0, 10000);
    m_pos = new QLabel("--:--");
    m_pos->setFont(panel::monoFont());
    tr_->addWidget(m_playBtn);
    tr_->addWidget(m_seek, 1);
    tr_->addWidget(m_pos);
    v->addLayout(tr_);

    connect(m_layoutCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { setTileCount(m_layoutCombo->currentData().toInt()); });
    connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { setSyncMode(SyncMode(m_modeCombo->currentData().toInt())); });
    connect(m_playBtn, &QToolButton::clicked, this, &MultiviewWindow::togglePlay);
    connect(m_seek, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_seek, &QSlider::sliderReleased, this, [this] {
        m_seeking = false;
        double maxEnd = 0;
        if (m_mode != Unsynced) {
            for (auto* t : m_tiles)
                if (tileSynced(t) && !std::isnan(t->duration())) maxEnd = std::max(maxEnd, t->startTime() + t->duration() - tileOffset(t));
            seekShared(maxEnd * m_seek->value() / 10000.0);
        } else if (m_selected && m_selected->isOpen() && !std::isnan(m_selected->duration())) {
            m_selected->player().seek(m_selected->duration() * m_seek->value() / 10000.0);
        }
    });
    new QShortcut(QKeySequence(Qt::Key_Space), this, [this] { togglePlay(); });
    for (int i = 0; i < 4; ++i) new QShortcut(QKeySequence(Qt::Key_1 + i), this, [this, i] { selectTile(m_tiles[size_t(i)]); });

    auto* timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, &MultiviewWindow::tick);
    timer->start();

    m_selected = m_tiles[0];
    m_tiles[0]->setSelected(true);
    relayout();
    for (auto* t : m_tiles) t->setSyncControlsVisible(m_mode != Unsynced);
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
    const int idx = m_layoutCombo->findData(m_count);
    if (idx >= 0 && idx != m_layoutCombo->currentIndex()) m_layoutCombo->setCurrentIndex(idx);
    relayout();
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
}

void MultiviewWindow::openTile(int index, const QString& url) {
    if (index < 0 || index >= 4) return;
    if (index >= m_count) setTileCount(4);
    auto* t = m_tiles[size_t(index)];
    const bool synced = m_mode != Unsynced && !looksLive(url);
    t->openSource(url, synced ? m_clock : nullptr, t == m_selected);
    t->setProperty("aligned", false);
    if (!m_armed) m_armWaitStart = steadySec();
}

void MultiviewWindow::setSyncMode(SyncMode m) {
    m_mode = m;
    const int idx = m_modeCombo->findData(int(m));
    if (idx >= 0 && idx != m_modeCombo->currentIndex()) m_modeCombo->setCurrentIndex(idx);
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
    m_playBtn->setText(m_paused ? tr("Play") : tr("Pause"));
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

void MultiviewWindow::updateTransport() {
    double pos = NAN, maxEnd = 0;
    QStringList offs;
    if (m_mode != Unsynced) {
        pos = m_clock->now();
        for (auto* t : m_tiles) {
            if (!tileSynced(t)) continue;
            const double off = tileOffset(t);
            if (!std::isnan(t->duration())) maxEnd = std::max(maxEnd, t->startTime() + t->duration() - off);
            offs << QString("%1:%2s").arg(t->index() + 1).arg(off - (std::isnan(t->startTime()) ? 0 : t->startTime()), 0, 'f', 3);
        }
        m_syncInfo->setText(m_armed ? tr("synced on shared clock (tile %1 drives) — offsets vs start %2")
                                          .arg(m_selected ? m_selected->index() + 1 : 0).arg(offs.join("  "))
                                    : tr("waiting for sources to align…"));
    } else {
        if (m_selected && m_selected->isOpen()) {
            pos = m_selected->lastStats().position - (std::isnan(m_selected->startTime()) ? 0 : m_selected->startTime());
            maxEnd = std::isnan(m_selected->duration()) ? 0 : m_selected->duration();
        }
        m_syncInfo->setText(tr("unsynced — every tile runs on its own clock"));
    }
    m_pos->setText(std::isnan(pos) ? "--:--" : panel::fmtTime(pos, 1) + (maxEnd > 0 ? " / " + panel::fmtTime(maxEnd) : QString()));
    if (!m_seeking && maxEnd > 0 && !std::isnan(pos)) m_seek->setValue(int(std::clamp(pos / maxEnd, 0.0, 1.0) * 10000));
    m_seek->setEnabled(maxEnd > 0);
}

QImage MultiviewWindow::grabComposite() {
    QImage img = grab().toImage();
    QPainter p(&img);
    for (auto* t : m_tiles) {
        if (!t->isVisible()) continue;
        if (auto* gl = t->findChild<QOpenGLWidget*>()) { // window grabs miss GL content: paint it in
            const QImage fb = gl->grabFramebuffer();
            p.drawImage(QRect(gl->mapTo(this, QPoint(0, 0)), gl->size()), fb);
        }
    }
    return img;
}

void MultiviewWindow::runSelfTest(const QStringList& urls, SyncMode mode, double seconds, const QString& outPng) {
    setTileCount(urls.size() <= 1 ? 1 : urls.size() == 2 ? 2 : 4);
    setSyncMode(mode);
    for (int i = 0; i < urls.size() && i < 4; ++i) openTile(i, urls[i]);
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
