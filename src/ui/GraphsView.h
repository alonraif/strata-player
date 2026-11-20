#pragma once
#include <QWidget>
#include <memory>
#include "core/Frames.h"

// Three graph cards (bitrate, GOP structure, video frame interval). Each card has a title/unit/legend header,
// hover crosshair + value readout, a per-graph export menu (PNG / CSV of the underlying series) and a painted
// empty state. The bitrate window (30 s ... All) is a Segmented in the bitrate card header.
class GraphsView : public QWidget {
    Q_OBJECT
public:
    explicit GraphsView(QWidget* parent = nullptr);
    ~GraphsView() override;
    void addPacket(const lp::PacketStat& p);
    void addVideoFrameInfo(double pts, char pictType, int64_t size);
    void clear();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
