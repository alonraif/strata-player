// WCAG 2.x contrast checks for the Theme token sets (src/ui/theme/Theme.h). No QApplication needed.
#include <gtest/gtest.h>
#include "theme/Theme.h"

namespace {
struct Case { const char* name; QColor fg, bg; double min; };

void checkAll(Theme::Mode m) {
    const Theme::Tokens t = Theme::tokensFor(m);
    const Theme::Tokens& plot = Theme::plotTokens();
    const Case cases[] = {
        {"fg/bg1", t.fg, t.bg1, 4.5},
        {"fg/bg2", t.fg, t.bg2, 4.5},
        {"fg/bg3", t.fg, t.bg3, 4.5},
        {"fgMuted/bg2", t.fgMuted, t.bg2, 4.5},
        {"fgMuted/bg1", t.fgMuted, t.bg1, 4.5},
        {"fgDim/bg2", t.fgDim, t.bg2, 3.0},
        {"accentFg/bg2", t.accentFg, t.bg2, 4.5},
        {"accentFg/bg1", t.accentFg, t.bg1, 4.5},
        {"onAccent/accent", t.onAccent, t.accent, 4.5},
        {"ok/bg2", t.ok, t.bg2, 3.0},
        {"warn/bg2", t.warn, t.bg2, 3.0},
        {"err/bg2", t.err, t.bg2, 3.0},
        {"info/bg2", t.info, t.bg2, 3.0},
        {"ok/plotBg", t.ok, t.plotBg, 3.0},
        {"warn/plotBg", t.warn, t.plotBg, 3.0},
        {"err/plotBg", t.err, t.plotBg, 3.0},
        {"info/plotBg", t.info, t.plotBg, 3.0},
        {"white/live", QColor(Qt::white), t.live, 4.5},
        {"plotFg/plotBg", plot.plotFg, t.plotBg, 4.5},
        {"plotFgDim/plotBg", plot.plotFgDim, t.plotBg, 4.5},
    };
    for (const Case& c : cases) {
        const double r = Theme::contrastRatio(c.fg, c.bg);
        EXPECT_GE(r, c.min) << (m == Theme::Mode::Dark ? "dark " : "light ") << c.name << " = " << r << " ("
                            << c.fg.name().toStdString() << " on " << c.bg.name().toStdString() << ")";
    }
}
} // namespace

TEST(UiTheme, ContrastRatioMath) {
    EXPECT_NEAR(Theme::contrastRatio(Qt::black, Qt::white), 21.0, 1e-6);
    EXPECT_NEAR(Theme::contrastRatio(Qt::white, Qt::white), 1.0, 1e-6);
    EXPECT_NEAR(Theme::contrastRatio(QColor("#767676"), Qt::white), 4.54, 0.01);
}

TEST(UiTheme, DarkContrast) { checkAll(Theme::Mode::Dark); }
TEST(UiTheme, LightContrast) { checkAll(Theme::Mode::Light); }

TEST(UiTheme, WellsStayDarkInBothThemes) {
    for (auto m : {Theme::Mode::Dark, Theme::Mode::Light}) {
        const Theme::Tokens t = Theme::tokensFor(m);
        EXPECT_LT(t.bg0.lightnessF(), 0.1);
        EXPECT_LT(t.plotBg.lightnessF(), 0.1);
    }
    EXPECT_TRUE(Theme::tokensFor(Theme::Mode::Dark).dark);
    EXPECT_FALSE(Theme::tokensFor(Theme::Mode::Light).dark);
}

TEST(UiTheme, ModeStrings) {
    EXPECT_EQ(Theme::modeFromString("light"), Theme::Mode::Light);
    EXPECT_EQ(Theme::modeFromString(" System "), Theme::Mode::System);
    EXPECT_EQ(Theme::modeFromString("bogus", Theme::Mode::Light), Theme::Mode::Light);
    EXPECT_EQ(Theme::modeToString(Theme::Mode::Dark).toStdString(), "dark");
}

TEST(UiTheme, StatusGlyphsAreDistinct) {
    const QString ok = Theme::statusGlyph(Theme::Status::Ok), warn = Theme::statusGlyph(Theme::Status::Warn),
                  err = Theme::statusGlyph(Theme::Status::Err);
    EXPECT_NE(ok, warn);
    EXPECT_NE(ok, err);
    EXPECT_NE(warn, err);
}

// Text drawn on video (overlay chips, HUD, drop target) uses the fixed on-video ink over a black scrim; it must
// read even when the scrim sits over a white frame (scrim composited over white is the worst case).
TEST(UiTheme, OnVideoInkContrast) {
    const QColor overWhite = Theme::mix(QColor(Qt::white), Theme::scrim(0.63), 1.0);   // lightest Neutral chip scrim
    EXPECT_GE(Theme::contrastRatio(Theme::onVideo(), overWhite), 4.5);
    EXPECT_GE(Theme::contrastRatio(Theme::onVideo(), Theme::plotTokens().bg0), 4.5);
    // REC / LIVE chips: onAccent text on the rec/live fills
    for (auto m : {Theme::Mode::Dark, Theme::Mode::Light}) {
        const auto t = Theme::tokensFor(m);
        EXPECT_GE(Theme::contrastRatio(t.onAccent, t.accent), 4.5) << int(m);
    }
}
