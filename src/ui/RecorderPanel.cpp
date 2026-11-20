#include "RecorderPanel.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include "theme/Format.h"
#include "theme/Theme.h"
#include "widgets/Chip.h"
#include "widgets/IconButton.h"
#include "widgets/StatusDot.h"

// Label that elides its text in the middle and shows the full text as tooltip.
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget* p = nullptr) : QLabel(p) { setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); }
    void setFull(const QString& t) { m_full = t; setToolTip(t); refresh(); }
    QSize minimumSizeHint() const override { return {40, QLabel::minimumSizeHint().height()}; }
protected:
    void resizeEvent(QResizeEvent* e) override { QLabel::resizeEvent(e); refresh(); }
private:
    void refresh() { setText(fontMetrics().elidedText(m_full, Qt::ElideMiddle, std::max(20, width()))); }
    QString m_full;
};

QString RecorderPanel::defaultDir() {
    return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/LiveU";
}

RecorderPanel::RecorderPanel(QWidget* parent) : QWidget(parent) {
    setAccessibleName(tr("Recorder"));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    lay->setSpacing(Theme::s3);

    // ---- state card
    auto* card = new QFrame;
    card->setProperty("surface", "panel");
    auto* cv = new QVBoxLayout(card);
    cv->setContentsMargins(14, 12, 14, 12);
    cv->setSpacing(6);
    auto* top = new QHBoxLayout;
    m_dot = new StatusDot;
    m_dot->setAccessibleName(tr("Recording state"));
    m_dot->hide();
    m_chip = new Chip(tr("IDLE"), Chip::Kind::Neutral);
    m_title = new QLabel;
    m_title->setProperty("role", "muted");
    top->addWidget(m_chip);
    top->addWidget(m_dot);
    top->addSpacing(4);
    top->addWidget(m_title, 1);
    cv->addLayout(top);
    m_elapsed = new QLabel;
    QFont ef = Theme::font(Theme::FontRole::Display, 8);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    ef.setFeature("tnum", 1);
#endif
    m_elapsed->setFont(ef);
    cv->addWidget(m_elapsed);
    m_size = new QLabel;
    m_size->setFont(Theme::font(Theme::FontRole::MonoNum));
    cv->addWidget(m_size);
    m_file = new ElidedLabel;
    m_file->setProperty("role", "muted");
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cv->addWidget(m_file);
    m_mode = new QLabel;
    m_mode->setProperty("role", "dim");
    m_mode->setFont(Theme::font(Theme::FontRole::Caption));
    cv->addWidget(m_mode);
    m_warn = new QLabel;
    m_warn->setWordWrap(true);
    m_warn->hide();
    cv->addWidget(m_warn);
    m_prerollLbl = new QLabel;
    m_prerollLbl->setFont(Theme::font(Theme::FontRole::Caption));
    m_prerollLbl->setProperty("role", "muted");
    m_prog = new QProgressBar;
    m_prog->setTextVisible(false);
    m_prog->setFixedHeight(8);
    m_prog->setRange(0, 1000);
    cv->addWidget(m_prerollLbl);
    cv->addWidget(m_prog);
    auto* row = new QHBoxLayout;
    m_start = new QPushButton(tr("Start recording"));
    m_start->setProperty("variant", "primary");
    m_start->setIcon(Icons::get("circle-dot", Icons::Role::OnAccent));
    m_stop = new QPushButton(tr("Stop"));
    m_stop->setIcon(Icons::get("square"));
    row->addWidget(m_start, 1);
    row->addWidget(m_stop, 1);
    cv->addLayout(row);
    lay->addWidget(card);

    // ---- settings
    QSettings st;
    auto* f = new QFormLayout;
    f->setLabelAlignment(Qt::AlignLeft);
    f->setHorizontalSpacing(Theme::s3);
    f->setVerticalSpacing(Theme::s2);
    lay->addLayout(f);
    m_dir = new QLineEdit(st.value("recorder/dir", defaultDir()).toString());
    m_dir->setAccessibleName(tr("Recording folder"));
    auto* browse = new IconButton("folder", tr("Choose folder..."), this);
    auto* openF = new IconButton("folder-open", tr("Open folder in file manager"), this);
    auto* dirRow = new QHBoxLayout;
    dirRow->setSpacing(Theme::s1);
    dirRow->addWidget(m_dir, 1);
    dirRow->addWidget(browse);
    dirRow->addWidget(openF);
    f->addRow(tr("Folder"), dirRow);
    m_split = new QComboBox;
    m_split->addItem(tr("No split"), 0);
    for (int mb : {100, 500, 1000, 2000, 4000}) m_split->addItem(tr("%1 MB").arg(mb), mb);
    m_split->setCurrentIndex(qMax(0, m_split->findData(st.value("recorder/splitMB", 0))));
    f->addRow(tr("Split at"), m_split);
    m_preroll = new QCheckBox;
    m_preroll->setChecked(st.value("recorder/preroll", true).toBool());
    f->addRow(m_preroll);
    lay->addStretch(1);

    m_tick = new QTimer(this);
    m_tick->setInterval(250);
    connect(m_tick, &QTimer::timeout, this, &RecorderPanel::refreshState);
    m_tick->start();
    connect(browse, &QToolButton::clicked, this, &RecorderPanel::chooseDir);
    connect(openF, &QToolButton::clicked, this, &RecorderPanel::openFolder);
    connect(m_start, &QPushButton::clicked, this, &RecorderPanel::startRequested);
    connect(m_stop, &QPushButton::clicked, this, &RecorderPanel::stopRequested);
    connect(m_preroll, &QCheckBox::toggled, this, [this] { refreshState(); });
    setPrerollSeconds(m_prerollSec);
    setStatus({});
}

void RecorderPanel::chooseDir() {
    QString d = QFileDialog::getExistingDirectory(this, tr("Recording folder"), m_dir->text());
    if (!d.isEmpty()) m_dir->setText(d);
}

void RecorderPanel::openFolder() {
    QString p = m_lastFile.isEmpty() ? m_dir->text() : QFileInfo(m_lastFile).absolutePath();
    QDir().mkpath(p);
    QDesktopServices::openUrl(QUrl::fromLocalFile(p));
}

lp::RecordOptions RecorderPanel::options() const {
    QSettings st;
    st.setValue("recorder/dir", m_dir->text());
    st.setValue("recorder/splitMB", m_split->currentData());
    st.setValue("recorder/preroll", m_preroll->isChecked());
    lp::RecordOptions o;
    QDir().mkpath(m_dir->text());
    o.directory = m_dir->text().toStdString();
    o.splitBytes = uint64_t(m_split->currentData().toInt()) * 1000ull * 1000ull;
    o.includePreroll = m_preroll->isChecked();
    return o;
}

QString RecorderPanel::dir() const { return m_dir->text(); }
int RecorderPanel::splitMB() const { return m_split->currentData().toInt(); }
bool RecorderPanel::preroll() const { return m_preroll->isChecked(); }
void RecorderPanel::applySettings(const QString& dir, int splitMB, bool preroll) {
    if (!dir.isEmpty()) m_dir->setText(dir);
    m_split->setCurrentIndex(qMax(0, m_split->findData(splitMB)));
    m_preroll->setChecked(preroll);
}

void RecorderPanel::setPrerollSeconds(double s) {
    m_prerollSec = s;
    m_preroll->setText(s > 0 ? tr("Include pre-roll (%1 s)").arg(s, 0, 'f', 0) : tr("Include pre-roll (disabled in settings)"));
    m_preroll->setEnabled(s > 0);
    refreshState();
}

void RecorderPanel::setPrerollBuffered(double s) { m_prerollBuf = s; refreshState(); }

void RecorderPanel::setSourceActive(bool a) {
    if (a && !m_source) { m_armedClock.restart(); m_prerollBuf = -1; }
    m_source = a;
    refreshState();
}

void RecorderPanel::setStatus(const lp::RecordingStatus& s) {
    m_status = s;
    m_recording = s.active;
    if (s.active || !s.currentFile.empty()) m_lastFile = QString::fromStdString(s.currentFile);
    if (!s.active && m_source) { m_armedClock.restart(); m_prerollBuf = -1; }
    refreshState();
}

void RecorderPanel::refreshState() {
    m_start->setEnabled(m_source && !m_recording);
    m_stop->setEnabled(m_recording);
    const auto& s = m_status;
    const bool armed = m_source && !m_recording;
    const bool prerollOn = m_preroll->isChecked() && m_prerollSec > 0;
    auto tone = [](QLabel* l, const char* t) {
        const QVariant want = (t && *t) ? QVariant(QString::fromLatin1(t)) : QVariant();
        if (l->property("tone") != want) { l->setProperty("tone", want); Theme::repolish(l); }
    };
    m_warn->hide();
    m_prog->hide();
    m_prerollLbl->hide();
    m_dot->setPulsing(false);
    m_dot->hide();
    if (m_recording) {
        const bool incomplete = s.droppedBytes > 0;
        m_chip->setKind(incomplete ? Chip::Kind::Warn : Chip::Kind::Rec);
        m_chip->setText(incomplete ? tr("REC - INCOMPLETE") : tr("REC"));
        m_chip->setGlyph(incomplete ? Theme::statusGlyph(Theme::Status::Warn) : QString());
        m_dot->setStatus(Theme::Status::Err);
        m_dot->setColor(Theme::tok().rec);
        m_dot->setPulsing(true);
        m_dot->show();
        m_title->setText(tr("Recording"));
        m_elapsed->setText(Format::hms(s.seconds));
        m_size->setText(Format::bytes(qint64(s.bytesWritten)) + (s.fileCount > 1 ? tr("  ·  %1 files").arg(s.fileCount) : QString()));
        m_file->setFull(m_lastFile);
        m_file->setVisible(!m_lastFile.isEmpty());
        m_mode->setText(s.rawMode ? tr("Raw byte-exact dump") : tr("Remux copy (no re-encode)"));
        m_mode->show();
        if (incomplete) {
            m_warn->setText(Theme::statusGlyph(Theme::Status::Warn) + tr(" Incomplete: %1 dropped (%2 packets) - the disk is too slow.")
                                .arg(Format::bytes(qint64(s.droppedBytes))).arg(s.droppedPackets));
            tone(m_warn, "warn");
            m_warn->show();
        }
    } else if (armed) {
        m_chip->setKind(prerollOn ? Chip::Kind::Info : Chip::Kind::Neutral);
        m_chip->setText(prerollOn ? tr("ARMED") : tr("READY"));
        m_chip->setGlyph(QString());
        m_title->setText(prerollOn ? tr("Pre-roll buffer filling") : tr("Ready to record"));
        m_elapsed->setText(Format::hms(0));
        m_size->setText(m_lastFile.isEmpty() ? tr("Not recording") : tr("Last: %1").arg(Format::bytes(qint64(s.bytesWritten))));
        m_file->setFull(m_lastFile);
        m_file->setVisible(!m_lastFile.isEmpty());
        m_mode->hide();
        if (prerollOn) {
            const double have = m_prerollBuf >= 0 ? m_prerollBuf : std::min(m_prerollSec, m_armedClock.isValid() ? m_armedClock.elapsed() / 1000.0 : 0.0);
            m_prog->setValue(int(std::clamp(have / m_prerollSec, 0.0, 1.0) * 1000));
            m_prerollLbl->setText(tr("%1 of %2 s buffered - recording starts with this footage").arg(have, 0, 'f', 0).arg(m_prerollSec, 0, 'f', 0));
            m_prog->show();
            m_prerollLbl->show();
        }
    } else {
        m_chip->setKind(Chip::Kind::Neutral);
        m_chip->setText(tr("IDLE"));
        m_chip->setGlyph(QString());
        m_title->setText(tr("Not recording"));
        m_elapsed->setText(Format::hms(0));
        m_size->setText(m_lastFile.isEmpty() ? tr("Open a source to record") : tr("Last: %1").arg(Format::bytes(qint64(s.bytesWritten))));
        m_file->setFull(m_lastFile);
        m_file->setVisible(!m_lastFile.isEmpty());
        m_mode->hide();
    }
    tone(m_elapsed, m_recording ? "" : "muted");
}
