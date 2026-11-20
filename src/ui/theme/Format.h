#pragma once
// Shared number/time formatting for every UI surface (one source of truth; replaces the per-file helpers).
// Pure functions, QtCore only - unit tested in tests/unit/ui_format_test.cpp.
#include <QString>
#include <QtGlobal>

namespace Format {

// Clock time for positions/durations: "m:ss" below one hour, "h:mm:ss" above; `decimals` (0..3) appends a
// fraction ("1:05.3"). Truncates toward zero (a player at 5.97 s shows 0:05, not 0:06) with a 1 µs epsilon so
// exact values such as 59.9999999 from float math still read 1:00. Negative values get a leading '-'.
// NaN/inf -> "--:--".
QString time(double sec, int decimals = 0);
// Convenience: time(sec, tenths ? 1 : 0).
inline QString time(double sec, bool tenths) { return time(sec, tenths ? 1 : 0); }
// Fixed-width "hh:mm:ss.mmm" (rounded to the millisecond), for inspector/report fields. NaN -> "-".
QString timeMs(double sec);
// Fixed-width "hh:mm:ss" (truncated), e.g. recording duration. NaN/negative -> "--:--:--".
QString hms(double sec);
// SMPTE-style timecode "hh:mm:ss:ff" ("hh:mm:ss;ff" when dropFrame) from seconds at `fps` (no drop-frame
// arithmetic is applied - the separator only labels it). fps <= 0 or NaN -> "--:--:--:--".
QString timecode(double sec, double fps, bool dropFrame = false);
// Short human duration: "850 ms", "12.3 s", "4 min 05 s", "2 h 03 min". NaN -> "-".
QString duration(double sec);
// Seconds with fixed decimals and unit: "1.50 s" (NaN -> "-"); kept for panel_common fmtDur().
QString seconds(double sec, int decimals = 2);

// Binary byte sizes: "512 B", "1.50 KiB", "6.67 MiB", "1.23 GiB", "2.00 TiB" (3 significant digits).
QString bytes(qint64 n);
// Bit rate: >= 1 Mb/s "6.97 Mb/s" (2 decimals), >= 1 kb/s "850 kb/s", else "120 b/s"; <= 0 or NaN -> "-".
QString bitrate(double bps);
// Bit rate in Mb/s without unit, fixed decimals ("6.97"); kept for panel_common fmtMbps().
QString mbps(double bps, int decimals = 2);

// Frame/sample rate from a rational: 30000/1001 -> "29.97", 25/1 -> "25", 24000/1001 -> "23.976",
// 60/1 -> "60"; den <= 0 or num <= 0 -> "-". Up to 3 decimals, trailing zeros trimmed.
QString rate(int num, int den);
QString rate(double fps);
// Exact ratio form for tooltips/reports: "30000/1001", "25/1".
QString rateExact(int num, int den);

} // namespace Format
