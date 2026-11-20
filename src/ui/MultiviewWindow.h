#pragma once
// Multiviewer: up to 4 sources side by side, free running or synced on a shared clock
// (aligned by start, by embedded timecode, plus a manual offset per tile). The selected tile
// (accent border + speaker chip) is audible and drives the shared clock; live sources always run unsynced.
// Optional PGM/PVW tally mode: clicking a tile makes it PVW (green), Take (Enter) swaps PVW to PGM (red).
// Chrome: a toolbar like the main shell (layout / sync segmented controls, status chip, info popover,
// tally and fullscreen buttons) and the shared TransportHud over the tile grid.
#include <QStringList>
#include <QWidget>
#include <array>
#include <memory>
#include "core/SharedClock.h"

class MultiviewTile;
class QGridLayout;
class QPushButton;
class QMenu;
class Segmented;
class Chip;
class IconButton;
class TransportHud;

class MultiviewWindow : public QWidget {
    Q_OBJECT
public:
    enum SyncMode { Unsynced = 0, SyncStart = 1, SyncTimecode = 2 };
    explicit MultiviewWindow(QWidget* parent = nullptr);
    ~MultiviewWindow() override;

    void setTileCount(int n);              // 1, 2 or 4
    void setSyncMode(SyncMode m);
    void openTile(int index, const QString& url);
    // --selftest-multiview: opens the URLs, plays `seconds`, saves a composed screenshot (window +
    // every tile's GL framebuffer), prints per-tile stats / sync spread / CPU, then quits the app.
    void runSelfTest(const QStringList& urls, SyncMode mode, double seconds, const QString& outPng);
    QImage grabComposite();
    // Keep the transport HUD visible (screenshots / self test).
    void pinHud();
    void applyHudMode();
    bool tallyMode() const { return m_tallyMode; }
    void setTallyMode(bool on);
    void take();                           // PVW -> PGM (tally mode)
    void toggleFullscreen();

signals:
    void openInPlayerRequested(const QString& url);

protected:
    void changeEvent(QEvent* e) override;

private:
    void onTileClicked(MultiviewTile* t);
    void applyTally();
    void applyVolume();
    void showInfoPopover();
    void seekTo(double sec);
    double spreadSec() const;
    void escape();
    void selectTile(MultiviewTile* t);
    void toggleSolo(MultiviewTile* t);
    void relayout();
    void togglePlay();
    void seekShared(double t);
    void tick();
    bool tileSynced(const MultiviewTile* t) const;
    double tileOffset(const MultiviewTile* t) const; // shared time -> tile pts
    void applySync(bool reseek);
    void updateTransport();

    std::array<MultiviewTile*, 4> m_tiles{};
    int m_count = 4;
    MultiviewTile* m_solo = nullptr;
    MultiviewTile* m_selected = nullptr;
    SyncMode m_mode = SyncStart;
    std::shared_ptr<lp::SharedClock> m_clock = std::make_shared<lp::SharedClock>();
    bool m_armed = false;        // synced: clock started after every tile became ready
    double m_armWaitStart = 0;
    bool m_paused = false;
    bool m_seeking = false;

    QWidget* m_stage = nullptr;
    QGridLayout* m_grid = nullptr;
    Segmented *m_layoutSeg = nullptr, *m_modeSeg = nullptr;
    Chip* m_syncChip = nullptr;
    IconButton *m_infoBtn = nullptr, *m_tallyBtn = nullptr, *m_fsBtn = nullptr;
    QPushButton* m_takeBtn = nullptr;
    TransportHud* m_hud = nullptr;
    QMenu* m_hudMenu = nullptr;
    bool m_tallyMode = false;
    MultiviewTile *m_pgm = nullptr, *m_pvw = nullptr;
    double m_volume = 1.0, m_lastPos = 0;
    bool m_muted = false;
};
