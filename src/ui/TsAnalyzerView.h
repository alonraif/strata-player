#pragma once
#include <QString>
#include <QWidget>
#include <memory>
#include "analysis/TsAnalyzer.h"

// MPEG-TS analyzer panel: KPI cards, TR 101 290 priority groups, PID/program tables (updated in place),
// SCTE-35 section list with decoded tree + hex dump.
//
// Shell wiring:
//   * setSourceState(...)  - tell the view what is open. NoSource ("No source") / NotTransportStream
//     ("Not an MPEG-TS source" empty state) / TransportStream. clear() resets to NoSource; the first
//     setSnapshot() on a NoSource view promotes it to TransportStream automatically.
//   * checkActivated(name) - a TR 101 290 row was clicked/activated. `name` is the analyzer's check key as
//     found in TsError events (event.data["check"], e.g. "continuity_count_error") so the shell can filter the
//     event log (EventLogView::setCheckFilter) and timeline.
//   * seekRequested(pts)   - "Jump to time" on a SCTE-35 section (stream-timeline seconds).
class TsAnalyzerView : public QWidget {
    Q_OBJECT
public:
    enum class SourceState { NoSource, NotTransportStream, TransportStream };
    explicit TsAnalyzerView(QWidget* parent = nullptr);
    ~TsAnalyzerView() override;
    void setSnapshot(const lp::TsSnapshot& s);
    void addEvent(const lp::AnalysisEvent& e);
    void clear();
    void setSourceState(SourceState s);
    SourceState sourceState() const;
public slots:
    // Reset the displayed TR 101 290 counters (UI-side baseline; the analyzer is untouched).
    void acknowledgeChecks();
public:
    // TR 101 290 error count for priority 1 or 2 since the last Ack (what the check rows show). The health
    // strip uses this so an acknowledged stream goes back to green in both places.
    quint64 acknowledgedCount(int priority) const;
signals:
    void checksAcknowledged();
    void checkActivated(const QString& checkName);
    void seekRequested(double pts);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
