#pragma once
#include <QString>
#include <QWidget>
#include <memory>
#include "analysis/Events.h"

// Event log: searchable, type-filterable table with an inline detail pane (JSON tree). Capped at 50k rows.
//
// Shell wiring:
//   * setCheckFilter(name) - show only TsError events whose data["check"] == name (the analyzer key, e.g.
//     "continuity_count_error"); empty string clears. Connect to TsAnalyzerView::checkActivated.
//   * seekRequested(pts)   - "Jump to time" from the context menu / detail pane (stream-timeline seconds).
//   * setTypeFilter(type) / clearFilters() are also available as slots.
class EventLogView : public QWidget {
    Q_OBJECT
public:
    explicit EventLogView(QWidget* parent = nullptr);
    ~EventLogView() override;
    void addEvent(const lp::AnalysisEvent& e);
    void clear();
    QString toCsv() const;
public slots:
    void setCheckFilter(const QString& checkName);
    void setTypeFilter(int eventType);   // lp::EventType as int; shows only that type
    void clearFilters();
signals:
    void seekRequested(double pts);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
