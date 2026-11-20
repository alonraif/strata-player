#pragma once
// Small shared building blocks for the data-heavy panels (TS analyzer, event log): painted tags, a themed JSON
// tree, a hex dump view, a flow layout, and table copy/export helpers. Not part of the design system proper.
#include <QAbstractItemView>
#include <QByteArray>
#include <QColor>
#include <QLayout>
#include <QRectF>
#include <QString>
#include <QTextEdit>
#include <QTreeWidget>
#include <nlohmann/json.hpp>

class QPainter;
class QFont;

namespace PanelViews {

// Text colour for `c` that reads on `bg` (>= 4.5:1): `c` itself if it already does, else mixed toward fg.
QColor readable(const QColor& c, const QColor& bg);

// Tinted rounded tag ("pill") painted in a cell: fill = bg mixed with `c`, text in a readable shade of `c`.
// Returns the pill rect. The text is elided to fit `maxWidth` (<= 0: unlimited).
QRectF paintTag(QPainter* p, const QPointF& topLeft, const QString& text, const QColor& c, const QFont& font,
                const QColor& base, qreal maxWidth = 0);
QSizeF tagSize(const QString& text, const QFont& font);

// Selected cells of a view (visible columns, view order) as TSV, with a header line.
QString selectionToTsv(QAbstractItemView* v, bool header = true);
// Every row of the view's model (view/proxy order) as CSV with a header line (DisplayRole).
QString viewToCsv(QAbstractItemView* v);
QString csvEscape(const QString& s);
// Ctrl+C on the view copies the selection as TSV.
void installCopyShortcut(QAbstractItemView* v);
// Asks for a file and writes `text` (UTF-8); shows a warning box on failure. Returns the path or empty.
QString saveTextFile(QWidget* parent, const QString& caption, const QString& defaultName, const QString& filter,
                     const QString& text);

// Themed JSON tree: Field | Value columns, type-coloured values, re-tints on Theme::changed.
class JsonTree : public QTreeWidget {
public:
    explicit JsonTree(QWidget* parent = nullptr);
    void setJson(const nlohmann::json& j);
    void setJsonText(const QString& text);   // parse; invalid/empty -> empty tree
    void setPlaceholder(const QString& t) { m_placeholder = t; viewport()->update(); }
    bool hasData() const { return topLevelItemCount() > 0; }
protected:
    void paintEvent(QPaintEvent* e) override;
private:
    void recolor();
    QString m_placeholder;
};

// Hex dump: offset column, 16 bytes per line (gap after 8), ASCII gutter. Theme-aware.
class HexView : public QTextEdit {
public:
    explicit HexView(QWidget* parent = nullptr);
    void setBytes(const QByteArray& b);
    void setPlaceholder(const QString& t) { m_placeholder = t; viewport()->update(); }
    bool hasData() const { return !m_bytes.isEmpty(); }
protected:
    void paintEvent(QPaintEvent* e) override;
private:
    void render();
    QByteArray m_bytes;
    QString m_placeholder;
};

// Wrapping horizontal layout (Qt "flow layout" example), for chip rows.
class FlowLayout : public QLayout {
public:
    explicit FlowLayout(QWidget* parent = nullptr, int hSpacing = 6, int vSpacing = 6);
    ~FlowLayout() override;
    void addItem(QLayoutItem* item) override { m_items.append(item); }
    int count() const override { return int(m_items.size()); }
    QLayoutItem* itemAt(int i) const override { return m_items.value(i); }
    QLayoutItem* takeAt(int i) override { return (i >= 0 && i < m_items.size()) ? m_items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return doLayout(QRect(0, 0, w, 0), true); }
    void setGeometry(const QRect& r) override { QLayout::setGeometry(r); doLayout(r, false); }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override;
private:
    int doLayout(const QRect& r, bool test) const;
    QList<QLayoutItem*> m_items;
    int m_h, m_v;
};

} // namespace PanelViews
