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

// ---- SCTE-35 event interpretation -------------------------------------------------------------
// Structured data from lp::parseScte35 (see src/analysis/Scte35.cpp): the command object sits under
// data[<command name>], e.g. data["splice_insert"]["break_duration"]["duration_s"]. Segmentation
// descriptors (time_signal) map Start/End type ids to OUT/IN.
struct ScteInfo {
    QString command;     // splice_insert, time_signal, ...
    QString eventId;     // "0x4800008F"
    enum Dir { None, Out, In } dir = None;
    double dur = NAN;    // break / segmentation duration seconds
    bool cancel = false;
    QString segType;     // first segmentation_type_name, if any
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

inline bool jsonTrue(const nlohmann::json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0;
    return false;
}

inline QString hexId(const nlohmann::json& v) {
    if (v.is_number_unsigned() || v.is_number_integer())
        return QStringLiteral("0x%1").arg(v.get<quint64>(), 8, 16, QChar('0')).toUpper().replace("0X", "0x");
    if (v.is_string()) return QString::fromStdString(v.get<std::string>());
    return {};
}

inline ScteInfo parseScte(const lp::AnalysisEvent& e) {
    ScteInfo s;
    const auto& d = e.data;
    if (d.is_object()) {
        if (auto it = d.find("splice_command_name"); it != d.end() && it->is_string())
            s.command = QString::fromStdString(it->get<std::string>());
        if (auto it = d.find("splice_insert"); it != d.end() && it->is_object()) {
            const auto& si = *it;
            if (auto f = si.find("splice_event_id"); f != si.end()) s.eventId = hexId(*f);
            if (auto f = si.find("splice_event_cancel_indicator"); f != si.end()) s.cancel = jsonTrue(*f);
            if (!s.cancel)
                if (auto f = si.find("out_of_network_indicator"); f != si.end())
                    s.dir = jsonTrue(*f) ? ScteInfo::Out : ScteInfo::In;
            if (auto f = si.find("break_duration"); f != si.end() && f->is_object())
                if (auto ds = f->find("duration_s"); ds != f->end() && ds->is_number()) s.dur = ds->get<double>();
        }
        if (auto it = d.find("descriptors"); it != d.end() && it->is_array()) {
            for (const auto& desc : *it) {
                if (!desc.is_object() || !desc.contains("segmentation_type_id")) continue;
                if (s.segType.isEmpty() && desc.contains("segmentation_type_name") && desc["segmentation_type_name"].is_string())
                    s.segType = QString::fromStdString(desc["segmentation_type_name"].get<std::string>());
                if (s.dir == ScteInfo::None && !jsonTrue(desc.value("segmentation_event_cancel_indicator", nlohmann::json(0)))) {
                    int t = desc["segmentation_type_id"].is_number() ? desc["segmentation_type_id"].get<int>() : 0;
                    // Start/Begin type ids are even in the 0x10..0x51 ranges (0x10 Program Start, 0x22 Break Start,
                    // 0x30/0x32/0x34/0x36/0x38/0x3A/0x3C/0x3E/0x40/0x44/0x46/0x50 ... Start); End = Start + 1.
                    if (t >= 0x10) s.dir = (t % 2 == 0) ? ScteInfo::Out : ScteInfo::In;
                    if (std::isnan(s.dur) && desc.contains("segmentation_duration_s") && desc["segmentation_duration_s"].is_number())
                        s.dur = desc["segmentation_duration_s"].get<double>();
                    if (s.eventId.isEmpty() && desc.contains("segmentation_event_id")) s.eventId = hexId(desc["segmentation_event_id"]);
                }
            }
        }
    }
    if (s.command.isEmpty()) {
        static const QRegularExpression cmdRe(R"(^\s*([A-Za-z_0-9]+))");
        if (auto m = cmdRe.match(QString::fromStdString(e.title)); m.hasMatch()) s.command = m.captured(1);
        else s.command = QStringLiteral("scte35");
    }
    return s;
}

inline QString fmtDur(double d) { return std::isnan(d) ? QStringLiteral("-") : QString::number(d, 'f', 2) + " s"; }

} // namespace panel
