#pragma once
// StatusDot: a small filled circle showing a Theme::Status (ok / warn / err / info / neutral), optionally
// pulsing to draw attention (e.g. an error that is still increasing). Generalises the TS analyzer "Lamp".
// Colour is never the only signal: set a tooltip/accessible name, or place a glyph/label next to it.
// A custom colour (setColor) overrides the status colour until setStatus() is called again.
#include <QColor>
#include <QWidget>
#include "theme/Theme.h"

class QVariantAnimation;

class StatusDot : public QWidget {
    Q_OBJECT
public:
    explicit StatusDot(QWidget* parent = nullptr);
    StatusDot(Theme::Status s, QWidget* parent = nullptr);

    Theme::Status status() const { return m_status; }
    void setStatus(Theme::Status s);
    void setColor(const QColor& c);       // explicit colour (overrides the status colour)
    void setDiameter(int px);             // default 10
    int diameter() const { return m_d; }
    void setPulsing(bool on);             // gentle 1.2 s halo pulse
    bool isPulsing() const { return m_pulse != nullptr; }

    QSize sizeHint() const override { return {m_d + 6, m_d + 6}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QColor color() const;
    Theme::Status m_status = Theme::Status::Neutral;
    QColor m_custom;
    int m_d = 10;
    qreal m_phase = 0;
    QVariantAnimation* m_pulse = nullptr;
};
