#pragma once
#include <QWidget>
#include <memory>
#include "analysis/Events.h"
#include "core/Frames.h"


class TimelineWidget : public QWidget {
    Q_OBJECT
public:
    explicit TimelineWidget(QWidget* parent = nullptr);
    ~TimelineWidget() override;
    void addEvent(const lp::AnalysisEvent& e);
    void addPacket(const lp::PacketStat& p);
    void setPosition(double pts);
    void setDuration(double seconds); // NaN = live
    void clear();
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
signals:
    void seekRequested(double seconds);
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    bool event(QEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

