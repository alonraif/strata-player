#pragma once
// Segmented: an exclusive segmented control (e.g. Luma | RGB | YUV, 1x1 | 2x2), items with text and/or a
// Lucide icon. Keyboard: Left/Right (and Home/End) move the selection while focused.
//
//   auto* s = new Segmented;
//   s->addItem(tr("Luma")); s->addItem(tr("RGB")); s->addItem({}, "grid-2x2", tr("2x2 grid"));
//   connect(s, &Segmented::currentChanged, this, [](int i) { ... });
//
// The accessible name is the control's (setAccessibleName); the accessible description tracks the selected
// item ("RGB, 2 of 3").
#include <QVector>
#include <QWidget>

class Segmented : public QWidget {
    Q_OBJECT
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentChanged)
public:
    explicit Segmented(QWidget* parent = nullptr);

    // Returns the new item's index. `toolTip` defaults to the text (needed for icon-only items).
    int addItem(const QString& text, const QString& iconName = {}, const QString& toolTip = {});
    void setItemText(int i, const QString& text);
    void setItemEnabled(int i, bool on);
    int count() const { return int(m_items.size()); }
    void clear();
    int currentIndex() const { return m_current; }
    QString currentText() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

public slots:
    void setCurrentIndex(int i);

signals:
    void currentChanged(int index);

protected:
    bool event(QEvent* e) override;
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    struct Item { QString text, icon, tip; bool enabled = true; };
    QVector<QRectF> segmentRects() const;
    qreal itemWidth(const Item& it) const;
    int indexAt(const QPointF& p) const;
    void step(int dir);
    void updateAccessible();
    QVector<Item> m_items;
    int m_current = -1;
    int m_hover = -1;
};
