#pragma once
// Multiviewer: up to 4 sources side by side, free running or synced on a shared clock
// (aligned by start, by embedded timecode, plus a manual offset per tile). The selected tile
// (blue border) is audible and drives the shared clock; live sources always run unsynced.
#include <QStringList>
#include <QWidget>
#include <array>
#include <memory>
#include "core/SharedClock.h"

class MultiviewTile;
class QComboBox;
class QGridLayout;
class QLabel;
class QSlider;
class QToolButton;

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

signals:
    void openInPlayerRequested(const QString& url);

private:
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

    QGridLayout* m_grid = nullptr;
    QComboBox *m_layoutCombo = nullptr, *m_modeCombo = nullptr;
    QToolButton* m_playBtn = nullptr;
    QSlider* m_seek = nullptr;
    QLabel *m_pos = nullptr, *m_syncInfo = nullptr;
};
