#include "ReportView.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>
#include "theme/Format.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/EmptyState.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"

static QString q(const std::string& s) { return QString::fromStdString(s); }

// Minimal RFC-4180-ish CSV line splitter (quotes, doubled quotes). Events CSV is produced by EventLog::toCsv.
static QStringList splitCsvLine(const QString& line) {
    QStringList out; QString cur; bool inQ = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (inQ) {
            if (c == '"') { if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; ++i; } else inQ = false; }
            else cur += c;
        } else if (c == '"') inQ = true;
        else if (c == ',') { out << cur; cur.clear(); }
        else cur += c;
    }
    out << cur;
    return out;
}

ReportView::ReportView(QWidget* parent) : QWidget(parent) {
    setAccessibleName(tr("Report"));
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Window);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(Theme::s2, Theme::s2, Theme::s2, Theme::s2);
    lay->setSpacing(Theme::s2);

    auto* row = new QHBoxLayout;
    row->setSpacing(Theme::s1);
    m_mode = new Segmented;
    m_mode->setAccessibleName(tr("Report view mode"));
    m_mode->addItem(tr("Rendered"));
    m_mode->addItem(tr("Plain"), {}, tr("Plain text"));
    m_mode->setCurrentIndex(0);
    m_mode->setAccessibleName(tr("Report view mode"));
    row->addWidget(m_mode);
    row->addStretch(1);
    m_refreshBtn = new IconButton("refresh-cw", tr("Refresh report"), this);
    m_copyBtn = new IconButton("copy", tr("Copy report as text"), this);
    m_saveBtn = new IconButton("download", tr("Save report"), this);
    m_saveBtn->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(m_saveBtn);
    menu->addAction(tr("Save as .txt..."), this, [this] { saveAs("txt"); });
    menu->addAction(tr("Save as .json..."), this, [this] { saveAs("json"); });
    menu->addAction(tr("Save as .md..."), this, [this] { saveAs("md"); });
    m_saveBtn->setMenu(menu);
    for (auto* b : {m_refreshBtn, m_copyBtn, m_saveBtn}) row->addWidget(b);
    lay->addLayout(row);

    m_stack = new QStackedWidget;
    lay->addWidget(m_stack, 1);
    m_empty = new EmptyState("file-text", tr("No source"), tr("Open a file or stream to generate a report"));
    m_stack->addWidget(m_empty);
    m_browser = new QTextBrowser;
    m_browser->setOpenLinks(false);
    m_browser->setAccessibleName(tr("Report (rendered)"));
    m_browser->setFrameShape(QFrame::NoFrame);
    m_stack->addWidget(m_browser);
    m_plain = new QPlainTextEdit;
    m_plain->setReadOnly(true);
    m_plain->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_plain->setFont(Theme::font(Theme::FontRole::Mono));
    m_plain->setAccessibleName(tr("Report (plain text)"));
    m_stack->addWidget(m_plain);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(300);
    connect(m_debounce, &QTimer::timeout, this, &ReportView::refresh);
    // Live statistics while visible: setStats() marks the stats dirty; this re-renders from the cached snapshot
    // (no event CSV rebuild). Skipped while the user is selecting text or dragging.
    m_live = new QTimer(this);
    m_live->setInterval(1500);
    connect(m_live, &QTimer::timeout, this, [this] {
        if (!isVisible() || !m_statsDirty || !m_hasSource) return;
        if (m_browser->textCursor().hasSelection() || m_plain->textCursor().hasSelection()) return;
        if (QApplication::mouseButtons() != Qt::NoButton) return;
        m_statsDirty = false;
        renderViews();
    });

    connect(m_refreshBtn, &QToolButton::clicked, this, &ReportView::refresh);
    connect(m_copyBtn, &QToolButton::clicked, this, &ReportView::copyText);
    connect(m_mode, &Segmented::currentChanged, this, [this] { applyMode(); });
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        m_plain->setFont(Theme::font(Theme::FontRole::Mono));
        rebuildHtml();
    });
    applyMode();
}

void ReportView::setProvider(std::function<Snapshot()> provider) { m_provider = std::move(provider); }

void ReportView::refresh() {
    m_debounce->stop();
    m_dirty = false;
    if (m_provider) render(m_provider());
    else emit refreshRequested();
}

void ReportView::invalidate() {
    m_dirty = true;
    if (isVisible()) m_debounce->start();
}

void ReportView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    m_live->start();
    // Always re-pull on show: the data may have changed any number of times while hidden (this is what
    // fixes the "0 streams" report generated before the media info arrived).
    refresh();
}

void ReportView::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    m_live->stop();
}

void ReportView::applyMode() {
    const bool plain = m_mode->currentIndex() == 1;
    if (!m_hasSource) m_stack->setCurrentWidget(m_empty);
    else m_stack->setCurrentWidget(plain ? static_cast<QWidget*>(m_plain) : static_cast<QWidget*>(m_browser));
    m_copyBtn->setEnabled(m_hasSource);
    m_saveBtn->setEnabled(m_hasSource);
    m_mode->setEnabled(m_hasSource);
}

void ReportView::setContent(const lp::MediaInfo& info, const lp::TsSnapshot& ts, bool hasTs, const lp::PlayerStats& st,
                            const QString& eventsCsv, const QString& source) {
    Snapshot s;
    s.info = info; s.ts = ts; s.hasTs = hasTs; s.stats = st; s.eventsCsv = eventsCsv; s.source = source;
    render(s);
}

namespace {
constexpr int kViewEventRows = 500;   // event rows shown in the on-screen views (saved reports keep them all)
}

void ReportView::render(const Snapshot& snap) {
    m_snap = snap;
    m_statsDirty = false;
    m_hasSource = !snap.source.isEmpty() || !snap.info.streams.empty() || !snap.info.container.formatName.empty();
    renderViews();
}

void ReportView::setStats(const lp::PlayerStats& stats) {
    m_snap.stats = stats;
    m_statsDirty = true;
}

QString ReportView::text() const { return buildText(-1); }

QString ReportView::buildText(int maxEventRows) const {
    const Snapshot& snap = m_snap;
    const lp::MediaInfo& info = snap.info;
    const lp::TsSnapshot& ts = snap.ts;
    const lp::PlayerStats& st = snap.stats;
    QString out;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    const QString ffmpeg = QString::fromStdString(lp::ffmpegVersionInfo()).section('\n', 0, 0);
    out += QString("Strata Player report\n===================\nGenerated: %1\nApplication: Strata Player %2\nFFmpeg: %3\nSource: %4\n\n")
               .arg(now, QApplication::applicationVersion(), ffmpeg, snap.source);
    out += "== Media info ==\n" + QString::fromStdString(info.toText()) + "\n";
    out += "== Player statistics ==\n";
    out += QString("Input bitrate: %1 kb/s\nBytes read: %2\nVideo frames decoded/presented/dropped: %3 / %4 / %5\nDecode errors: %6\nA/V sync: %7 ms\nHW accel: %8\nWallclock: %9 s\n\n")
               .arg(st.inputBitrateBps / 1000, 0, 'f', 0).arg(st.bytesRead).arg(st.videoFramesDecoded).arg(st.videoFramesPresented)
               .arg(st.videoFramesDropped).arg(st.decodeErrors).arg(st.avSyncMs, 0, 'f', 1)
               .arg(st.hwaccel.empty() ? "none" : QString::fromStdString(st.hwaccel)).arg(st.wallclock, 0, 'f', 1);
    if (snap.hasTs) {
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
    }
    out += "== Recent events ==\n";
    if (snap.eventsCsv.isEmpty()) {
        out += QStringLiteral("(none)\n");
    } else if (maxEventRows < 0) {
        out += snap.eventsCsv;
    } else {
        // header + the newest rows only; the saved report has all of them
        const QStringList lines = snap.eventsCsv.split('\n', Qt::SkipEmptyParts);
        const qsizetype rows = lines.size() - 1;
        out += lines.value(0) + '\n';
        const qsizetype first = std::max<qsizetype>(1, lines.size() - maxEventRows);
        if (first > 1) out += tr("(%1 older events omitted here; Save or Copy includes them)").arg(first - 1) + '\n';
        for (qsizetype i = first; i < lines.size(); ++i) out += lines[i] + '\n';
        (void)rows;
    }
    return out;
}

nlohmann::json ReportView::buildJson() const {
    const Snapshot& snap = m_snap;
    const lp::PlayerStats& st = snap.stats;
    nlohmann::json j;
    j["generated"] = QDateTime::currentDateTime().toString(Qt::ISODate).toStdString();
    j["application"] = "Strata Player " + QApplication::applicationVersion().toStdString();
    j["ffmpeg"] = lp::ffmpegVersionInfo();
    j["source"] = snap.source.toStdString();
    j["media_info"] = snap.info.toJson();
    j["player_stats"] = {{"input_bitrate_bps", st.inputBitrateBps}, {"bytes_read", st.bytesRead},
                         {"frames_decoded", st.videoFramesDecoded}, {"frames_presented", st.videoFramesPresented},
                         {"frames_dropped", st.videoFramesDropped}, {"decode_errors", st.decodeErrors},
                         {"av_sync_ms", st.avSyncMs}, {"hwaccel", st.hwaccel}};
    if (snap.hasTs) j["transport_stream"] = snap.ts.toJson();
    j["events_csv"] = snap.eventsCsv.toStdString();
    return j;
}

void ReportView::renderViews() {
    const Snapshot& snap = m_snap;
    const lp::MediaInfo& info = snap.info;
    const lp::TsSnapshot& ts = snap.ts;
    const lp::PlayerStats& st = snap.stats;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    const QString ffmpeg = QString::fromStdString(lp::ffmpegVersionInfo()).section('\n', 0, 0);

    // ---- structured model for the rendered / markdown views ----
    m_sections.clear();
    {
        Section s; s.title = tr("Report");
        s.kv << qMakePair(tr("Generated"), now) << qMakePair(tr("Application"), QString("Strata Player %1").arg(QApplication::applicationVersion()))
             << qMakePair(tr("FFmpeg"), ffmpeg) << qMakePair(tr("Source"), snap.source);
        m_sections << s;
    }
    {
        // MediaInfo::toText() blocks: "Title\nKey<pad>: value\n..." separated by blank lines.
        const QStringList blocks = QString::fromStdString(info.toText()).split("\n\n", Qt::SkipEmptyParts);
        for (const QString& b : blocks) {
            const QStringList lines = b.split('\n', Qt::SkipEmptyParts);
            if (lines.isEmpty()) continue;
            Section s; s.title = lines[0].trimmed();
            for (int i = 1; i < lines.size(); ++i) {
                const int p = lines[i].indexOf(" : ");
                const int c = p >= 0 ? p : lines[i].indexOf(": ");
                if (c < 0) continue;
                s.kv << qMakePair(lines[i].left(c).trimmed(), lines[i].mid(c + (p >= 0 ? 3 : 2)).trimmed());
            }
            m_sections << s;
        }
    }
    {
        Section s; s.title = tr("Player statistics");
        s.kv << qMakePair(tr("Input bitrate"), Format::bitrate(st.inputBitrateBps))
             << qMakePair(tr("Bytes read"), QString("%1 (%2)").arg(Format::bytes(qint64(st.bytesRead))).arg(st.bytesRead))
             << qMakePair(tr("Frames decoded / presented / dropped"), QString("%1 / %2 / %3").arg(st.videoFramesDecoded).arg(st.videoFramesPresented).arg(st.videoFramesDropped))
             << qMakePair(tr("Decode errors"), QString::number(st.decodeErrors))
             << qMakePair(tr("A/V sync"), QString("%1 ms").arg(st.avSyncMs, 0, 'f', 1))
             << qMakePair(tr("HW accel"), st.hwaccel.empty() ? tr("none") : q(st.hwaccel))
             << qMakePair(tr("Wallclock"), QString("%1 s").arg(st.wallclock, 0, 'f', 1));
        m_sections << s;
    }
    if (snap.hasTs) {
        const auto& t = ts.tr;
        Section a; a.title = tr("Transport stream");
        a.kv << qMakePair(tr("Total packets"), QString::number(ts.totalPackets))
             << qMakePair(tr("Bitrate"), Format::bitrate(ts.totalBitrateBps))
             << qMakePair(tr("TSID"), QString::number(ts.transportStreamId))
             << qMakePair(tr("SCTE-35 sections"), QString::number(ts.scte35Sections))
             << qMakePair(tr("PCR jitter max"), QString("%1 ns").arg(ts.pcrJitterMaxNs, 0, 'f', 0))
             << qMakePair(tr("PCR interval max"), QString("%1 ms").arg(ts.pcrIntervalMaxMs, 0, 'f', 1));
        m_sections << a;
        Section b; b.title = tr("TR 101 290");
        auto n = [](auto v) { return QString::number(v); };
        b.kv << qMakePair(QString("P1 · sync loss / sync byte / PAT / CC / PMT / PID"),
                          QString("%1 / %2 / %3 / %4 / %5 / %6").arg(n(t.tsSyncLoss), n(t.syncByteError), n(t.patError), n(t.continuityCountError), n(t.pmtError), n(t.pidError)))
             << qMakePair(QString("P2 · TEI / CRC / PCR rep / PCR disc / PCR acc / PTS / CAT"),
                          QString("%1 / %2 / %3 / %4 / %5 / %6 / %7").arg(n(t.transportError), n(t.crcError), n(t.pcrRepetitionError), n(t.pcrDiscontinuityError), n(t.pcrAccuracyError), n(t.ptsError), n(t.catError)));
        m_sections << b;
        Section c; c.title = tr("PIDs");
        c.head = {tr("PID"), tr("Kind"), tr("Codec"), tr("Packets"), tr("Bitrate (kb/s)"), tr("CC err"), tr("TEI")};
        for (const auto& p : ts.pids)
            c.rows.push_back({QString("0x%1").arg(p.pid, 4, 16, QChar('0')), q(p.kind), q(p.codec), QString::number(p.packets),
                              QString::number(p.bitrateBps / 1000, 'f', 1), QString::number(p.ccErrors), QString::number(p.teiErrors)});
        m_sections << c;
    }
    {
        Section s; s.title = tr("Recent events");
        const QStringList lines = snap.eventsCsv.split('\n', Qt::SkipEmptyParts);
        if (lines.size() > 1) {
            s.head = splitCsvLine(lines[0]);
            // newest rows only (the rendered view shows at most 200 of these; Save writes everything)
            for (qsizetype i = std::max<qsizetype>(1, lines.size() - kViewEventRows); i < lines.size(); ++i)
                s.rows.push_back(splitCsvLine(lines[i]));
        } else s.note = tr("No events recorded.");
        m_sections << s;
    }

    // Plain view: keep the reader's scroll position across live refreshes.
    {
        const int v = m_plain->verticalScrollBar()->value(), h = m_plain->horizontalScrollBar()->value();
        m_plain->setPlainText(buildText(kViewEventRows));
        m_plain->verticalScrollBar()->setValue(v);
        m_plain->horizontalScrollBar()->setValue(h);
    }
    rebuildHtml();
    applyMode();
}
static QString hex(const QColor& c) { return c.name(); }

QString ReportView::buildHtml() const {
    const auto& t = Theme::tok();
    const QString ui = Theme::uiFamily(), mono = Theme::monoFamily();
    QString h;
    h += QString("<h1 style=\"font-size:16px\">%1</h1>").arg(tr("Strata Player report").toHtmlEscaped());
    for (const Section& s : m_sections) {
        if (s.title == tr("Report")) continue;  // folded into the subtitle below
        h += QString("<h2 style=\"font-size:13px\">%1</h2>").arg(s.title.toHtmlEscaped());
        if (!s.kv.isEmpty()) {
            h += "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"4\">";
            for (const auto& [k, v] : s.kv)
                h += QString("<tr><td class=\"k\" width=\"30%\">%1</td><td class=\"v\">%2</td></tr>")
                         .arg(k.toHtmlEscaped(), v.toHtmlEscaped());
            h += "</table>";
        }
        if (!s.head.isEmpty()) {
            h += "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"4\"><tr>";
            for (const QString& c : s.head) h += QString("<th align=\"left\">%1</th>").arg(c.toHtmlEscaped());
            h += "</tr>";
            const int maxRows = 200;
            for (int r = 0; r < s.rows.size() && r < maxRows; ++r) {
                h += "<tr>";
                for (int c = 0; c < s.rows[r].size(); ++c)
                    h += QString("<td class=\"%1\">%2</td>").arg(c == 0 ? "m" : "v", s.rows[r][c].toHtmlEscaped());
                h += "</tr>";
            }
            h += "</table>";
            if (s.rows.size() > maxRows) h += QString("<p class=\"n\">%1</p>").arg(tr("%1 more rows in the plain-text report.").arg(s.rows.size() - maxRows));
        }
        if (!s.note.isEmpty()) h += QString("<p class=\"n\">%1</p>").arg(s.note.toHtmlEscaped());
    }
    QString sub;
    if (!m_sections.isEmpty())
        for (const auto& [k, v] : m_sections[0].kv) sub += QString("%1 %2 &nbsp;·&nbsp; ").arg(k.toHtmlEscaped() + ":", v.toHtmlEscaped());
    sub.chop(sub.endsWith("&nbsp;·&nbsp; ") ? 14 : 0);
    h.insert(h.indexOf("</h1>") + 5, QString("<p class=\"n\">%1</p>").arg(sub));
    const QString css = QString(
        "body { color:%1; font-family:'%2'; }"
        "h1 { font-size:15px; font-weight:600; margin-top:4px; margin-bottom:0px; color:%1; }"
        "h2 { font-size:12px; font-weight:600; margin-top:18px; margin-bottom:4px; color:%1; }"
        "td.k { color:%3; border-bottom:1px solid %4; }"
        "td.v { color:%1; border-bottom:1px solid %4; }"
        "td.m { color:%1; font-family:'%5'; border-bottom:1px solid %4; }"
        "th { color:%3; font-weight:600; font-size:11px; border-bottom:1px solid %6; }"
        "p.n { color:%3; font-size:12px; margin-top:2px; }")
        .arg(hex(t.fg), ui, hex(t.fgMuted), hex(t.stroke), mono, hex(t.strokeStrong));
    return QString("<html><head><style>%1</style></head><body>%2</body></html>").arg(css, h);
}

void ReportView::rebuildHtml() {
    const int sb = m_browser->verticalScrollBar()->value();
    m_browser->document()->setDefaultFont(Theme::font(Theme::FontRole::Body));
    m_html = buildHtml();
    m_browser->setHtml(m_html);
    m_browser->verticalScrollBar()->setValue(sb);
}

QString ReportView::buildMarkdown() const {
    auto esc = [](QString s) { return s.replace('|', "\\|").replace('\n', ' '); };
    QString md;
    for (const Section& s : m_sections) {
        md += (s.title == tr("Report") ? "# Strata Player report\n\n" : QString("## %1\n\n").arg(s.title));
        if (!s.kv.isEmpty()) {
            md += "| Property | Value |\n|---|---|\n";
            for (const auto& [k, v] : s.kv) md += QString("| %1 | %2 |\n").arg(esc(k), esc(v));
            md += "\n";
        }
        if (!s.head.isEmpty()) {
            md += "| " + s.head.join(" | ") + " |\n|" + QString("---|").repeated(s.head.size()) + "\n";
            QVector<QStringList> all;   // the on-screen model keeps only the newest events; a saved report has all
            if (s.title == tr("Recent events")) {
                const QStringList lines = m_snap.eventsCsv.split('\n', Qt::SkipEmptyParts);
                for (qsizetype i = 1; i < lines.size(); ++i) all.push_back(splitCsvLine(lines[i]));
            }
            for (const auto& r : (all.isEmpty() ? s.rows : all)) {
                QStringList cells; for (const QString& c : r) cells << esc(c);
                md += "| " + cells.join(" | ") + " |\n";
            }
            md += "\n";
        }
        if (!s.note.isEmpty()) md += s.note + "\n\n";
    }
    return md;
}

void ReportView::copyText() { QApplication::clipboard()->setText(buildText(-1)); }

void ReportView::saveAs(const QString& ext) {
    const QString filter = ext == "txt" ? tr("Text (*.txt)") : ext == "json" ? tr("JSON (*.json)") : tr("Markdown (*.md)");
    QString f = QFileDialog::getSaveFileName(this, tr("Save report"), "strata-report." + ext, filter);
    if (f.isEmpty()) return;
    QFile file(f);
    const auto mode = ext == "json" ? QIODevice::WriteOnly : (QIODevice::WriteOnly | QIODevice::Text);
    if (!file.open(mode)) { QMessageBox::warning(this, tr("Save"), file.errorString()); return; }
    // Built here, not on every refresh: the full event CSV can be tens of thousands of rows.
    if (ext == "txt") file.write(buildText(-1).toUtf8());
    else if (ext == "json") file.write(QByteArray::fromStdString(buildJson().dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
    else file.write(buildMarkdown().toUtf8());
}
