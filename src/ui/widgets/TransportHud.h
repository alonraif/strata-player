#pragma once
// TransportHud: the translucent, auto-hiding transport overlay drawn over a video surface.
//
//   auto* hud = new TransportHud(videoWidget);        // child of the video area; docks itself at the bottom
//   connect(hud, &TransportHud::playPauseClicked, ...); connect(hud, &TransportHud::seekRequested, ...);
//   hud->setOpen(true); hud->setDuration(120); hud->setPosition(t); hud->setPlaying(true);
//
// It is decoupled from any window/player: everything goes through generic setters and signals, so the main
// window and the multiviewer can both drive one. Times are "source relative" seconds (0 = start of the media);
// the owner converts to/from stream pts.
//
// Layout (two rows inside a rounded dark pill, max 760 px wide, 16 px above the bottom edge):
//   [=================== scrubber with keyframe / SCTE-35 ticks ===================]
//   [play] [-5 s] [+5 s] [|<] [>|]  0:12 / 1:30                 [LIVE] [mute][volume] [options] [fullscreen]
// For live sources the scrubber row is hidden and the LIVE pill offers "jump to live".
//
// Auto-hide: after 2.5 s without mouse movement over the video it fades out (in 150 ms / out 300 ms) and the
// cursor is hidden with it; it stays while paused, hovered, scrubbing, while a child has keyboard focus or a
// menu is open, or when pinned (setAutoHide(false)). The HUD always uses the dark "on video" palette, so it
// reads the same over pictures in both themes.
#include <QPointer>
#include <QVector>
#include <QWidget>
#include <cmath>
#include <set>

class QGraphicsOpacityEffect;
class QLabel;
class QMenu;
class QTimer;
class QToolButton;
class QVariantAnimation;
class IconButton;
class HudSlider;
class HudLivePill;

class TransportHud : public QWidget {
    Q_OBJECT
public:
    enum class MarkKind { Keyframe, ScteOut, ScteIn, Scte };
    enum class TimeMode { Elapsed, Remaining, Timecode };
    Q_ENUM(TimeMode)

    // `area` is the video surface; the HUD becomes its child, tracks its size and watches the mouse over it.
    explicit TransportHud(QWidget* area);
    ~TransportHud() override;

    // ---- state (all cheap; call freely from 10 Hz stats) ----
    void setOpen(bool open);              // a source is loaded: HUD may show; false hides it completely
    bool isOpen() const { return m_open; }
    void setPlaying(bool playing);        // paused = not playing -> HUD stays visible
    bool isPlaying() const { return m_playing; }
    void setLive(bool live);              // hides the scrubber + skip / frame-step buttons, shows the LIVE pill
    void setFrameStepAvailable(bool on);  // show the previous / next frame buttons (off by default)
    void setDuration(double sec);         // NaN = unknown
    void setPosition(double sec);         // ignored while the user drags the scrubber
    void setTimecode(const QString& tc);  // source timecode of the current frame (optional)
    void setFrameRate(double fps);        // used for the computed timecode when no source timecode exists
    void setAtLiveEdge(bool atEdge);      // LIVE pill: red when at the edge, grey (clickable) when behind

    // Scrubber tick marks (seconds, source relative). Keyframes are de-duplicated to 10 ms.
    void addMark(double sec, MarkKind kind, const QString& label = {});
    void clearMarks();

    void setVolume(double v01);           // does not emit volumeChanged
    double volume() const;
    void setMuted(bool muted);            // does not emit muteToggled
    bool isMuted() const { return m_muted; }
    void setFullscreen(bool fs);
    // Menu shown by the options (sliders) button: deinterlace, overlays... owned by the caller.
    void setOptionsMenu(QMenu* menu);

    TimeMode timeMode() const { return m_timeMode; }
    void setTimeMode(TimeMode m);

    // false = pinned: always visible while open (screenshots, accessibility preference).
    void setAutoHide(bool on);
    bool autoHide() const { return m_autoHide; }
    // Show now and restart the idle timer (e.g. after a keyboard shortcut acted on the player).
    void wake();
    bool isScrubbing() const;
    // Watch an additional widget for mouse movement (children added to the area after construction).
    void watch(QWidget* w);

    QSize sizeHint() const override;

signals:
    void playPauseClicked();
    void seekRequested(double sec);       // absolute, source relative (on scrub release / click / keys)
    void stepRequested(double deltaSec);  // -5 / +5 buttons
    void frameStepRequested(int dir);     // previous (-1) / next (+1) frame buttons
    void volumeChanged(double v01);
    void muteToggled(bool muted);
    void jumpToLiveClicked();
    void fullscreenClicked();
    void timeModeChanged(TransportHud::TimeMode mode);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    void reposition();
    void updateTimeText();
    void updateMuteIcon();
    void updateVisibilityRules();
    bool mustStay() const;
    void fadeTo(qreal target);
    void onIdle();
    void setCursorHidden(bool hidden);

    QPointer<QWidget> m_area;
    QGraphicsOpacityEffect* m_fx = nullptr;
    QVariantAnimation* m_anim = nullptr;
    QTimer* m_idle = nullptr;

    QWidget* m_scrubRow = nullptr;
    HudSlider* m_scrub = nullptr;
    HudSlider* m_vol = nullptr;
    IconButton *m_play = nullptr, *m_back = nullptr, *m_fwd = nullptr, *m_frameBack = nullptr, *m_frameFwd = nullptr, *m_mute = nullptr, *m_opts = nullptr, *m_fs = nullptr;
    QToolButton* m_time = nullptr;
    HudLivePill* m_livePill = nullptr;

    bool m_frameStep = false;   // owner handles frameStepRequested
    bool m_liveKnown = false;   // setLive() has applied a state at least once
    bool m_open = false, m_playing = false, m_live = false, m_muted = false, m_autoHide = true;
    bool m_hover = false, m_menuOpen = false, m_cursorHidden = false, m_shown = false;
    double m_duration = NAN, m_position = NAN, m_fps = 0;
    QString m_tc;
    TimeMode m_timeMode = TimeMode::Elapsed;
};
