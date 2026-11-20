#include "PanelViews.h"
#include <QApplication>
#include <QFile>
#include <QFileDialog>
#include <QFontMetricsF>
#include <QHeaderView>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QShortcut>
#include <QTableView>
#include <cmath>
#include <QClipboard>
#include <algorithm>
#include <map>
#include "theme/Theme.h"

namespace PanelViews {

QColor readable(const QColor& c, const QColor& bg) {
    if (Theme::contrastRatio(c, bg) >= 4.5) return c;
    const QColor fg = Theme::tok().fg;
    for (double t = 0.15; t <= 1.0; t += 0.15) {
        const QColor m = Theme::mix(c, fg, t);
        if (Theme::contrastRatio(m, bg) >= 4.5) return m;
    }
    return fg;
}

QSizeF tagSize(const QString& text, const QFont& font) {
    QFontMetricsF fm(font);
    return {std::ceil(fm.horizontalAdvance(text)) + 12, std::ceil(fm.height()) + 2};
}

QRectF paintTag(QPainter* p, const QPointF& topLeft, const QString& text, const QColor& c, const QFont& font,
                const QColor& base, qreal maxWidth) {
    QFontMetricsF fm(font);
    QString t = text;
    QSizeF sz = tagSize(t, font);
    if (maxWidth > 0 && sz.width() > maxWidth) {
        t = fm.elidedText(text, Qt::ElideRight, maxWidth - 12);
        sz.setWidth(maxWidth);
    }
    const QRectF r(topLeft, sz);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QColor fill = Theme::mix(base, c, 0.18);
    const QColor border = Theme::mix(base, c, 0.45);
    QPainterPath path;
    path.addRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), Theme::rSm, Theme::rSm);
    p->fillPath(path, fill);
    p->setPen(QPen(border, 1));
    p->drawPath(path);
    p->setFont(font);
    p->setPen(readable(c, fill));
    p->drawText(r, Qt::AlignCenter, t);
    p->restore();
    return r;
}

QString csvEscape(const QString& s) {
    if (s.contains(',') || s.contains('"') || s.contains('\n') || s.contains('\r')) {
        QString t = s;
        t.replace('"', "\"\"");
        return '"' + t + '"';
    }
    return s;
}

static QString cellText(const QModelIndex& i) {
    QString s = i.data(Qt::DisplayRole).toString();
    s.replace('\t', ' ').replace('\n', ' ').replace('\r', ' ');
    return s;
}

static QList<int> visualColumns(QAbstractItemView* v) {
    QList<int> cols;
    if (auto* tv = qobject_cast<QTableView*>(v)) {
        QHeaderView* h = tv->horizontalHeader();
        for (int vi = 0; vi < h->count(); ++vi) {
            int l = h->logicalIndex(vi);
            if (!h->isSectionHidden(l)) cols << l;
        }
    } else {
        for (int c = 0; c < v->model()->columnCount(); ++c) cols << c;
    }
    return cols;
}

QString selectionToTsv(QAbstractItemView* v, bool header) {
    if (!v || !v->model() || !v->selectionModel()) return {};
    QModelIndexList sel = v->selectionModel()->selectedIndexes();
    if (sel.isEmpty()) return {};
    std::map<int, bool> rows;
    for (const auto& i : sel) rows[i.row()] = true;
    const QList<int> cols = visualColumns(v);
    QString out;
    if (header) {
        QStringList h;
        for (int c : cols) h << v->model()->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        out += h.join('\t') + '\n';
    }
    for (auto& [row, _] : rows) {
        QStringList cells;
        for (int c : cols) cells << cellText(v->model()->index(row, c));
        out += cells.join('\t') + '\n';
    }
    return out;
}

QString viewToCsv(QAbstractItemView* v) {
    if (!v || !v->model()) return {};
    const QList<int> cols = visualColumns(v);
    QString out;
    QStringList h;
    for (int c : cols) h << csvEscape(v->model()->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString());
    out += h.join(',') + '\n';
    for (int r = 0; r < v->model()->rowCount(); ++r) {
        QStringList cells;
        for (int c : cols) cells << csvEscape(v->model()->index(r, c).data(Qt::DisplayRole).toString());
        out += cells.join(',') + '\n';
    }
    return out;
}

void installCopyShortcut(QAbstractItemView* v) {
    auto* sc = new QShortcut(QKeySequence::Copy, v);
    sc->setContext(Qt::WidgetShortcut);
    QObject::connect(sc, &QShortcut::activated, v, [v] {
        const QString t = selectionToTsv(v);
        if (!t.isEmpty()) QApplication::clipboard()->setText(t);
    });
}

QString saveTextFile(QWidget* parent, const QString& caption, const QString& defaultName, const QString& filter,
                     const QString& text) {
    const QString fn = QFileDialog::getSaveFileName(parent, caption, defaultName, filter);
    if (fn.isEmpty()) return {};
    QFile f(fn);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(parent, caption, QObject::tr("Cannot write %1").arg(fn));
        return {};
    }
    f.write(text.toUtf8());
    return fn;
}

// ---- JsonTree ------------------------------------------------------------------------------------------
namespace {
enum JKind { JStr = 0, JNum, JBool, JNull, JCont };
constexpr int kKindRole = Qt::UserRole + 40;

QColor kindColor(int k) {
    const auto& t = Theme::tok();
    switch (k) {
    case JStr: return readable(t.ok, t.bg2);
    case JNum: return readable(t.cyan, t.bg2);
    case JBool: return readable(t.purple, t.bg2);
    case JNull: return t.fgDim;
    default: return t.fgMuted;
    }
}

void fillTree(QTreeWidgetItem* parent, const QString& key, const nlohmann::json& j, int depth = 0) {
    auto* it = new QTreeWidgetItem(parent);
    it->setText(0, key);
    if (j.is_object()) {
        it->setText(1, QString("{%1}").arg(j.size()));
        it->setData(1, kKindRole, JCont);
        if (depth < 16) for (auto& kv : j.items()) fillTree(it, QString::fromStdString(kv.key()), kv.value(), depth + 1);
    } else if (j.is_array()) {
        it->setText(1, QString("[%1]").arg(j.size()));
        it->setData(1, kKindRole, JCont);
        int i = 0;
        if (depth < 16) for (auto& v : j) fillTree(it, QString("[%1]").arg(i++), v, depth + 1);
    } else {
        QString v;
        int k = JNum;
        if (j.is_string()) { v = QString::fromStdString(j.get<std::string>()); k = JStr; }
        else if (j.is_boolean()) { v = j.get<bool>() ? "true" : "false"; k = JBool; }
        else if (j.is_null()) { v = "null"; k = JNull; }
        else v = QString::fromStdString(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        it->setText(1, v);
        it->setData(1, kKindRole, k);
        it->setToolTip(1, v);
    }
}
} // namespace

JsonTree::JsonTree(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(2);
    setHeaderHidden(true);
    setFont(Theme::font(Theme::FontRole::Mono));
    setIndentation(14);
    setUniformRowHeights(true);
    setEditTriggers(NoEditTriggers);
    setSelectionMode(ExtendedSelection);
    setAlternatingRowColors(false);
    setFrameShape(QFrame::NoFrame);
    connect(&Theme::instance(), &Theme::changed, this, [this] { recolor(); });
    installCopyShortcut(this);
}

void JsonTree::recolor() {
    QTreeWidgetItemIterator it(this);
    while (*it) {
        const int k = (*it)->data(1, kKindRole).toInt();
        (*it)->setForeground(1, kindColor(k));
        (*it)->setForeground(0, Theme::tok().fg);
        ++it;
    }
}

void JsonTree::setJson(const nlohmann::json& j) {
    setUpdatesEnabled(false);
    clear();
    if (!j.is_null()) {
        if (j.is_object()) for (auto& kv : j.items()) fillTree(invisibleRootItem(), QString::fromStdString(kv.key()), kv.value());
        else fillTree(invisibleRootItem(), "data", j);
        recolor();
        expandAll();
        resizeColumnToContents(0);
    }
    setUpdatesEnabled(true);
    viewport()->update();
}

void JsonTree::setJsonText(const QString& text) {
    if (text.isEmpty()) { setJson(nlohmann::json()); return; }
    auto j = nlohmann::json::parse(text.toStdString(), nullptr, false);
    setJson(j.is_discarded() ? nlohmann::json() : j);
}

void JsonTree::paintEvent(QPaintEvent* e) {
    QTreeWidget::paintEvent(e);
    if (topLevelItemCount() == 0 && !m_placeholder.isEmpty()) {
        QPainter p(viewport());
        p.setPen(Theme::tok().fgDim);
        p.setFont(Theme::font(Theme::FontRole::Body));
        p.drawText(viewport()->rect().adjusted(12, 8, -12, -8), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, m_placeholder);
    }
}

// ---- HexView -------------------------------------------------------------------------------------------
HexView::HexView(QWidget* parent) : QTextEdit(parent) {
    setReadOnly(true);
    setLineWrapMode(NoWrap);
    setFrameShape(QFrame::NoFrame);
    setFont(Theme::font(Theme::FontRole::Mono));
    connect(&Theme::instance(), &Theme::changed, this, [this] { render(); });
}

void HexView::setBytes(const QByteArray& b) { m_bytes = b; render(); }

void HexView::render() {
    clear();
    if (m_bytes.isEmpty()) { viewport()->update(); return; }
    const auto& t = Theme::tok();
    const QString dim = t.fgDim.name(), muted = t.fgMuted.name(), fg = t.fg.name();
    QString html = QStringLiteral("<pre style=\"margin:0\">");
    for (int i = 0; i < m_bytes.size(); i += 16) {
        html += QString("<span style=\"color:%1\">%2</span>  ").arg(dim).arg(i, 4, 16, QChar('0'));
        QString asc, hex;
        for (int j = 0; j < 16; ++j) {
            if (i + j < m_bytes.size()) {
                const uchar c = uchar(m_bytes[i + j]);
                hex += QString("%1 ").arg(c, 2, 16, QChar('0'));
                const QChar ch = (c >= 32 && c < 127) ? QChar(c) : QChar('.');
                asc += ch == '<' ? QStringLiteral("&lt;") : ch == '&' ? QStringLiteral("&amp;") : QString(ch);
            } else hex += "   ";
            if (j == 7) hex += " ";
        }
        html += QString("<span style=\"color:%1\">%2</span> <span style=\"color:%3\">|%4|</span>\n").arg(fg, hex, muted, asc);
    }
    html += "</pre>";
    setHtml(html);
}

void HexView::paintEvent(QPaintEvent* e) {
    QTextEdit::paintEvent(e);
    if (m_bytes.isEmpty() && !m_placeholder.isEmpty()) {
        QPainter p(viewport());
        p.setPen(Theme::tok().fgDim);
        p.setFont(Theme::font(Theme::FontRole::Body));
        p.drawText(viewport()->rect().adjusted(12, 8, -12, -8), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, m_placeholder);
    }
}

// ---- FlowLayout ----------------------------------------------------------------------------------------
FlowLayout::FlowLayout(QWidget* parent, int h, int v) : QLayout(parent), m_h(h), m_v(v) { setContentsMargins(0, 0, 0, 0); }
FlowLayout::~FlowLayout() { while (QLayoutItem* it = takeAt(0)) delete it; }

QSize FlowLayout::minimumSize() const {
    QSize s;
    for (auto* it : m_items) s = s.expandedTo(it->minimumSize());
    const QMargins m = contentsMargins();
    return s + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int FlowLayout::doLayout(const QRect& rect, bool test) const {
    const QMargins m = contentsMargins();
    const QRect eff = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = eff.x(), y = eff.y(), lineH = 0;
    for (auto* it : m_items) {
        if (it->isEmpty()) continue;
        const QSize sz = it->sizeHint();
        int nx = x + sz.width() + m_h;
        if (nx - m_h > eff.right() + 1 && lineH > 0) {
            x = eff.x();
            y += lineH + m_v;
            nx = x + sz.width() + m_h;
            lineH = 0;
        }
        if (!test) it->setGeometry(QRect(QPoint(x, y), sz));
        x = nx;
        lineH = std::max(lineH, sz.height());
    }
    return y + lineH - rect.y() + m.bottom();
}

} // namespace PanelViews
