#pragma once
#include <QString>
#include <QWidget>
#include <memory>
#include "analysis/Events.h"


class EventLogView : public QWidget {
    Q_OBJECT
public:
    explicit EventLogView(QWidget* parent = nullptr);
    ~EventLogView() override;
    void addEvent(const lp::AnalysisEvent& e);
    void clear();
    QString toCsv() const;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

