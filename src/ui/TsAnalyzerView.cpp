#include "TsAnalyzerView.h"
#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <map>
#include "panel_common.h"

namespace {

class NumItem : public QTableWidgetItem {
public:
    NumItem(const QString& text, double v) : QTableWidgetItem(text) { setData(Qt::UserRole, v); setTextAlignment(Qt::AlignRight | Qt::AlignVCenter); }
    bool operator<(const QTableWidgetItem& o) const override {
        QVariant a = data(Qt::UserRole), b = o.data(Qt::UserRole);
        if (a.isValid() && b.isValid()) return a.toDouble() < b.toDouble();
        return QTableWidgetItem::operator<(o);
    }
};

class Lamp : public QWidget {
public:
    explicit Lamp(QWidget* p = nullptr) : QWidget(p) { setFixedSize(12, 12); }
    QColor color = panel::cGray();
    void set(QColor c) { if (c != color) { color = c; update(); } }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
        QRadialGradient g(r.center() - QPointF(1.5, 1.5), r.width());
        g.setColorAt(0, color.lighter(160));
        g.setColorAt(0.6, color);
        g.setColorAt(1, color.darker(160));
        p.setPen(QPen(color.darker(200), 1));
        p.setBrush(g);
        p.drawEllipse(r);
    }
};

struct Check {
    const char* name;
    uint64_t lp::Tr101290Counters::*field;
    int prio;
    const char* tip;
};
const Check kChecks[] = {
    {"TS_sync_loss", &lp::Tr101290Counters::tsSyncLoss, 1, "1.1 TS sync loss"},
    {"Sync_byte_error", &lp::Tr101290Counters::syncByteError, 1, "1.2 Sync byte error"},
    {"PAT_error", &lp::Tr101290Counters::patError, 1, "1.3 PAT error (repetition > 0.5 s, scrambled, table id)"},
    {"Continuity_count_error", &lp::Tr101290Counters::continuityCountError, 1, "1.4 Continuity count error"},
    {"PMT_error", &lp::Tr101290Counters::pmtError, 1, "1.5 PMT error"},
    {"PID_error", &lp::Tr101290Counters::pidError, 1, "1.6 PID error (referred PID missing)"},
    {"Transport_error", &lp::Tr101290Counters::transportError, 2, "2.1 Transport error indicator"},
    {"CRC_error", &lp::Tr101290Counters::crcError, 2, "2.2 CRC error"},
    {"PCR_repetition_error", &lp::Tr101290Counters::pcrRepetitionError, 2, "2.3a PCR repetition > 40 ms"},
    {"PCR_discontinuity_error", &lp::Tr101290Counters::pcrDiscontinuityError, 2, "2.3b PCR discontinuity"},
    {"PCR_accuracy_error", &lp::Tr101290Counters::pcrAccuracyError, 2, "2.4 PCR accuracy (+-500 ns)"},
    {"PTS_error", &lp::Tr101290Counters::ptsError, 2, "2.5 PTS repetition > 700 ms"},
    {"CAT_error", &lp::Tr101290Counters::catError, 2, "2.6 CAT error"},
};
constexpr int kNumChecks = sizeof(kChecks) / sizeof(kChecks[0]);

QString hexDump(const QByteArray& b) {
    QString out;
    for (int i = 0; i < b.size(); i += 16) {
        out += QString("%1  ").arg(i, 4, 16, QChar('0'));
        QString asc;
        for (int j = 0; j < 16; ++j) {
            if (i + j < b.size()) {
                uchar c = uchar(b[i + j]);
                out += QString("%1 ").arg(c, 2, 16, QChar('0'));
                asc += (c >= 32 && c < 127) ? QChar(c) : QChar('.');
            } else out += "   ";
            if (j == 7) out += " ";
        }
        out += " |" + asc + "|\n";
    }
    return out;
}

void fillTree(QTreeWidgetItem* parent, const QString& key, const nlohmann::json& j) {
    auto* it = new QTreeWidgetItem(parent);
    it->setText(0, key);
    if (j.is_object()) {
        it->setText(1, QString("{%1}").arg(j.size()));
        for (auto& kv : j.items()) fillTree(it, QString::fromStdString(kv.key()), kv.value());
    } else if (j.is_array()) {
        it->setText(1, QString("[%1]").arg(j.size()));
        int i = 0;
        for (auto& v : j) fillTree(it, QString("[%1]").arg(i++), v);
    } else {
        QString v;
        if (j.is_string()) v = QString::fromStdString(j.get<std::string>());
        else if (j.is_boolean()) v = j.get<bool>() ? "true" : "false";
        else if (j.is_null()) v = "null";
        else v = QString::fromStdString(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        it->setText(1, v);
        it->setForeground(1, j.is_string() ? panel::cGreen() : j.is_boolean() ? panel::cPurple() : panel::cCyan());
    }
}

bool findHex(const nlohmann::json& j, QByteArray& out, int depth = 0) {
    if (depth > 8) return false;
    if (j.is_object()) {
        for (auto& kv : j.items()) {
            QString k = QString::fromStdString(kv.key()).toLower();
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

} // namespace

struct TsAnalyzerView::Impl {
    TsAnalyzerView* q = nullptr;
    QLabel *totalLbl = nullptr, *tsidLbl = nullptr, *pktLbl = nullptr;
    QTableWidget *progTable = nullptr, *pidTable = nullptr;
    Lamp* lamps[kNumChecks] = {};
    QLabel* counts[kNumChecks] = {};
    QLabel *jitterLbl = nullptr, *intervalLbl = nullptr;
    QTreeWidget *scteList = nullptr, *jsonTree = nullptr;
    QPlainTextEdit* hex = nullptr;
    QPushButton* copyBtn = nullptr;
    QLabel* detailTitle = nullptr;

    QElapsedTimer clock;
    bool haveBaseline = false;
    uint64_t last[kNumChecks] = {};
    qint64 lastIncrease[kNumChecks];

    void updateLamps(const lp::Tr101290Counters& tr) {
        qint64 now = clock.elapsed();
        for (int i = 0; i < kNumChecks; ++i) {
            uint64_t v = tr.*(kChecks[i].field);
            if (haveBaseline && v > last[i]) lastIncrease[i] = now;
            last[i] = v;
            QColor c;
            if (lastIncrease[i] >= 0 && now - lastIncrease[i] < 5000) c = panel::cRed();
            else if (v > 0) c = panel::cAmber();
            else c = panel::cGreen();
            lamps[i]->set(c);
            counts[i]->setText(QString::number(v));
            counts[i]->setStyleSheet(v > 0 ? QString("color:%1;font-weight:bold;").arg(c.name()) : QString());
        }
        haveBaseline = true;
    }

    void showEvent(QTreeWidgetItem* it) {
        jsonTree->clear();
        hex->clear();
        copyBtn->setEnabled(false);
        if (!it) { detailTitle->setText(tr("Select an event to see the decoded tree")); return; }
        detailTitle->setText(it->text(0) + "  -  " + it->data(1, Qt::ToolTipRole).toString());
        QString js = it->data(0, Qt::UserRole).toString();
        nlohmann::json j = nlohmann::json::parse(js.toStdString(), nullptr, false);
        if (j.is_discarded() || j.is_null()) {
            auto* n = new QTreeWidgetItem(jsonTree);
            n->setText(0, tr("(no decoded data)"));
            hex->setPlainText(tr("(no raw data)"));
            return;
        }
        copyBtn->setEnabled(true);
        if (j.is_object()) for (auto& kv : j.items()) fillTree(jsonTree->invisibleRootItem(), QString::fromStdString(kv.key()), kv.value());
        else fillTree(jsonTree->invisibleRootItem(), "data", j);
        jsonTree->expandAll();
        jsonTree->resizeColumnToContents(0);
        QByteArray raw;
        if (findHex(j, raw)) hex->setPlainText(hexDump(raw));
        else hex->setPlainText(tr("(no raw section bytes in event data)"));
    }
    static QString tr(const char* s) { return QCoreApplication::translate("TsAnalyzerView", s); }
};

TsAnalyzerView::TsAnalyzerView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    d->clock.start();
    for (auto& v : d->lastIncrease) v = -1;
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    auto* split = new QSplitter(Qt::Horizontal);
    root->addWidget(split);

    auto styleTable = [](QTableWidget* t) {
        t->setSelectionBehavior(QAbstractItemView::SelectRows);
        t->setSelectionMode(QAbstractItemView::SingleSelection);
        t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        t->verticalHeader()->setVisible(false);
        t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 6);
        t->setAlternatingRowColors(true);
        t->setShowGrid(false);
        t->setFont(panel::monoFont(-1));
        t->horizontalHeader()->setStretchLastSection(true);
        t->horizontalHeader()->setFont(panel::uiFont(-1));
    };

    // ---- left: programs + pids
    auto* left = new QWidget;
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    auto* hdr = new QHBoxLayout;
    d->totalLbl = new QLabel("0.000 Mb/s");
    QFont bf = panel::monoFont(4); bf.setBold(true);
    d->totalLbl->setFont(bf);
    d->tsidLbl = new QLabel;
    d->pktLbl = new QLabel;
    hdr->addWidget(new QLabel(tr("Total")));
    hdr->addWidget(d->totalLbl);
    hdr->addSpacing(12);
    hdr->addWidget(d->tsidLbl);
    hdr->addStretch(1);
    lv->addLayout(hdr);
    d->pktLbl->setFont(panel::uiFont(-1));
    d->pktLbl->setEnabled(false);
    lv->addWidget(d->pktLbl);

    d->progTable = new QTableWidget(0, 6);
    d->progTable->setHorizontalHeaderLabels({tr("Prog"), tr("Service"), tr("Provider"), tr("PMT"), tr("PCR"), tr("PIDs")});
    styleTable(d->progTable);
    d->progTable->setMaximumHeight(90);
    d->progTable->setMinimumHeight(60);
    d->progTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    d->progTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    lv->addWidget(d->progTable);

    d->pidTable = new QTableWidget(0, 10);
    d->pidTable->setHorizontalHeaderLabels({tr("PID"), tr("Kind"), tr("Codec"), tr("Prog"), tr("Packets"), tr("Mb/s"), tr("CC err"), tr("TEI"), tr("Scr"), tr("PCR")});
    styleTable(d->pidTable);
    d->pidTable->setSortingEnabled(true);
    d->pidTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    d->pidTable->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
    lv->addWidget(d->pidTable, 1);
    split->addWidget(left);

    // ---- right
    auto* rsplit = new QSplitter(Qt::Vertical);
    auto* tr101 = new QGroupBox(tr("TR 101 290"));
    auto* tg = new QGridLayout(tr101);
    tg->setVerticalSpacing(2);
    tg->setHorizontalSpacing(6);
    int rowP[3] = {0, 0, 0};
    auto head = [&](int col, const QString& s) {
        auto* l = new QLabel(s);
        QFont f = panel::uiFont(-1); f.setBold(true);
        l->setFont(f);
        tg->addWidget(l, 0, col * 3, 1, 3);
    };
    head(0, tr("Priority 1"));
    head(1, tr("Priority 2"));
    for (int i = 0; i < kNumChecks; ++i) {
        int col = kChecks[i].prio - 1;
        int r = 1 + rowP[col]++;
        d->lamps[i] = new Lamp;
        auto* nm = new QLabel(kChecks[i].name);
        nm->setFont(panel::monoFont(-1));
        nm->setToolTip(kChecks[i].tip);
        d->counts[i] = new QLabel("0");
        d->counts[i]->setFont(panel::monoFont(-1));
        d->counts[i]->setAlignment(Qt::AlignRight);
        d->counts[i]->setMinimumWidth(48);
        tg->addWidget(d->lamps[i], r, col * 3);
        tg->addWidget(nm, r, col * 3 + 1);
        tg->addWidget(d->counts[i], r, col * 3 + 2);
    }
    tg->setColumnStretch(1, 1);
    tg->setColumnStretch(4, 1);
    tg->setColumnMinimumWidth(3, 16);
    int br = 1 + std::max(rowP[0], rowP[1]);
    d->jitterLbl = new QLabel;
    d->intervalLbl = new QLabel;
    d->jitterLbl->setFont(panel::monoFont(-1));
    d->intervalLbl->setFont(panel::monoFont(-1));
    tg->addWidget(d->jitterLbl, br, 0, 1, 3);
    tg->addWidget(d->intervalLbl, br, 3, 1, 3);
    tg->setRowStretch(br + 1, 1);
    rsplit->addWidget(tr101);

    auto* scteBox = new QGroupBox(tr("SCTE-35"));
    auto* sv = new QVBoxLayout(scteBox);
    auto* ssplit = new QSplitter(Qt::Vertical);
    d->scteList = new QTreeWidget;
    d->scteList->setColumnCount(5);
    d->scteList->setHeaderLabels({tr("Time"), tr("Command"), tr("Event ID"), tr("Out/In"), tr("Duration")});
    d->scteList->setRootIsDecorated(false);
    d->scteList->setAlternatingRowColors(true);
    d->scteList->setFont(panel::monoFont(-1));
    d->scteList->setMinimumHeight(60);
    ssplit->addWidget(d->scteList);

    auto* detail = new QWidget;
    auto* dv = new QVBoxLayout(detail);
    dv->setContentsMargins(0, 0, 0, 0);
    auto* dh = new QHBoxLayout;
    d->detailTitle = new QLabel(tr("Select an event to see the decoded tree"));
    d->detailTitle->setFont(panel::uiFont(-1));
    d->copyBtn = new QPushButton(tr("Copy JSON"));
    d->copyBtn->setEnabled(false);
    dh->addWidget(d->detailTitle, 1);
    dh->addWidget(d->copyBtn);
    dv->addLayout(dh);
    auto* dsplit = new QSplitter(Qt::Horizontal);
    d->jsonTree = new QTreeWidget;
    d->jsonTree->setColumnCount(2);
    d->jsonTree->setHeaderLabels({tr("Field"), tr("Value")});
    d->jsonTree->setFont(panel::monoFont(-1));
    d->jsonTree->setAlternatingRowColors(true);
    dsplit->addWidget(d->jsonTree);
    d->hex = new QPlainTextEdit;
    d->hex->setReadOnly(true);
    d->hex->setFont(panel::monoFont(-1));
    d->hex->setLineWrapMode(QPlainTextEdit::NoWrap);
    dsplit->addWidget(d->hex);
    dsplit->setStretchFactor(0, 3);
    dsplit->setStretchFactor(1, 2);
    dv->addWidget(dsplit, 1);
    ssplit->addWidget(detail);
    ssplit->setStretchFactor(0, 1);
    ssplit->setStretchFactor(1, 2);
    sv->addWidget(ssplit);
    rsplit->addWidget(scteBox);
    rsplit->setStretchFactor(0, 0);
    rsplit->setStretchFactor(1, 1);
    split->addWidget(rsplit);
    split->setStretchFactor(0, 5);
    split->setStretchFactor(1, 4);
    split->setSizes({640, 560});

    connect(d->scteList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) { d->showEvent(cur); });
    connect(d->copyBtn, &QPushButton::clicked, this, [this] {
        auto* it = d->scteList->currentItem();
        if (!it) return;
        auto j = nlohmann::json::parse(it->data(0, Qt::UserRole).toString().toStdString(), nullptr, false);
        if (!j.is_discarded()) QApplication::clipboard()->setText(QString::fromStdString(j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace)));
    });
    clear();
}

TsAnalyzerView::~TsAnalyzerView() = default;

void TsAnalyzerView::setSnapshot(const lp::TsSnapshot& s) {
    d->totalLbl->setText(QString("%1 Mb/s").arg(panel::fmtMbps(s.totalBitrateBps, 3)));
    d->tsidLbl->setText(s.transportStreamId >= 0 ? QString("TSID %1 (0x%2)").arg(s.transportStreamId).arg(s.transportStreamId, 4, 16, QChar('0')) : QString());
    d->pktLbl->setText(QString("%1 packets  |  %2 SCTE-35 sections").arg(s.totalPackets).arg(s.scte35Sections));

    // programs
    d->progTable->setRowCount((int)s.programs.size());
    for (int r = 0; r < (int)s.programs.size(); ++r) {
        const auto& p = s.programs[r];
        auto set = [&](int c, const QString& t) { d->progTable->setItem(r, c, new QTableWidgetItem(t)); };
        set(0, QString::number(p.number));
        set(1, QString::fromStdString(p.serviceName));
        set(2, QString::fromStdString(p.provider));
        auto pidTxt = [](int pid) { return pid < 0 ? QStringLiteral("-") : QString("0x%1 (%2)").arg(pid, 4, 16, QChar('0')).arg(pid); };
        set(3, pidTxt(p.pmtPid));
        set(4, pidTxt(p.pcrPid));
        set(5, QString::number(p.pids.size()));
    }

    // PID table (preserve selection + sort)
    int selPid = -1;
    if (auto* cur = d->pidTable->currentItem()) selPid = d->pidTable->item(cur->row(), 0)->data(Qt::UserRole).toInt();
    QHeaderView* hv = d->pidTable->horizontalHeader();
    int sortCol = hv->sortIndicatorSection();
    Qt::SortOrder order = hv->sortIndicatorOrder();
    d->pidTable->setSortingEnabled(false);
    d->pidTable->setRowCount((int)s.pids.size());
    int selRow = -1;
    QColor red = panel::cRed(), amber = panel::cAmber();
    for (int r = 0; r < (int)s.pids.size(); ++r) {
        const auto& p = s.pids[r];
        auto num = [&](int c, uint64_t v, const QString& text, bool bad, QColor col) {
            auto* it = new NumItem(text, double(v));
            if (bad) { it->setForeground(Qt::white); it->setBackground(col); }
            d->pidTable->setItem(r, c, it);
        };
        auto txt = [&](int c, const QString& t) { d->pidTable->setItem(r, c, new QTableWidgetItem(t)); };
        auto* pidItem = new NumItem(QString("0x%1  %2").arg(p.pid, 4, 16, QChar('0')).arg(p.pid), p.pid);
        pidItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        d->pidTable->setItem(r, 0, pidItem);
        txt(1, QString::fromStdString(p.kind));
        txt(2, QString::fromStdString(p.codec));
        num(3, p.program < 0 ? 0 : p.program, p.program < 0 ? QStringLiteral("-") : QString::number(p.program), false, red);
        num(4, p.packets, QString::number(p.packets), false, red);
        num(5, uint64_t(p.bitrateBps), panel::fmtMbps(p.bitrateBps, 3), false, red);
        num(6, p.ccErrors, QString::number(p.ccErrors), p.ccErrors > 0, red);
        num(7, p.teiErrors, QString::number(p.teiErrors), p.teiErrors > 0, red);
        num(8, p.scrambled, p.scrambled ? "yes" : "", p.scrambled, amber);
        num(9, p.hasPcr, p.hasPcr ? "PCR" : "", false, red);
        if (p.kind == "null") for (int c = 0; c < 10; ++c) if (auto* it = d->pidTable->item(r, c)) it->setForeground(panel::cGray());
        if ((int)p.pid == selPid) selRow = r;
    }
    d->pidTable->setSortingEnabled(true);
    d->pidTable->sortByColumn(sortCol, order);
    if (selPid >= 0) {
        for (int r = 0; r < d->pidTable->rowCount(); ++r)
            if (d->pidTable->item(r, 0)->data(Qt::UserRole).toInt() == selPid) { d->pidTable->selectRow(r); break; }
    }
    (void)selRow;

    d->updateLamps(s.tr);
    QString jc = QString("PCR jitter max: %1 ns").arg(s.pcrJitterMaxNs, 0, 'f', 0);
    d->jitterLbl->setText(jc);
    d->jitterLbl->setStyleSheet(s.pcrJitterMaxNs > 500 ? QString("color:%1;").arg(red.name()) : QString());
    d->intervalLbl->setText(QString("PCR interval max: %1 ms").arg(s.pcrIntervalMaxMs, 0, 'f', 1));
    d->intervalLbl->setStyleSheet(s.pcrIntervalMaxMs > 40 ? QString("color:%1;").arg(red.name()) : QString());
}

void TsAnalyzerView::addEvent(const lp::AnalysisEvent& e) {
    if (e.type != lp::EventType::Scte35) return;
    auto info = panel::parseScte(e);
    auto* it = new QTreeWidgetItem(d->scteList);
    it->setText(0, panel::fmtTime(e.pts, 2));
    it->setText(1, info.command);
    it->setText(2, info.eventId.isEmpty() ? QStringLiteral("-") : info.eventId);
    it->setText(3, info.dir == panel::ScteInfo::Out ? "OUT" : info.dir == panel::ScteInfo::In ? "IN" : "-");
    it->setText(4, panel::fmtDur(info.dur));
    if (info.dir == panel::ScteInfo::Out) it->setForeground(3, panel::cCoral());
    else if (info.dir == panel::ScteInfo::In) it->setForeground(3, panel::cGreen());
    it->setData(0, Qt::UserRole, e.data.is_null() ? QString() : QString::fromStdString(e.data.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)));
    it->setToolTip(0, QString::fromStdString(e.title));
    // keep a copy of the title for the detail header (stored in col 1 tooltip too)
    it->setText(1, info.command);
    it->setData(1, Qt::ToolTipRole, QString::fromStdString(e.title));
    while (d->scteList->topLevelItemCount() > 5000) delete d->scteList->takeTopLevelItem(0);
    if (!d->scteList->currentItem()) d->scteList->setCurrentItem(it);
    d->scteList->scrollToItem(it);
}

void TsAnalyzerView::clear() {
    d->progTable->setRowCount(0);
    d->pidTable->setRowCount(0);
    d->scteList->clear();
    d->showEvent(nullptr);
    d->haveBaseline = false;
    for (int i = 0; i < kNumChecks; ++i) { d->last[i] = 0; d->lastIncrease[i] = -1; d->lamps[i]->set(panel::cGray()); d->counts[i]->setText("-"); d->counts[i]->setStyleSheet({}); }
    d->totalLbl->setText("0.000 Mb/s");
    d->tsidLbl->clear();
    d->pktLbl->clear();
    d->jitterLbl->setText("PCR jitter max: -");
    d->intervalLbl->setText("PCR interval max: -");
    d->jitterLbl->setStyleSheet({});
    d->intervalLbl->setStyleSheet({});
}
