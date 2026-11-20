#include "Format.h"
#include <cmath>

namespace Format {

namespace {
QString two(qint64 v) { return QStringLiteral("%1").arg(v, 2, 10, QLatin1Char('0')); }

QString trimZeros(QString s) {
    if (!s.contains(QLatin1Char('.'))) return s;
    while (s.endsWith(QLatin1Char('0'))) s.chop(1);
    if (s.endsWith(QLatin1Char('.'))) s.chop(1);
    return s;
}
} // namespace

QString time(double s, int decimals) {
    if (std::isnan(s) || std::isinf(s)) return QStringLiteral("--:--");
    decimals = qBound(0, decimals, 3);
    const bool neg = s < 0;
    if (neg) s = -s;
    const double scale = std::pow(10.0, decimals);
    const qint64 units = qint64(std::floor(s * scale + 1e-6 * scale));  // whole display units, truncated
    const qint64 scaleI = qint64(scale);
    const qint64 whole = units / scaleI;
    const qint64 frac = units % scaleI;
    const qint64 h = whole / 3600, m = (whole / 60) % 60, sec = whole % 60;
    QString r = h > 0 ? QStringLiteral("%1:%2:%3").arg(h).arg(two(m), two(sec)) : QStringLiteral("%1:%2").arg(m).arg(two(sec));
    if (decimals > 0) r += QStringLiteral(".%1").arg(frac, decimals, 10, QLatin1Char('0'));
    return (neg && units > 0) ? QStringLiteral("-") + r : r;
}

QString timeMs(double s) {
    if (std::isnan(s) || std::isinf(s)) return QStringLiteral("-");
    const bool neg = s < 0;
    const qint64 ms = std::llround(std::fabs(s) * 1000.0);
    QString r = QStringLiteral("%1:%2:%3.%4").arg(two(ms / 3600000), two(ms / 60000 % 60), two(ms / 1000 % 60))
                    .arg(ms % 1000, 3, 10, QLatin1Char('0'));
    return neg && ms > 0 ? QStringLiteral("-") + r : r;
}

QString hms(double s) {
    if (std::isnan(s) || std::isinf(s) || s < 0) return QStringLiteral("--:--:--");
    const qint64 t = qint64(std::floor(s + 1e-6));
    return QStringLiteral("%1:%2:%3").arg(two(t / 3600), two(t / 60 % 60), two(t % 60));
}

QString timecode(double s, double fps, bool dropFrame) {
    if (std::isnan(s) || std::isinf(s) || std::isnan(fps) || fps <= 0 || s < 0) return QStringLiteral("--:--:--:--");
    const qint64 nominal = qint64(std::llround(fps));
    const qint64 frames = qint64(std::floor(s * fps + 1e-6));
    const qint64 ff = frames % std::max<qint64>(1, nominal);
    const qint64 t = frames / std::max<qint64>(1, nominal);
    return QStringLiteral("%1:%2:%3%4%5").arg(two(t / 3600), two(t / 60 % 60), two(t % 60))
        .arg(dropFrame ? QLatin1Char(';') : QLatin1Char(':')).arg(two(ff));
}

QString duration(double s) {
    if (std::isnan(s) || std::isinf(s)) return QStringLiteral("-");
    const bool neg = s < 0;
    s = std::fabs(s);
    QString r;
    if (s < 1.0) r = QStringLiteral("%1 ms").arg(std::llround(s * 1000.0));
    else if (s < 60.0) r = QStringLiteral("%1 s").arg(s, 0, 'f', s < 10.0 ? 2 : 1);
    else if (s < 3600.0) {
        const qint64 t = qint64(std::floor(s));
        r = QStringLiteral("%1 min %2 s").arg(t / 60).arg(two(t % 60));
    } else {
        const qint64 t = qint64(std::floor(s));
        r = QStringLiteral("%1 h %2 min").arg(t / 3600).arg(two(t / 60 % 60));
    }
    return neg ? QStringLiteral("-") + r : r;
}

QString seconds(double s, int decimals) {
    if (std::isnan(s)) return QStringLiteral("-");
    return QString::number(s, 'f', decimals) + QStringLiteral(" s");
}

QString bytes(qint64 n) {
    const bool neg = n < 0;
    double v = std::fabs(double(n));
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int u = 0;
    while (v >= 1024.0 && u < 5) { v /= 1024.0; ++u; }
    QString r;
    if (u == 0) r = QStringLiteral("%1 B").arg(qint64(v));
    else {
        const int dec = v >= 100 ? 0 : v >= 10 ? 1 : 2;
        // rounding may hit 1024.0 (e.g. 1023.99 KiB): promote to the next unit
        if (QString::number(v, 'f', dec).toDouble() >= 1024.0 && u < 5) { v /= 1024.0; ++u; }
        r = QStringLiteral("%1 %2").arg(QString::number(v, 'f', v >= 100 ? 0 : v >= 10 ? 1 : 2), QLatin1String(units[u]));
    }
    return neg ? QStringLiteral("-") + r : r;
}

QString bitrate(double bps) {
    if (std::isnan(bps) || bps <= 0) return QStringLiteral("-");
    if (bps >= 999.5e3) return QStringLiteral("%1 Mb/s").arg(bps / 1e6, 0, 'f', 2);
    if (bps >= 1e3) return QStringLiteral("%1 kb/s").arg(bps / 1e3, 0, 'f', 0);
    return QStringLiteral("%1 b/s").arg(bps, 0, 'f', 0);
}

QString mbps(double bps, int decimals) { return QString::number(bps / 1e6, 'f', decimals); }

QString rate(double fps) {
    if (std::isnan(fps) || fps <= 0) return QStringLiteral("-");
    return trimZeros(QString::number(fps, 'f', 3));
}

QString rate(int num, int den) {
    if (num <= 0 || den <= 0) return QStringLiteral("-");
    const double f = double(num) / double(den);
    // NTSC-family rates read as two decimals (29.97, 59.94) except 23.976
    QString s = QString::number(f, 'f', 3);
    if (den == 1001 && num != 24000) s = QString::number(f, 'f', 2);
    return trimZeros(s);
}

QString rateExact(int num, int den) {
    if (num <= 0 || den <= 0) return QStringLiteral("-");
    return QStringLiteral("%1/%2").arg(num).arg(den);
}

} // namespace Format
