#include "EventLogView.h"
#include <QScrollBar>
#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <deque>
#include "PanelViews.h"
#include "panel_common.h"
#include "widgets/Chip.h"
#include "widgets/EmptyState.h"
#include "widgets/IconButton.h"

namespace {
constexpr int kMaxRows = 50000;
constexpr int kNumTypes = int(lp::EventType::Recording) + 1;

struct Row {
    double wall = 0, pts = NAN;
    int type = 0;
    QString typeName, title, detail, json, check, hay;
};

QString typeLabel(int t) {
    using T = lp::EventType;
    switch (T(t)) {
    case T::Info: return QObject::tr("Info");
    case T::Warning: return QObject::tr("Warnings");
    case T::Error: return QObject::tr("Errors");
    case T::Scte35: return QObject::tr("SCTE-35");
    case T::Timecode: return QObject::tr("Timecode");
    case T::Caption: return QObject::tr("Captions");
    case T::Hdr: return QObject::tr("HDR");
    case T::Afd: return QObject::tr("AFD");
    case T::TsError: return QObject::tr("TS errors");
    case T::StreamChange: return QObject::tr("Stream");
    case T::Recording: return QObject::tr("Recording");
    }
    return QString::fromLatin1(lp::toString(T(t)));
}
QString typeTag(int t) {   // singular, for the table tag
    using T = lp::EventType;
    switch (T(t)) {
    case T::Warning: return QObject::tr("Warning");
    case T::Error: return QObject::tr("Error");
    case T::Caption: return QObject::tr("Caption");
    case T::TsError: return QObject::tr("TS error");
    default: return typeLabel(t);
    }
}
Chip::Kind chipKind(int t) {
    using T = lp::EventType;
    switch (T(t)) {
    case T::Error: case T::TsError: return Chip::Kind::Err;
    case T::Warning: return Chip::Kind::Warn;
    case T::Info: case T::StreamChange: return Chip::Kind::Info;
    case T::Recording: return Chip::Kind::Rec;
    case T::Scte35: return Chip::Kind::Accent;
    default: return Chip::Kind::Neutral;
    }
}
bool isBad(int t) { return t == int(lp::EventType::Error) || t == int(lp::EventType::TsError); }

class LogModel : public QAbstractTableModel {
public:
    enum { TypeRole = Qt::UserRole, PtsRole = Qt::UserRole + 1 };
    std::deque<Row> rows;
    int counts[kNumTypes] = {};
    int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : (int)rows.size(); }
    int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : 4; }
    QVariant headerData(int s, Qt::Orientation o, int role) const override {
        if (o != Qt::Horizontal) return {};
        if (role == Qt::DisplayRole) {
            switch (s) {
            case 0: return tr("Wallclock");
            case 1: return tr("PTS");
            case 2: return tr("Type");
            case 3: return tr("Title");
            }
        } else if (role == Qt::TextAlignmentRole) return int((s < 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        else if (role == Qt::ToolTipRole) {
            if (s == 0) return tr("Seconds since the source was opened");
            if (s == 1) return tr("Presentation time on the stream timeline");
        }
        return {};
    }
    QVariant data(const QModelIndex& idx, int role) const override {
        if (!idx.isValid() || idx.row() >= (int)rows.size()) return {};
        const Row& r = rows[idx.row()];
        switch (role) {
        case Qt::DisplayRole:
            switch (idx.column()) {
            case 0: return panel::fmtTime(r.wall, 3);
            case 1: return std::isnan(r.pts) ? QString("-") : panel::fmtTime(r.pts, 3);
            case 2: return typeTag(r.type);
            case 3: return r.title;
            }
            break;
        case Qt::ForegroundRole:
            if (idx.column() < 2) return Theme::tok().fgMuted;
            break;
        case Qt::BackgroundRole:
            if (isBad(r.type)) return Theme::mix(Theme::tok().bg2, Theme::tok().err, 0.13);
            if (r.type == int(lp::EventType::Warning)) return Theme::mix(Theme::tok().bg2, Theme::tok().warn, 0.11);
            break;
        case Qt::TextAlignmentRole:
            if (idx.column() < 2) return int(Qt::AlignRight | Qt::AlignVCenter);
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        case Qt::FontRole:
            if (idx.column() < 2) return Theme::cachedFont(Theme::FontRole::MonoNum);
            break;
        case Qt::ToolTipRole:
            if (idx.column() == 3 && !r.detail.isEmpty()) return r.title + "\n" + r.detail;
            break;
        case TypeRole: return r.type;
        case PtsRole: return r.pts;
        }
        return {};
    }
    void append(Row r) {
        int over = int(rows.size()) + 1 - kMaxRows;
        if (over > 0) {
            beginRemoveRows({}, 0, over - 1);
            for (int i = 0; i < over; ++i) { --counts[rows.front().type]; rows.pop_front(); }
            endRemoveRows();
        }
        beginInsertRows({}, (int)rows.size(), (int)rows.size());
        ++counts[r.type];
        rows.push_back(std::move(r));
        endInsertRows();
    }
    void clearAll() { beginResetModel(); rows.clear(); for (int& c : counts) c = 0; endResetModel(); }
    static QString tr(const char* s) { return QCoreApplication::translate("EventLogView", s); }
};

class LogProxy : public QSortFilterProxyModel {
public:
    quint32 typeMask = 0;   // 0 = all types
    QString text;           // lower-cased
    QString check;
    void refresh() { invalidateFilter(); }
protected:
    bool filterAcceptsRow(int row, const QModelIndex&) const override {
        const auto* m = static_cast<const LogModel*>(sourceModel());
        if (row >= int(m->rows.size())) return false;
        const Row& r = m->rows[size_t(row)];
        if (typeMask && !(typeMask & (1u << r.type))) return false;
        if (!check.isEmpty() && !(r.type == int(lp::EventType::TsError) && r.check == check)) return false;
        if (!text.isEmpty() && !r.hay.contains(text)) return false;
        return true;
    }
};

class TypeDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        if (idx.column() != 2) { QStyledItemDelegate::paint(p, opt, idx); return; }
        QStyleOptionViewItem o = opt;
        initStyleOption(&o, idx);
        const QString text = o.text;
        o.text.clear();
        QStyle* st = o.widget ? o.widget->style() : QApplication::style();
        st->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);
        QFont f = Theme::font(Theme::FontRole::Caption);
        f.setWeight(QFont::DemiBold);
        const QSizeF sz = PanelViews::tagSize(text, f);
        const int t = idx.data(LogModel::TypeRole).toInt();
        PanelViews::paintTag(p, QPointF(opt.rect.left() + 4, opt.rect.top() + (opt.rect.height() - sz.height()) / 2), text,
                             Theme::instance().typeColor(lp::EventType(t)), f, Theme::tok().bg2, opt.rect.width() - 8);
    }
    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        QSize s = QStyledItemDelegate::sizeHint(o, i);
        s.setHeight(Theme::rowHeight);
        return s;
    }
};
} // namespace

struct EventLogView::Impl {
    EventLogView* q = nullptr;
    LogModel* model = nullptr;
    LogProxy* proxy = nullptr;
    QTableView* table = nullptr;
    QLineEdit* search = nullptr;
    IconButton *autoScroll = nullptr, *clearBtn = nullptr, *exportBtn = nullptr;
    QLabel* count = nullptr;
    QTimer* tick = nullptr;
    bool dirty = false;
    QStackedWidget* stack = nullptr;
    EmptyState* empty = nullptr;
    QSplitter* split = nullptr;
    PanelViews::FlowLayout* chipFlow = nullptr;
    Chip* allChip = nullptr;
    Chip* typeChip[kNumTypes] = {};
    Chip* checkChip = nullptr;

    // detail pane
    QWidget* detail = nullptr;
    QLabel *dTitle = nullptr, *dTimes = nullptr, *dText = nullptr;
    Chip* dType = nullptr;
    PanelViews::JsonTree* dJson = nullptr;
    IconButton *dCopy = nullptr, *dJump = nullptr;
    int detailRow = -1;   // source row shown

    bool filtering() const { return proxy->typeMask || !proxy->text.isEmpty() || !proxy->check.isEmpty(); }

    void refreshFilter() {
        proxy->refresh();
        refreshChips();
        updateCount();
    }

    void refreshChips() {
        int total = model->rowCount();
        allChip->setText(tx("All  %1").arg(total));
        allChip->setKind(proxy->typeMask == 0 ? Chip::Kind::Accent : Chip::Kind::Neutral);
        allChip->setGlyph(proxy->typeMask == 0 ? QStringLiteral("✓") : QString());
        for (int t = 0; t < kNumTypes; ++t) {
            Chip* c = typeChip[t];
            const bool sel = proxy->typeMask & (1u << t);
            c->setVisible(model->counts[t] > 0 || sel);
            c->setText(QString("%1  %2").arg(typeLabel(t)).arg(model->counts[t]));
            c->setKind(sel ? Chip::Kind::Accent : Chip::Kind::Neutral);
            c->setGlyph(sel ? QStringLiteral("✓") : QString());
        }
        checkChip->setVisible(!proxy->check.isEmpty());
        if (!proxy->check.isEmpty()) checkChip->setText(tx("Check: %1  ✕").arg(proxy->check));
        chipFlow->invalidate();
    }

    void updateCount() {
        count->setText(QString("%1 / %2").arg(proxy->rowCount()).arg(model->rowCount()));
        const bool none = proxy->rowCount() == 0;
        if (none) {
            if (model->rowCount() == 0) {
                empty->setIconName("list");
                empty->setTitle(tx("No events yet"));
                empty->setSubtitle(tx("SCTE-35 cues, captions, timecode and TS errors appear here as they happen."));
                empty->setAction({});
            } else {
                empty->setIconName("funnel");
                empty->setTitle(tx("No matching events"));
                empty->setSubtitle(tx("%1 events are hidden by the current filters.").arg(model->rowCount()));
                empty->setAction(tx("Clear filters"), [this] { q->clearFilters(); });
            }
        }
        stack->setCurrentIndex(none ? 0 : 1);
        exportBtn->setEnabled(model->rowCount() > 0);
        clearBtn->setEnabled(model->rowCount() > 0);
    }

    void toggleType(int t) {
        proxy->typeMask ^= (1u << t);
        refreshFilter();
    }

    void showDetail(const QModelIndex& pidx) {
        QModelIndex si = pidx.isValid() ? proxy->mapToSource(pidx) : QModelIndex();
        if (!si.isValid() || si.row() >= int(model->rows.size())) { hideDetail(); return; }
        const Row& r = model->rows[size_t(si.row())];
        detailRow = si.row();
        dTitle->setText(r.title);
        dTitle->setToolTip(r.title);
        dType->setText(typeTag(r.type));
        dType->setKind(chipKind(r.type));
        dTimes->setText(tx("wallclock %1   pts %2").arg(panel::fmtTime(r.wall, 3), std::isnan(r.pts) ? QStringLiteral("-") : panel::fmtTime(r.pts, 3)));
        dText->setText(r.detail);
        dText->setVisible(!r.detail.isEmpty());
        dJson->setPlaceholder(tx("No structured data for this event."));
        dJson->setJsonText(r.json);
        dCopy->setEnabled(!r.json.isEmpty());
        dJump->setEnabled(!std::isnan(r.pts));
        if (!detail->isVisible()) {
            detail->show();
            QSettings st;
            const int w = st.value("eventlog/detailWidth", 380).toInt();
            const int tot = split->width();
            split->setSizes({std::max(200, tot - w), w});
        }
    }
    void hideDetail() { detail->hide(); detailRow = -1; }

    static QString tx(const char* s) { return QCoreApplication::translate("EventLogView", s); }
};

EventLogView::EventLogView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    setAccessibleName(tr("Event log"));
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(Theme::s2, Theme::s2, Theme::s2, 0);
    v->setSpacing(Theme::s2);

    // ---- toolbar
    auto* bar = new QHBoxLayout;
    bar->setSpacing(Theme::s1);
    d->search = new QLineEdit;
    d->search->setPlaceholderText(tr("Search events..."));
    d->search->setClearButtonEnabled(true);
    d->search->addAction(Icons::get("search", Icons::Role::Muted), QLineEdit::LeadingPosition);
    d->search->setAccessibleName(tr("Search events"));
    d->search->setMinimumWidth(140);
    d->autoScroll = new IconButton("chevron-down", tr("Auto-scroll to the newest event"), this);
    d->autoScroll->setCheckable(true);
    d->autoScroll->setChecked(true);
    d->count = new QLabel;
    d->count->setProperty("role", "muted");
    d->count->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
    d->count->setToolTip(tr("Shown / total events"));
    d->clearBtn = new IconButton("x", tr("Clear the event log"), this);
    d->exportBtn = new IconButton("download", tr("Export CSV..."), this);
    bar->addWidget(d->search, 1);
    bar->addSpacing(Theme::s1);
    bar->addWidget(d->count);
    bar->addWidget(d->autoScroll);
    bar->addWidget(d->exportBtn);
    bar->addWidget(d->clearBtn);
    v->addLayout(bar);

    // ---- type chips
    auto* chipHost = new QWidget;
    d->chipFlow = new PanelViews::FlowLayout(chipHost, 6, 4);
    d->allChip = new Chip(tr("All"), Chip::Kind::Accent);
    d->allChip->setClickable(true);
    d->allChip->setToolTip(tr("Show all event types"));
    d->chipFlow->addWidget(d->allChip);
    connect(d->allChip, &Chip::clicked, this, [this] { d->proxy->typeMask = 0; d->refreshFilter(); });
    for (int t = 0; t < kNumTypes; ++t) {
        auto* c = new Chip(typeLabel(t), Chip::Kind::Neutral);
        c->setClickable(true);
        c->setToolTip(tr("Toggle %1 events").arg(typeLabel(t)));
        c->hide();
        d->typeChip[t] = c;
        d->chipFlow->addWidget(c);
        connect(c, &Chip::clicked, this, [this, t] { d->toggleType(t); });
    }
    d->checkChip = new Chip(QString(), Chip::Kind::Warn);
    d->checkChip->setClickable(true);
    d->checkChip->setToolTip(tr("Remove the TR 101 290 check filter"));
    d->checkChip->hide();
    d->chipFlow->addWidget(d->checkChip);
    connect(d->checkChip, &Chip::clicked, this, [this] { setCheckFilter({}); });
    v->addWidget(chipHost);

    // ---- table | detail
    d->model = new LogModel;
    d->model->setParent(this);
    d->proxy = new LogProxy;
    d->proxy->setParent(this);
    d->proxy->setSourceModel(d->model);
    // detailRow is a source row: keep it pointing at the same event when the cap drops rows from the front.
    connect(d->model, &QAbstractItemModel::rowsRemoved, this, [this](const QModelIndex& parent, int first, int last) {
        if (parent.isValid() || d->detailRow < 0) return;
        if (d->detailRow > last) d->detailRow -= last - first + 1;
        else if (d->detailRow >= first) d->hideDetail();   // the shown event itself was dropped
    });
    connect(d->model, &QAbstractItemModel::modelReset, this, [this] { if (d->detailRow >= 0) d->hideDetail(); });
    d->table = new QTableView;
    d->table->setModel(d->proxy);
    d->table->setSelectionBehavior(QAbstractItemView::SelectRows);
    d->table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    d->table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    d->table->setShowGrid(false);
    d->table->setAlternatingRowColors(false);
    d->table->setFrameShape(QFrame::NoFrame);
    d->table->setWordWrap(false);
    d->table->setItemDelegate(new TypeDelegate(d->table));
    d->table->setContextMenuPolicy(Qt::CustomContextMenu);
    d->table->setAccessibleName(tr("Event table"));
    d->table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    d->table->verticalHeader()->setVisible(false);
    d->table->verticalHeader()->setDefaultSectionSize(Theme::rowHeight);
    d->table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    d->table->horizontalHeader()->setStretchLastSection(true);
    d->table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    d->table->horizontalHeader()->setHighlightSections(false);
    d->table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    d->table->horizontalHeader()->setMinimumSectionSize(48);
    // Title stretches (and elides) when there is room; a narrow dock scrolls horizontally instead of hiding it
    d->table->setTextElideMode(Qt::ElideRight);
    d->table->setColumnWidth(0, 84);
    d->table->setColumnWidth(1, 84);
    d->table->setColumnWidth(2, 96);
    PanelViews::installCopyShortcut(d->table);

    d->split = new QSplitter(Qt::Horizontal);
    d->split->setChildrenCollapsible(false);
    d->split->addWidget(d->table);

    d->detail = new QFrame;
    d->detail->setProperty("surface", "panel");
    auto* dv = new QVBoxLayout(d->detail);
    dv->setContentsMargins(12, 8, 8, 8);
    dv->setSpacing(4);
    auto* dh = new QHBoxLayout;
    dh->setSpacing(Theme::s1);
    d->dType = new Chip;
    d->dJump = new IconButton("crosshair", tr("Jump to time"), d->detail);
    d->dCopy = new IconButton("clipboard-copy", tr("Copy JSON"), d->detail);
    auto* dClose = new IconButton("x", tr("Close details"), d->detail);
    dh->addWidget(d->dType);
    dh->addStretch(1);
    dh->addWidget(d->dJump);
    dh->addWidget(d->dCopy);
    dh->addWidget(dClose);
    dv->addLayout(dh);
    d->dTitle = new QLabel;
    d->dTitle->setFont(Theme::font(Theme::FontRole::BodyStrong));
    d->dTitle->setWordWrap(true);
    d->dTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
    d->dTimes = new QLabel;
    d->dTimes->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
    d->dTimes->setProperty("role", "muted");
    d->dText = new QLabel;
    d->dText->setWordWrap(true);
    d->dText->setProperty("role", "muted");
    d->dText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    d->dJson = new PanelViews::JsonTree;
    d->dJson->setAccessibleName(tr("Event data"));
    dv->addWidget(d->dTitle);
    dv->addWidget(d->dTimes);
    dv->addWidget(d->dText);
    dv->addWidget(d->dJson, 1);
    d->detail->setMinimumWidth(220);
    d->detail->hide();
    d->split->addWidget(d->detail);
    d->split->setStretchFactor(0, 1);
    d->split->setStretchFactor(1, 0);

    d->stack = new QStackedWidget;
    d->empty = new EmptyState("list", tr("No events yet"));
    d->stack->addWidget(d->empty);
    d->stack->addWidget(d->split);
    v->addWidget(d->stack, 1);

    d->tick = new QTimer(this);
    d->tick->setInterval(100);
    connect(d->tick, &QTimer::timeout, this, [this] {
        if (!d->dirty) return;
        d->dirty = false;
        d->updateCount();
        d->refreshChips();
        if (d->autoScroll->isChecked() && d->stack->currentIndex() == 1) d->table->scrollToBottom();
    });
    d->tick->start();

    connect(d->search, &QLineEdit::textChanged, this, [this](const QString& t) {
        d->proxy->text = t.trimmed().toLower();
        d->refreshFilter();
    });
    connect(d->clearBtn, &QToolButton::clicked, this, [this] { clear(); });
    connect(d->exportBtn, &QToolButton::clicked, this, [this] {
        PanelViews::saveTextFile(this, tr("Export event log"), "events.csv", tr("CSV (*.csv)"), toCsv());
    });
    connect(d->table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& cur, const QModelIndex&) { d->showDetail(cur); });
    connect(dClose, &QToolButton::clicked, this, [this] { d->hideDetail(); d->table->clearSelection(); });
    connect(d->dCopy, &QToolButton::clicked, this, [this] {
        if (d->detailRow >= 0 && d->detailRow < int(d->model->rows.size())) QApplication::clipboard()->setText(d->model->rows[size_t(d->detailRow)].json);
    });
    connect(d->dJump, &QToolButton::clicked, this, [this] {
        if (d->detailRow >= 0 && d->detailRow < int(d->model->rows.size())) emit seekRequested(d->model->rows[size_t(d->detailRow)].pts);
    });
    connect(d->split, &QSplitter::splitterMoved, this, [this] {
        if (d->detail->isVisible()) QSettings().setValue("eventlog/detailWidth", d->detail->width());
    });
    connect(d->table, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex pi = d->table->indexAt(pos);
        if (!pi.isValid()) return;
        if (!d->table->selectionModel()->isSelected(pi)) d->table->selectRow(pi.row());
        const QModelIndex si = d->proxy->mapToSource(pi);
        const Row r = d->model->rows[size_t(si.row())];
        QMenu m(this);
        QAction* cp = m.addAction(Icons::get("copy"), tr("Copy"));
        QAction* jump = m.addAction(Icons::get("crosshair"), tr("Jump to time"));
        jump->setEnabled(!std::isnan(r.pts));
        QAction* ft = m.addAction(Icons::get("funnel"), tr("Filter to this type (%1)").arg(typeLabel(r.type)));
        QAction* fc = nullptr;
        if (!r.check.isEmpty()) fc = m.addAction(tr("Filter to this check (%1)").arg(r.check));
        QAction* r2 = m.exec(d->table->viewport()->mapToGlobal(pos));
        if (!r2) return;
        if (r2 == cp) QApplication::clipboard()->setText(PanelViews::selectionToTsv(d->table));
        else if (r2 == jump) emit seekRequested(r.pts);
        else if (r2 == ft) setTypeFilter(r.type);
        else if (r2 == fc) setCheckFilter(r.check);
    });
    d->refreshChips();
    d->updateCount();
    // keyboard order follows the visual order of the toolbar, then the table
    setTabOrder(d->search, d->autoScroll);
    setTabOrder(d->autoScroll, d->exportBtn);
    setTabOrder(d->exportBtn, d->clearBtn);
    setTabOrder(d->clearBtn, d->table);
}

EventLogView::~EventLogView() = default;

void EventLogView::addEvent(const lp::AnalysisEvent& e) {
    Row r;
    r.wall = e.wallclock;
    r.pts = e.pts;
    r.type = (int)e.type;
    r.typeName = QString::fromLatin1(lp::toString(e.type));
    r.title = QString::fromStdString(e.title);
    r.detail = QString::fromStdString(e.detail);
    if (!e.data.is_null()) {
        r.json = QString::fromStdString(e.data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
        if (e.type == lp::EventType::TsError && e.data.is_object())
            if (auto it = e.data.find("check"); it != e.data.end() && it->is_string()) r.check = QString::fromStdString(it->get<std::string>());
    }
    r.hay = (r.title + ' ' + r.detail + ' ' + r.typeName + ' ' + typeTag(r.type)).toLower();
    d->model->append(std::move(r));
    d->dirty = true;
}

void EventLogView::clear() {
    d->hideDetail();
    d->model->clearAll();
    d->refreshChips();
    d->updateCount();
}

void EventLogView::setCheckFilter(const QString& checkName) {
    d->proxy->check = checkName;
    d->refreshFilter();
}

void EventLogView::setTypeFilter(int t) {
    d->proxy->typeMask = (t >= 0 && t < kNumTypes) ? (1u << t) : 0;
    d->refreshFilter();
}

void EventLogView::clearFilters() {
    d->proxy->typeMask = 0;
    d->proxy->check.clear();
    d->search->clear();   // triggers refresh
    d->refreshFilter();
}

QString EventLogView::toCsv() const {
    QString out = QStringLiteral("wallclock,pts,type,title,detail\n");
    for (const Row& r : d->model->rows) {
        out += QString::number(r.wall, 'f', 3) + ',' + (std::isnan(r.pts) ? QString() : QString::number(r.pts, 'f', 3)) + ',' +
               PanelViews::csvEscape(r.typeName) + ',' + PanelViews::csvEscape(r.title) + ',' + PanelViews::csvEscape(r.detail) + '\n';
    }
    return out;
}
