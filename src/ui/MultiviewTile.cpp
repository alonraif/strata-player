#include "MultiviewTile.h"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>
#include <functional>
#include <vector>
#include "PlayerBridge.h"
#include "VideoWidget.h"
#include "panel_common.h"
#include "theme/Format.h"
#include "theme/MeterScale.h"
#include "widgets/Chip.h"
#include "widgets/EmptyState.h"
#include "widgets/IconButton.h"
#include "widgets/SourcePill.h"
#include "widgets/Toast.h"

namespace {
constexpr int kM = 8; // overlay margin over the video

QString redactedUrl(const QString& u) { return QString::fromStdString(lp::redactUrl(u.toStdString())); }

// Transparent (mouse-passing) child of the stage that paints the tile's overlays.
} // namespace

class PaintProxy : public QWidget {
public:
    explicit PaintProxy(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
    }
    std::function<void(QPainter&, const QRectF&)> fn;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (fn) fn(p, QRectF(rect()));
    }
};

namespace {
// Small popup (Qt::Popup) with a URL field: an inline replacement for a modal input dialog.
class UrlPopover : public QFrame {
public:
    UrlPopover(const QString& title, QWidget* parent, std::function<void(const QString&)> accept)
        : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint) {
        setAttribute(Qt::WA_DeleteOnClose);
        setProperty("surface", "raised");
        setFrameShape(QFrame::StyledPanel);
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
        v->setSpacing(Theme::s2);
        auto* t = new QLabel(title);
        t->setFont(Theme::font(Theme::FontRole::BodyStrong));
        m_edit = new QLineEdit;
        m_edit->setPlaceholderText(QObject::tr("srt://host:port  ·  udp://@:5000  ·  https://…/index.m3u8"));
        m_edit->setClearButtonEnabled(true);
        m_edit->setAccessibleName(QObject::tr("Source URL"));
        auto* hint = new QLabel(QObject::tr("Press Enter to open · Esc to cancel"));
        hint->setProperty("role", "muted");
        v->addWidget(t);
        v->addWidget(m_edit);
        v->addWidget(hint);
        setFixedWidth(380);
        QObject::connect(m_edit, &QLineEdit::returnPressed, this, [this, accept] {
            const QString u = m_edit->text().trimmed();
            if (u.isEmpty()) return;
            close();
            accept(u);
        });
    }
    void popup(const QPoint& g) {
        const QClipboard* cb = QApplication::clipboard();
        const QString clip = cb ? cb->text().trimmed() : QString();
        if (clip.contains("://") && !clip.contains('\n')) { m_edit->setText(clip); m_edit->selectAll(); }
        adjustSize();
        move(g);
        show();
        m_edit->setFocus();
    }
private:
    QLineEdit* m_edit = nullptr;
};
} // namespace

MultiviewTile::MultiviewTile(int index, QWidget* parent) : QFrame(parent), m_index(index) {
    setObjectName("mvTile");
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::ClickFocus);
    setAcceptDrops(true);
    setMouseTracking(true);
    setAccessibleName(tr("Tile %1").arg(index + 1));
    setAccessibleDescription(tr("Multiviewer tile. Click to select, double-click to solo, right-click for more."));
    m_bridge = new PlayerBridge(this);

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    m_stage = new QWidget;
    m_stage->setMinimumSize(160, 90);
    m_stage->setMouseTracking(true);
    m_stage->installEventFilter(this);
    v->addWidget(m_stage, 1);

    m_video = new VideoWidget(m_stage);
    m_video->setMinimumSize(0, 0);
    m_video->setShowCaptions(true);
    m_video->setShowFormat(false);
    m_video->setShowScte(false); // the tile paints its own OUT badge (with countdown)
    m_video->setEmptyStateEnabled(false);
    m_video->setAccessibleName(tr("Tile %1 video").arg(index + 1));
    m_video->hide();

    m_overlay = new PaintProxy(m_stage);
    m_overlay->fn = [this](QPainter& p, const QRectF& r) { paintOverlay(p, r); };

    m_empty = new EmptyState("monitor-play", tr("Drop a source"), tr("File or stream URL"), m_stage);
    m_empty->setAction(tr("Open\u2026"), [this] {
        QMenu m(this);
        QAction* f = m.addAction(Icons::get("folder-open"), tr("Open file\u2026"));
        QAction* u = m.addAction(Icons::get("link"), tr("Open URL\u2026"));
        QAction* a = m.exec(QCursor::pos());
        if (a == f) browse();
        else if (a == u) showOpenUrlPopover();
    });
    m_empty->setAccessibleName(tr("Tile %1 is empty").arg(index + 1));

    m_more = new IconButton("ellipsis", tr("Tile menu"), m_stage);
    m_more->setIconRole(Icons::Role::OnVideo);
    m_more->setFixedSize(28, 28);
    m_more->setToolTip(tr("More: open in player window, record, inspector, change source (or right-click the tile)"));
    m_more->setAccessibleName(tr("Tile %1 menu").arg(index + 1));
    m_more->hide();
    connect(m_more, &QToolButton::clicked, this, [this] { showMenu(m_more->mapToGlobal(QPoint(0, m_more->height() + 2))); });

    m_offset = new QDoubleSpinBox(m_stage);
    m_offset->setRange(-600000, 600000);
    m_offset->setDecimals(0);
    m_offset->setSingleStep(40);
    m_offset->setSuffix(" ms");
    m_offset->setToolTip(tr("Manual sync offset for this tile (positive = show later media)"));
    m_offset->setAccessibleName(tr("Tile %1 sync offset").arg(index + 1));
    m_offset->setFixedSize(92, 24);
    m_offset->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
    m_offset->hide();

    m_infoLine = new QLabel("-");
    m_infoLine->setObjectName("mvInfo");
    m_infoLine->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
    m_infoLine->setTextInteractionFlags(Qt::NoTextInteraction);
    m_infoLine->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_infoLine->setContentsMargins(kM, 3, kM, 4);
    m_infoLine->setAccessibleName(tr("Tile %1 stream info").arg(index + 1));
    m_infoLine->hide();
    v->addWidget(m_infoLine);

    connect(m_video, &VideoWidget::fileDropped, this, [this](const QString& u) { emit openRequested(this, u); });
    connect(m_video, &VideoWidget::doubleClicked, this, [this] { emit soloRequested(this); });
    connect(m_offset, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] {
        updateOffsetVisibility();
        emit manualOffsetChanged(this);
    });

    connect(m_bridge, &PlayerBridge::frameReady, m_video, &VideoWidget::setFrame);
    connect(m_bridge, &PlayerBridge::stateChanged, this, &MultiviewTile::onState);
    connect(m_bridge, &PlayerBridge::infoChanged, this, &MultiviewTile::onInfo);
    connect(m_bridge, &PlayerBridge::eventReceived, this, &MultiviewTile::onEvent);
    connect(m_bridge, &PlayerBridge::statsUpdated, this, &MultiviewTile::onStats);
    connect(m_bridge, &PlayerBridge::metersUpdated, this, [this](const lp::MeterSnapshot& m) {
        m_peakDb = m.peakDb;
        if (m_peakDb.size() > 8) m_peakDb.resize(8);
        m_overlay->update();
    });
    connect(m_bridge, &PlayerBridge::recordingUpdated, this, [this](const lp::RecordingStatus&) { updateInfoLine(); });

    auto* t = new QTimer(this); // SCTE-35 tally timeout + countdown
    t->setInterval(250);
    connect(t, &QTimer::timeout, this, [this] {
        if (m_scteOut && m_scteOutDur > 0 && m_scteClock.elapsed() / 1000.0 > m_scteOutDur) {
            m_scteOut = false;
            updateBorder();
        }
        if (m_scteOut) m_overlay->update();
    });
    t->start();
    m_hoverTimer = new QTimer(this); // hover controls: geometry poll is robust over GL children / popups
    m_hoverTimer->setInterval(120);
    connect(m_hoverTimer, &QTimer::timeout, this, &MultiviewTile::updateHover);
    m_hoverTimer->start();

    updateBorder();
    layoutStage();
    updateInfoLine();
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        m_offset->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
        m_infoLine->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
        updateBorder();
        m_overlay->update();
    });
}

MultiviewTile::~MultiviewTile() { m_bridge->close(); }

lp::Player& MultiviewTile::player() const { return m_bridge->player(); }
bool MultiviewTile::isOpen() const { return m_bridge->isOpen(); }
bool MultiviewTile::isLive() const { return m_bridge->isOpen() && m_bridge->isLive(); }

bool MultiviewTile::isReady() const {
    if (!m_bridge->isOpen()) return false;
    const bool st = m_state == lp::PlayerState::Playing || m_state == lp::PlayerState::Paused || m_state == lp::PlayerState::Ended;
    return st && !std::isnan(startTime());
}

double MultiviewTile::startTime() const { return m_bridge->isOpen() ? m_bridge->player().startTime() : NAN; }
double MultiviewTile::duration() const { return m_bridge->isOpen() ? m_bridge->duration() : NAN; }
double MultiviewTile::manualOffsetSec() const { return m_offset->value() / 1000.0; }
void MultiviewTile::setManualOffsetMs(double ms) { m_offset->setValue(ms); }
void MultiviewTile::setSyncControlsVisible(bool v) {
    m_syncVisible = v;
    updateOffsetVisibility();
}

void MultiviewTile::updateOffsetVisibility() {
    const bool show = m_syncVisible && !m_url.isEmpty() && (m_hover || m_offset->value() != 0 || m_offset->hasFocus());
    if (m_offset->isVisible() != show) m_offset->setVisible(show);
    if (show) m_offset->raise();
    m_overlay->update();
}

QString MultiviewTile::displayName() const { return m_url.isEmpty() ? QString() : SourcePill::shortName(m_url); }

void MultiviewTile::setTally(Tally t) {
    if (m_tally == t) return;
    m_tally = t;
    updateBorder();
    m_overlay->update();
}

void MultiviewTile::layoutStage() {
    const QRect r = m_stage->rect();
    m_video->setGeometry(r);
    m_overlay->setGeometry(r);
    m_empty->setGeometry(r);
    m_more->move(r.right() - kM - m_more->width() + 1, kM - 2);
    const int barsW = m_peakDb.empty() ? 0 : int(m_peakDb.size()) * 4 + 10;
    m_offset->move(r.right() - kM - barsW - m_offset->width() - 2, r.bottom() - kM - m_offset->height() + 1);
    m_video->lower();
    m_overlay->raise();
    m_empty->raise();
    m_offset->raise();
    m_more->raise();
}

void MultiviewTile::updateHover() {
    const bool h = isVisible() && QApplication::activeWindow() == window() &&
                   rect().contains(mapFromGlobal(QCursor::pos())) && !m_url.isEmpty();
    const bool showMore = (h || m_menuOpen) && !m_url.isEmpty();
    if (m_more->isVisible() != showMore) {
        m_more->setVisible(showMore);
        m_overlay->update();
    }
    if (h != m_hover) {
        m_hover = h;
        updateOffsetVisibility();
    }
}

bool MultiviewTile::eventFilter(QObject* o, QEvent* e) {
    if (o == m_stage && e->type() == QEvent::Resize) layoutStage();
    return QFrame::eventFilter(o, e);
}

void MultiviewTile::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls() || e->mimeData()->hasText()) e->acceptProposedAction();
}

void MultiviewTile::dropEvent(QDropEvent* e) {
    QString u;
    if (e->mimeData()->hasUrls() && !e->mimeData()->urls().isEmpty()) {
        const QUrl q = e->mimeData()->urls().first();
        u = q.isLocalFile() ? q.toLocalFile() : q.toString();
    } else if (e->mimeData()->hasText()) {
        u = e->mimeData()->text().trimmed();
    }
    if (u.isEmpty()) return;
    e->acceptProposedAction();
    emit openRequested(this, u);
}

void MultiviewTile::showOpenUrlPopover() {
    auto* p = new UrlPopover(tr("Open URL in tile %1").arg(m_index + 1), this, [this](const QString& u) { emit openRequested(this, u); });
    const QPoint c = m_stage->mapToGlobal(QPoint(m_stage->width() / 2 - 190, std::max(8, m_stage->height() / 2 - 50)));
    p->popup(c);
}

void MultiviewTile::paintOverlaysInto(QPainter& p, QWidget* ref) {
    auto render = [&](QWidget* w) {
        if (!w || !w->isVisible()) return;
        w->render(&p, w->mapTo(ref, QPoint(0, 0)), QRegion(), QWidget::DrawChildren);
    };
    render(m_overlay);
    render(m_empty);
    render(m_more);
    render(m_offset);
}

double MultiviewTile::firstTcSeconds() const {
    if (!m_tcSet) return NAN;
    // HH:MM:SS[:;.]FF, drop-frame (';') aware, against the stream's nominal rate
    const QString t = m_tcText;
    const bool drop = t.contains(';') || t.contains('.');
    const QStringList p = QString(t).replace(';', ':').replace('.', ':').split(':');
    if (p.size() != 4) return NAN;
    double fps = 25;
    for (const auto& s : m_info.streams)
        if (s.mediaType == "video" && s.avgFrameRate > 0) { fps = s.avgFrameRate; break; }
    const int nominal = int(std::lround(fps));
    const long long hh = p[0].toLongLong(), mm = p[1].toLongLong(), ss = p[2].toLongLong(), ff = p[3].toLongLong();
    long long frames = ((hh * 3600 + mm * 60 + ss) * nominal) + ff;
    if (drop && (nominal == 30 || nominal == 60)) {
        const long long dropPerMin = nominal == 30 ? 2 : 4;
        const long long totalMinutes = hh * 60 + mm;
        frames -= dropPerMin * (totalMinutes - totalMinutes / 10);
    }
    return frames / fps;
}

void MultiviewTile::openSource(const QString& urlIn, std::shared_ptr<lp::SharedClock> clock, bool audible) {
    QString url = urlIn.trimmed();
    if (url.startsWith("file://")) url = QUrl(url).toLocalFile();
    if (url.isEmpty()) return;
    m_url = url;
    m_info = {};
    m_stats = {};
    m_tcSet = false;
    m_tcText.clear();
    m_tcPts = NAN;
    m_lastTc.clear();
    m_scteOut = false;
    m_reconnecting = false;
    m_peakDb.clear();
    m_video->clear();
    m_empty->hide();
    m_video->show();
    setToolTip(redactedUrl(url));
    m_stage->setToolTip(redactedUrl(url));
    setAccessibleDescription(tr("Source %1").arg(SourcePill::shortName(url)));
    m_video->setMessage(tr("Opening…"));
    lp::OpenOptions o;
    o.url = url.toStdString();
    o.hwaccel = QSettings().value("settings/hwaccel", true).toBool();
    o.openTimeoutSec = QSettings().value("settings/openTimeout", 10.0).toDouble();
    o.prerollSeconds = QSettings().value("settings/preroll", 60.0).toDouble();
    o.deinterlace = QSettings().value("settings/deinterlace", -1).toInt();
    o.sharedClock = std::move(clock);
    o.audioEnabled = audible;
    o.computeScope = false;           // tiles show no scopes
    o.decoderThreads = 4;             // share the cores between up to four tiles
    o.maxOutputWidth = int(std::max(160, m_video->width()) * devicePixelRatioF());
    if (!m_bridge->open(o)) m_video->setMessage(tr("Failed to open"));
    updateInfoLine();
    updateBorder();
    layoutStage();
    m_overlay->update();
}

void MultiviewTile::closeSource() {
    m_bridge->close();
    m_url.clear();
    m_info = {};
    m_state = lp::PlayerState::Idle;
    m_stats = {};
    m_tcSet = false;
    m_reconnecting = false;
    m_video->clear();
    m_video->setMessage({});
    m_peakDb.clear();
    m_scteOut = false;
    m_empty->show();
    m_video->hide(); // the video well paints its own "No source" message: the empty state replaces it
    setToolTip({});
    m_stage->setToolTip({});
    m_more->hide();
    m_offset->hide();
    setAccessibleDescription(tr("Empty tile"));
    updateInfoLine();
    updateBorder();
    layoutStage();
    m_overlay->update();
    emit stateChanged(this);
}

void MultiviewTile::setSelected(bool s) {
    m_selected = s;
    updateBorder();
    m_overlay->update();
}

void MultiviewTile::setAudible(bool a) {
    if (m_bridge->isOpen()) m_bridge->player().setAudioEnabled(a);
}

void MultiviewTile::applyOutputWidth() {
    if (m_bridge->isOpen()) m_bridge->player().setMaxOutputWidth(int(std::max(160, m_video->width()) * devicePixelRatioF()));
}

void MultiviewTile::resizeEvent(QResizeEvent* e) {
    QFrame::resizeEvent(e);
    applyOutputWidth();
    updateInfoLine();
}

void MultiviewTile::updateBorder() {
    const Theme::Tokens& t = Theme::tok();
    const Theme::Tokens& pt = Theme::plotTokens();
    QColor c = t.stroke;
    if (m_scteOut) c = t.scte;
    else if (m_tally == Tally::Pgm) c = t.tallyPgm;
    else if (m_tally == Tally::Pvw) c = t.tallyPvw;
    else if (m_selected) c = t.accent;
    // an empty tile is a drop target: on light themes keep it a panel (EmptyState text uses theme colours)
    const QColor bg = m_url.isEmpty() && !t.dark ? t.bg2 : t.bg0;
    setStyleSheet(QString("QFrame#mvTile { border: 2px solid %1; border-radius: %2px; background: %3; }"
                          "QLabel#mvInfo { color: %4; background: transparent; border: none; }")
                      .arg(c.name()).arg(Theme::rSm).arg(bg.name()).arg(pt.fgMuted.name()));
    m_more->setStyleSheet(QString("QToolButton { background: %2; border: 1px solid %3; border-radius: %1px; }"
                                  "QToolButton:hover { background: %4; }")
                              .arg(Theme::rMd).arg(Theme::css(Theme::scrim(0.59)), Theme::css(Theme::onVideo(0.10)), Theme::css(Theme::scrim(0.78))));
}

void MultiviewTile::onState(int state, const QString& msg) {
    m_state = lp::PlayerState(state);
    m_stateText = msg;
    if (m_state == lp::PlayerState::Error) m_video->setMessage(tr("Error: %1").arg(msg));
    if (m_state == lp::PlayerState::Playing) m_reconnecting = false;
    updateInfoLine();
    emit stateChanged(this);
}

void MultiviewTile::onInfo(const lp::MediaInfo& info) {
    m_info = info;
    updateInfoLine();
    emit stateChanged(this);
}

void MultiviewTile::onEvent(const lp::AnalysisEvent& ev) {
    using T = lp::EventType;
    if (ev.type == T::Timecode && !m_tcSet && ev.data.is_object() && ev.data.contains("timecode") && ev.data["timecode"].is_string()) {
        m_tcText = QString::fromStdString(ev.data["timecode"].get<std::string>());
        m_tcPts = ev.pts;
        m_tcSet = !std::isnan(ev.pts);
        if (m_tcSet) emit stateChanged(this);
    } else if (ev.type == T::Scte35) {
        const panel::ScteInfo si = panel::parseScte(ev);
        if (si.dir == panel::ScteInfo::Out) {
            m_scteOut = true;
            m_scteOutDur = std::isnan(si.dur) ? 0 : si.dur;
            m_scteClock.restart();
            m_video->scte35Event(true, m_scteOutDur, {});
        } else if (si.dir == panel::ScteInfo::In) {
            m_scteOut = false;
            m_video->scte35Event(false, 0, tr("IN"));
        }
        updateBorder();
    } else if (ev.title == "input lost, reconnecting") {
        m_reconnecting = true;
        updateInfoLine();
    } else if (ev.title == "reconnected") {
        m_reconnecting = false;
        updateInfoLine();
    }
}

void MultiviewTile::onStats(const lp::PlayerStats& s) {
    m_stats = s;
    updateInfoLine();
}

void MultiviewTile::updateInfoLine() {
    m_overlay->update();
    if (m_url.isEmpty()) {
        m_infoLine->hide();
        return;
    }
    m_infoLine->show();
    QStringList parts;
    if (const auto& f = m_video->frame(); f && !f->timecode.empty()) parts << QString::fromStdString(f->timecode);
    for (const auto& s : m_info.streams) {
        if (s.mediaType != "video") continue;
        QString scan = s.fieldOrder == "tff" || s.fieldOrder == "bff" ? "i" : "p";
        parts << QString("%1 %2x%3%4%5").arg(QString::fromStdString(s.codecName)).arg(s.width).arg(s.height).arg(scan)
                     .arg(s.avgFrameRate > 0 ? QString::number(s.avgFrameRate, 'f', s.avgFrameRate == std::floor(s.avgFrameRate) ? 0 : 2) : QString());
        break;
    }
    if (m_stats.inputBitrateBps > 0) parts << Format::bitrate(m_stats.inputBitrateBps);
    if (m_stats.videoFramesDropped) parts << tr("%1 dropped").arg(m_stats.videoFramesDropped);
    const lp::RecordingStatus rs = m_bridge->recordingStatus();
    if (rs.active) parts << tr("REC %1").arg(Format::bytes(qint64(rs.bytesWritten)));
    m_infoFull = parts.isEmpty() ? QString("-") : parts.join("  \u00b7  ");
    const QString el = m_infoLine->fontMetrics().elidedText(m_infoFull, Qt::ElideRight, std::max(20, m_infoLine->width() - 2 * kM));
    m_infoLine->setText(el);
    m_infoLine->setToolTip(el == m_infoFull ? QString() : m_infoFull);
}

void MultiviewTile::browse() {
    QSettings st;
    const QString f = QFileDialog::getOpenFileName(this, tr("Open media file"), st.value("lastDir").toString(),
        tr("Media (*.ts *.m2ts *.mts *.mp4 *.mov *.mxf *.mkv *.webm *.avi *.flv *.m3u8);;All files (*)"));
    if (f.isEmpty()) return;
    st.setValue("lastDir", QFileInfo(f).absolutePath());
    emit openRequested(this, f);
}

void MultiviewTile::mousePressEvent(QMouseEvent* e) {
    emit clicked(this);
    QFrame::mousePressEvent(e);
}

void MultiviewTile::contextMenuEvent(QContextMenuEvent* e) {
    emit clicked(this);
    showMenu(e->globalPos());
}

void MultiviewTile::showMenu(const QPoint& globalPos) {
    QMenu m(this);
    const bool open = m_bridge->isOpen();
    QAction* full = m.addAction(Icons::get("external-link"), tr("Open in player window"));
    full->setEnabled(open);
    QAction* rec = m.addAction(Icons::get("circle-dot"), m_bridge->recordingStatus().active ? tr("Stop recording this tile") : tr("Record this tile"));
    rec->setEnabled(open);
    QAction* insp = m.addAction(Icons::get("info"), tr("Inspector\u2026"));
    insp->setEnabled(open);
    m.addSeparator();
    QAction* openF = m.addAction(Icons::get("folder-open"), tr("Open file\u2026"));
    QAction* openU = m.addAction(Icons::get("link"), tr("Open URL\u2026"));
    QAction* close = m.addAction(Icons::get("x"), tr("Close source"));
    close->setEnabled(!m_url.isEmpty());
    m_menuOpen = true;
    QAction* a = m.exec(globalPos);
    m_menuOpen = false;
    if (a == full) emit openInPlayerRequested(m_url);
    else if (a == rec) toggleRecord();
    else if (a == insp) showInspector();
    else if (a == openF) browse();
    else if (a == openU) QTimer::singleShot(0, this, [this] { showOpenUrlPopover(); });
    else if (a == close) closeSource();
}

void MultiviewTile::toggleRecord() {
    if (m_bridge->recordingStatus().active) {
        m_bridge->stopRecording();
        return;
    }
    const QString dir = QSettings().value("recorder/dir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/LiveU").toString();
    QDir().mkpath(dir);
    lp::RecordOptions o;
    o.directory = dir.toStdString();
    o.splitBytes = uint64_t(QSettings().value("recorder/splitMB", 0).toInt()) * 1000ull * 1000ull;
    o.includePreroll = QSettings().value("recorder/preroll", true).toBool();
    std::string err;
    if (!m_bridge->startRecording(o, &err))
        Toast::show(window(), tr("Tile %1: cannot record: %2").arg(m_index + 1).arg(QString::fromStdString(err)), Chip::Kind::Err);
}

void MultiviewTile::showInspector() {
    auto* d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(tr("Tile %1 - %2").arg(m_index + 1).arg(redactedUrl(m_url)));
    auto* l = new QVBoxLayout(d);
    auto* t = new QPlainTextEdit(QString::fromStdString(m_info.toText()));
    t->setReadOnly(true);
    t->setFont(panel::monoFont(-1));
    l->addWidget(t);
    d->resize(640, 560);
    d->show();
}

void MultiviewTile::paintOverlay(QPainter& p, const QRectF& r) {
    const Theme::Tokens& pt = Theme::plotTokens();
    const bool hasSrc = !m_url.isEmpty();
    const QFont cap = Chip::defaultFont();
    using K = Chip::Kind;

    // ---- empty tile: dashed drop outline + tile number
    if (!hasSrc) {
        p.setPen(QPen(pt.plotGridStrong, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        const QColor ed = Theme::tok().dark ? pt.plotGridStrong : Theme::tok().strokeStrong;
        p.setPen(QPen(ed, 1, Qt::DashLine));
        p.drawRoundedRect(r.adjusted(10, 10, -10, -10), Theme::rLg, Theme::rLg);
        Chip::paint(p, QPointF(kM, kM), QString::number(m_index + 1), K::Neutral, {}, Theme::tok().dark);
        return;
    }

    // ---- top-left: tally / audible / SCTE OUT / REC
    qreal x = kM;
    const qreal y = kM;
    auto put = [&](const QString& text, K kind, const QString& glyph = {}, const QString& icon = {}) {
        const QRectF rc = Chip::paint(p, QPointF(x, y), text, kind, glyph, true, &cap, icon);
        x = rc.right() + 4;
    };
    if (m_tally == Tally::Pgm) put(tr("PGM"), K::Live, QStringLiteral("\u25cf"));
    else if (m_tally == Tally::Pvw) put(tr("PVW"), K::Ok, QStringLiteral("\u25cf"));
    if (m_selected) put({}, K::Accent, {}, "volume-2");
    if (m_scteOut) {
        QString t = tr("OUT");
        if (m_scteOutDur > 0) {
            const double left = std::max(0.0, m_scteOutDur - m_scteClock.elapsed() / 1000.0);
            t += QStringLiteral(" ") + Format::time(left, 0);
        }
        put(t, K::Err, Theme::statusGlyph(Theme::Status::Err));
    }
    if (m_bridge->recordingStatus().active) put(tr("REC"), K::Rec, QStringLiteral("\u25cf"));

    // ---- top-right: state chip (shifts left while the hover menu button is shown)
    {
        QString text, glyph, icon;
        K kind = K::Neutral;
        const bool open = m_bridge->isOpen();
        if (!open && m_state != lp::PlayerState::Opening && m_state != lp::PlayerState::Error) {
            text = tr("Error"); kind = K::Err; glyph = Theme::statusGlyph(Theme::Status::Err);
        } else if (m_reconnecting) {
            text = tr("Reconnecting"); kind = K::Warn; icon = "refresh-cw";
        } else {
            switch (m_state) {
            case lp::PlayerState::Opening: text = tr("Opening"); kind = K::Info; icon = "refresh-cw"; break;
            case lp::PlayerState::Playing:
                if (isLive()) { text = tr("LIVE"); kind = K::Live; glyph = QStringLiteral("\u25cf"); }
                else { text = tr("Playing"); kind = K::Ok; icon = "play"; }
                break;
            case lp::PlayerState::Paused: text = tr("Paused"); icon = "pause"; break;
            case lp::PlayerState::Buffering: text = tr("Buffering"); kind = K::Warn; icon = "refresh-cw"; break;
            case lp::PlayerState::Ended: text = tr("Ended"); icon = "square"; break;
            case lp::PlayerState::Error: text = tr("Error"); kind = K::Err; glyph = Theme::statusGlyph(Theme::Status::Err); break;
            default: break;
            }
        }
        if (!text.isEmpty()) {
            const QSizeF s = Chip::sizeFor(text, glyph, cap, !icon.isEmpty());
            const qreal right = r.right() - kM - (m_more->isVisible() ? 32 : 0);
            // never overlap the top-left chips: on a narrow tile the state chip drops to a second row
            const qreal sy = right - s.width() < x + 4 ? y + s.height() + 4 : y;
            Chip::paint(p, QPointF(right - s.width(), sy), text, kind, glyph, true, &cap, icon);
        }
    }

    // ---- right edge: mini audio bars (same zones as the main meters)
    qreal barsLeft = r.right() - kM;
    if (!m_peakDb.empty()) {
        const int n = int(m_peakDb.size());
        const qreal bw = 3, gap = 1, pad = 4;
        const qreal w = n * bw + (n - 1) * gap + 2 * pad;
        const qreal top = std::min<qreal>(r.height() * 0.30, 46), bottom = std::min<qreal>(r.height() * 0.30, 40);
        const QRectF box(r.right() - kM - w, r.top() + top, w, std::max<qreal>(24, r.height() - top - bottom));
        barsLeft = box.left();
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::scrim(0.47));
        p.drawRoundedRect(box, 3, 3);
        const QRectF in = box.adjusted(pad, pad, -pad, -pad);
        auto yOf = [&](double db) {
            const double f = (std::clamp(db, meter::kPeakFloorDb, 0.0) - meter::kPeakFloorDb) / -meter::kPeakFloorDb;
            return in.bottom() - f * in.height();
        };
        for (int i = 0; i < n; ++i) {
            const double db = std::isfinite(m_peakDb[size_t(i)]) ? m_peakDb[size_t(i)] : meter::kPeakFloorDb;
            const qreal bx = in.left() + i * (bw + gap);
            p.fillRect(QRectF(bx, in.top(), bw, in.height()), Theme::onVideo(0.07));
            const double yTop = yOf(db);
            struct Seg { double lo, hi; meter::Zone z; };
            const Seg segs[3] = {{meter::kPeakFloorDb, meter::kPeakWarnDb, meter::Zone::Ok},
                                 {meter::kPeakWarnDb, meter::kPeakOverDb, meter::Zone::Warn},
                                 {meter::kPeakOverDb, 0.0, meter::Zone::Over}};
            for (const Seg& s : segs) {
                const double yb = yOf(s.lo), yt = std::max(yOf(s.hi), yTop);
                if (yt < yb) p.fillRect(QRectF(bx, yt, bw, yb - yt), meter::zoneColor(s.z, pt));
            }
        }
    }

    // ---- bottom-left: lower-third (tile number + short source name; full URL is in the tooltip)
    {
        const qreal h = Chip::sizeFor("0", {}, cap).height();
        const qreal by = r.bottom() - kM - h;
        const QRectF nb = Chip::paint(p, QPointF(kM, by), QString::number(m_index + 1), m_selected ? K::Accent : K::Neutral, {}, true, &cap);
        QString name = displayName();
        const qreal avail = barsLeft - (m_offset->isVisible() ? m_offset->width() + 8 : 0) - nb.right() - 4 - kM - 8;
        const QFontMetricsF fm(cap);
        name = fm.elidedText(name, Qt::ElideMiddle, std::max<qreal>(40, avail - 16));
        Chip::paint(p, QPointF(nb.right() + 4, by), name, K::Neutral, {}, true, &cap);
    }
}
