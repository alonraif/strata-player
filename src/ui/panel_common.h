#pragma once
// Private helpers shared by the analysis panels (ScopesPanel, AudioMetersPanel, TimelineWidget,
// TsAnalyzerView, GraphsView, EventLogView). Header-only, no Q_OBJECT classes.
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include <QString>
#include <QWidget>
#include <cmath>
#include <functional>
#include "analysis/Events.h"

namespace panel {

inline QFont monoFont(double pointDelta = 0) {
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    double base = QGuiApplication::font().pointSizeF();
    if (base <= 0) base = 10;
    f.setPointSizeF(std::max(6.0, base + pointDelta));
    return f;
}
inline QFont uiFont(double pointDelta = 0) {
    QFont f = QGuiApplication::font();
    double base = f.pointSizeF();
    if (base <= 0) base = 10;
    f.setPointSizeF(std::max(6.0, base + pointDelta));
    return f;
}

inline QColor cGreen()  { return QColor(0x3f, 0xc1, 0x6c); }
inline QColor cAmber()  { return QColor(0xf0, 0xb4, 0x29); }
inline QColor cRed()    { return QColor(0xe5, 0x48, 0x4d); }
inline QColor cCoral()  { return QColor(0xff, 0x7a, 0x5c); }
inline QColor cBlue()   { return QColor(0x4c, 0x8d, 0xf6); }
inline QColor cCyan()   { return QColor(0x2d, 0xc4, 0xd6); }
inline QColor cPurple() { return QColor(0xa7, 0x7b, 0xf0); }
inline QColor cGray()   { return QColor(0x8b, 0x93, 0x9e); }
inline QColor plotBg()  { return QColor(0x0d, 0x10, 0x14); }

inline QColor blend(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(a.redF() * (1 - t) + b.redF() * t, a.greenF() * (1 - t) + b.greenF() * t,
                            a.blueF() * (1 - t) + b.blueF() * t, a.alphaF() * (1 - t) + b.alphaF() * t);
}
inline QColor textDim(const QPalette& p) { return blend(p.color(QPalette::WindowText), p.color(QPalette::Window), 0.45); }
inline QColor gridColor(const QPalette& p) { return blend(p.color(QPalette::WindowText), p.color(QPalette::Window), 0.85); }

inline QColor typeColor(lp::EventType t) {
    using T = lp::EventType;
    switch (t) {
    case T::Info: return cGray();
    case T::Warning: return cAmber();
    case T::Error: return cRed();
    case T::Scte35: return cCoral();
    case T::Timecode: return cCyan();
    case T::Caption: return cGreen();
    case T::Hdr: return cPurple();
    case T::Afd: return QColor(0x4f, 0xd1, 0xb0);
    case T::TsError: return QColor(0xff, 0x5d, 0x6c);
    case T::StreamChange: return cBlue();
    case T::Recording: return QColor(0xf0, 0x6e, 0xb4);
    }
    return cGray();
}

// h:mm:ss[.t] / m:ss[.t]
inline QString fmtTime(double s, int decimals = 0) {
    if (std::isnan(s) || std::isinf(s)) return QStringLiteral("--:--");
    bool neg = s < 0;
    if (neg) s = -s;
    double scale = std::pow(10.0, decimals);
    s = std::floor(s * scale + 0.5) / scale;
    long long whole = (long long)s;
    int h = int(whole / 3600), m = int((whole / 60) % 60), sec = int(whole % 60);
    QString r;
    if (h > 0) r = QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 2, 10, QChar('0'));
    else r = QString("%1:%2").arg(m).arg(sec, 2, 10, QChar('0'));
    if (decimals > 0) r += QString(".%1").arg(int(std::llround((s - double(whole)) * scale)), decimals, 10, QChar('0'));
    return neg ? "-" + r : r;
}

inline QString fmtMbps(double bps, int dec = 2) { return QString::number(bps / 1e6, 'f', dec); }

// Generic painting surface; avoids moc for tiny internal widgets.
class Canvas : public QWidget {
public:
    explicit Canvas(QWidget* parent = nullptr) : QWidget(parent) {}
    std::function<void(QPainter&, const QRect&)> onPaint;
    std::function<void(QMouseEvent*)> onPress;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (onPaint) onPaint(p, rect());
    }
    void mousePressEvent(QMouseEvent* e) override { if (onPress) onPress(e); else QWidget::mousePressEvent(e); }
};

// ---- SCTE-35 event interpretation (title is "splice_insert OUT id=0x4800008F dur=60.29s") -----------
struct ScteInfo {
    QString command;     // splice_insert, time_signal, ...
    QString eventId;     // "0x4800008F"
    enum Dir { None, Out, In } dir = None;
    double dur = NAN;    // break duration seconds
    bool cancel = false;
};

inline const nlohmann::json* findKey(const nlohmann::json& j, const char* key, int depth = 0) {
    if (depth > 8) return nullptr;
    if (j.is_object()) {
        auto it = j.find(key);
        if (it != j.end()) return &*it;
        for (auto& kv : j.items())
            if (auto* r = findKey(kv.value(), key, depth + 1)) return r;
    } else if (j.is_array()) {
        for (auto& v : j)
            if (auto* r = findKey(v, key, depth + 1)) return r;
    }
    return nullptr;
}

inline ScteInfo parseScte(const lp::AnalysisEvent& e) {
    ScteInfo s;
    QString t = QString::fromStdString(e.title);
    static const QRegularExpression cmdRe(R"(^\s*([A-Za-z_0-9]+))");
    if (auto m = cmdRe.match(t); m.hasMatch()) s.command = m.captured(1);
    static const QRegularExpression outRe(R"(\bOUT\b)"), inRe(R"(\bIN\b)"), durRe(R"(dur(?:ation)?\s*=\s*([0-9.]+)\s*s)"),
        idRe(R"(id\s*=\s*(0x[0-9A-Fa-f]+|\d+))");
    if (outRe.match(t).hasMatch()) s.dir = ScteInfo::Out;
    else if (inRe.match(t).hasMatch()) s.dir = ScteInfo::In;
    if (auto m = durRe.match(t); m.hasMatch()) s.dur = m.captured(1).toDouble();
    if (auto m = idRe.match(t); m.hasMatch()) s.eventId = m.captured(1);
    s.cancel = t.contains("cancel", Qt::CaseInsensitive);

    const auto& d = e.data;
    if (d.is_object() || d.is_array()) {
        if (s.dir == ScteInfo::None)
            if (auto* o = findKey(d, "out_of_network_indicator"))
                if (o->is_boolean() || o->is_number_integer()) s.dir = (o->is_boolean() ? o->get<bool>() : o->get<int>() != 0) ? ScteInfo::Out : ScteInfo::In;
        if (s.eventId.isEmpty())
            if (auto* o = findKey(d, "splice_event_id")) {
                if (o->is_number_unsigned()) s.eventId = QString("0x%1").arg(o->get<quint64>(), 8, 16, QChar('0')).toUpper().replace("0X", "0x");
                else if (o->is_string()) s.eventId = QString::fromStdString(o->get<std::string>());
            }
        if (std::isnan(s.dur))
            if (auto* o = findKey(d, "break_duration")) {
                if (o->is_number()) { double v = o->get<double>(); s.dur = v > 1e5 ? v / 90000.0 : v; }
                else if (o->is_object()) {
                    for (const char* k : {"seconds", "duration_sec", "duration_seconds", "sec"})
                        if (o->contains(k) && (*o)[k].is_number()) { s.dur = (*o)[k].get<double>(); break; }
                    if (std::isnan(s.dur) && o->contains("duration") && (*o)["duration"].is_number()) {
                        double v = (*o)["duration"].get<double>();
                        s.dur = v > 1e5 ? v / 90000.0 : v;
                    }
                }
            }
        if (s.command.isEmpty())
            if (auto* o = findKey(d, "command_name"); o && o->is_string()) s.command = QString::fromStdString(o->get<std::string>());
    }
    if (s.command.isEmpty()) s.command = QStringLiteral("scte35");
    return s;
}

inline QString fmtDur(double d) { return std::isnan(d) ? QStringLiteral("-") : QString::number(d, 'f', 2) + " s"; }

} // namespace panel
