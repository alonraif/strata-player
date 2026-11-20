#include "StatusDot.h"
#include <QPainter>
#include <QVariantAnimation>

StatusDot::StatusDot(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

StatusDot::StatusDot(Theme::Status s, QWidget* parent) : StatusDot(parent) { m_status = s; }

void StatusDot::setStatus(Theme::Status s) {
    m_custom = QColor();
    if (s == m_status) { update(); return; }
    m_status = s;
    update();
}

void StatusDot::setColor(const QColor& c) { m_custom = c; update(); }

void StatusDot::setDiameter(int px) {
    m_d = std::max(4, px);
    updateGeometry();
    update();
}

void StatusDot::setPulsing(bool on) {
    if (on == isPulsing()) return;
    if (!on) {
        delete m_pulse;
        m_pulse = nullptr;
        m_phase = 0;
        update();
        return;
    }
    m_pulse = new QVariantAnimation(this);
    m_pulse->setStartValue(0.0);
    m_pulse->setEndValue(1.0);
    m_pulse->setDuration(1200);
    m_pulse->setLoopCount(-1);
    connect(m_pulse, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { m_phase = v.toReal(); update(); });
    m_pulse->start();
}

QColor StatusDot::color() const { return m_custom.isValid() ? m_custom : Theme::instance().statusColor(m_status); }

void StatusDot::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c = QRectF(rect()).center();
    const QColor col = color();
    if (m_pulse) {
        QColor halo = col;
        halo.setAlphaF(float(0.45 * (1.0 - m_phase)));
        const qreal r = m_d / 2.0 + 3.0 * m_phase;
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(c, r, r);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(isEnabled() ? col : Theme::tok().fgDim);
    p.drawEllipse(c, m_d / 2.0, m_d / 2.0);
}
