#include "InspectorPanel.h"
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include <algorithm>
#include <functional>
#include <QEvent>
#include "InspectorHumanize.h"
#include "theme/Format.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/Chip.h"
#include "widgets/EmptyState.h"
#include "widgets/IconButton.h"

static QString secs(double s) { return Format::timeMs(s); }
static QString bps(double b) { return Format::bitrate(b); }
static QString q(const std::string& s) { return QString::fromStdString(s); }

namespace {
constexpr int kRawRole = Qt::UserRole + 1;
constexpr int kSectionRole = Qt::UserRole + 2;

// Minimal wrapping flow layout (Qt's documented example, trimmed) for the summary chips.
}
class FlowLayout : public QLayout {
public:
    explicit FlowLayout(QWidget* parent, int hs = 6, int vs = 6) : QLayout(parent), m_h(hs), m_v(vs) { setContentsMargins(0, 0, 0, 0); }
    ~FlowLayout() override { qDeleteAll(m_items); }
    void addItem(QLayoutItem* i) override { m_items.append(i); }
    int count() const override { return m_items.size(); }
    QLayoutItem* itemAt(int i) const override { return m_items.value(i); }
    QLayoutItem* takeAt(int i) override { return (i >= 0 && i < m_items.size()) ? m_items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return doLayout(QRect(0, 0, w, 0), true); }
    void setGeometry(const QRect& r) override { QLayout::setGeometry(r); doLayout(r, false); }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override {
        QSize s;
        for (auto* i : m_items) s = s.expandedTo(i->minimumSize());
        const auto m = contentsMargins();
        return s + QSize(m.left() + m.right(), m.top() + m.bottom());
    }
private:
    int doLayout(const QRect& rect, bool testOnly) const {
        const auto m = contentsMargins();
        const QRect eff = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
        int x = eff.x(), y = eff.y(), lineH = 0;
        for (auto* i : m_items) {
            if (i->isEmpty()) continue;
            const QSize sz = i->sizeHint();
            if (x + sz.width() > eff.right() + 1 && lineH > 0) { x = eff.x(); y += lineH + m_v; lineH = 0; }
            if (!testOnly) i->setGeometry(QRect(QPoint(x, y), sz));
            x += sz.width() + m_h;
            lineH = qMax(lineH, sz.height());
        }
        return y + lineH - rect.y() + m.bottom();
    }
    QList<QLayoutItem*> m_items;
    int m_h, m_v;
};

namespace {
// Calls `fn` whenever the watched widget is resized (no moc needed).
class ResizeHook : public QObject {
public:
    ResizeHook(QObject* parent, std::function<void()> fn) : QObject(parent), m_fn(std::move(fn)) {}
    bool eventFilter(QObject*, QEvent* e) override {
        if (e->type() == QEvent::Resize) m_fn();
        return false;
    }
private:
    std::function<void()> m_fn;
};
} // namespace

InspectorPanel::InspectorPanel(QWidget* parent) : QWidget(parent) {
    setAccessibleName(tr("Inspector"));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(Theme::s2, Theme::s2, Theme::s2, Theme::s2);
    lay->setSpacing(Theme::s2);

    // filter + copy row
    auto* row = new QHBoxLayout;
    row->setSpacing(Theme::s1);
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Filter properties"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setAccessibleName(tr("Filter properties"));
    auto* sa = m_filter->addAction(Icons::get("search", Icons::Role::Muted), QLineEdit::LeadingPosition);
    Q_UNUSED(sa);
    row->addWidget(m_filter, 1);
    m_copyBtn = new IconButton("copy", tr("Copy"), this);
    m_copyBtn->setAccessibleName(tr("Copy inspector data"));
    m_copyBtn->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(m_copyBtn);
    menu->addAction(tr("Copy as text"), this, &InspectorPanel::copyAsText);
    menu->addAction(tr("Copy as JSON"), this, &InspectorPanel::copyAsJson);
    m_copyBtn->setMenu(menu);
    row->addWidget(m_copyBtn);
    lay->addLayout(row);

    m_stack = new QStackedWidget;
    lay->addWidget(m_stack, 1);

    m_empty = new EmptyState("scan", tr("No source"), tr("Open a file or stream to inspect it"));
    m_stack->addWidget(m_empty);

    auto* page = new QWidget;
    auto* pl = new QVBoxLayout(page);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(Theme::s2);

    m_card = new QFrame;
    m_card->setProperty("surface", "raised");
    m_card->setAccessibleName(tr("Media summary"));
    auto* cl = new QVBoxLayout(m_card);
    cl->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    cl->setSpacing(Theme::s2);
    m_headline = new QLabel;
    m_headline->setWordWrap(true);
    m_headline->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_headline->setFont(Theme::font(Theme::FontRole::Title));
    cl->addWidget(m_headline);
    m_chipHost = new QWidget;
    m_chips = new FlowLayout(m_chipHost);
    cl->addWidget(m_chipHost);
    pl->addWidget(m_card);

    m_tree = new QTreeWidget;
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setAlternatingRowColors(false);
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(10);
    m_tree->setUniformRowHeights(false);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setTextElideMode(Qt::ElideRight);
    m_tree->setWordWrap(false);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setAccessibleName(tr("Media properties"));
    // Value column has priority: the property column takes its content width but at most ~45% of the view.
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_tree->header()->setStretchLastSection(true);
    m_tree->viewport()->installEventFilter(new ResizeHook(m_tree->viewport(), [this] { fitColumns(); }));
    pl->addWidget(m_tree, 1);
    m_stack->addWidget(page);

    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &InspectorPanel::contextMenu);
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* it) {
        if (!m_filtering && !m_building && it->parent() == nullptr) m_expanded[it->data(0, kSectionRole).toString()] = true;
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* it) {
        if (!m_filtering && !m_building && it->parent() == nullptr) m_expanded[it->data(0, kSectionRole).toString()] = false;
    });
    connect(m_filter, &QLineEdit::textChanged, this, [this] { applyFilter(); });
    auto* sc = new QShortcut(QKeySequence::Copy, m_tree);
    sc->setContext(Qt::WidgetShortcut);
    connect(sc, &QShortcut::activated, this, &InspectorPanel::copySelection);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        m_headline->setFont(Theme::font(Theme::FontRole::Title));
        rebuildSummary();
        if (m_hasInfo) { const auto i = m_info; setMediaInfo(i); }
    });
    clear();
    setTabOrder(m_filter, m_copyBtn);
    setTabOrder(m_copyBtn, m_tree);
}

QTreeWidgetItem* InspectorPanel::section(const QString& title) {
    auto* it = new QTreeWidgetItem(m_tree, QStringList{title});
    it->setFont(0, Theme::font(Theme::FontRole::BodyStrong));
    it->setForeground(0, Theme::tok().fg);
    it->setFirstColumnSpanned(true);
    it->setSizeHint(0, QSize(QFontMetrics(it->font(0)).horizontalAdvance(title) + 40, 30));
    it->setData(0, kSectionRole, title);
    return it;
}

QTreeWidgetItem* InspectorPanel::kv(QTreeWidgetItem* parent, const QString& k, const QString& display, const QString& raw,
                                    const QString& tip) {
    if (display.isEmpty()) return nullptr;
    auto* it = new QTreeWidgetItem(parent, QStringList{k, display});
    const auto& t = Theme::tok();
    it->setForeground(0, t.fgMuted);
    it->setForeground(1, t.fg);
    it->setFont(0, Theme::font(Theme::FontRole::Body));
    it->setFont(1, Theme::font(Theme::FontRole::Body));
    it->setSizeHint(0, QSize(QFontMetrics(it->font(0)).horizontalAdvance(k) + 12, Theme::rowHeight));
    const QString r = raw.isEmpty() ? display : raw;
    it->setData(1, kRawRole, r);
    QString tt = tip;
    if (r != display) tt += (tt.isEmpty() ? QString() : QStringLiteral("\n")) + tr("Raw value: %1").arg(r);
    if (tt.isEmpty() && display.size() > 40) tt = display;
    if (!tt.isEmpty()) { it->setToolTip(1, tt); it->setToolTip(0, tt); }
    return it;
}

void InspectorPanel::clear() {
    m_tree->clear();
    m_hasInfo = false;
    m_info = {};
    m_live = nullptr;
    rebuildSummary();
    m_stack->setCurrentWidget(m_empty);
    m_copyBtn->setEnabled(false);
    m_filter->setEnabled(false);
}

void InspectorPanel::rebuildSummary() {
    while (auto* i = m_chips->takeAt(0)) { delete i->widget(); delete i; }
    const auto sum = Humanize::summarize(m_info);
    m_headline->setText(sum.headline);
    m_headline->setVisible(!sum.headline.isEmpty());
    for (const auto& c : sum.chips) {
        Chip::Kind k = Chip::Kind::Neutral;
        switch (c.kind) {
            case Humanize::ChipSpec::Accent: k = Chip::Kind::Accent; break;
            case Humanize::ChipSpec::Info: k = Chip::Kind::Info; break;
            case Humanize::ChipSpec::Warn: k = Chip::Kind::Warn; break;
            case Humanize::ChipSpec::Live: k = Chip::Kind::Live; break;
            default: break;
        }
        auto* chip = new Chip(c.text, k, m_chipHost);
        chip->setToolTip(c.tip);
        chip->setAccessibleName(c.text);
        m_chips->addWidget(chip);
    }
    m_card->setVisible(!sum.empty());
    m_chipHost->updateGeometry();
}

void InspectorPanel::setMediaInfo(const lp::MediaInfo& info) {
    // keep scroll position across rebuilds (stream change re-delivers info)
    const int scroll = m_tree->verticalScrollBar()->value();
    m_building = true;
    m_info = info;
    m_hasInfo = true;
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    const auto& c = info.container;
    using namespace Humanize;

    auto* w = section(tr("Wrapper"));
    kv(w, tr("Source"), sourceName(c.url), sourceFull(c.url), sourceFull(c.url));
    kv(w, tr("Format"), q(c.formatName).toUpper() == q(c.formatName) ? q(c.formatName) : containerBadge(c.formatName),
       q(c.formatName) + (c.formatLongName.empty() ? "" : " (" + q(c.formatLongName) + ")"), q(c.formatLongName));
    kv(w, tr("Type"), c.isLive ? tr("Live") : tr("File"));
    if (!std::isnan(c.duration)) kv(w, tr("Duration"), secs(c.duration), QString::number(c.duration, 'f', 6) + " s");
    if (!std::isnan(c.startTime)) kv(w, tr("Start time"), secs(c.startTime), QString::number(c.startTime, 'f', 6) + " s");
    if (c.bitRate > 0) kv(w, tr("Overall bitrate"), bps(double(c.bitRate)), QString::number(c.bitRate) + " b/s");
    if (c.sizeBytes >= 0)
        kv(w, tr("File size"), Format::bytes(c.sizeBytes), QString("%1 bytes").arg(c.sizeBytes),
           tr("%1 bytes").arg(QLocale().toString(qlonglong(c.sizeBytes))));
    for (const auto& [k, v] : c.metadata) kv(w, q(k), q(v));
    for (const auto& p : c.programs) {
        auto* pi = new QTreeWidgetItem(w, QStringList{tr("Program %1").arg(p.id), QString()});
        pi->setForeground(0, Theme::tok().fgMuted);
        pi->setSizeHint(0, QSize(QFontMetrics(pi->font(0)).horizontalAdvance(pi->text(0)) + 24, Theme::rowHeight));
        auto pid = [](int v) { return QString("%1 (0x%2)").arg(v).arg(v, 0, 16); };
        if (p.pmtPid >= 0) kv(pi, tr("PMT PID"), pid(p.pmtPid));
        if (p.pcrPid >= 0) kv(pi, tr("PCR PID"), pid(p.pcrPid));
        for (const auto& [k, v] : p.metadata) kv(pi, q(k), q(v));
        QStringList idx; for (int i : p.streamIndices) idx << QString::number(i);
        kv(pi, tr("Streams"), idx.join(", "));
        pi->setExpanded(true);
    }

    int nv = 0, na = 0, nd = 0;
    for (const auto& s : info.streams) {
        QString title;
        if (s.mediaType == "video") title = tr("Video #%1").arg(nv++);
        else if (s.mediaType == "audio") title = tr("Audio #%1").arg(na++);
        else title = tr("Data #%1 (%2)").arg(nd++).arg(q(s.mediaType));
        auto* it = section(title);
        kv(it, tr("Stream index"), QString::number(s.index));
        if (s.id >= 0) kv(it, tr("ID / PID"), QString("%1 (0x%2)").arg(s.id).arg(s.id, 0, 16));
        kv(it, tr("Codec"), codecShort(s.codecName, s.codecLongName),
           q(s.codecName) + (s.codecLongName.empty() ? "" : " (" + q(s.codecLongName) + ")"), q(s.codecLongName));
        kv(it, tr("Profile"), q(s.profile));
        kv(it, tr("Level"), q(s.level));
        kv(it, tr("Codec tag"), codecTag(s.codecTag), q(s.codecTag));
        if (s.mediaType == "video") {
            if (s.width) kv(it, tr("Resolution"), QString("%1 × %2").arg(s.width).arg(s.height), QString("%1 x %2").arg(s.width).arg(s.height));
            kv(it, tr("SAR / DAR"), q(s.sar) + (s.dar.empty() ? "" : " / " + q(s.dar)));
            kv(it, tr("Frame rate"), frameRate(s.frameRateText, s.avgFrameRate), q(s.frameRateText));
            kv(it, tr("Scan type"), scanType(s.fieldOrder), q(s.fieldOrder), describe(s.fieldOrder));
            kv(it, tr("Pixel format"), q(s.pixFmt));
            kv(it, tr("Chroma"), q(s.chroma));
            if (s.bitDepth) kv(it, tr("Bit depth"), tr("%1-bit").arg(s.bitDepth), QString::number(s.bitDepth));
            kv(it, tr("Color range"), colorRange(s.colorRange), q(s.colorRange), describe(s.colorRange));
            kv(it, tr("Primaries"), primaries(s.colorPrimaries), q(s.colorPrimaries), describe(s.colorPrimaries));
            kv(it, tr("Transfer"), transfer(s.colorTransfer), q(s.colorTransfer), describe(s.colorTransfer));
            kv(it, tr("Matrix"), matrix(s.colorSpace), q(s.colorSpace), describe(s.colorSpace));
            kv(it, tr("Chroma location"), chromaLocation(s.chromaLocation), q(s.chromaLocation), describe(s.chromaLocation));
            kv(it, tr("HDR"), q(s.hdrFormat));
            if (s.hasBFrames) kv(it, tr("B-frames"), QString::number(s.hasBFrames));
            if (s.refs) kv(it, tr("Ref frames"), QString::number(s.refs));
            kv(it, tr("Start timecode"), q(s.timecode));
            for (const auto& sd : s.sideData) kv(it, tr("Side data"), q(sd));
        } else if (s.mediaType == "audio") {
            if (s.sampleRate) kv(it, tr("Sample rate"), sampleRate(s.sampleRate), QString("%1 Hz").arg(s.sampleRate));
            if (s.channels)
                kv(it, tr("Channels"), QString("%1 · %2").arg(s.channels).arg(channelLayout(s.channelLayout, s.channels)),
                   QString("%1 (%2)").arg(s.channels).arg(q(s.channelLayout)));
            kv(it, tr("Sample format"), q(s.sampleFmt));
            if (s.bitsPerSample) kv(it, tr("Bits/sample"), QString::number(s.bitsPerSample));
        }
        if (s.bitRate > 0) kv(it, tr("Bitrate"), bps(double(s.bitRate)), QString::number(s.bitRate) + " b/s");
        kv(it, tr("Time base"), q(s.timeBase));
        if (!std::isnan(s.startTime)) kv(it, tr("Start"), secs(s.startTime), QString::number(s.startTime, 'f', 6) + " s");
        if (!std::isnan(s.duration)) kv(it, tr("Duration"), secs(s.duration), QString::number(s.duration, 'f', 6) + " s");
        if (s.nbFrames > 0) kv(it, tr("Frames"), QString::number(s.nbFrames));
        kv(it, tr("Language"), q(s.language));
        if (!s.disposition.empty()) {
            QStringList d; for (const auto& x : s.disposition) d << q(x);
            kv(it, tr("Disposition"), d.join(", "));
        }
        for (const auto& [k, v] : s.metadata) kv(it, q(k), q(v));
    }

    m_live = section(tr("Live"));
    m_lPos = kv(m_live, tr("Position"), "-");
    m_lBitrate = kv(m_live, tr("Input bitrate"), "-");
    m_lFrames = kv(m_live, tr("Frames dec / pres / drop"), "-");
    m_lSync = kv(m_live, tr("A/V sync"), "-");
    m_lQueue = kv(m_live, tr("Queues (video / audio)"), "-");
    m_lHw = kv(m_live, tr("Hardware decode"), "-");

    // restore expand state (default open)
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        auto* top = m_tree->topLevelItem(i);
        const QString key = top->data(0, kSectionRole).toString();
        top->setExpanded(m_expanded.value(key, true));
    }
    m_building = false;
    m_tree->setUpdatesEnabled(true);
    m_stack->setCurrentIndex(1);
    m_copyBtn->setEnabled(true);
    m_filter->setEnabled(true);
    rebuildSummary();
    if (!m_filter->text().isEmpty()) applyFilter();
    m_tree->verticalScrollBar()->setValue(scroll);
    fitColumns();
}

void InspectorPanel::fitColumns() {
    const int avail = m_tree->viewport()->width();
    if (avail <= 0) return;
    int want = 0;   // widest property name (section rows span both columns and are ignored)
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        const auto* top = m_tree->topLevelItem(i);
        for (int c = 0; c < top->childCount(); ++c) {
            const auto* it = top->child(c);
            want = std::max(want, QFontMetrics(it->font(0)).horizontalAdvance(it->text(0)));
        }
    }
    want += 2 * m_tree->indentation() + Theme::s3;
    m_tree->header()->resizeSection(0, std::clamp(want, 80, std::max(80, avail * 45 / 100)));
}

void InspectorPanel::setStats(const lp::PlayerStats& s) {
    if (!m_live || !m_lPos) return;
    auto set = [](QTreeWidgetItem* it, const QString& v) { if (it->text(1) != v) { it->setText(1, v); it->setData(1, kRawRole, v); } };
    set(m_lPos, secs(s.position));
    set(m_lBitrate, bps(s.inputBitrateBps) + QString("   (%1 read)").arg(Format::bytes(qint64(s.bytesRead))));
    set(m_lFrames, QString("%1 / %2 / %3").arg(s.videoFramesDecoded).arg(s.videoFramesPresented).arg(s.videoFramesDropped));
    set(m_lSync, QString("%1 ms").arg(s.avSyncMs, 0, 'f', 1));
    set(m_lQueue, QString("%1 s / %2 s").arg(s.videoQueueSec, 0, 'f', 2).arg(s.audioBufferedSec, 0, 'f', 2));
    set(m_lHw, s.hwaccel.empty() ? tr("none") : q(s.hwaccel));
}

void InspectorPanel::applyFilter() {
    const QString f = m_filter->text().trimmed();
    const bool filtering = !f.isEmpty();
    m_filtering = filtering;
    std::function<bool(QTreeWidgetItem*)> rec = [&](QTreeWidgetItem* it) -> bool {
        bool anyChild = false;
        for (int i = 0; i < it->childCount(); ++i) anyChild |= rec(it->child(i));
        bool self = !filtering || it->text(0).contains(f, Qt::CaseInsensitive) || it->text(1).contains(f, Qt::CaseInsensitive) ||
                    it->data(1, kRawRole).toString().contains(f, Qt::CaseInsensitive);
        bool vis = !filtering || self || anyChild;
        // a matching section/program row keeps all of its children visible
        if (filtering && self && it->childCount() > 0 && !anyChild)
            for (int i = 0; i < it->childCount(); ++i) it->child(i)->setHidden(false);
        it->setHidden(!vis);
        if (filtering && vis && it->childCount() > 0) it->setExpanded(true);
        return vis;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) rec(m_tree->topLevelItem(i));
    if (!filtering) {
        m_building = true;
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            auto* top = m_tree->topLevelItem(i);
            top->setExpanded(m_expanded.value(top->data(0, kSectionRole).toString(), true));
        }
        m_building = false;
    }
}

QString InspectorPanel::rawText(QTreeWidgetItem* it) const {
    const QVariant r = it->data(1, kRawRole);
    return r.isValid() ? r.toString() : it->text(1);
}

QString InspectorPanel::allText() const {
    QStringList out;
    std::function<void(QTreeWidgetItem*, int)> rec = [&](QTreeWidgetItem* it, int depth) {
        QString line = QString(depth * 2, ' ') + it->text(0);
        const QString v = rawText(it);
        if (!v.isEmpty()) line += ": " + v;
        out << line;
        for (int i = 0; i < it->childCount(); ++i) rec(it->child(i), depth + 1);
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) rec(m_tree->topLevelItem(i), 0);
    return out.join('\n');
}

void InspectorPanel::copyAsText() {
    if (!m_hasInfo) return;
    QApplication::clipboard()->setText(q(m_info.toText()));
}

void InspectorPanel::copyAsJson() {
    if (!m_hasInfo) return;
    QApplication::clipboard()->setText(q(m_info.toJson().dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
}

void InspectorPanel::copySelection() {
    const auto sel = m_tree->selectedItems();
    if (sel.isEmpty()) return;
    QStringList lines;
    for (auto* it : sel) lines << (rawText(it).isEmpty() ? it->text(0) : it->text(0) + ": " + rawText(it));
    QApplication::clipboard()->setText(lines.join('\n'));
}

void InspectorPanel::contextMenu(const QPoint& pos) {
    QMenu m(this);
    QTreeWidgetItem* it = m_tree->itemAt(pos);
    if (it && !rawText(it).isEmpty())
        m.addAction(tr("Copy value"), [this, it] { QApplication::clipboard()->setText(rawText(it)); });
    if (it)
        m.addAction(tr("Copy line"), [this, it] { QApplication::clipboard()->setText(it->text(0) + ": " + rawText(it)); });
    m.addAction(tr("Copy all"), [this] { QApplication::clipboard()->setText(allText()); });
    m.exec(m_tree->viewport()->mapToGlobal(pos));
}
