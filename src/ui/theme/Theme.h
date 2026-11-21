#pragma once
// Strata Player design system: colour tokens, spacing/radius/size constants, font roles, and the generated
// app-wide QPalette + QSS.
//
// Contract for consumers (panels, widgets, later UI phases):
//  * Never hard-code colours. Read `Theme::instance().tokens()` (or `Theme::tok()`) at paint time and repaint
//    on `Theme::changed()` (widgets that only use the QPalette/QSS get this for free: Theme::apply() sets
//    both on qApp and Qt propagates them).
//  * Surfaces: bg0 = video / scope / plot wells (stays near-black in BOTH themes - pictures and plots are
//    judged against dark), bg1 = window, bg2 = panel, bg3 = raised / hover, bg4 = pressed / selected.
//  * Anything drawn ON a bg0/plot surface should use `Theme::plotTokens()` (always the dark set) so it reads
//    against the dark well in the light theme too.
//  * Status colours are never the only signal: pair them with `Theme::statusGlyph()` / `statusIcon()`.
//  * `accent` is the fill colour (primary buttons, slider sub-page, focus ring, selection tint); text drawn
//    in the accent hue on a surface must use `accentFg`; text drawn on an accent fill uses `onAccent`.
//  * Styling hooks provided by the app-wide QSS (set with QObject::setProperty before the widget is shown,
//    or call Theme::repolish(w) after changing them):
//      QPushButton[variant="primary"]  accent-filled button     QPushButton[variant="flat"]   borderless
//      QLabel[role="caption"|"muted"|"dim"|"title"|"display"|"mono"]
//      QLabel[kind="neutral"|"accent"|"ok"|"warn"|"err"|"info"|"live"|"rec"]  status badge (filled pill)
//      QLabel[tone="ok"|"warn"|"err"|"info"|"muted"]  coloured text only (no fill)
//      QFrame[surface="well"|"panel"|"raised"]
#include <QColor>
#include <QFont>
#include <QHash>
#include <QObject>
#include <QString>
#include "analysis/Events.h"

class QWidget;
class QTemporaryDir;

class Theme : public QObject {
    Q_OBJECT
public:
    enum class Mode { Dark, Light, System };
    Q_ENUM(Mode)
    enum class Status { Ok, Warn, Err, Info, Neutral };
    enum class FontRole { Caption, Body, BodyStrong, Title, Display, Mono, MonoNum };

    struct Tokens {
        bool dark = true;
        // surfaces (elevation by lightness)
        QColor bg0, bg1, bg2, bg3, bg4;
        QColor stroke, strokeStrong;
        // text
        QColor fg, fgMuted, fgDim;
        // accent
        QColor accent;     // fill
        QColor accentFg;   // accent-hued text/icons on bg1..bg3 (>= 4.5:1 on bg2)
        QColor onAccent;   // text/icons on an accent fill
        // status (Okabe-Ito inspired, colourblind-considerate; >= 3:1 on bg2 and on the plot background)
        QColor ok, warn, err, info;
        // broadcast
        QColor tallyPgm, tallyPvw, scte, live, rec;
        QColor loudOk, loudWarn, loudOver;
        // plots / scopes (plotBg is dark in both themes)
        QColor plotBg, plotGrid, plotGridStrong, plotFg, plotFgDim;
        QColor seriesVideo, seriesAudio, seriesOther;
        QColor gopI, gopP, gopB;
        QColor chR, chG, chB, luma;
        // extra categorical hues (charts, event types)
        QColor cyan, purple, teal, pink, gray;
        // event type colours (index = int(lp::EventType)), see Theme::typeColor()
        QColor evInfo, evWarning, evError, evScte35, evTimecode, evCaption, evHdr, evAfd, evTsError,
            evStreamChange, evRecording;
    };

    // ---- layout constants (device-independent px) ----
    static constexpr int s1 = 4, s2 = 8, s3 = 12, s4 = 16, s5 = 24, s6 = 32;
    static constexpr int rSm = 4, rMd = 6, rLg = 10;
    static constexpr int rowHeight = 24;
    static constexpr int controlHeight = 28;  // buttons, fields, tool buttons (min hit target)
    static constexpr int iconSm = 16, iconMd = 18, iconLg = 20;

    static Theme& instance();
    static const Tokens& tok() { return instance().tokens(); }

    // Pure: the token set for a mode (System resolves via the current platform scheme if a QGuiApplication
    // exists, otherwise Dark). Safe to call without a QApplication (used by unit tests).
    static Tokens tokensFor(Mode m);
    // Tokens for content drawn on bg0 / plot wells: always the dark set.
    static const Tokens& plotTokens();
    // WCAG 2.x contrast ratio (1..21).
    static double contrastRatio(const QColor& a, const QColor& b);
    // Alpha-composite `fg` (with its alpha, or the given alpha 0..1) over an opaque `bg`.
    static QColor mix(const QColor& bg, const QColor& fg, double alpha);
    // Content drawn directly on video (overlays, HUD, drop targets) uses this fixed "on video" pair in both
    // themes: a near-white ink and a black scrim, each at the given opacity (0..1).
    static QColor onVideo(double alpha = 1.0);
    static QColor scrim(double alpha);
    static QString css(const QColor& c);   // "#rrggbb" or "rgba(r,g,b,a)" for inline style sheets

    // false below Qt 6.5 (no platform colour-scheme API): the System option resolves to Dark and the UI
    // should disable it with a tooltip.
    static bool systemModeSupported();

    Mode mode() const { return m_mode; }          // as chosen (may be System)
    Mode effectiveMode() const { return m_tokens.dark ? Mode::Dark : Mode::Light; }
    bool isDark() const { return m_tokens.dark; }
    const Tokens& tokens() const { return m_tokens; }

    // Change mode; persist=true stores it in QSettings "ui/theme" ("dark"|"light"|"system").
    void setMode(Mode m, bool persist = true);
    static Mode modeFromString(const QString& s, Mode fallback = Mode::Dark);
    static QString modeToString(Mode m);
    // Reads "ui/theme" from QSettings (default Dark) without applying.
    static Mode savedMode();

    // Build QPalette + app-wide QSS from the current tokens and set both on qApp; emits changed().
    void apply();
    // Fonts. Body is 13 pt on macOS (= 13 px), 9 pt (= 12 px at 96 dpi) on Windows/Linux to match native
    // density. `delta` adds points. MonoNum is for numeric readouts: from Qt 6.7 it is the UI face with
    // tabular figures ("tnum"); below 6.7 (no OpenType feature API) it falls back to the mono face.
    static QFont font(FontRole role, double delta = 0);
    // Same as font(role) but cached until the next theme change: for item-model data(FontRole) and other
    // per-cell / per-paint callers.
    static const QFont& cachedFont(FontRole role);
    static QString uiFamily();     // "Inter" when registered, else the platform UI font family
    static QString monoFamily();   // "JetBrains Mono NL" when registered, else the platform fixed font
    // Register the embedded fonts from :/fonts (call once after QApplication is constructed).
    static void registerFonts();

    // Status helpers: colour for the current theme, a text glyph (✓ ▲ ✕ ● i) and a Lucide icon name.
    QColor statusColor(Status s) const;
    static QString statusGlyph(Status s);
    static QString statusIcon(Status s);
    // Event-type colour (moved from panel_common.h). onPlot=true returns the dark-set colour.
    QColor typeColor(lp::EventType t, bool onPlot = false) const;

    // Re-evaluate the QSS for a widget after changing a styling property (role/kind/variant...).
    static void repolish(QWidget* w);

    // The generated stylesheet for the current tokens (exposed for debugging / tests).
    QString styleSheet() const;

signals:
    void changed();

private:
    Theme();
    ~Theme() override;
    void resolve();
    QString iconFile(const QString& name, const QColor& c, int px);  // tinted SVG on disk for QSS url()

    Mode m_mode = Mode::Dark;
    Tokens m_tokens;
    QTemporaryDir* m_tmp = nullptr;
    QHash<int, QFont> m_fontCache;
    bool m_systemHooked = false;
};
