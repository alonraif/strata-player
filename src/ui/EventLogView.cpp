#include "EventLogView.h"
#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <deque>
#include "panel_common.h"

namespace {
constexpr int kMaxRows = 50000;

struct Row {
    double wall = 0, pts = NAN;
    int type = 0;
    QString typeName, title, detail, json;
};

class LogModel : public QAbstractTableModel {
public:
    std::deque<Row> rows;
    int rowCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : (int)rows.size(); }
    int columnCount(const QModelIndex& p = {}) const override { return p.isValid() ? 0 : 4; }
    QVariant headerData(int s, Qt::Orientation o, int role) const override {
        if (o == Qt::Horizontal && role == Qt::DisplayRole) {
            static const char* h[] = {"Wallclock", "PTS", "Type", "Title"};
            return QString(h[s]);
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
            case 2: return r.typeName;
            case 3: return r.title;
            }
            break;
        case Qt::ForegroundRole: {
            QColor c = panel::typeColor(lp::EventType(r.type));
            if (idx.column() == 2) return c;
            if (r.type == (int)lp::EventType::Error || r.type == (int)lp::EventType::TsError) return c.lighter(120);
            if (r.type == (int)lp::EventType::Warning) return c;
            break;
        }
        case Qt::BackgroundRole:
            if (r.type == (int)lp::EventType::Error || r.type == (int)lp::EventType::TsError) return QColor(229, 72, 77, 28);
            if (r.type == (int)lp::EventType::Warning) return QColor(240, 180, 41, 22);
            break;
        case Qt::TextAlignmentRole:
            if (idx.column() < 2) return int(Qt::AlignRight | Qt::AlignVCenter);
            break;
        case Qt::FontRole:
            if (idx.column() < 2) return panel::monoFont(-1);
            break;
        case Qt::UserRole: return r.type;
        case Qt::UserRole + 1: return r.title + " " + r.detail + " " + r.typeName;
        }
        return {};
    }
    void append(Row r) {
        int over = int(rows.size()) + 1 - kMaxRows;
        if (over > 0) {
            beginRemoveRows({}, 0, over - 1);
            for (int i = 0; i < over; ++i) rows.pop_front();
            endRemoveRows();
        }
        beginInsertRows({}, (int)rows.size(), (int)rows.size());
        rows.push_back(std::move(r));
        endInsertRows();
    }
    void clearAll() { beginResetModel(); rows.clear(); endResetModel(); }
};

class LogProxy : public QSortFilterProxyModel {
public:
    int typeFilter = -1;
    QString text;
    void refresh() { invalidateFilter(); }
protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        auto* m = sourceModel();
        QModelIndex i = m->index(row, 0, parent);
        if (typeFilter >= 0 && m->data(i, Qt::UserRole).toInt() != typeFilter) return false;
        if (!text.isEmpty() && !m->data(i, Qt::UserRole + 1).toString().contains(text, Qt::CaseInsensitive)) return false;
        return true;
    }
};

QString csvEscape(const QString& s) {
    if (s.contains(',') || s.contains('"') || s.contains('\n') || s.contains('\r')) {
        QString t = s;
        t.replace('"', "\"\"");
        return '"' + t + '"';
    }
    return s;
}
} // namespace

struct EventLogView::Impl {
    EventLogView* q = nullptr;
    LogModel* model = nullptr;
    LogProxy* proxy = nullptr;
    QTableView* table = nullptr;
    QComboBox* typeBox = nullptr;
    QLineEdit* filter = nullptr;
    QCheckBox* autoScroll = nullptr;
    QLabel* count = nullptr;
    QTimer* scrollTimer = nullptr;
    bool scrollPending = false;

    void updateCount() {
        count->setText(QString("%1 / %2").arg(proxy->rowCount()).arg(model->rowCount()));
    }

    void showDetail(const QModelIndex& pidx) {
        QModelIndex si = proxy->mapToSource(pidx);
        if (!si.isValid()) return;
        const Row& r = model->rows[si.row()];
        QDialog dlg(q);
        dlg.setWindowTitle(QString("%1  -  %2").arg(r.typeName, r.title));
        dlg.resize(640, 480);
        auto* v = new QVBoxLayout(&dlg);
        auto* head = new QLabel(QString("<b>%1</b><br>wallclock %2 &nbsp; pts %3<br>%4")
                                    .arg(r.title.toHtmlEscaped(), panel::fmtTime(r.wall, 3),
                                         std::isnan(r.pts) ? "-" : panel::fmtTime(r.pts, 3), r.detail.toHtmlEscaped().replace("\n", "<br>")));
        head->setWordWrap(true);
        head->setTextInteractionFlags(Qt::TextSelectableByMouse);
        v->addWidget(head);
        auto* te = new QPlainTextEdit;
        te->setReadOnly(true);
        te->setFont(panel::monoFont(-1));
        te->setLineWrapMode(QPlainTextEdit::NoWrap);
        te->setPlainText(r.json.isEmpty() ? QObject::tr("(no data)") : r.json);
        v->addWidget(te, 1);
        auto* h = new QHBoxLayout;
        auto* copy = new QPushButton(QObject::tr("Copy JSON"));
        copy->setEnabled(!r.json.isEmpty());
        QObject::connect(copy, &QPushButton::clicked, &dlg, [&] { QApplication::clipboard()->setText(r.json); });
        auto* close = new QPushButton(QObject::tr("Close"));
        QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
        h->addStretch(1); h->addWidget(copy); h->addWidget(close);
        v->addLayout(h);
        dlg.exec();
    }
};

EventLogView::EventLogView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(4, 4, 4, 4);
    auto* bar = new QHBoxLayout;
    d->typeBox = new QComboBox;
    d->typeBox->addItem(tr("All types"), -1);
    for (int t = (int)lp::EventType::Info; t <= (int)lp::EventType::Recording; ++t) d->typeBox->addItem(lp::toString(lp::EventType(t)), t);
    d->filter = new QLineEdit;
    d->filter->setPlaceholderText(tr("Filter text..."));
    d->filter->setClearButtonEnabled(true);
    d->autoScroll = new QCheckBox(tr("Auto-scroll"));
    d->autoScroll->setChecked(true);
    auto* clearBtn = new QPushButton(tr("Clear"));
    auto* exportBtn = new QPushButton(tr("Export CSV..."));
    d->count = new QLabel;
    d->count->setEnabled(false);
    bar->addWidget(d->typeBox);
    bar->addWidget(d->filter, 1);
    bar->addWidget(d->autoScroll);
    bar->addWidget(d->count);
    bar->addWidget(clearBtn);
    bar->addWidget(exportBtn);
    v->addLayout(bar);

    d->model = new LogModel;
    d->model->setParent(this);
    d->proxy = new LogProxy;
    d->proxy->setParent(this);
    d->proxy->setSourceModel(d->model);
    d->table = new QTableView;
    d->table->setModel(d->proxy);
    d->table->setSelectionBehavior(QAbstractItemView::SelectRows);
    d->table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    d->table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    d->table->setShowGrid(false);
    d->table->setAlternatingRowColors(true);
    d->table->verticalHeader()->setVisible(false);
    d->table->verticalHeader()->setDefaultSectionSize(d->table->fontMetrics().height() + 6);
    d->table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    d->table->horizontalHeader()->setStretchLastSection(true);
    d->table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    d->table->setColumnWidth(0, 96);
    d->table->setColumnWidth(1, 96);
    d->table->setColumnWidth(2, 110);
    d->table->setWordWrap(false);
    v->addWidget(d->table, 1);

    d->scrollTimer = new QTimer(this);
    d->scrollTimer->setInterval(100);
    connect(d->scrollTimer, &QTimer::timeout, this, [this] {
        if (!d->scrollPending) return;
        d->scrollPending = false;
        d->updateCount();
        if (d->autoScroll->isChecked()) d->table->scrollToBottom();
    });
    d->scrollTimer->start();

    connect(d->typeBox, &QComboBox::currentIndexChanged, this, [this] {
        d->proxy->typeFilter = d->typeBox->currentData().toInt();
        d->proxy->refresh();
        d->updateCount();
    });
    connect(d->filter, &QLineEdit::textChanged, this, [this](const QString& t) {
        d->proxy->text = t.trimmed();
        d->proxy->refresh();
        d->updateCount();
    });
    connect(clearBtn, &QPushButton::clicked, this, [this] { clear(); });
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        QString fn = QFileDialog::getSaveFileName(this, tr("Export event log"), "events.csv", tr("CSV (*.csv)"));
        if (fn.isEmpty()) return;
        QFile f(fn);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QMessageBox::warning(this, tr("Export"), tr("Cannot write %1").arg(fn));
            return;
        }
        f.write(toCsv().toUtf8());
    });
    connect(d->table, &QTableView::doubleClicked, this, [this](const QModelIndex& i) { d->showDetail(i); });
    d->updateCount();
}

EventLogView::~EventLogView() = default;

void EventLogView::addEvent(const lp::AnalysisEvent& e) {
    Row r;
    r.wall = e.wallclock;
    r.pts = e.pts;
    r.type = (int)e.type;
    r.typeName = lp::toString(e.type);
    r.title = QString::fromStdString(e.title);
    r.detail = QString::fromStdString(e.detail);
    if (!e.data.is_null()) r.json = QString::fromStdString(e.data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace));
    d->model->append(std::move(r));
    d->scrollPending = true;
}

void EventLogView::clear() {
    d->model->clearAll();
    d->updateCount();
}

QString EventLogView::toCsv() const {
    QString out = QStringLiteral("wallclock,pts,type,title,detail\n");
    for (const Row& r : d->model->rows) {
        out += QString::number(r.wall, 'f', 3) + ',' + (std::isnan(r.pts) ? QString() : QString::number(r.pts, 'f', 3)) + ',' +
               csvEscape(r.typeName) + ',' + csvEscape(r.title) + ',' + csvEscape(r.detail) + '\n';
    }
    return out;
}
