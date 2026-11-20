#include "SectionHeader.h"
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QVBoxLayout>
#include "theme/Icons.h"
#include "theme/Theme.h"

SectionHeader::SectionHeader(const QString& title, const QString& settingsKey, bool defaultExpanded, QWidget* parent)
    : QWidget(parent), m_key(settingsKey) {
    m_expanded = m_key.isEmpty() ? defaultExpanded : QSettings().value(m_key, defaultExpanded).toBool();
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(Theme::s2, 0, Theme::s1, 0);
    lay->setSpacing(Theme::s1 + 2);
    m_chev = new QLabel;
    m_chev->setFixedSize(Theme::iconSm, Theme::iconSm);
    m_title = new QLabel(title);
    m_title->setFont(Theme::font(Theme::FontRole::BodyStrong));
    lay->addWidget(m_chev);
    lay->addWidget(m_title, 1);
    m_trailing = new QHBoxLayout;
    m_trailing->setSpacing(2);
    lay->addLayout(m_trailing);
    setAccessibleName(title);
    refreshChevron();
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        m_title->setFont(Theme::font(Theme::FontRole::BodyStrong));
        refreshChevron();
        update();
    });
}

void SectionHeader::setTitle(const QString& t) { m_title->setText(t); setAccessibleName(t); }
QString SectionHeader::title() const { return m_title->text(); }

void SectionHeader::setContent(QWidget* w) {
    m_content = w;
    if (m_content) m_content->setVisible(m_expanded);
}

void SectionHeader::addTrailingWidget(QWidget* w) {
    w->setCursor(Qt::ArrowCursor);
    m_trailing->addWidget(w);
}

void SectionHeader::setExpanded(bool on) {
    if (on == m_expanded) return;
    m_expanded = on;
    if (!m_key.isEmpty()) QSettings().setValue(m_key, on);
    if (m_content) m_content->setVisible(on);
    refreshChevron();
    emit toggled(on);
}

void SectionHeader::refreshChevron() {
    const QColor c = Theme::tok().fgMuted;
    m_chev->setPixmap(Icons::pixmap(m_expanded ? "chevron-down" : "chevron-right", Theme::iconSm, c, devicePixelRatioF()));
    setAccessibleDescription(m_expanded ? tr("expanded") : tr("collapsed"));
}

QSize SectionHeader::sizeHint() const {
    QSize s = QWidget::sizeHint();
    s.setHeight(std::max(s.height(), Theme::controlHeight));
    return s;
}

QWidget* SectionHeader::wrap(const QString& title, QWidget* content, const QString& settingsKey, bool defaultExpanded,
                             SectionHeader** headerOut) {
    auto* box = new QWidget;
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* h = new SectionHeader(title, settingsKey, defaultExpanded, box);
    v->addWidget(h);
    if (content) { v->addWidget(content); h->setContent(content); }
    if (headerOut) *headerOut = h;
    return box;
}

void SectionHeader::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const Theme::Tokens& t = Theme::tok();
    p.fillRect(rect(), m_hover ? t.bg3 : t.bg2);
    p.setPen(t.stroke);
    p.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
    if (hasFocus()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(t.accent, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
    }
}

void SectionHeader::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) toggle();
    QWidget::mouseReleaseEvent(e);
}

void SectionHeader::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Space: case Qt::Key_Return: case Qt::Key_Enter: toggle(); return;
    case Qt::Key_Left: setExpanded(false); return;
    case Qt::Key_Right: setExpanded(true); return;
    default: QWidget::keyPressEvent(e);
    }
}

void SectionHeader::enterEvent(QEnterEvent* e) { m_hover = true; update(); QWidget::enterEvent(e); }
void SectionHeader::leaveEvent(QEvent* e) { m_hover = false; update(); QWidget::leaveEvent(e); }
