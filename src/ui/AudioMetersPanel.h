#pragma once
#include <QWidget>
#include <memory>
#include "analysis/AudioMeter.h"


class AudioMetersPanel : public QWidget {
    Q_OBJECT
public:
    explicit AudioMetersPanel(QWidget* parent = nullptr);
    ~AudioMetersPanel() override;
    void setSnapshot(const lp::MeterSnapshot& s);
    void clear();
signals:
    void resetLoudnessRequested();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

