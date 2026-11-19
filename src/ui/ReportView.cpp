#include "ReportView.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

ReportView::ReportView(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    auto* row = new QHBoxLayout;
    auto* refresh = new QPushButton(tr("Refresh"));
    auto* txt = new QPushButton(tr("Save as .txt"));
    auto* js = new QPushButton(tr("Save as .json"));
    auto* cp = new QPushButton(tr("Copy"));
    row->addWidget(refresh); row->addStretch(1); row->addWidget(cp); row->addWidget(txt); row->addWidget(js);
    lay->addLayout(row);
    m_edit = new QPlainTextEdit;
    m_edit->setReadOnly(true);
    m_edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    lay->addWidget(m_edit, 1);
    connect(refresh, &QPushButton::clicked, this, &ReportView::refreshRequested);
    connect(cp, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_edit->toPlainText()); });
    connect(txt, &QPushButton::clicked, this, &ReportView::saveTxt);
    connect(js, &QPushButton::clicked, this, &ReportView::saveJson);
}

QString ReportView::text() const { return m_edit->toPlainText(); }

void ReportView::setContent(const lp::MediaInfo& info, const lp::TsSnapshot& ts, bool hasTs, const lp::PlayerStats& st,
                            const QString& eventsCsv, const QString& source) {
    QString out;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    out += QString("LiveU Player report\n===================\nGenerated: %1\nApplication: LiveU Player %2\nFFmpeg: %3\nSource: %4\n\n")
               .arg(now, QApplication::applicationVersion(), QString::fromStdString(lp::ffmpegVersionInfo()).section('\n', 0, 0), source);
    out += "== Media info ==\n" + QString::fromStdString(info.toText()) + "\n";

    out += "== Player statistics ==\n";
    out += QString("Input bitrate: %1 kb/s\nBytes read: %2\nVideo frames decoded/presented/dropped: %3 / %4 / %5\nDecode errors: %6\nA/V sync: %7 ms\nHW accel: %8\nWallclock: %9 s\n\n")
               .arg(st.inputBitrateBps / 1000, 0, 'f', 0).arg(st.bytesRead).arg(st.videoFramesDecoded).arg(st.videoFramesPresented)
               .arg(st.videoFramesDropped).arg(st.decodeErrors).arg(st.avSyncMs, 0, 'f', 1)
               .arg(st.hwaccel.empty() ? "none" : QString::fromStdString(st.hwaccel)).arg(st.wallclock, 0, 'f', 1);

    nlohmann::json j;
    j["generated"] = now.toStdString();
    j["application"] = "LiveU Player " + QApplication::applicationVersion().toStdString();
    j["ffmpeg"] = lp::ffmpegVersionInfo();
    j["source"] = source.toStdString();
    j["media_info"] = info.toJson();
    j["player_stats"] = {{"input_bitrate_bps", st.inputBitrateBps}, {"bytes_read", st.bytesRead},
                         {"frames_decoded", st.videoFramesDecoded}, {"frames_presented", st.videoFramesPresented},
                         {"frames_dropped", st.videoFramesDropped}, {"decode_errors", st.decodeErrors},
                         {"av_sync_ms", st.avSyncMs}, {"hwaccel", st.hwaccel}};

    if (hasTs) {
        out += "== Transport stream ==\n";
        out += QString("Total packets: %1   Bitrate: %2 Mb/s   TSID: %3   SCTE-35 sections: %4\n")
                   .arg(ts.totalPackets).arg(ts.totalBitrateBps / 1e6, 0, 'f', 3).arg(ts.transportStreamId).arg(ts.scte35Sections);
        out += QString("PCR jitter max: %1 ns   PCR interval max: %2 ms\n").arg(ts.pcrJitterMaxNs, 0, 'f', 0).arg(ts.pcrIntervalMaxMs, 0, 'f', 1);
        const auto& t = ts.tr;
        out += QString("TR 101 290  P1: sync_loss=%1 sync_byte=%2 PAT=%3 CC=%4 PMT=%5 PID=%6\n"
                       "            P2: TEI=%7 CRC=%8 PCR_rep=%9 PCR_disc=%10 PCR_acc=%11 PTS=%12 CAT=%13\n")
                   .arg(t.tsSyncLoss).arg(t.syncByteError).arg(t.patError).arg(t.continuityCountError).arg(t.pmtError).arg(t.pidError)
                   .arg(t.transportError).arg(t.crcError).arg(t.pcrRepetitionError).arg(t.pcrDiscontinuityError)
                   .arg(t.pcrAccuracyError).arg(t.ptsError).arg(t.catError);
        out += "\nPID    Kind     Codec        Packets   Bitrate(kb/s)  CCerr TEI\n";
        for (const auto& p : ts.pids)
            out += QString("%1 %2 %3 %4 %5 %6 %7\n").arg(QString("0x%1").arg(p.pid, 4, 16, QChar('0')), -6)
                       .arg(QString::fromStdString(p.kind), -8).arg(QString::fromStdString(p.codec), -12)
                       .arg(p.packets, 9).arg(p.bitrateBps / 1000, 13, 'f', 1).arg(p.ccErrors, 6).arg(p.teiErrors, 4);
        out += "\n";
        j["transport_stream"] = ts.toJson();
    }

    out += "== Recent events ==\n" + (eventsCsv.isEmpty() ? QString("(none)\n") : eventsCsv);
    j["events_csv"] = eventsCsv.toStdString();
    m_json = j;
    m_edit->setPlainText(out);
}

void ReportView::saveTxt() {
    QString f = QFileDialog::getSaveFileName(this, tr("Save report"), "liveu-report.txt", tr("Text (*.txt)"));
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { QMessageBox::warning(this, tr("Save"), file.errorString()); return; }
    file.write(m_edit->toPlainText().toUtf8());
}

void ReportView::saveJson() {
    QString f = QFileDialog::getSaveFileName(this, tr("Save report"), "liveu-report.json", tr("JSON (*.json)"));
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::WriteOnly)) { QMessageBox::warning(this, tr("Save"), file.errorString()); return; }
    file.write(QByteArray::fromStdString(m_json.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
}
