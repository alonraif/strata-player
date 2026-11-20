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
    void reloadSettings();   // loudness target / scale were changed elsewhere (Settings window)
signals:
    void resetLoudnessRequested();
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
