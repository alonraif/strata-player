#include "InspectorPanel.h"
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

static QString secs(double s) {
    if (std::isnan(s)) return QStringLiteral("-");
    int64_t ms = int64_t(std::llround(s * 1000));
    return QString("%1:%2:%3.%4").arg(ms / 3600000, 2, 10, QChar('0')).arg(ms / 60000 % 60, 2, 10, QChar('0'))
        .arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
}
static QString bps(double b) {
    if (b <= 0) return QStringLiteral("-");
    if (b >= 1e6) return QString("%1 Mb/s").arg(b / 1e6, 0, 'f', 2);
    return QString("%1 kb/s").arg(b / 1e3, 0, 'f', 0);
}
static QString q(const std::string& s) { return QString::fromStdString(s); }

InspectorPanel::InspectorPanel(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);
    m_tree = new QTreeWidget;
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Property"), tr("Value")});
    m_tree->setAlternatingRowColors(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(true);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &InspectorPanel::contextMenu);
    lay->addWidget(m_tree, 1);

    auto* row = new QHBoxLayout;
    auto* bt = new QPushButton(tr("Copy as text"));
    auto* bj = new QPushButton(tr("Copy JSON"));
    row->addWidget(bt); row->addWidget(bj);
    lay->addLayout(row);
    connect(bt, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(m_hasInfo ? q(m_info.toText()) : allText());
    });
    connect(bj, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(q(m_info.toJson().dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
    });
    clear();
}

QTreeWidgetItem* InspectorPanel::section(const QString& title) {
    auto* it = new QTreeWidgetItem(m_tree, QStringList{title});
    QFont f = it->font(0); f.setBold(true);
    it->setFont(0, f);
    it->setFirstColumnSpanned(true);
    it->setBackground(0, palette().alternateBase());
    return it;
}

void InspectorPanel::kv(QTreeWidgetItem* parent, const QString& k, const QString& v) {
    if (v.isEmpty()) return;
    new QTreeWidgetItem(parent, QStringList{k, v});
}

void InspectorPanel::clear() {
    m_tree->clear();
    m_hasInfo = false;
    m_info = {};
    m_live = nullptr;
}

void InspectorPanel::setMediaInfo(const lp::MediaInfo& info) {
    m_info = info;
    m_hasInfo = true;
    m_tree->clear();
    const auto& c = info.container;

    auto* w = section(tr("Wrapper"));
    kv(w, tr("Source"), q(c.url));
    kv(w, tr("Format"), q(c.formatName) + (c.formatLongName.empty() ? "" : " (" + q(c.formatLongName) + ")"));
    kv(w, tr("Type"), c.isLive ? tr("Live") : tr("File"));
    if (!std::isnan(c.duration)) kv(w, tr("Duration"), secs(c.duration));
    if (!std::isnan(c.startTime)) kv(w, tr("Start time"), secs(c.startTime));
    if (c.bitRate > 0) kv(w, tr("Overall bitrate"), bps(double(c.bitRate)));
    if (c.sizeBytes >= 0) kv(w, tr("File size"), QString("%1 bytes").arg(c.sizeBytes));
    for (const auto& [k, v] : c.metadata) kv(w, q(k), q(v));
    for (const auto& p : c.programs) {
        auto* pi = new QTreeWidgetItem(w, QStringList{tr("Program %1").arg(p.id), QString()});
        kv(pi, tr("PMT PID"), p.pmtPid >= 0 ? QString("%1 (0x%2)").arg(p.pmtPid).arg(p.pmtPid, 0, 16) : QString());
        kv(pi, tr("PCR PID"), p.pcrPid >= 0 ? QString("%1 (0x%2)").arg(p.pcrPid).arg(p.pcrPid, 0, 16) : QString());
        for (const auto& [k, v] : p.metadata) kv(pi, q(k), q(v));
        QStringList idx; for (int i : p.streamIndices) idx << QString::number(i);
        kv(pi, tr("Streams"), idx.join(", "));
    }
    w->setExpanded(true);

    int nv = 0, na = 0, nd = 0;
    for (const auto& s : info.streams) {
        QString title;
        if (s.mediaType == "video") title = tr("Video #%1").arg(nv++);
        else if (s.mediaType == "audio") title = tr("Audio #%1").arg(na++);
        else title = tr("Data #%1 (%2)").arg(nd++).arg(q(s.mediaType));
        auto* it = section(title);
        kv(it, tr("Stream index"), QString::number(s.index));
        if (s.id >= 0) kv(it, tr("ID / PID"), QString("%1 (0x%2)").arg(s.id).arg(s.id, 0, 16));
        kv(it, tr("Codec"), q(s.codecName) + (s.codecLongName.empty() ? "" : " (" + q(s.codecLongName) + ")"));
        kv(it, tr("Profile"), q(s.profile));
        kv(it, tr("Level"), q(s.level));
        kv(it, tr("Codec tag"), q(s.codecTag));
        if (s.mediaType == "video") {
            if (s.width) kv(it, tr("Resolution"), QString("%1 x %2").arg(s.width).arg(s.height));
            kv(it, tr("SAR / DAR"), q(s.sar) + (s.dar.empty() ? "" : " / " + q(s.dar)));
            kv(it, tr("Frame rate"), q(s.frameRateText));
            kv(it, tr("Scan type"), q(s.fieldOrder));
            kv(it, tr("Pixel format"), q(s.pixFmt));
            kv(it, tr("Chroma"), q(s.chroma));
            if (s.bitDepth) kv(it, tr("Bit depth"), QString::number(s.bitDepth));
            kv(it, tr("Color range"), q(s.colorRange));
            kv(it, tr("Primaries"), q(s.colorPrimaries));
            kv(it, tr("Transfer"), q(s.colorTransfer));
            kv(it, tr("Matrix"), q(s.colorSpace));
            kv(it, tr("Chroma location"), q(s.chromaLocation));
            kv(it, tr("HDR"), q(s.hdrFormat));
            if (s.hasBFrames) kv(it, tr("B-frames"), QString::number(s.hasBFrames));
            if (s.refs) kv(it, tr("Ref frames"), QString::number(s.refs));
            kv(it, tr("Start timecode"), q(s.timecode));
            for (const auto& sd : s.sideData) kv(it, tr("Side data"), q(sd));
        } else if (s.mediaType == "audio") {
            if (s.sampleRate) kv(it, tr("Sample rate"), QString("%1 Hz").arg(s.sampleRate));
            if (s.channels) kv(it, tr("Channels"), QString("%1 (%2)").arg(s.channels).arg(q(s.channelLayout)));
            kv(it, tr("Sample format"), q(s.sampleFmt));
            if (s.bitsPerSample) kv(it, tr("Bits/sample"), QString::number(s.bitsPerSample));
        }
        if (s.bitRate > 0) kv(it, tr("Bitrate"), bps(double(s.bitRate)));
        kv(it, tr("Time base"), q(s.timeBase));
        if (!std::isnan(s.startTime)) kv(it, tr("Start"), secs(s.startTime));
        if (!std::isnan(s.duration)) kv(it, tr("Duration"), secs(s.duration));
        if (s.nbFrames > 0) kv(it, tr("Frames"), QString::number(s.nbFrames));
        kv(it, tr("Language"), q(s.language));
        if (!s.disposition.empty()) {
            QStringList d; for (const auto& x : s.disposition) d << q(x);
            kv(it, tr("Disposition"), d.join(", "));
        }
        for (const auto& [k, v] : s.metadata) kv(it, q(k), q(v));
        it->setExpanded(true);
    }

    m_live = section(tr("Live"));
    m_lPos = new QTreeWidgetItem(m_live, QStringList{tr("Position"), "-"});
    m_lBitrate = new QTreeWidgetItem(m_live, QStringList{tr("Input bitrate"), "-"});
    m_lFrames = new QTreeWidgetItem(m_live, QStringList{tr("Frames dec / pres / drop"), "-"});
    m_lSync = new QTreeWidgetItem(m_live, QStringList{tr("A/V sync"), "-"});
    m_lQueue = new QTreeWidgetItem(m_live, QStringList{tr("Queues (video / audio)"), "-"});
    m_lHw = new QTreeWidgetItem(m_live, QStringList{tr("Hardware decode"), "-"});
    m_live->setExpanded(true);
}

void InspectorPanel::setStats(const lp::PlayerStats& s) {
    if (!m_live) return;
    m_lPos->setText(1, secs(s.position));
    m_lBitrate->setText(1, bps(s.inputBitrateBps) + QString("   (%1 MB read)").arg(s.bytesRead / 1048576.0, 0, 'f', 1));
    m_lFrames->setText(1, QString("%1 / %2 / %3").arg(s.videoFramesDecoded).arg(s.videoFramesPresented).arg(s.videoFramesDropped));
    m_lSync->setText(1, QString("%1 ms").arg(s.avSyncMs, 0, 'f', 1));
    m_lQueue->setText(1, QString("%1 s / %2 s").arg(s.videoQueueSec, 0, 'f', 2).arg(s.audioBufferedSec, 0, 'f', 2));
    m_lHw->setText(1, s.hwaccel.empty() ? tr("none") : q(s.hwaccel));
}

QString InspectorPanel::allText() const {
    QStringList out;
    std::function<void(QTreeWidgetItem*, int)> rec = [&](QTreeWidgetItem* it, int depth) {
        QString line = QString(depth * 2, ' ') + it->text(0);
        if (!it->text(1).isEmpty()) line += ": " + it->text(1);
        out << line;
        for (int i = 0; i < it->childCount(); ++i) rec(it->child(i), depth + 1);
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) rec(m_tree->topLevelItem(i), 0);
    return out.join('\n');
}

void InspectorPanel::contextMenu(const QPoint& pos) {
    QMenu m(this);
    QTreeWidgetItem* it = m_tree->itemAt(pos);
    if (it && !it->text(1).isEmpty())
        m.addAction(tr("Copy value"), [it] { QApplication::clipboard()->setText(it->text(1)); });
    if (it)
        m.addAction(tr("Copy line"), [it] { QApplication::clipboard()->setText(it->text(0) + ": " + it->text(1)); });
    m.addAction(tr("Copy all"), [this] { QApplication::clipboard()->setText(allText()); });
    m.exec(m_tree->viewport()->mapToGlobal(pos));
}
