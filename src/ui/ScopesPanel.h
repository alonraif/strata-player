#pragma once
#include <QWidget>
#include <memory>
#include "core/Frames.h"


class ScopesPanel : public QWidget {
    Q_OBJECT
public:
    explicit ScopesPanel(QWidget* parent = nullptr);
    ~ScopesPanel() override;
    void updateFrame(std::shared_ptr<const lp::VideoFrame> f);
    void clear();
protected:
    void resizeEvent(QResizeEvent*) override;
    QSize minimumSizeHint() const override;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

