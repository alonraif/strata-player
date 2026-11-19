#pragma once
#include <QWidget>
#include <memory>
#include "core/Frames.h"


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

