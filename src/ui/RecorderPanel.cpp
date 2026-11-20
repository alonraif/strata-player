#include "RecorderPanel.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

static QString human(double b) {
    if (b >= 1e9) return QString("%1 GB").arg(b / 1e9, 0, 'f', 2);
    if (b >= 1e6) return QString("%1 MB").arg(b / 1e6, 0, 'f', 1);
    if (b >= 1e3) return QString("%1 kB").arg(b / 1e3, 0, 'f', 0);
    return QString("%1 B").arg(b, 0, 'f', 0);
}

RecorderPanel::RecorderPanel(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    auto* f = new QFormLayout;
    lay->addLayout(f);
    QSettings st;
    m_dir = new QLineEdit(st.value("recorder/dir",
        QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString());
    auto* browse = new QPushButton(tr("..."));
    browse->setFixedWidth(32);
    auto* dirRow = new QHBoxLayout;
    dirRow->addWidget(m_dir, 1); dirRow->addWidget(browse);
    f->addRow(tr("Folder"), dirRow);
    m_split = new QComboBox;
    m_split->addItem(tr("No split"), 0);
    for (int mb : {100, 500, 1000, 2000, 4000}) m_split->addItem(tr("%1 MB").arg(mb), mb);
    m_split->setCurrentIndex(qMax(0, m_split->findData(st.value("recorder/splitMB", 0))));
    f->addRow(tr("Split at"), m_split);
    m_preroll = new QCheckBox(tr("Include pre-roll (60 s)"));
    m_preroll->setChecked(st.value("recorder/preroll", true).toBool());
    f->addRow(m_preroll);

    auto* row = new QHBoxLayout;
    m_start = new QPushButton(tr("Start recording"));
    m_stop = new QPushButton(tr("Stop"));
    row->addWidget(m_start); row->addWidget(m_stop);
    lay->addLayout(row);

    auto* g = new QFormLayout;
    m_mode = new QLabel("-"); m_file = new QLabel("-"); m_bytes = new QLabel("-"); m_dur = new QLabel("-");
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_file->setWordWrap(true);
    g->addRow(tr("Mode"), m_mode);
    g->addRow(tr("File"), m_file);
    g->addRow(tr("Size"), m_bytes);
    g->addRow(tr("Duration"), m_dur);
    lay->addLayout(g);
    auto* of = new QPushButton(tr("Open containing folder"));
    lay->addWidget(of);
    lay->addStretch(1);

    connect(browse, &QPushButton::clicked, this, &RecorderPanel::chooseDir);
    connect(of, &QPushButton::clicked, this, &RecorderPanel::openFolder);
    connect(m_start, &QPushButton::clicked, this, &RecorderPanel::startRequested);
    connect(m_stop, &QPushButton::clicked, this, &RecorderPanel::stopRequested);
    setStatus({});
}

void RecorderPanel::chooseDir() {
    QString d = QFileDialog::getExistingDirectory(this, tr("Recording folder"), m_dir->text());
    if (!d.isEmpty()) m_dir->setText(d);
}

void RecorderPanel::openFolder() {
    QString p = m_lastFile.isEmpty() ? m_dir->text() : QFileInfo(m_lastFile).absolutePath();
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
    m_preroll->setText(s > 0 ? tr("Include pre-roll (%1 s)").arg(s, 0, 'f', 0) : tr("Include pre-roll (disabled in settings)"));
    m_preroll->setEnabled(s > 0);
}

void RecorderPanel::setSourceActive(bool a) {
    m_source = a;
    m_start->setEnabled(m_source && !m_recording);
}

void RecorderPanel::setStatus(const lp::RecordingStatus& s) {
    m_recording = s.active;
    m_start->setEnabled(m_source && !m_recording);
    m_stop->setEnabled(m_recording);
    if (s.active || !s.currentFile.empty()) {
        m_lastFile = QString::fromStdString(s.currentFile);
        m_file->setText(m_lastFile);
        QString b = human(double(s.bytesWritten)) + (s.fileCount > 1 ? tr("  (%1 files)").arg(s.fileCount) : QString());
        if (s.droppedBytes > 0) {
            b += tr("  - INCOMPLETE: %1 dropped (%2 packets, disk too slow)").arg(human(double(s.droppedBytes))).arg(s.droppedPackets);
            m_bytes->setStyleSheet("color:#ff9800;font-weight:bold");
        } else {
            m_bytes->setStyleSheet({});
        }
        m_bytes->setText(b);
        int t = int(s.seconds);
        m_dur->setText(QString("%1:%2:%3").arg(t / 3600, 2, 10, QChar('0')).arg(t / 60 % 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0')));
        m_mode->setText(s.rawMode ? tr("Raw byte-exact dump") : tr("Remux copy (no re-encode)"));
    } else {
        m_mode->setText("-"); m_file->setText("-"); m_bytes->setText("-"); m_dur->setText("-");
    }
}
