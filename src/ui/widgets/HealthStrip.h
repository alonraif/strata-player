#pragma once
// HealthStrip: the thin status strip along the bottom of the main window - one Chip per health signal, each
// with a glyph (never colour alone) and a tooltip. Replaces the old status-bar text labels.
//
//   Signal · Bitrate · TR 101 290 P1 · P2 · Loudness I · A/V · Dropped · HW decode
//
//   strip->setSignal(tr("Playing"), Chip::Kind::Ok, "✓");
//   strip->setStats(stats);                     // bitrate, A/V offset, dropped frames, HW decode
//   strip->setTr101290(p1, p2, isTs);           // counts (0 = ✓); hidden for non-TS sources
//   strip->setLoudness(integratedLufs, -23);    // zone-coloured vs the target (±1 ok, ±3 warn, else over)
//   connect(strip, &HealthStrip::itemClicked, ...);   // P1/P2 -> TS workspace, Loudness -> Audio workspace
#include <QWidget>
#include "Chip.h"

namespace lp { struct PlayerStats; }
class QLabel;

class HealthStrip : public QWidget {
    Q_OBJECT
public:
    enum class Item { Signal, Bitrate, P1, P2, Loudness, AvSync, Dropped, Hw };
    Q_ENUM(Item)

    explicit HealthStrip(QWidget* parent = nullptr);

    void setSignal(const QString& text, Chip::Kind kind, const QString& glyph, const QString& toolTip = {});
    void setStats(const lp::PlayerStats& s);
    void setTr101290(quint64 p1, quint64 p2, bool isTs, const QString& p1Detail = {}, const QString& p2Detail = {});
    void setLoudness(double integratedLufs, double target = -23.0);
    // Short right-aligned text (e.g. the source format line).
    void setMessage(const QString& text);
    void reset();   // no source: everything back to "-"

    Chip* chip(Item i) const;

    QSize sizeHint() const override;

signals:
    void itemClicked(HealthStrip::Item item);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Chip* m_chips[8] = {};
    QLabel* m_msg = nullptr;
    QWidget* m_trSep = nullptr;
};
