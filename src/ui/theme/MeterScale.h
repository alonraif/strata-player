#pragma once
// Shared audio-meter scale: dBFS peak zones, true-peak limit, EBU R128 loudness zones/targets and the EBU
// +9 / +18 scale ranges. Used by AudioMetersPanel and meant to be adopted by the Multiviewer tile meters so
// every bar in the app agrees on where amber and red start.
//
//   QColor c = meter::peakColor(db, Theme::plotTokens());      // bar segment / peak-hold colour
//   meter::Zone z = meter::loudnessZone(lufs - target.lufs);   // ok within +-1 LU, warn +-1..3, over > +3
//   QColor t = meter::zoneColor(z, Theme::tok());              // readout text on a panel surface
//   QString glyph = meter::zoneGlyph(z);                       // never colour alone: check / triangle / cross
//
// Pass Theme::plotTokens() when painting on a dark well (bars, scopes) and Theme::tok() for text on panels.
#include <QColor>
#include <QString>
#include <cmath>
#include "Theme.h"

namespace meter {

// ---- sample / true peak (dBFS / dBTP) ----
constexpr double kPeakFloorDb = -60.0;      // bottom of the peak scale
constexpr double kPeakWarnDb = -18.0;       // amber from here (EBU PPM "test level" region)
constexpr double kPeakOverDb = -9.0;        // red from here (EBU Tech 3341: PPM permitted max level)
constexpr double kTruePeakLimitDb = -1.0;   // EBU R128 max permitted true peak: > -1 dBTP is an overshoot
constexpr double kTruePeakWarnDb = -3.0;    // approaching the limit

// ---- loudness zones, in LU relative to the target ----
constexpr double kLoudOkLu = 1.0;           // |delta| <= 1 LU: on target (EBU R128 tolerance +-0.5/+-1 LU)
constexpr double kLoudWarnLu = 3.0;         // 1..3 LU: warn; above +3 LU: over

enum class Zone { Ok, Warn, Over };

inline Zone peakZone(double db) {
    if (db > kPeakOverDb) return Zone::Over;
    if (db >= kPeakWarnDb) return Zone::Warn;
    return Zone::Ok;
}
inline Zone loudnessZone(double deltaLu) {
    if (std::fabs(deltaLu) <= kLoudOkLu) return Zone::Ok;
    if (deltaLu > kLoudWarnLu) return Zone::Over;
    return Zone::Warn;  // 1..3 LU either side, and anything quieter than -3 LU
}
inline Zone truePeakZone(double dbtp) {
    if (dbtp > kTruePeakLimitDb) return Zone::Over;
    if (dbtp >= kTruePeakWarnDb) return Zone::Warn;
    return Zone::Ok;
}

inline QColor zoneColor(Zone z, const Theme::Tokens& t) {
    switch (z) {
    case Zone::Ok: return t.loudOk;
    case Zone::Warn: return t.loudWarn;
    case Zone::Over: return t.loudOver;
    }
    return t.loudOk;
}
inline QColor peakColor(double db, const Theme::Tokens& t) { return zoneColor(peakZone(db), t); }

inline QString zoneGlyph(Zone z) {
    switch (z) {
    case Zone::Ok: return Theme::statusGlyph(Theme::Status::Ok);
    case Zone::Warn: return Theme::statusGlyph(Theme::Status::Warn);
    case Zone::Over: return Theme::statusGlyph(Theme::Status::Err);
    }
    return {};
}

// ---- loudness targets ----
struct Target {
    const char* id;    // QSettings value
    const char* name;  // menu / chip text (untranslated)
    double lufs;
    const char* unit;  // "LUFS" or "LKFS" (same quantity, ATSC names it LKFS)
};
inline constexpr Target kTargets[] = {
    {"ebu", "EBU R128", -23.0, "LUFS"},
    {"atsc", "ATSC A/85", -24.0, "LKFS"},
    {"stream14", "Streaming -14", -14.0, "LUFS"},
    {"stream16", "Streaming -16", -16.0, "LUFS"},
};
constexpr int kTargetCount = int(sizeof(kTargets) / sizeof(kTargets[0]));

// ---- EBU +9 / +18 loudness scale (LU relative to target; EBU Tech 3341 section 2.4) ----
struct ScaleRange {
    double lo, hi;       // LU
    double tick;         // minor tick spacing
    double label;        // label spacing
};
inline ScaleRange scaleRange(int plus) {
    return plus >= 18 ? ScaleRange{-36.0, 18.0, 3.0, 6.0} : ScaleRange{-18.0, 9.0, 1.0, 3.0};
}

} // namespace meter
