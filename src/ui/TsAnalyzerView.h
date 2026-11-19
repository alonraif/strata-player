#pragma once
#include <QWidget>
#include <memory>
#include "analysis/TsAnalyzer.h"


class TsAnalyzerView : public QWidget {
    Q_OBJECT
public:
    explicit TsAnalyzerView(QWidget* parent = nullptr);
    ~TsAnalyzerView() override;
    void setSnapshot(const lp::TsSnapshot& s);
    void addEvent(const lp::AnalysisEvent& e);
    void clear();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

