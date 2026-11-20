#include "MultiviewTile.h"
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include "PlayerBridge.h"
#include "VideoWidget.h"
#include "panel_common.h"

// Mini per-channel peak bars.
class AudioBars : public QWidget {
public:
    explicit AudioBars(QWidget* parent) : QWidget(parent) { setFixedWidth(34); setMinimumHeight(16); }
    void setLevels(const std::vector<float>& peakDb) {
        m_db = peakDb;
        if (m_db.size() > 8) m_db.resize(8);
        update();
    }
    void clear() { m_db.clear(); update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(12, 13, 16));
        if (m_db.empty()) return;
        const int n = int(m_db.size());
        const double bw = double(width() - 2) / n;
        for (int i = 0; i < n; ++i) {
            const double db = std::isfinite(m_db[i]) ? std::clamp<double>(m_db[i], -60.0, 0.0) : -60.0;
            const double frac = (db + 60.0) / 60.0;
            const int h = int(frac * (height() - 2));
            const QColor c = db > -3 ? panel::cRed() : db > -12 ? panel::cAmber() : panel::cGreen();
            p.fillRect(QRectF(1 + i * bw + 0.5, height() - 1 - h, std::max(1.0, bw - 1), h), c);
        }
    }
private:
    std::vector<float> m_db;
};

static QString redactedUrl(const QString& u) { return QString::fromStdString(lp::redactUrl(u.toStdString())); }

MultiviewTile::MultiviewTile(int index, QWidget* parent) : QFrame(parent), m_index(index) {
    setObjectName("mvTile");
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::ClickFocus);
    m_bridge = new PlayerBridge(this);

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(3, 3, 3, 3);
    v->setSpacing(2);

    auto* top = new QHBoxLayout;
    top->setSpacing(4);
    m_name = new QLabel(tr("Tile %1").arg(index + 1));
    m_name->setFont(panel::uiFont(-1));
    m_name->setStyleSheet("font-weight:bold");
    m_src = new QLineEdit;
    m_src->setPlaceholderText(tr("file or URL (or drop here)"));
    m_src->setClearButtonEnabled(true);
    m_openBtn = new QToolButton;
    m_openBtn->setText("…");
    m_openBtn->setToolTip(tr("Open file"));
    m_stateTag = new QLabel;
    m_stateTag->setFont(panel::uiFont(-2));
    top->addWidget(m_name);
    top->addWidget(m_src, 1);
    top->addWidget(m_openBtn);
    top->addWidget(m_stateTag);
    v->addLayout(top);

    m_video = new VideoWidget(this);
    m_video->setMinimumSize(160, 90);
    m_video->setShowCaptions(true);
    m_video->setShowFormat(false);
    v->addWidget(m_video, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(4);
    m_infoLine = new QLabel("-");
    m_infoLine->setFont(panel::monoFont(-2));
    m_infoLine->setTextInteractionFlags(Qt::NoTextInteraction);
    m_bars = new AudioBars(this);
    m_offsetBox = new QWidget;
    auto* ob = new QHBoxLayout(m_offsetBox);
    ob->setContentsMargins(0, 0, 0, 0);
    auto* ol = new QLabel(tr("offset"));
    ol->setFont(panel::uiFont(-2));
    m_offset = new QDoubleSpinBox;
    m_offset->setRange(-600000, 600000);
    m_offset->setDecimals(0);
    m_offset->setSingleStep(40);
    m_offset->setSuffix(" ms");
    m_offset->setToolTip(tr("Manual sync offset for this tile (positive = show later media)"));
    m_offset->setFixedWidth(96);
    ob->addWidget(ol);
    ob->addWidget(m_offset);
    bottom->addWidget(m_infoLine, 1);
    bottom->addWidget(m_offsetBox);
    bottom->addWidget(m_bars);
    v->addLayout(bottom);
    m_offsetBox->setVisible(false);

    connect(m_src, &QLineEdit::returnPressed, this, [this] {
        const QString u = m_src->text().trimmed();
        // the field shows the redacted URL while a source is open: keep the real one then
        if (!u.isEmpty()) emit openRequested(this, u == redactedUrl(m_url) ? m_url : u);
    });
    connect(m_openBtn, &QToolButton::clicked, this, &MultiviewTile::browse);
    connect(m_video, &VideoWidget::fileDropped, this, [this](const QString& u) { emit openRequested(this, u); });
    connect(m_video, &VideoWidget::doubleClicked, this, [this] { emit soloRequested(this); });
    connect(m_offset, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] { emit manualOffsetChanged(this); });

    connect(m_bridge, &PlayerBridge::frameReady, m_video, &VideoWidget::setFrame);
    connect(m_bridge, &PlayerBridge::stateChanged, this, &MultiviewTile::onState);
    connect(m_bridge, &PlayerBridge::infoChanged, this, &MultiviewTile::onInfo);
    connect(m_bridge, &PlayerBridge::eventReceived, this, &MultiviewTile::onEvent);
    connect(m_bridge, &PlayerBridge::statsUpdated, this, &MultiviewTile::onStats);
    connect(m_bridge, &PlayerBridge::metersUpdated, this, [this](const lp::MeterSnapshot& m) { m_bars->setLevels(m.peakDb); });
    connect(m_bridge, &PlayerBridge::recordingUpdated, this, [this](const lp::RecordingStatus&) { updateInfoLine(); });

    auto* t = new QTimer(this); // SCTE-35 tally timeout
    t->setInterval(250);
    connect(t, &QTimer::timeout, this, [this] {
        if (m_scteOut && m_scteOutDur > 0 && m_scteClock.elapsed() / 1000.0 > m_scteOutDur) {
            m_scteOut = false;
            updateBorder();
        }
    });
    t->start();
    updateBorder();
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
void MultiviewTile::setSyncControlsVisible(bool v) { m_offsetBox->setVisible(v); }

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
    m_bars->clear();
    m_video->clear();
    const QFileInfo fi(url);
    m_name->setText(QString::number(m_index + 1)); // the source field next to it shows the (redacted) name
    m_name->setToolTip(redactedUrl(url));
    m_src->setText(redactedUrl(url));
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
}

void MultiviewTile::closeSource() {
    m_bridge->close();
    m_url.clear();
    m_info = {};
    m_state = lp::PlayerState::Idle;
    m_name->setText(tr("Tile %1").arg(m_index + 1));
    m_src->clear();
    m_video->clear();
    m_video->setMessage({});
    m_bars->clear();
    m_scteOut = false;
    m_stateTag->clear();
    updateInfoLine();
    updateBorder();
    emit stateChanged(this);
}

void MultiviewTile::setSelected(bool s) {
    m_selected = s;
    updateBorder();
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
}

void MultiviewTile::updateBorder() {
    const QString c = m_scteOut ? "#e5484d" : m_selected ? "#4c8df6" : "#2a2d33";
    setStyleSheet(QString("QFrame#mvTile { border: 3px solid %1; border-radius: 3px; background: #101216; }").arg(c));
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
    if (!m_bridge->isOpen()) {
        m_infoLine->setText("-");
        m_stateTag->clear();
        return;
    }
    QStringList parts;
    if (const auto& f = m_video->frame(); f && !f->timecode.empty()) parts << QString::fromStdString(f->timecode);
    for (const auto& s : m_info.streams) {
        if (s.mediaType != "video") continue;
        QString scan = s.fieldOrder == "tff" || s.fieldOrder == "bff" ? "i" : "p";
        parts << QString("%1 %2x%3%4%5").arg(QString::fromStdString(s.codecName)).arg(s.width).arg(s.height).arg(scan)
                     .arg(s.avgFrameRate > 0 ? QString::number(s.avgFrameRate, 'f', s.avgFrameRate == std::floor(s.avgFrameRate) ? 0 : 2) : QString());
        break;
    }
    if (m_stats.inputBitrateBps > 0) parts << QString("%1 Mb/s").arg(m_stats.inputBitrateBps / 1e6, 0, 'f', 2);
    if (m_stats.videoFramesDropped) parts << tr("drop %1").arg(m_stats.videoFramesDropped);
    const lp::RecordingStatus rs = m_bridge->recordingStatus();
    if (rs.active) parts << tr("REC %1 MB").arg(rs.bytesWritten / 1e6, 0, 'f', 1);
    m_infoLine->setText(parts.join("  |  "));

    QString tag, color = "#8b939e";
    switch (m_state) {
    case lp::PlayerState::Opening: tag = tr("opening"); break;
    case lp::PlayerState::Playing: tag = isLive() ? tr("LIVE") : tr("playing"); color = isLive() ? "#e5484d" : "#3fc16c"; break;
    case lp::PlayerState::Paused: tag = tr("paused"); break;
    case lp::PlayerState::Buffering: tag = tr("buffering"); color = "#f0b429"; break;
    case lp::PlayerState::Ended: tag = tr("ended"); break;
    case lp::PlayerState::Error: tag = tr("error"); color = "#e5484d"; break;
    default: break;
    }
    if (m_reconnecting) tag = tr("reconnecting"), color = "#f0b429";
    m_stateTag->setText(tag);
    m_stateTag->setStyleSheet(QString("color:%1;font-weight:bold").arg(color));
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
    QMenu m(this);
    const bool open = m_bridge->isOpen();
    QAction* full = m.addAction(tr("Open in player window"));
    full->setEnabled(open);
    QAction* rec = m.addAction(m_bridge->recordingStatus().active ? tr("Stop recording this tile") : tr("Record this tile"));
    rec->setEnabled(open);
    QAction* insp = m.addAction(tr("Inspector…"));
    insp->setEnabled(open);
    m.addSeparator();
    QAction* openF = m.addAction(tr("Open file…"));
    QAction* close = m.addAction(tr("Close source"));
    close->setEnabled(open);
    QAction* a = m.exec(e->globalPos());
    if (a == full) emit openInPlayerRequested(m_url);
    else if (a == rec) toggleRecord();
    else if (a == insp) showInspector();
    else if (a == openF) browse();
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
    if (!m_bridge->startRecording(o, &err)) QMessageBox::warning(this, tr("Record"), QString::fromStdString(err));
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
