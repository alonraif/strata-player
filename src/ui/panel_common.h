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
#include "theme/Format.h"
#include "theme/Theme.h"

namespace panel {

// Fonts and colours come from the design system (src/ui/theme/Theme.h); these thin wrappers keep the
// existing panel call sites compiling and make every panel follow the active theme. `pointDelta` is in points.
inline QFont monoFont(double pointDelta = 0) { return Theme::font(Theme::FontRole::Mono, pointDelta); }
inline QFont uiFont(double pointDelta = 0) { return Theme::font(Theme::FontRole::Body, pointDelta); }

inline QColor cGreen()  { return Theme::tok().ok; }
inline QColor cAmber()  { return Theme::tok().warn; }
inline QColor cRed()    { return Theme::tok().err; }
inline QColor cCoral()  { return Theme::tok().scte; }
inline QColor cBlue()   { return Theme::tok().seriesVideo; }
inline QColor cCyan()   { return Theme::tok().cyan; }
inline QColor cPurple() { return Theme::tok().purple; }
inline QColor cGray()   { return Theme::tok().gray; }
inline QColor plotBg()  { return Theme::tok().plotBg; }

inline QColor blend(const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(a.redF() * (1 - t) + b.redF() * t, a.greenF() * (1 - t) + b.greenF() * t,
                            a.blueF() * (1 - t) + b.blueF() * t, a.alphaF() * (1 - t) + b.alphaF() * t);
}
// Secondary text / grid lines on chrome surfaces (the palette argument is kept for source compatibility).
inline QColor textDim(const QPalette&) { return Theme::tok().fgMuted; }
inline QColor gridColor(const QPalette&) { return Theme::tok().strokeStrong; }

// Coloured text via the Theme QSS hook QLabel[tone="ok"|"warn"|"err"|"info"|"muted"]; empty = default colour.
// Re-polishes only when the tone actually changes (cheap to call every update).
inline void setTone(QWidget* w, const char* tone) {
    const QVariant want = (tone && *tone) ? QVariant(QString::fromLatin1(tone)) : QVariant();
    if (w->property("tone") == want) return;
    w->setProperty("tone", want);
    Theme::repolish(w);
}

inline QColor typeColor(lp::EventType t) { return Theme::instance().typeColor(t); }

// h:mm:ss[.t] / m:ss[.t]  (see Format::time)
inline QString fmtTime(double s, int decimals = 0) { return Format::time(s, decimals); }
inline QString fmtMbps(double bps, int dec = 2) { return Format::mbps(bps, dec); }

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

inline QString fmtDur(double d) { return Format::seconds(d, 2); }

} // namespace panel
