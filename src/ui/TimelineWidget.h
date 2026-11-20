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
    // "Hide empty tracks" (persisted in QSettings ui/timelineHideEmpty; also in the right-click menu).
    void setHideEmptyTracks(bool on);
    bool hideEmptyTracks() const;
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
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    bool event(QEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

