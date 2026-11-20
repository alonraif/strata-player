#include "Segmented.h"
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include "theme/Icons.h"
#include "theme/Theme.h"

namespace {
constexpr qreal kPadX = 10, kInset = 2, kIconGap = 6;
}

Segmented::Segmented(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFont(Theme::font(Theme::FontRole::Body));
    connect(&Theme::instance(), &Theme::changed, this, [this] { setFont(Theme::font(Theme::FontRole::Body)); updateGeometry(); update(); });
}

int Segmented::addItem(const QString& text, const QString& iconName, const QString& toolTip) {
    m_items.push_back({text, iconName, toolTip.isEmpty() ? text : toolTip, true});
    if (m_current < 0) m_current = 0;
    updateGeometry();
    update();
    updateAccessible();
    return int(m_items.size()) - 1;
}

void Segmented::setItemText(int i, const QString& text) {
    if (i < 0 || i >= count()) return;
    m_items[i].text = text;
    updateGeometry();
    update();
    updateAccessible();
}

void Segmented::setItemEnabled(int i, bool on) {
    if (i < 0 || i >= count()) return;
    m_items[i].enabled = on;
    update();
}

void Segmented::clear() {
    m_items.clear();
    m_current = -1;
    m_hover = -1;
    updateGeometry();
    update();
}

QString Segmented::currentText() const { return m_current >= 0 && m_current < count() ? m_items[m_current].text : QString(); }

void Segmented::setCurrentIndex(int i) {
    if (i < 0 || i >= count() || i == m_current) return;
    m_current = i;
    update();
    updateAccessible();
    emit currentChanged(i);
}

void Segmented::updateAccessible() {
    if (m_current < 0) { setAccessibleDescription({}); return; }
    const Item& it = m_items[m_current];
    setAccessibleDescription(tr("%1, %2 of %3").arg(it.text.isEmpty() ? it.tip : it.text).arg(m_current + 1).arg(count()));
}

qreal Segmented::itemWidth(const Item& it) const {
    QFontMetricsF fm(font());
    qreal w = kPadX * 2;
    if (!it.icon.isEmpty()) w += Theme::iconSm;
    if (!it.icon.isEmpty() && !it.text.isEmpty()) w += kIconGap;
    w += fm.horizontalAdvance(it.text);
    return std::max<qreal>(w, Theme::controlHeight);
}

QSize Segmented::sizeHint() const {
    qreal w = kInset * 2;
    for (const Item& it : m_items) w += itemWidth(it);
    return QSize(int(std::ceil(w)), Theme::controlHeight);
}

QVector<QRectF> Segmented::segmentRects() const {
    QVector<QRectF> r;
    // distribute any extra width proportionally
    const qreal natural = sizeHint().width() - kInset * 2;
    const qreal avail = width() - kInset * 2;
    const qreal k = natural > 0 ? avail / natural : 1.0;
    qreal x = kInset;
    for (const Item& it : m_items) {
        const qreal w = itemWidth(it) * k;
        r.push_back(QRectF(x, kInset, w, height() - kInset * 2));
        x += w;
    }
    return r;
}

int Segmented::indexAt(const QPointF& p) const {
    const auto rs = segmentRects();
    for (int i = 0; i < rs.size(); ++i)
        if (rs[i].contains(p)) return i;
    return -1;
}

void Segmented::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Theme::Tokens& t = Theme::tok();
    const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath bg;
    bg.addRoundedRect(outer, Theme::rMd, Theme::rMd);
    p.fillPath(bg, t.dark ? t.bg1 : t.bg3);
    p.setPen(QPen(hasFocus() ? t.accent : t.stroke, hasFocus() ? 1.5 : 1));
    p.drawPath(bg);
    const auto rs = segmentRects();
    QFontMetricsF fm(font());
    for (int i = 0; i < rs.size(); ++i) {
        const Item& it = m_items[i];
        const bool sel = i == m_current, hov = i == m_hover && it.enabled && !sel;
        const QRectF r = rs[i];
        if (sel || hov) {
            QPainterPath seg;
            seg.addRoundedRect(r, Theme::rMd - 2, Theme::rMd - 2);
            p.fillPath(seg, sel ? (t.dark ? t.bg4 : t.bg2) : (t.dark ? t.bg3 : t.bg4));
            if (sel) { p.setPen(QPen(t.strokeStrong, 1)); p.drawPath(seg); }
        } else if (i > 0 && i - 1 != m_current) {
            p.setPen(QPen(t.stroke, 1));  // divider between unselected neighbours
            p.drawLine(QPointF(r.left(), r.top() + 6), QPointF(r.left(), r.bottom() - 6));
        }
        const QColor fg = !it.enabled || !isEnabled() ? t.fgDim : sel ? t.fg : t.fgMuted;
        qreal cw = (it.icon.isEmpty() ? 0 : Theme::iconSm) + (it.icon.isEmpty() || it.text.isEmpty() ? 0 : kIconGap) + fm.horizontalAdvance(it.text);
        qreal x = r.left() + (r.width() - cw) / 2;
        if (!it.icon.isEmpty()) {
            const QPixmap pm = Icons::pixmap(it.icon, Theme::iconSm, fg, devicePixelRatioF());
            p.drawPixmap(QPointF(x, r.top() + (r.height() - Theme::iconSm) / 2), pm);
            x += Theme::iconSm + (it.text.isEmpty() ? 0 : kIconGap);
        }
        if (!it.text.isEmpty()) {
            QFont f = font();
            if (sel) f.setWeight(QFont::Medium);
            p.setFont(f);
            p.setPen(fg);
            p.drawText(QPointF(x, r.top() + (r.height() - fm.height()) / 2 + fm.ascent()), it.text);
        }
    }
}

bool Segmented::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        const int i = indexAt(he->pos());
        if (i >= 0 && !m_items[i].tip.isEmpty()) QToolTip::showText(he->globalPos(), m_items[i].tip, this);
        else QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

void Segmented::mouseMoveEvent(QMouseEvent* e) {
    const int i = indexAt(e->position());
    if (i != m_hover) { m_hover = i; update(); }
}

void Segmented::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
    const int i = indexAt(e->position());
    if (i >= 0 && m_items[i].enabled) setCurrentIndex(i);
}

void Segmented::leaveEvent(QEvent* e) { m_hover = -1; update(); QWidget::leaveEvent(e); }

void Segmented::step(int dir) {
    for (int i = m_current + dir; i >= 0 && i < count(); i += dir)
        if (m_items[i].enabled) { setCurrentIndex(i); return; }
}

void Segmented::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Left: step(layoutDirection() == Qt::RightToLeft ? 1 : -1); return;
    case Qt::Key_Right: step(layoutDirection() == Qt::RightToLeft ? -1 : 1); return;
    case Qt::Key_Home:
        for (int i = 0; i < count(); ++i) if (m_items[i].enabled) { setCurrentIndex(i); break; }
        return;
    case Qt::Key_End:
        for (int i = count() - 1; i >= 0; --i) if (m_items[i].enabled) { setCurrentIndex(i); break; }
        return;
    default: QWidget::keyPressEvent(e);
    }
}
