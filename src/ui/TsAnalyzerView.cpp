#include "TsAnalyzerView.h"
#include <algorithm>
#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cmath>
#include "PanelViews.h"
#include "panel_common.h"
#include "widgets/Chip.h"
#include "widgets/EmptyState.h"
#include "widgets/IconButton.h"
#include "widgets/StatusDot.h"

namespace {

using Status = Theme::Status;
constexpr int kRowH = Theme::rowHeight;

// ---- TR 101 290 check table ----------------------------------------------------------------------------
struct Check {
    const char* key;     // analyzer event key (event.data["check"])
    const char* raw;     // raw field name shown in the tooltip
    const char* human;   // user-facing name (translated)
    uint64_t lp::Tr101290Counters::*field;
    int prio;
    const char* ref;     // TR 101 290 clause
    const char* expl;    // one-line explanation (translated)
};
const Check kChecks[] = {
    {"ts_sync_loss", "TS_sync_loss", QT_TRANSLATE_NOOP("TsAnalyzerView", "TS sync loss"), &lp::Tr101290Counters::tsSyncLoss, 1, "1.1",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "Receiver lost packet synchronisation (consecutive corrupted sync bytes).")},
    {"sync_byte_error", "Sync_byte_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "Sync byte"), &lp::Tr101290Counters::syncByteError, 1, "1.2",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "A packet did not start with the 0x47 sync byte.")},
    {"pat_error", "PAT_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PAT"), &lp::Tr101290Counters::patError, 1, "1.3",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "PAT repeated less often than every 0.5 s, scrambled, or wrong table id.")},
    {"continuity_count_error", "Continuity_count_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "Continuity count"), &lp::Tr101290Counters::continuityCountError, 1, "1.4",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "Packets lost, duplicated or out of order on a PID (continuity counter jump).")},
    {"pmt_error", "PMT_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PMT"), &lp::Tr101290Counters::pmtError, 1, "1.5",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "PMT not repeated at least every 0.5 s, or scrambled.")},
    {"pid_error", "PID_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "Referred PID"), &lp::Tr101290Counters::pidError, 1, "1.6",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "A PID referenced by the PMT did not occur within the allowed time.")},
    {"transport_error", "Transport_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "Transport error"), &lp::Tr101290Counters::transportError, 2, "2.1",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "Transport error indicator (TEI) set: uncorrectable errors upstream.")},
    {"crc_error", "CRC_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "CRC"), &lp::Tr101290Counters::crcError, 2, "2.2",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "CRC-32 mismatch in a PSI/SI table section.")},
    {"pcr_repetition_error", "PCR_repetition_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PCR repetition"), &lp::Tr101290Counters::pcrRepetitionError, 2, "2.3a",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "More than 40 ms between consecutive PCRs.")},
    {"pcr_discontinuity_indicator_error", "PCR_discontinuity_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PCR discontinuity"), &lp::Tr101290Counters::pcrDiscontinuityError, 2, "2.3b",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "PCR jumped by more than 100 ms without a discontinuity indicator.")},
    {"pcr_accuracy_error", "PCR_accuracy_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PCR accuracy"), &lp::Tr101290Counters::pcrAccuracyError, 2, "2.4",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "PCR jitter beyond +-500 ns.")},
    {"pts_error", "PTS_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "PTS repetition"), &lp::Tr101290Counters::ptsError, 2, "2.5",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "More than 700 ms between PTS values on a PES PID.")},
    {"cat_error", "CAT_error", QT_TRANSLATE_NOOP("TsAnalyzerView", "CAT"), &lp::Tr101290Counters::catError, 2, "2.6",
     QT_TRANSLATE_NOOP("TsAnalyzerView", "CAT missing while scrambled packets exist, or wrong table id.")},
};
constexpr int kNumChecks = sizeof(kChecks) / sizeof(kChecks[0]);
constexpr qint64 kActiveMs = 5000;   // an increase within this window shows the check as an active error

QString tx(const char* s) { return QCoreApplication::translate("TsAnalyzerView", s); }

QString relTime(qint64 ms) {
    const qint64 s = ms / 1000;
    if (s < 1) return tx("just now");
    if (s < 60) return tx("%1 s ago").arg(s);
    if (s < 3600) return tx("%1 min ago").arg(s / 60);
    return tx("%1 h ago").arg(s / 3600);
}

QFont tabularFont(Theme::FontRole role, double delta = 0) {
    QFont f = Theme::font(role, delta);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    f.setFeature("tnum", 1);
#endif
    return f;
}

bool findHex(const nlohmann::json& j, QByteArray& out, int depth = 0) {
    if (depth > 8) return false;
    if (j.is_object()) {
        for (auto& kv : j.items()) {
            const QString k = QString::fromStdString(kv.key()).toLower();
            if (kv.value().is_string() && (k == "raw_hex" || k == "hex" || k == "raw" || k == "section_hex" || k.endsWith("_hex"))) {
                QString s = QString::fromStdString(kv.value().get<std::string>());
                s.remove(QRegularExpression("[^0-9A-Fa-f]"));
                if (s.size() >= 2) { out = QByteArray::fromHex(s.toLatin1()); return true; }
            }
        }
        for (auto& kv : j.items()) if (findHex(kv.value(), out, depth + 1)) return true;
    } else if (j.is_array()) {
        for (auto& v : j) if (findHex(v, out, depth + 1)) return true;
    }
    return false;
}

QString pidHex(int pid) { return pid < 0 ? QStringLiteral("-") : QString("0x%1").arg(pid, 4, 16, QChar('0')).toUpper().replace("0X", "0x"); }

// ---- PID table model (rows updated in place) -----------------------------------------------------------
class PidModel : public QAbstractTableModel {
public:
    enum Col { Pid, Kind, Codec, Prog, Packets, Rate, Share, CcErr, Tei, Scr, Pcr, NCols };
    enum { SortRole = Qt::UserRole, ShareRole = Qt::UserRole + 1, ClassRole = Qt::UserRole + 2, BadRole = Qt::UserRole + 3 };
    std::vector<lp::PidStats> rows;
    double total = 0;

    int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : NCols; }
    QVariant headerData(int s, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal) return {};
        if (role == Qt::DisplayRole) {
            switch (s) {
            case Pid: return tr("PID"); case Kind: return tr("Kind"); case Codec: return tr("Codec");
            case Prog: return tr("Prog"); case Packets: return tr("Packets"); case Rate: return tr("Mb/s");
            case Share: return tr("Share"); case CcErr: return tr("CC err"); case Tei: return tr("TEI");
            case Scr: return tr("Scr"); case Pcr: return tr("PCR");
            }
        } else if (role == Qt::TextAlignmentRole) {
            if (s >= Prog && s != Share && s != Pcr) return int(Qt::AlignRight | Qt::AlignVCenter);
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        } else if (role == Qt::ToolTipRole) {
            switch (s) {
            case CcErr: return tr("Continuity counter errors on this PID");
            case Tei: return tr("Packets with the transport error indicator set");
            case Scr: return tr("PID carries scrambled (encrypted) packets");
            case Share: return tr("Share of the total stream bitrate");
            case Rate: return tr("Bitrate over the last second");
            }
        }
        return {};
    }
    static int classOf(const lp::PidStats& p) {
        if (p.kind == "null") return 3;
        if (p.kind == "video") return 0;
        if (p.kind == "audio") return 1;
        return 2;
    }
    double share(const lp::PidStats& p) const { return total > 0 ? std::clamp(p.bitrateBps / total, 0.0, 1.0) : 0.0; }
    QVariant data(const QModelIndex& idx, int role) const override {
        if (!idx.isValid() || idx.row() >= int(rows.size())) return {};
        const auto& p = rows[size_t(idx.row())];
        const int c = idx.column();
        switch (role) {
        case Qt::DisplayRole:
            switch (c) {
            case Pid: return QString("%1  %2").arg(pidHex(p.pid), QString::number(p.pid));
            case Kind: return QString::fromStdString(p.kind);
            case Codec: return QString::fromStdString(p.codec);
            case Prog: return p.program < 0 ? QStringLiteral("-") : QString::number(p.program);
            case Packets: return QString::number(p.packets);
            case Rate: return panel::fmtMbps(p.bitrateBps, 3);
            case Share: return QString("%1%").arg(share(p) * 100.0, 0, 'f', 1);
            case CcErr: return QString::number(p.ccErrors);
            case Tei: return QString::number(p.teiErrors);
            case Scr: return p.scrambled ? tr("yes") : QString();
            case Pcr: return p.hasPcr ? QStringLiteral("PCR") : QString();
            }
            break;
        case SortRole:
            switch (c) {
            case Pid: return int(p.pid);
            case Kind: return QString::fromStdString(p.kind);
            case Codec: return QString::fromStdString(p.codec);
            case Prog: return p.program;
            case Packets: return qulonglong(p.packets);
            case Rate: case Share: return p.bitrateBps;
            case CcErr: return qulonglong(p.ccErrors);
            case Tei: return qulonglong(p.teiErrors);
            case Scr: return p.scrambled ? 1 : 0;
            case Pcr: return p.hasPcr ? 1 : 0;
            }
            break;
        case ShareRole: return share(p);
        case ClassRole: return classOf(p);
        case BadRole:
            return c == CcErr ? p.ccErrors > 0 : c == Tei ? p.teiErrors > 0 : c == Scr ? p.scrambled : false;
        case Qt::TextAlignmentRole:
            if (c >= Prog && c != Share && c != Pcr) return int(Qt::AlignRight | Qt::AlignVCenter);
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        case Qt::FontRole:
            if (c == Pid || c >= Prog) return Theme::cachedFont(Theme::FontRole::MonoNum);
            break;
        case Qt::ForegroundRole:
            if (p.kind == "null") return Theme::tok().fgDim;
            break;
        case Qt::ToolTipRole:
            if (c == Pid) return tr("PID %1 (%2)").arg(pidHex(p.pid)).arg(p.pid);
            break;
        }
        return {};
    }
    void update(const lp::TsSnapshot& s) {
        bool same = rows.size() == s.pids.size();
        for (size_t i = 0; same && i < rows.size(); ++i) same = rows[i].pid == s.pids[i].pid;
        total = s.totalBitrateBps;
        if (same) {
            rows = s.pids;
            if (!rows.empty()) emit dataChanged(index(0, 0), index(int(rows.size()) - 1, NCols - 1));
        } else {
            beginResetModel();
            rows = s.pids;
            endResetModel();
        }
    }
    void clearAll() { beginResetModel(); rows.clear(); total = 0; endResetModel(); }
    static QString tr(const char* s) { return QCoreApplication::translate("TsAnalyzerView", s); }
};

class PidDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        const int c = idx.column();
        const bool custom = c == PidModel::Kind || c == PidModel::Share ||
                            ((c == PidModel::CcErr || c == PidModel::Tei || c == PidModel::Scr) && idx.data(PidModel::BadRole).toBool());
        if (!custom) { QStyledItemDelegate::paint(p, opt, idx); return; }
        QStyleOptionViewItem o = opt;
        initStyleOption(&o, idx);
        const QString text = o.text;
        o.text.clear();
        QStyle* st = o.widget ? o.widget->style() : QApplication::style();
        st->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);
        const auto& t = Theme::tok();
        const QRect r = opt.rect;
        p->save();
        if (c == PidModel::Kind) {
            const int cls = idx.data(PidModel::ClassRole).toInt();
            const QColor col = cls == 0 ? t.seriesVideo : cls == 1 ? t.seriesAudio : cls == 3 ? t.fgDim : t.seriesOther;
            QFont f = Theme::font(Theme::FontRole::Caption);
            f.setWeight(QFont::DemiBold);
            const QSizeF sz = PanelViews::tagSize(text, f);
            PanelViews::paintTag(p, QPointF(r.left() + 6, r.top() + (r.height() - sz.height()) / 2), text, col, f, t.bg2,
                                 r.width() - 10);
        } else if (c == PidModel::Share) {
            const double sh = idx.data(PidModel::ShareRole).toDouble();
            const int cls = idx.data(PidModel::ClassRole).toInt();
            const QColor col = cls == 0 ? t.seriesVideo : cls == 1 ? t.seriesAudio : cls == 3 ? t.fgDim : t.seriesOther;
            p->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
            const int tw = p->fontMetrics().horizontalAdvance(QStringLiteral("100.0%")) + 4;
            const QRectF track(r.left() + 8, r.center().y() - 2.5, std::max(8, r.width() - tw - 20), 5);
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(t.bg4);
            p->drawRoundedRect(track, 2.5, 2.5);
            if (sh > 0) {
                p->setBrush(col);
                p->drawRoundedRect(QRectF(track.left(), track.top(), std::max(3.0, track.width() * sh), track.height()), 2.5, 2.5);
            }
            p->setPen(t.fgMuted);
            p->drawText(QRect(r.right() - tw - 6, r.top(), tw, r.height()), Qt::AlignRight | Qt::AlignVCenter, text);
        } else {
            const bool warn = c == PidModel::Scr;
            const QColor col = warn ? t.warn : t.err;
            QColor tint = col;
            tint.setAlpha(warn ? 46 : 58);
            p->fillRect(r.adjusted(0, 1, 0, -1), tint);
            p->setFont(Theme::font(Theme::FontRole::MonoNum));
            const QString glyph = Theme::statusGlyph(warn ? Status::Warn : Status::Err);
            const QRect tr2 = r.adjusted(6, 0, -8, 0);
            p->setPen(col);
            p->drawText(tr2, Qt::AlignLeft | Qt::AlignVCenter, glyph);
            p->setPen(t.fg);
            p->drawText(tr2, Qt::AlignRight | Qt::AlignVCenter, text);
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        QSize s = QStyledItemDelegate::sizeHint(o, i);
        s.setHeight(kRowH);
        if (i.column() == PidModel::Share) s.setWidth(std::max(s.width(), 110));
        return s;
    }
};

// ---- program table model -------------------------------------------------------------------------------
class ProgModel : public QAbstractTableModel {
public:
    std::vector<lp::ProgramSummary> rows;
    int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : 6; }
    QVariant headerData(int s, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal) return {};
        if (role == Qt::DisplayRole) {
            switch (s) {
            case 0: return PidModel::tr("Prog"); case 1: return PidModel::tr("Service"); case 2: return PidModel::tr("Provider");
            case 3: return PidModel::tr("PMT"); case 4: return PidModel::tr("PCR"); case 5: return PidModel::tr("PIDs");
            }
        } else if (role == Qt::TextAlignmentRole) return int((s == 5 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        return {};
    }
    QVariant data(const QModelIndex& idx, int role) const override {
        if (!idx.isValid() || idx.row() >= int(rows.size())) return {};
        const auto& p = rows[size_t(idx.row())];
        const int c = idx.column();
        if (role == Qt::DisplayRole) {
            auto pidTxt = [](int pid) { return pid < 0 ? QStringLiteral("-") : QString("%1  %2").arg(pidHex(pid), QString::number(pid)); };
            switch (c) {
            case 0: return QString::number(p.number);
            case 1: return QString::fromStdString(p.serviceName);
            case 2: return QString::fromStdString(p.provider);
            case 3: return pidTxt(p.pmtPid);
            case 4: return pidTxt(p.pcrPid);
            case 5: return QString::number(p.pids.size());
            }
        } else if (role == Qt::TextAlignmentRole) return int((c == 5 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        else if (role == Qt::FontRole && (c == 0 || c >= 3)) return Theme::cachedFont(Theme::FontRole::MonoNum);
        return {};
    }
    void update(const std::vector<lp::ProgramSummary>& v) {
        bool same = rows.size() == v.size();
        if (same) {
            rows = v;
            if (!rows.empty()) emit dataChanged(index(0, 0), index(int(rows.size()) - 1, 5));
        } else {
            beginResetModel(); rows = v; endResetModel();
        }
    }
};

void styleTable(QTableView* t, bool sortable) {
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::ExtendedSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setShowGrid(false);
    t->setAlternatingRowColors(false);
    t->setWordWrap(false);
    t->setFrameShape(QFrame::NoFrame);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(kRowH);
    t->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    t->horizontalHeader()->setStretchLastSection(false);
    t->horizontalHeader()->setHighlightSections(false);
    t->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    t->horizontalHeader()->setMinimumSectionSize(36);
    t->horizontalHeader()->setSectionsClickable(sortable);
    t->horizontalHeader()->setSortIndicatorShown(sortable);
    t->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    t->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    t->setContextMenuPolicy(Qt::CustomContextMenu);
}

// ---- one TR 101 290 row --------------------------------------------------------------------------------
class CheckRow : public QFrame {
public:
    std::function<void()> onActivate;
    QLabel *glyph, *name, *count, *seen;
    CheckRow(const QString& human, const QString& tip, QWidget* parent = nullptr) : QFrame(parent) {
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(kRowH + 2);
        setToolTip(tip);
        setAttribute(Qt::WA_Hover);
        setAccessibleName(human);
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(6, 0, 8, 0);
        h->setSpacing(6);
        glyph = new QLabel;
        glyph->setFixedWidth(14);
        glyph->setAlignment(Qt::AlignCenter);
        name = new QLabel(human);
        count = new QLabel("-");
        count->setFont(Theme::font(Theme::FontRole::MonoNum));
        count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        count->setMinimumWidth(36);
        seen = new QLabel(QStringLiteral("—"));
        seen->setProperty("role", "dim");
        seen->setFont(Theme::font(Theme::FontRole::Caption));
        seen->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        seen->setMinimumWidth(58);
        for (QWidget* w : {static_cast<QWidget*>(glyph), static_cast<QWidget*>(name), static_cast<QWidget*>(count), static_cast<QWidget*>(seen)})
            w->setAttribute(Qt::WA_TransparentForMouseEvents);
        h->addWidget(glyph);
        h->addWidget(name, 1);
        h->addWidget(count);
        h->addWidget(seen);
    }
    void setState(Status s, uint64_t n, bool known, const QString& seenText) {
        glyph->setText(known ? Theme::statusGlyph(s) : QStringLiteral("·"));
        const char* tone = !known ? "muted" : s == Status::Err ? "err" : s == Status::Warn ? "warn" : s == Status::Ok ? "ok" : "";
        panel::setTone(glyph, tone);
        count->setText(known ? QString::number(n) : QStringLiteral("-"));
        panel::setTone(count, !known || n == 0 ? "muted" : s == Status::Err ? "err" : "warn");
        seen->setText(seenText);
        QFont f = name->font();
        f.setWeight(s == Status::Err ? QFont::DemiBold : QFont::Normal);
        name->setFont(f);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::tok().bg3);
            p.drawRoundedRect(rect().adjusted(0, 0, 0, 0), Theme::rSm, Theme::rSm);
        }
        if (hasFocus()) {
            p.setPen(QPen(Theme::tok().accent, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && onActivate) onActivate();
    }
    void keyPressEvent(QKeyEvent* e) override {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) && onActivate) { onActivate(); return; }
        QFrame::keyPressEvent(e);
    }
    void focusInEvent(QFocusEvent* e) override { QFrame::focusInEvent(e); update(); }
    void focusOutEvent(QFocusEvent* e) override { QFrame::focusOutEvent(e); update(); }
    void enterEvent(QEnterEvent* e) override { QFrame::enterEvent(e); update(); }
    void leaveEvent(QEvent* e) override { QFrame::leaveEvent(e); update(); }
};

// ---- SCTE-35 list delegate (OUT / IN pill) -------------------------------------------------------------
class ScteDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        const QString text = idx.data(Qt::DisplayRole).toString();
        if (idx.column() != 3 || (text != "OUT" && text != "IN")) { QStyledItemDelegate::paint(p, opt, idx); return; }
        QStyleOptionViewItem o = opt;
        initStyleOption(&o, idx);
        o.text.clear();
        QStyle* st = o.widget ? o.widget->style() : QApplication::style();
        st->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);
        const auto& t = Theme::tok();
        QFont f = Theme::font(Theme::FontRole::Caption);
        f.setWeight(QFont::DemiBold);
        const QString shown = text == "OUT" ? Theme::statusGlyph(Status::Info).isEmpty() ? text : QStringLiteral("▶ OUT") : QStringLiteral("◀ IN");
        const QSizeF sz = PanelViews::tagSize(shown, f);
        PanelViews::paintTag(p, QPointF(opt.rect.left() + 4, opt.rect.top() + (opt.rect.height() - sz.height()) / 2), shown,
                             text == "OUT" ? t.scte : t.ok, f, t.bg2);
    }
    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        QSize s = QStyledItemDelegate::sizeHint(o, i);
        s.setHeight(kRowH);
        return s;
    }
};

QWidget* makeCard(QWidget* parent = nullptr) {
    auto* f = new QFrame(parent);
    f->setProperty("surface", "panel");
    return f;
}

} // namespace

struct TsAnalyzerView::Impl {
    TsAnalyzerView* q = nullptr;
    SourceState state = SourceState::NoSource;
    QStackedWidget* stack = nullptr;
    EmptyState* empty = nullptr;

    // KPI cards
    QLabel *kBitrate = nullptr, *kTsid = nullptr, *kPackets = nullptr, *kNull = nullptr, *kScte = nullptr, *kJitter = nullptr;
    QLabel *kBitrateSub = nullptr, *kTsidSub = nullptr, *kNullSub = nullptr, *kJitterSub = nullptr;

    // programs / PIDs
    QFrame* progCard = nullptr;
    QLabel* progSummary = nullptr;
    QTableView *progTable = nullptr, *pidTable = nullptr;
    ProgModel* progModel = nullptr;
    PidModel* pidModel = nullptr;
    QSortFilterProxyModel* pidProxy = nullptr;
    QLabel* pidCount = nullptr;

    // TR 101 290
    CheckRow* rows[kNumChecks] = {};
    Chip* groupChip[2] = {};
    Chip* overallChip = nullptr;
    QElapsedTimer clock;
    bool haveBaseline = false;
    uint64_t raw[kNumChecks] = {}, base[kNumChecks] = {};
    qint64 lastIncrease[kNumChecks];
    bool haveSeen[kNumChecks] = {};

    // SCTE-35
    QTreeWidget* scteList = nullptr;
    QStackedWidget* scteStack = nullptr;
    QLabel* scteCount = nullptr;
    PanelViews::JsonTree* jsonTree = nullptr;
    PanelViews::HexView* hex = nullptr;
    QLabel* detailTitle = nullptr;
    IconButton* copyBtn = nullptr;

    uint64_t displayed(int i) const { return raw[i] >= base[i] ? raw[i] - base[i] : raw[i]; }

    void refreshChecks() {
        const qint64 now = clock.elapsed();
        int errN[2] = {0, 0}, warnN[2] = {0, 0};
        for (int i = 0; i < kNumChecks; ++i) {
            const uint64_t v = displayed(i);
            const bool active = lastIncrease[i] >= 0 && now - lastIncrease[i] < kActiveMs;
            Status s = active ? Status::Err : v > 0 ? Status::Warn : Status::Ok;
            const int g = kChecks[i].prio - 1;
            if (s == Status::Err) ++errN[g]; else if (s == Status::Warn) ++warnN[g];
            const QString seen = lastIncrease[i] >= 0 ? relTime(now - lastIncrease[i]) : QStringLiteral("—");
            rows[i]->setState(s, v, haveBaseline, seen);
        }
        auto chip = [](Chip* c, int e, int w, bool known) {
            if (!known) { c->setKind(Chip::Kind::Neutral); c->setGlyph(QStringLiteral("·")); c->setText(tx("No data")); return; }
            if (e) { c->setKind(Chip::Kind::Err); c->setGlyph(Theme::statusGlyph(Status::Err)); c->setText(tx("%1 active").arg(e)); }
            else if (w) { c->setKind(Chip::Kind::Warn); c->setGlyph(Theme::statusGlyph(Status::Warn)); c->setText(tx("%1 past").arg(w)); }
            else { c->setKind(Chip::Kind::Ok); c->setGlyph(Theme::statusGlyph(Status::Ok)); c->setText(tx("OK")); }
        };
        for (int g = 0; g < 2; ++g) chip(groupChip[g], errN[g], warnN[g], haveBaseline);
        chip(overallChip, errN[0] + errN[1], warnN[0] + warnN[1], haveBaseline);
    }

    void showScte(QTreeWidgetItem* it) {
        jsonTree->setJson(nlohmann::json());
        hex->setBytes({});
        copyBtn->setEnabled(false);
        if (!it) { detailTitle->setText(tx("Select a section to inspect it")); return; }
        detailTitle->setText(QString("%1  ·  %2").arg(it->text(1), it->data(1, Qt::ToolTipRole).toString()));
        const QString js = it->data(0, Qt::UserRole).toString();
        auto j = nlohmann::json::parse(js.toStdString(), nullptr, false);
        if (j.is_discarded() || j.is_null()) {
            jsonTree->setPlaceholder(tx("No decoded data for this section."));
            hex->setPlaceholder(tx("No raw section bytes available."));
            return;
        }
        copyBtn->setEnabled(true);
        jsonTree->setJson(j);
        QByteArray raw;
        if (findHex(j, raw)) hex->setBytes(raw);
        else hex->setPlaceholder(tx("No raw section bytes in the event data."));
    }

    void applyState() {
        const bool ts = state == SourceState::TransportStream;
        if (!ts) {
            if (state == SourceState::NotTransportStream) {
                empty->setIconName("radio");
                empty->setTitle(tx("Not an MPEG-TS source"));
                empty->setSubtitle(tx("TS analysis is available for transport streams (files, SRT, UDP, RTP)"));
            } else {
                empty->setIconName("activity");
                empty->setTitle(tx("No source"));
                empty->setSubtitle(tx("Open a transport stream to analyze PIDs, TR 101 290 and SCTE-35."));
            }
        }
        stack->setCurrentIndex(ts ? 1 : 0);
    }

    QWidget* kpiCard(const QString& caption, QLabel*& value, QLabel** sub) {
        auto* card = makeCard();
        auto* v = new QVBoxLayout(card);
        v->setContentsMargins(12, 8, 12, 8);
        v->setSpacing(0);
        auto* cap = new QLabel(caption);
        cap->setProperty("role", "caption");
        value = new QLabel(QStringLiteral("—"));
        value->setFont(tabularFont(Theme::FontRole::Display));
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->addWidget(cap);
        v->addWidget(value);
        if (sub) {
            *sub = new QLabel;
            (*sub)->setProperty("role", "muted");
            (*sub)->setFont(Theme::font(Theme::FontRole::Caption));
            v->addWidget(*sub);
        }
        v->addStretch(1);
        card->setMinimumWidth(90);
        return card;
    }
};

TsAnalyzerView::TsAnalyzerView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    d->clock.start();
    for (auto& v : d->lastIncrease) v = -1;
    setAccessibleName(tr("TS analyzer"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    d->stack = new QStackedWidget;
    outer->addWidget(d->stack);
    d->empty = new EmptyState("activity", tr("No source"));
    d->stack->addWidget(d->empty);
    auto fillBg = [this] {
        QPalette pal = palette();
        pal.setColor(QPalette::Window, Theme::tok().bg1);
        setPalette(pal);
        d->empty->setPalette(pal);
        d->empty->setAutoFillBackground(true);
        setAutoFillBackground(true);
    };
    fillBg();
    connect(&Theme::instance(), &Theme::changed, this, fillBg);

    auto* content = new QWidget;
    d->stack->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    root->setSpacing(Theme::s3);

    // ---- KPI row
    auto* kpi = new QHBoxLayout;
    kpi->setSpacing(Theme::s2);
    kpi->addWidget(d->kpiCard(tr("TOTAL BITRATE"), d->kBitrate, &d->kBitrateSub), 3);
    kpi->addWidget(d->kpiCard(tr("TSID"), d->kTsid, &d->kTsidSub), 2);
    kpi->addWidget(d->kpiCard(tr("PACKETS"), d->kPackets, nullptr), 3);
    kpi->addWidget(d->kpiCard(tr("NULL"), d->kNull, &d->kNullSub), 2);
    kpi->addWidget(d->kpiCard(tr("SCTE-35"), d->kScte, nullptr), 2);
    kpi->addWidget(d->kpiCard(tr("PCR JITTER MAX"), d->kJitter, &d->kJitterSub), 3);
    d->kScte->setToolTip(tr("SCTE-35 splice_info sections seen"));
    d->kNull->setToolTip(tr("Share of packets on the null PID (0x1FFF)"));
    d->kJitter->setToolTip(tr("Maximum PCR jitter observed (byte-position based). TR 101 290 limit is 500 ns."));
    root->addLayout(kpi);

    auto* split = new QSplitter(Qt::Horizontal);
    split->setChildrenCollapsible(false);
    root->addWidget(split, 1);

    // ---- left: programs + PIDs
    auto* left = new QWidget;
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    lv->setSpacing(Theme::s2);

    d->progCard = new QFrame;
    d->progCard->setProperty("surface", "panel");
    auto* pcl = new QVBoxLayout(d->progCard);
    pcl->setContentsMargins(0, 0, 0, 0);
    pcl->setSpacing(0);
    d->progSummary = new QLabel;
    d->progSummary->setContentsMargins(12, 8, 12, 8);
    d->progSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    d->progSummary->setWordWrap(true);
    pcl->addWidget(d->progSummary);
    d->progModel = new ProgModel;
    d->progModel->setParent(this);
    d->progTable = new QTableView;
    d->progTable->setModel(d->progModel);
    styleTable(d->progTable, false);
    d->progTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    d->progTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    d->progTable->setMaximumHeight(kRowH * 5 + 28);
    d->progTable->setAccessibleName(tr("Programs"));
    PanelViews::installCopyShortcut(d->progTable);
    pcl->addWidget(d->progTable);
    lv->addWidget(d->progCard);

    auto* pidCard = new QFrame;
    pidCard->setProperty("surface", "panel");
    auto* pv = new QVBoxLayout(pidCard);
    pv->setContentsMargins(0, 0, 0, 0);
    pv->setSpacing(0);
    auto* ph = new QHBoxLayout;
    ph->setContentsMargins(12, 6, 6, 4);
    ph->setSpacing(8);
    auto* pt = new QLabel(tr("PIDs"));
    pt->setProperty("role", "title");
    d->pidCount = new QLabel;
    d->pidCount->setProperty("role", "muted");
    auto* exp = new IconButton("download", tr("Export CSV..."), pidCard);
    auto* cpy = new IconButton("copy", tr("Copy table"), pidCard);
    ph->addWidget(pt);
    ph->addWidget(d->pidCount);
    ph->addStretch(1);
    ph->addWidget(cpy);
    ph->addWidget(exp);
    pv->addLayout(ph);
    d->pidModel = new PidModel;
    d->pidModel->setParent(this);
    d->pidProxy = new QSortFilterProxyModel(this);
    d->pidProxy->setSourceModel(d->pidModel);
    d->pidProxy->setSortRole(PidModel::SortRole);
    d->pidProxy->setDynamicSortFilter(true);
    d->pidTable = new QTableView;
    d->pidTable->setModel(d->pidProxy);
    styleTable(d->pidTable, true);
    d->pidTable->setItemDelegate(new PidDelegate(d->pidTable));
    d->pidTable->setSortingEnabled(true);
    d->pidTable->setAccessibleName(tr("PID table"));
    auto* hv = d->pidTable->horizontalHeader();
    hv->setSectionResizeMode(QHeaderView::ResizeToContents);
    for (int c : {int(PidModel::Kind), int(PidModel::Codec), int(PidModel::Prog), int(PidModel::Share)})
        hv->setSectionResizeMode(c, QHeaderView::Fixed);
    d->pidTable->setColumnWidth(PidModel::Kind, 80);
    d->pidTable->setColumnWidth(PidModel::Codec, 64);
    d->pidTable->setColumnWidth(PidModel::Prog, 44);
    d->pidTable->setColumnWidth(PidModel::Share, 120);
    hv->setStretchLastSection(true);
    d->pidTable->sortByColumn(PidModel::Pid, Qt::AscendingOrder);
    PanelViews::installCopyShortcut(d->pidTable);
    pv->addWidget(d->pidTable, 1);
    lv->addWidget(pidCard, 1);
    split->addWidget(left);

    auto copySel = [](QTableView* t) {
        QString s = PanelViews::selectionToTsv(t);
        if (s.isEmpty() && t->model()->rowCount() > 0) { t->selectAll(); s = PanelViews::selectionToTsv(t); t->clearSelection(); }
        if (!s.isEmpty()) QApplication::clipboard()->setText(s);
    };
    auto exportCsv = [this] {
        PanelViews::saveTextFile(this, tr("Export PID table"), "pids.csv", tr("CSV (*.csv)"), PanelViews::viewToCsv(d->pidTable));
    };
    connect(cpy, &QToolButton::clicked, this, [this, copySel] { copySel(d->pidTable); });
    connect(exp, &QToolButton::clicked, this, exportCsv);
    connect(d->pidTable, &QWidget::customContextMenuRequested, this, [this, copySel, exportCsv](const QPoint& pos) {
        QMenu m(this);
        QAction* a = m.addAction(Icons::get("copy"), tr("Copy"));
        a->setEnabled(d->pidTable->selectionModel()->hasSelection());
        QAction* all = m.addAction(tr("Copy all rows"));
        QAction* ex = m.addAction(Icons::get("download"), tr("Export CSV..."));
        QAction* r = m.exec(d->pidTable->viewport()->mapToGlobal(pos));
        if (r == a) { const QString s = PanelViews::selectionToTsv(d->pidTable); if (!s.isEmpty()) QApplication::clipboard()->setText(s); }
        else if (r == all) copySel(d->pidTable);
        else if (r == ex) exportCsv();
    });
    connect(d->progTable, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu m(this);
        QAction* a = m.addAction(Icons::get("copy"), tr("Copy"));
        a->setEnabled(d->progTable->selectionModel()->hasSelection());
        if (m.exec(d->progTable->viewport()->mapToGlobal(pos)) == a) QApplication::clipboard()->setText(PanelViews::selectionToTsv(d->progTable));
    });

    // ---- right: TR 101 290 + SCTE-35
    auto* right = new QWidget;
    auto* rv = new QVBoxLayout(right);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(Theme::s2);

    auto* trCard = makeCard();
    auto* tv = new QVBoxLayout(trCard);
    tv->setContentsMargins(12, 8, 12, 10);
    tv->setSpacing(4);
    auto* th = new QHBoxLayout;
    auto* tt = new QLabel(tr("TR 101 290"));
    tt->setProperty("role", "title");
    d->overallChip = new Chip(tr("No data"), Chip::Kind::Neutral);
    auto* ack = new IconButton("check", tr("Acknowledge: reset the displayed TR 101 290 counters"), trCard);
    th->addWidget(tt);
    th->addSpacing(6);
    th->addWidget(d->overallChip);
    th->addStretch(1);
    th->addWidget(ack);
    tv->addLayout(th);
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(Theme::s4);
    grid->setVerticalSpacing(0);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    const char* groupTitle[2] = {QT_TR_NOOP("Priority 1"), QT_TR_NOOP("Priority 2")};
    const char* groupSub[2] = {QT_TR_NOOP("Needed for decodability"), QT_TR_NOOP("Recommended for continuous monitoring")};
    int rowN[2] = {1, 1};
    for (int g = 0; g < 2; ++g) {
        auto* gh = new QHBoxLayout;
        gh->setContentsMargins(6, 8, 6, 4);
        auto* gt = new QLabel(tr(groupTitle[g]));
        gt->setFont(Theme::font(Theme::FontRole::BodyStrong));
        gt->setToolTip(tr(groupSub[g]));
        d->groupChip[g] = new Chip(tr("No data"), Chip::Kind::Neutral);
        gh->addWidget(gt);
        gh->addStretch(1);
        gh->addWidget(d->groupChip[g]);
        auto* ghw = new QWidget;
        ghw->setLayout(gh);
        grid->addWidget(ghw, 0, g);
    }
    for (int i = 0; i < kNumChecks; ++i) {
        const Check& c = kChecks[i];
        const QString human = QCoreApplication::translate("TsAnalyzerView", c.human);
        const QString tip = QString("<b>%1</b> <span style='color:gray'>(%2 · TR 101 290 %3)</span><br>%4<br><i>%5</i>")
                                .arg(human, c.raw, c.ref, QCoreApplication::translate("TsAnalyzerView", c.expl),
                                     tr("Click to filter the event log to this check."));
        auto* row = new CheckRow(human, tip);
        const QString key = c.key;
        row->onActivate = [this, key] { emit checkActivated(key); };
        d->rows[i] = row;
        const int g = c.prio - 1;
        grid->addWidget(row, rowN[g]++, g);
    }
    grid->setRowStretch(std::max(rowN[0], rowN[1]), 1);
    tv->addLayout(grid);
    rv->addWidget(trCard);

    auto* scteCard = makeCard();
    auto* sv = new QVBoxLayout(scteCard);
    sv->setContentsMargins(0, 0, 0, 0);
    sv->setSpacing(0);
    auto* sh = new QHBoxLayout;
    sh->setContentsMargins(12, 8, 12, 6);
    sh->setSpacing(8);
    auto* st = new QLabel(tr("SCTE-35"));
    st->setProperty("role", "title");
    d->scteCount = new QLabel;
    d->scteCount->setProperty("role", "muted");
    sh->addWidget(st);
    sh->addWidget(d->scteCount);
    sh->addStretch(1);
    sv->addLayout(sh);

    d->scteStack = new QStackedWidget;
    auto* scteEmpty = new EmptyState("radio", tr("No SCTE-35 sections yet"), tr("Cues appear here as they arrive in the stream."));
    d->scteStack->addWidget(scteEmpty);
    auto* ssplit = new QSplitter(Qt::Vertical);
    ssplit->setChildrenCollapsible(false);
    d->scteList = new QTreeWidget;
    d->scteList->setColumnCount(5);
    d->scteList->setHeaderLabels({tr("Time"), tr("Command"), tr("Event ID"), tr("Out/In"), tr("Duration")});
    d->scteList->setRootIsDecorated(false);
    d->scteList->setUniformRowHeights(true);
    d->scteList->setFrameShape(QFrame::NoFrame);
    d->scteList->setSelectionMode(QAbstractItemView::SingleSelection);
    d->scteList->setItemDelegate(new ScteDelegate(d->scteList));
    d->scteList->setContextMenuPolicy(Qt::CustomContextMenu);
    d->scteList->setAccessibleName(tr("SCTE-35 sections"));
    d->scteList->setMinimumHeight(70);
    d->scteList->header()->setStretchLastSection(false);
    d->scteList->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    d->scteList->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    d->scteList->header()->setMinimumSectionSize(72);
    d->scteList->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ssplit->addWidget(d->scteList);

    auto* detail = new QWidget;
    auto* dv = new QVBoxLayout(detail);
    dv->setContentsMargins(0, 0, 0, 0);
    dv->setSpacing(0);
    auto* dh = new QHBoxLayout;
    dh->setContentsMargins(12, 4, 6, 4);
    d->detailTitle = new QLabel(tr("Select a section to inspect it"));
    d->detailTitle->setProperty("role", "muted");
    d->copyBtn = new IconButton("clipboard-copy", tr("Copy JSON"), detail);
    d->copyBtn->setEnabled(false);
    dh->addWidget(d->detailTitle, 1);
    dh->addWidget(d->copyBtn);
    dv->addLayout(dh);
    auto* dsplit = new QSplitter(Qt::Horizontal);
    dsplit->setChildrenCollapsible(false);
    d->jsonTree = new PanelViews::JsonTree;
    d->jsonTree->setAccessibleName(tr("Decoded SCTE-35 tree"));
    dsplit->addWidget(d->jsonTree);
    d->hex = new PanelViews::HexView;
    d->hex->setAccessibleName(tr("Section hex dump"));
    dsplit->addWidget(d->hex);
    dsplit->setStretchFactor(0, 3);
    dsplit->setStretchFactor(1, 3);
    dv->addWidget(dsplit, 1);
    ssplit->addWidget(detail);
    ssplit->setStretchFactor(0, 1);
    ssplit->setStretchFactor(1, 2);
    d->scteStack->addWidget(ssplit);
    sv->addWidget(d->scteStack, 1);
    rv->addWidget(scteCard, 1);
    split->addWidget(right);
    split->setStretchFactor(0, 6);
    split->setStretchFactor(1, 4);

    connect(d->scteList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) { d->showScte(cur); });
    connect(d->copyBtn, &QToolButton::clicked, this, [this] {
        auto* it = d->scteList->currentItem();
        if (!it) return;
        auto j = nlohmann::json::parse(it->data(0, Qt::UserRole).toString().toStdString(), nullptr, false);
        if (!j.is_discarded()) QApplication::clipboard()->setText(QString::fromStdString(j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
    });
    connect(d->scteList, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        auto* it = d->scteList->itemAt(pos);
        if (!it) return;
        QMenu m(this);
        QAction* cp = m.addAction(Icons::get("clipboard-copy"), tr("Copy JSON"));
        QAction* row = m.addAction(Icons::get("copy"), tr("Copy row"));
        QAction* jump = m.addAction(Icons::get("crosshair"), tr("Jump to time"));
        const double pts = it->data(0, Qt::UserRole + 1).toDouble();
        jump->setEnabled(!std::isnan(pts));
        QAction* r = m.exec(d->scteList->viewport()->mapToGlobal(pos));
        if (r == cp) d->copyBtn->click();
        else if (r == row) {
            QStringList c;
            for (int i = 0; i < 5; ++i) c << it->text(i);
            QApplication::clipboard()->setText(c.join('\t'));
        } else if (r == jump) emit seekRequested(pts);
    });
    connect(d->scteList, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it, int) {
        const double pts = it->data(0, Qt::UserRole + 1).toDouble();
        if (!std::isnan(pts)) emit seekRequested(pts);
    });
    connect(ack, &QToolButton::clicked, this, &TsAnalyzerView::acknowledgeChecks);

    auto* tick = new QTimer(this);
    tick->setInterval(1000);
    connect(tick, &QTimer::timeout, this, [this] { if (d->haveBaseline && isVisible()) d->refreshChecks(); });
    tick->start();
    clear();
}

TsAnalyzerView::~TsAnalyzerView() = default;

void TsAnalyzerView::setSourceState(SourceState s) {
    d->state = s;
    d->applyState();
}

TsAnalyzerView::SourceState TsAnalyzerView::sourceState() const { return d->state; }

quint64 TsAnalyzerView::acknowledgedCount(int priority) const {
    quint64 n = 0;
    for (int i = 0; i < kNumChecks; ++i)
        if (kChecks[i].prio == priority) n += d->displayed(i);
    return n;
}

void TsAnalyzerView::acknowledgeChecks() {
    for (int i = 0; i < kNumChecks; ++i) { d->base[i] = d->raw[i]; d->lastIncrease[i] = -1; }
    d->refreshChecks();
    emit checksAcknowledged();
}

void TsAnalyzerView::setSnapshot(const lp::TsSnapshot& s) {
    if (d->state == SourceState::NoSource) setSourceState(SourceState::TransportStream);

    // KPIs
    d->kBitrate->setText(QString("%1 Mb/s").arg(panel::fmtMbps(s.totalBitrateBps, 3)));
    d->kTsid->setText(s.transportStreamId >= 0 ? QString::number(s.transportStreamId) : QStringLiteral("—"));
    d->kTsidSub->setText(s.transportStreamId >= 0 ? pidHex(s.transportStreamId) : QString());
    d->kPackets->setText(QLocale().toString(qulonglong(s.totalPackets)));
    uint64_t nullPk = 0;
    for (const auto& p : s.pids) if (p.pid == 0x1FFF) nullPk = p.packets;
    const double nullPct = s.totalPackets ? 100.0 * double(nullPk) / double(s.totalPackets) : 0.0;
    d->kNull->setText(QString("%1%").arg(nullPct, 0, 'f', 1));
    d->kScte->setText(QString::number(s.scte35Sections));
    d->kJitter->setText(QString("%1 ns").arg(s.pcrJitterMaxNs, 0, 'f', 0));
    d->kJitterSub->setText(tr("interval max %1 ms").arg(s.pcrIntervalMaxMs, 0, 'f', 1));
    panel::setTone(d->kJitter, s.pcrJitterMaxNs > 500 ? "err" : "");
    panel::setTone(d->kJitterSub, s.pcrIntervalMaxMs > 40 ? "err" : "muted");

    // programs
    d->progModel->update(s.programs);
    if (s.programs.size() == 1) {
        const auto& p = s.programs[0];
        QStringList parts{tr("Program %1").arg(p.number)};
        if (!p.serviceName.empty()) parts << QString::fromStdString(p.serviceName);
        if (!p.provider.empty()) parts << QString::fromStdString(p.provider);
        parts << tr("PMT %1").arg(pidHex(p.pmtPid)) << tr("PCR %1").arg(pidHex(p.pcrPid)) << tr("%n PID(s)", "", int(p.pids.size()));
        d->progSummary->setText(parts.join(QStringLiteral("  ·  ")));
        d->progSummary->show();
        d->progTable->hide();
        d->progCard->show();
    } else if (s.programs.empty()) {
        d->progCard->hide();
    } else {
        d->progSummary->hide();
        d->progTable->show();
        d->progCard->show();
    }

    // PIDs: in place; keep the selection by PID whenever the update moved it (structural reset, or a PID set
    // that changed at the same row count)
    auto selectedPids = [this] {
        QList<int> out;
        for (const auto& i : d->pidTable->selectionModel()->selectedRows(0)) out << i.data(PidModel::SortRole).toInt();
        std::sort(out.begin(), out.end());
        return out;
    };
    const QList<int> selPids = selectedPids();
    d->pidModel->update(s);
    if (!selPids.isEmpty() && selectedPids() != selPids) {
        d->pidTable->selectionModel()->clearSelection();
        for (int r = 0; r < d->pidProxy->rowCount(); ++r)
            if (selPids.contains(d->pidProxy->index(r, 0).data(PidModel::SortRole).toInt()))
                d->pidTable->selectionModel()->select(d->pidProxy->index(r, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
    d->pidCount->setText(QString::number(s.pids.size()));

    // TR 101 290
    const qint64 now = d->clock.elapsed();
    for (int i = 0; i < kNumChecks; ++i) {
        const uint64_t v = s.tr.*(kChecks[i].field);
        if (d->haveBaseline && v > d->raw[i]) d->lastIncrease[i] = now;
        if (v < d->raw[i]) { d->base[i] = 0; d->lastIncrease[i] = -1; }   // analyzer was reset
        d->raw[i] = v;
    }
    d->haveBaseline = true;
    d->refreshChecks();
}

void TsAnalyzerView::addEvent(const lp::AnalysisEvent& e) {
    if (e.type != lp::EventType::Scte35) return;
    auto info = panel::parseScte(e);
    auto* it = new QTreeWidgetItem(d->scteList);
    it->setText(0, panel::fmtTime(e.pts, 2));
    it->setText(1, info.command);
    it->setText(2, info.eventId.isEmpty() ? QStringLiteral("-") : info.eventId);
    it->setText(3, info.dir == panel::ScteInfo::Out ? "OUT" : info.dir == panel::ScteInfo::In ? "IN" : "-");
    it->setText(4, std::isnan(info.dur) ? QStringLiteral("-") : panel::fmtDur(info.dur));
    const QFont mono = Theme::font(Theme::FontRole::MonoNum);
    for (int c : {0, 2, 4}) it->setFont(c, mono);
    it->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
    it->setData(0, Qt::UserRole, e.data.is_null() ? QString() : QString::fromStdString(e.data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)));
    it->setData(0, Qt::UserRole + 1, e.pts);
    it->setToolTip(0, QString::fromStdString(e.title));
    it->setData(1, Qt::ToolTipRole, QString::fromStdString(e.title));
    it->setSizeHint(0, QSize(0, kRowH));
    while (d->scteList->topLevelItemCount() > 5000) delete d->scteList->takeTopLevelItem(0);
    if (!d->scteList->currentItem()) d->scteList->setCurrentItem(it);
    d->scteList->scrollToItem(it);
    d->scteStack->setCurrentIndex(1);
    d->scteCount->setText(QString::number(d->scteList->topLevelItemCount()));
}

void TsAnalyzerView::clear() {
    d->progModel->update({});
    d->pidModel->clearAll();
    d->scteList->clear();
    d->showScte(nullptr);
    d->scteStack->setCurrentIndex(0);
    d->scteCount->clear();
    d->haveBaseline = false;
    for (int i = 0; i < kNumChecks; ++i) { d->raw[i] = d->base[i] = 0; d->lastIncrease[i] = -1; }
    d->refreshChecks();
    d->kBitrate->setText(QStringLiteral("—"));
    d->kTsid->setText(QStringLiteral("—"));
    d->kTsidSub->clear();
    d->kPackets->setText(QStringLiteral("—"));
    d->kNull->setText(QStringLiteral("—"));
    d->kScte->setText(QStringLiteral("—"));
    d->kJitter->setText(QStringLiteral("—"));
    d->kJitterSub->clear();
    panel::setTone(d->kJitter, "");
    d->pidCount->clear();
    d->progSummary->clear();
    setSourceState(SourceState::NoSource);
}
