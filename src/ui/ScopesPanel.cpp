#include "ScopesPanel.h"
#include <QActionGroup>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include <array>
#include <map>
#include <mutex>
#include <tuple>
#include "analysis/Scopes.h"
#include "analysis/dsp_scope_geom.h"
#include "panel_common.h"
#include "theme/Icons.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"

namespace {

enum class Mode { Waveform = 0, Parade, Vector, Hist, False };
constexpr int kModeCount = 5;
constexpr int kMaxSlots = 3;

struct ModeInfo { const char* icon; const char* shortText; const char* longText; };
const ModeInfo kModes[kModeCount] = {
    {"activity", QT_TRANSLATE_NOOP("Scopes", "Wave"), QT_TRANSLATE_NOOP("Scopes", "Waveform (luma)")},
    {"audio-lines", QT_TRANSLATE_NOOP("Scopes", "Parade"), QT_TRANSLATE_NOOP("Scopes", "RGB / YUV parade")},
    {"crosshair", QT_TRANSLATE_NOOP("Scopes", "Vector"), QT_TRANSLATE_NOOP("Scopes", "Vectorscope")},
    {"chart-column", QT_TRANSLATE_NOOP("Scopes", "Hist"), QT_TRANSLATE_NOOP("Scopes", "Histogram")},
    {"eye", QT_TRANSLATE_NOOP("Scopes", "False"), QT_TRANSLATE_NOOP("Scopes", "False colour")},
};

// Per-slot display options (everything except Mode only affects painting, except parade type and vector zoom,
// which change what is computed).
struct SlotOpts {
    Mode mode = Mode::Waveform;
    int scale = 0;          // waveform/parade: 0 IRE, 1 mV, 2 8-bit, 3 10-bit
    bool setup = false;     // 7.5 IRE setup line
    int paradeType = 0;     // 0 RGB, 1 YUV
    bool zoom2 = false;     // vectorscope x2
    int targets = 2;        // vectorscope: 0 = 75%, 1 = 100%, 2 = both
    bool rgbHist = false;
    bool logHist = true;
};

QImage toImage(const lp::ScopeImage& s) {
    if (s.width <= 0 || s.height <= 0 || s.argb.size() < size_t(s.width) * s.height) return {};
    QImage img(s.width, s.height, QImage::Format_ARGB32);
    for (int y = 0; y < s.height; ++y) memcpy(img.scanLine(y), &s.argb[size_t(y) * s.width], size_t(s.width) * 4);
    return img;
}

// ---- graticule stripping -------------------------------------------------------------------------------
// The analysis layer bakes its own graticule into the scope images. We draw broadcast graticules in the
// widget instead, so the baked one is removed: the graticule-only image is rebuilt by taking the per-channel
// minimum of two scopes of tiny flat images (hits are purely additive, the graticule is identical), and any
// pixel equal to it becomes transparent.
using BaseKey = std::tuple<int, int, int, bool, int>;  // kind, w, h, fullRange, matrix
std::mutex g_baseMutex;
std::map<BaseKey, std::vector<uint32_t>> g_base;

lp::YuvImage flatYuv(int y, int u, int v, bool full, int matrix) {
    lp::YuvImage im;
    im.width = im.height = 1;
    im.fullRange = full;
    im.matrix = matrix;
    im.y = {uint8_t(y)};
    im.u = {uint8_t(u)};
    im.v = {uint8_t(v)};
    return im;
}

void stripGraticule(lp::ScopeImage& img, int kind, bool full, int matrix) {
    if (img.argb.empty()) return;
    const BaseKey key{kind, img.width, img.height, full, matrix};
    std::vector<uint32_t> base;
    {
        std::lock_guard<std::mutex> lk(g_baseMutex);
        auto it = g_base.find(key);
        if (it != g_base.end()) base = it->second;
    }
    if (base.empty()) {
        auto make = [&](const lp::YuvImage& im) {
            if (kind == 3) return lp::computeVectorscope(im, img.width);
            lp::WaveformMode m = kind == 1 ? lp::WaveformMode::RgbParade : kind == 2 ? lp::WaveformMode::YuvParade : lp::WaveformMode::Luma;
            return lp::computeWaveform(im, m, img.width, img.height);
        };
        lp::ScopeImage a = make(flatYuv(64, 100, 150, full, matrix));
        lp::ScopeImage b = make(flatYuv(200, 160, 100, full, matrix));
        if (a.argb.size() != img.argb.size() || b.argb.size() != img.argb.size()) return;
        base.resize(a.argb.size());
        for (size_t i = 0; i < base.size(); ++i) {
            uint32_t px = 0xFF000000u;
            for (int sh : {0, 8, 16}) px |= std::min((a.argb[i] >> sh) & 0xFF, (b.argb[i] >> sh) & 0xFF) << sh;
            base[i] = px;
        }
        std::lock_guard<std::mutex> lk(g_baseMutex);
        if (g_base.size() > 24) g_base.clear();
        g_base[key] = base;
    }
    for (size_t i = 0; i < img.argb.size(); ++i)
        if (img.argb[i] == base[i]) img.argb[i] = 0;
}

struct Request {
    std::array<bool, 3> wave{false, false, false};  // luma, rgb parade, yuv parade
    bool vec = false, vecZoom = false, hist = false, fc = false;
};

struct ScopeResult {
    std::array<QImage, 3> wave;
    QImage vec, falseColor;
    lp::Histogram hist;
    bool hasHist = false;
    bool fullRange = false;
    int matrix = 709;
    bool vecZoomed = false;
};

// Colours of the false-colour zones, mirroring lp::computeFalseColor (analysis/Scopes.cpp) for the legend.
// Deliberately literal (not theme tokens): the legend must match the analysis output pixel for pixel.
struct FcZone { uint32_t rgb; const char* label; };
constexpr FcZone kFcZones[] = {
    {0x8000C0, "<0"}, {0x0030FF, "0-2"}, {0x00A0A0, "2-10"}, {0x20C040, "42-52"}, {0xFF8000, "90-100"}, {0xFF0000, ">100"},
};

inline double snapPx(double v, double dpr) { return std::floor(v * dpr) / dpr + 0.5 / dpr; }
inline QColor withAlpha(QColor c, double a) { c.setAlphaF(a); return c; }

class ScopeView : public QWidget {
public:
    explicit ScopeView(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(120, 90);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        connect(&Theme::instance(), &Theme::changed, this, [this] { update(); });
    }
    SlotOpts opts;
    std::shared_ptr<const ScopeResult> res;

    void setResult(std::shared_ptr<const ScopeResult> r) { res = std::move(r); update(); }
    void refreshTip() {
        setToolTip(tr(kModes[int(opts.mode)].longText) + "\n" + tr("Click the sliders button for scale and display options"));
        setAccessibleName(tr(kModes[int(opts.mode)].longText));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const auto& t = Theme::plotTokens();
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), Theme::rMd, Theme::rMd);
        p.fillPath(clip, t.plotBg);
        p.setClipPath(clip);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -2));
        if (!hasData()) { paintEmpty(p, t); return; }
        switch (opts.mode) {
        case Mode::Waveform:
        case Mode::Parade: paintWave(p, t); break;
        case Mode::Vector: paintVec(p, t); break;
        case Mode::Hist: paintHist(p, t); break;
        case Mode::False: paintFalse(p, t); break;
        }
    }

private:
    const QImage* waveImage() const {
        if (!res) return nullptr;
        int i = opts.mode == Mode::Parade ? (opts.paradeType == 1 ? 2 : 1) : 0;
        return res->wave[i].isNull() ? nullptr : &res->wave[i];
    }
    bool hasData() const {
        if (!res) return false;
        switch (opts.mode) {
        case Mode::Waveform:
        case Mode::Parade: return waveImage() != nullptr;
        case Mode::Vector: return !res->vec.isNull();
        case Mode::Hist: return res->hasHist;
        case Mode::False: return !res->falseColor.isNull();
        }
        return false;
    }
    double dpr() const { return devicePixelRatioF(); }

    void paintEmpty(QPainter& p, const Theme::Tokens& t) {
        const int ic = 28;
        QPixmap pm = Icons::pixmap(kModes[int(opts.mode)].icon, ic, t.plotFgDim, dpr());
        QFontMetrics fm(p.font());
        QString txt = tr("No scope data");
        int total = ic + 6 + fm.height();
        int y0 = (height() - total) / 2;
        p.drawPixmap((width() - ic) / 2, y0, pm);
        p.setPen(t.plotFgDim);
        p.drawText(QRect(0, y0 + ic + 6, width(), fm.height()), Qt::AlignHCenter | Qt::AlignTop, txt);
    }

    // ---- waveform / parade ----
    void paintWave(QPainter& p, const Theme::Tokens& t) {
        const QImage& image = *waveImage();
        const bool rgb = opts.mode == Mode::Parade && opts.paradeType == 0;
        const bool nominalFull = res->fullRange || rgb;
        const int left = 40;
        QRect plot(left, 10, width() - left - 8, height() - 20);
        if (plot.width() < 20 || plot.height() < 20) return;
        const double d = dpr();
        QFontMetrics fm(p.font());
        auto codeAt = [&](double ire) { return nominalFull ? 255.0 * ire / 100.0 : 16.0 + 219.0 * ire / 100.0; };
        auto yAt = [&](double code) { return snapPx(plot.top() + (255.0 - code) / 255.0 * (plot.height() - 1), d); };

        struct Lv { double ire; QString label; };
        QVector<Lv> lv;
        switch (opts.scale) {
        case 1: for (int mv = 0; mv <= 700; mv += 100) lv.push_back({mv / 7.0, QString::number(mv)}); break;
        case 2: for (int i = 0; i <= 100; i += 20) lv.push_back({double(i), QString::number(int(std::lround(codeAt(i))))}); break;
        case 3: for (int i = 0; i <= 100; i += 20) lv.push_back({double(i), QString::number(int(std::lround(codeAt(i) * 4)))}); break;
        default: for (int i = 0; i <= 100; i += 20) lv.push_back({double(i), QString::number(i)}); break;
        }
        // graticule lines (under the trace)
        for (const Lv& l : lv) {
            const bool strong = l.ire <= 0.01 || l.ire >= 99.99;
            p.setPen(QPen(strong ? withAlpha(t.plotGridStrong, 0.55) : withAlpha(t.plotGrid, 0.5), 0));
            double y = yAt(codeAt(l.ire));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
        if (opts.setup) {
            QPen pen(withAlpha(t.warn, 0.55), 0, Qt::CustomDashLine);
            pen.setDashPattern({3, 3});
            p.setPen(pen);
            double y = yAt(codeAt(7.5));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
        // parade section dividers + labels
        const int nsec = opts.mode == Mode::Parade ? 3 : 1;
        for (int s = 1; s < nsec; ++s) {
            p.setPen(QPen(withAlpha(t.plotGridStrong, 0.5), 0));
            double x = snapPx(plot.left() + s * plot.width() / double(nsec), d);
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
        // trace
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(plot, image);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        if (nsec == 3) {
            const QColor cols[2][3] = {{t.chR, t.chG, t.chB}, {t.luma, t.chB, t.chR}};
            const char* names[2][3] = {{"R", "G", "B"}, {"Y", "Cb", "Cr"}};
            QFont bf = p.font(); bf.setBold(true); p.setFont(bf);
            for (int s = 0; s < 3; ++s) {
                p.setPen(cols[rgb ? 0 : 1][s]);
                p.drawText(plot.left() + s * plot.width() / 3 + 5, plot.top() + fm.ascent() + 2, names[rgb ? 0 : 1][s]);
            }
            p.setFont(Theme::font(Theme::FontRole::MonoNum, -2));
        }
        // scale labels (left)
        p.setPen(t.plotFgDim);
        for (const Lv& l : lv) {
            double y = yAt(codeAt(l.ire));
            int ty = std::clamp(int(y) + fm.ascent() / 2 - 1, plot.top() + fm.ascent() - 2, plot.bottom() + 3);
            p.drawText(plot.left() - 7 - fm.horizontalAdvance(l.label), ty, l.label);
        }
        if (opts.setup && opts.scale == 0) {
            double y = yAt(codeAt(7.5)), y0 = yAt(codeAt(0));
            if (y0 - y > fm.height() + 1) {
                p.setPen(withAlpha(t.warn, 0.9));
                p.drawText(plot.left() - 7 - fm.horizontalAdvance("7.5"), int(y) + fm.ascent() / 2 - 1, "7.5");
            }
        }
        // unit caption (top-right inside)
        static const char* units[] = {"IRE", "mV", "8-bit", "10-bit"};
        QString u = units[std::clamp(opts.scale, 0, 3)];
        p.setPen(t.plotFgDim);
        p.drawText(plot.right() - fm.horizontalAdvance(u) - 4, plot.top() + fm.ascent() + 2, u);
        p.setPen(QPen(t.plotGrid, 0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(snapPx(plot.left(), d), snapPx(plot.top(), d), plot.width() - 1, plot.height() - 1));
    }

    // ---- vectorscope ----
    void paintVec(QPainter& p, const Theme::Tokens& t) {
        const QImage& image = res->vec;
        const int side = std::min(width(), height()) - 12;
        if (side < 40) return;
        const QRectF r((width() - side) / 2.0, (height() - side) / 2.0, side, side);
        const int sz = image.width();
        const bool zoom = opts.zoom2;
        const QRectF src = zoom ? QRectF(sz / 4.0, sz / 4.0, sz / 2.0, sz / 2.0) : QRectF(0, 0, sz, sz);
        auto map = [&](double cb, double cr, QPointF& out) {
            double x, y;
            lp::dsp::vectorscopePos(cb, cr, sz, x, y);
            out = QPointF(r.left() + (x + 0.5 - src.x()) / src.width() * r.width(), r.top() + (y + 0.5 - src.y()) / src.height() * r.height());
        };
        const double pxPerImg = r.width() / src.width();
        const double d = dpr();
        QPointF c;
        map(0, 0, c);
        c = QPointF(snapPx(c.x(), d), snapPx(c.y(), d));

        p.save();
        p.setClipRect(r.adjusted(0, 0, 0, 0), Qt::IntersectClip);
        p.setRenderHint(QPainter::Antialiasing, true);
        // circle + cross + skin line
        const double rad = 0.53 * 0.92 * (sz - 1) * pxPerImg;
        p.setPen(QPen(withAlpha(t.plotGridStrong, 0.7), 0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, rad, rad);
        p.setPen(QPen(withAlpha(t.plotGrid, 0.6), 0));
        p.drawEllipse(c, rad * 0.5, rad * 0.5);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.drawLine(QPointF(r.left(), c.y()), QPointF(r.right(), c.y()));
        p.drawLine(QPointF(c.x(), r.top()), QPointF(c.x(), r.bottom()));
        p.setPen(QPen(withAlpha(t.plotFg, 0.55), 0));
        for (int s : {-1, 1}) {  // centre cross ticks
            p.drawLine(QPointF(c.x() + s * 2, c.y()), QPointF(c.x() + s * 6, c.y()));
            p.drawLine(QPointF(c.x(), c.y() + s * 2), QPointF(c.x(), c.y() + s * 6));
        }
        const double ang = 123.0 * M_PI / 180.0;
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(withAlpha(t.warn, 0.7), 0, Qt::CustomDashLine));
        {
            QPen sp(withAlpha(t.warn, 0.7), 0, Qt::CustomDashLine);
            sp.setDashPattern({4, 3});
            p.setPen(sp);
            p.drawLine(c, QPointF(c.x() + rad * std::cos(ang), c.y() - rad * std::sin(ang)));
        }
        // colour-bar targets
        const lp::dsp::MatrixCoeffs mc = lp::dsp::matrixCoeffs(res->matrix);
        struct Col { double r, g, b; const char* name; QColor col; };
        const Col cols[6] = {{1, 0, 0, "R", t.chR}, {1, 0, 1, "Mg", t.pink}, {0, 0, 1, "B", t.chB},
                             {0, 1, 1, "Cy", t.cyan}, {0, 1, 0, "G", t.chG}, {1, 1, 0, "Yl", t.warn}};
        const double bh = lp::dsp::vectorscopeBoxHalf(sz) * pxPerImg * 0.8;
        QFont lf = p.font();
        p.setFont(lf);
        QFontMetrics fm(lf);
        p.setRenderHint(QPainter::Antialiasing, false);
        for (const Col& cl : cols) {
            for (double amp : {1.0, 0.75}) {
                if (opts.targets == 0 && amp == 1.0) continue;
                if (opts.targets == 1 && amp != 1.0) continue;
                double yn, cb, cr;
                lp::dsp::rgbToNorm(cl.r * amp, cl.g * amp, cl.b * amp, mc, yn, cb, cr);
                QPointF pt;
                map(cb, cr, pt);
                pt = QPointF(snapPx(pt.x(), d), snapPx(pt.y(), d));
                const bool primary = (opts.targets == 2) ? amp == 0.75 : true;
                p.setPen(QPen(withAlpha(cl.col, primary ? 0.9 : 0.45), 0));
                p.drawRect(QRectF(pt.x() - bh, pt.y() - bh, bh * 2, bh * 2));
                if (amp == 0.75 || opts.targets == 1) {
                    // letter label pushed away from the centre
                    QPointF dir = pt - c;
                    double len = std::hypot(dir.x(), dir.y());
                    if (len > 1) dir /= len;
                    QPointF lp2 = pt + dir * (bh + 9);
                    QString nm = cl.name;
                    p.setPen(withAlpha(cl.col, 0.95));
                    p.drawText(QPointF(lp2.x() - fm.horizontalAdvance(nm) / 2.0, lp2.y() + fm.ascent() / 2.0 - 1), nm);
                }
            }
        }
        p.restore();
        // skin tone label + frame
        p.setPen(withAlpha(t.warn, 0.9));
        p.setPen(t.plotFgDim);
        QString zt = zoom ? "x2" : "x1";
        p.drawText(int(r.left()) + 4, int(r.top()) + fm.ascent() + 2, zt);
        p.setPen(QPen(t.plotGrid, 0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(snapPx(r.left(), d), snapPx(r.top(), d), r.width() - 1, r.height() - 1));
        // trace on top
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, image, src);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    }

    // ---- histogram ----
    void paintHist(QPainter& p, const Theme::Tokens& t) {
        const lp::Histogram& hist = res->hist;
        QRect plot(10, 8, width() - 20, height() - 28);
        if (plot.width() < 30 || plot.height() < 20) return;
        const double d = dpr();
        QFontMetrics fm(p.font());
        for (int i = 0; i <= 4; ++i) {  // vertical grid at 0/64/128/192/255
            double x = snapPx(plot.left() + i * (plot.width() - 1) / 4.0, d);
            p.setPen(QPen(i == 0 || i == 4 ? withAlpha(t.plotGridStrong, 0.55) : withAlpha(t.plotGrid, 0.5), 0));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
        p.setPen(QPen(withAlpha(t.plotGrid, 0.5), 0));
        for (int i = 1; i < 4; ++i) {
            double y = snapPx(plot.top() + i * plot.height() / 4.0, d);
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
        if (!res->fullRange) {  // legal range 16..235
            QPen pen(withAlpha(t.plotFgDim, 0.5), 0, Qt::CustomDashLine);
            pen.setDashPattern({2, 3});
            p.setPen(pen);
            for (int code : {16, 235}) {
                double x = snapPx(plot.left() + code / 255.0 * (plot.width() - 1), d);
                p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            }
        }
        const bool logScale = opts.logHist;
        auto series = [&](const std::array<uint32_t, 256>& h, QColor c, bool plus) {
            double mx = 1;
            for (int i = 1; i < 255; ++i) mx = std::max<double>(mx, h[i]);
            double norm = logScale ? 1.0 / std::log1p(mx * 1.1) : 1.0 / (mx * 1.05);
            QPainterPath path;
            path.moveTo(plot.left(), plot.bottom());
            for (int px = 0; px < plot.width(); ++px) {
                int bin = std::clamp(int(std::lround(double(px) / (plot.width() - 1) * 255.0)), 0, 255);
                double v = std::min(1.0, (logScale ? std::log1p(double(h[bin])) : double(h[bin])) * norm);
                path.lineTo(plot.left() + px, plot.bottom() - v * (plot.height() - 1));
            }
            path.lineTo(plot.right(), plot.bottom());
            path.closeSubpath();
            p.save();
            if (plus) p.setCompositionMode(QPainter::CompositionMode_Plus);
            p.fillPath(path, withAlpha(c, plus ? 0.47 : 0.55));
            p.setPen(QPen(withAlpha(c, plus ? 0.8 : 0.9), 1));
            p.drawPath(path);
            p.restore();
        };
        p.setRenderHint(QPainter::Antialiasing);
        if (opts.rgbHist) {
            series(hist.r, t.chR, true);
            series(hist.g, t.chG, true);
            series(hist.b, t.chB, true);
        } else
            series(hist.y, t.luma, false);
        p.setRenderHint(QPainter::Antialiasing, false);
        // clip markers
        auto total = [](const std::array<uint32_t, 256>& h) { uint64_t s = 0; for (auto v : h) s += v; return double(std::max<uint64_t>(s, 1)); };
        const double tot = total(hist.y);
        auto frac = [&](int bin) {
            double f = hist.y[bin] / tot;
            if (opts.rgbHist) f = std::max({f, hist.r[bin] / tot, hist.g[bin] / tot, hist.b[bin] / tot});
            return f;
        };
        auto marker = [&](bool leftSide, double f) {
            if (f <= 0.005) return;
            QString s = QString::number(f * 100.0, 'f', f < 0.1 ? 1 : 0) + "%";
            int w = fm.horizontalAdvance(s) + 2;
            int x = leftSide ? plot.left() : plot.right() - 3;
            p.fillRect(QRect(x, plot.top(), 3, plot.height()), t.err);
            QPolygonF tri;
            double ax = leftSide ? plot.left() + 3 : plot.right() - 3;
            double dir = leftSide ? 1 : -1;
            tri << QPointF(ax, plot.top()) << QPointF(ax + dir * 7, plot.top()) << QPointF(ax, plot.top() + 7);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(t.err);
            p.drawPolygon(tri);
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(t.err);
            p.drawText(leftSide ? plot.left() + 8 : plot.right() - 8 - w, plot.top() + fm.ascent() + 1, s);
        };
        marker(true, frac(0));
        marker(false, frac(255));
        // axis labels
        p.setPen(t.plotFgDim);
        const char* labs[] = {"0", "64", "128", "192", "255"};
        for (int i = 0; i <= 4; ++i) {
            QString s = labs[i];
            int x = plot.left() + i * (plot.width() - 1) / 4;
            int tx = std::clamp(x - fm.horizontalAdvance(s) / 2, 2, width() - fm.horizontalAdvance(s) - 2);
            p.drawText(tx, height() - 5, s);
        }
        QString m = logScale ? tr("log") : tr("lin");
        p.drawText(plot.right() - fm.horizontalAdvance(m), plot.bottom() - 4, m);
    }

    // ---- false colour ----
    void paintFalse(QPainter& p, const Theme::Tokens& t) {
        const bool legend = height() > 140 && width() > 220;
        const int legendH = legend ? 20 : 0;
        QRect box = rect().adjusted(8, 8, -8, -8 - legendH);
        if (box.width() < 20 || box.height() < 20) return;
        QSize sz = res->falseColor.size().scaled(box.size(), Qt::KeepAspectRatio);
        QRect r(QPoint(box.center().x() - sz.width() / 2, box.center().y() - sz.height() / 2), sz);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, res->falseColor);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        if (!legend) return;
        QFontMetrics fm(p.font());
        int x = 10, y = height() - legendH + 4;
        for (const FcZone& z : kFcZones) {
            QString s = QString::fromLatin1(z.label);
            int need = 10 + 4 + fm.horizontalAdvance(s) + 10;
            if (x + need > width() - 6) break;
            p.fillRect(QRect(x, y + 1, 10, 10), QColor::fromRgb(z.rgb));
            p.setPen(QPen(t.plotGrid, 0));
            p.drawRect(QRect(x, y + 1, 9, 9));
            p.setPen(t.plotFgDim);
            p.drawText(x + 14, y + fm.ascent() - 1, s);
            x += need;
        }
        p.setPen(t.plotFgDim);
        QString ire = tr("IRE");
        p.drawText(width() - 8 - fm.horizontalAdvance(ire), y + fm.ascent() - 1, ire);
    }
};

// One scope slot: header (mode switcher + options menu) over a ScopeView.
class ScopeSlot : public QWidget {
public:
    std::function<void()> onChanged;  // mode / option change (recompute + persist)
    ScopeView* view = nullptr;
    Segmented* seg = nullptr;
    IconButton* optBtn = nullptr;

    ScopeSlot(int index, QWidget* parent = nullptr) : QWidget(parent), idx(index) {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(Theme::s1);
        auto* h = new QHBoxLayout;
        h->setSpacing(Theme::s1);
        seg = new Segmented;
        seg->setAccessibleName(tr("Scope mode"));
        for (const ModeInfo& m : kModes) seg->addItem(tr(m.shortText), m.icon, tr(m.longText));
        optBtn = new IconButton("sliders-horizontal", tr("Scope options"));
        optBtn->setAccessibleName(tr("Scope options"));
        optBtn->setPopupMode(QToolButton::InstantPopup);
        menu = new QMenu(optBtn);
        optBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToShow, this, [this] { rebuildMenu(); });
        h->addWidget(seg);
        h->addStretch(1);
        h->addWidget(optBtn);
        v->addLayout(h);
        view = new ScopeView;
        v->addWidget(view, 1);
        connect(seg, &Segmented::currentChanged, this, [this](int i) {
            if (i < 0 || i >= kModeCount) return;
            view->opts.mode = Mode(i);
            syncMode();
            if (onChanged) onChanged();
        });
        load();
        seg->setCurrentIndex(int(view->opts.mode));
        syncMode();
    }

    void applyNarrow(bool narrow) {
        if (narrow == iconOnly) return;
        iconOnly = narrow;
        for (int i = 0; i < kModeCount; ++i) seg->setItemText(i, narrow ? QString() : tr(kModes[i].shortText));
        seg->updateGeometry();
    }

    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        applyNarrow(width() < 400);
    }

    void save() const {
        QSettings s;
        const SlotOpts& o = view->opts;
        const QString k = QString("scopes/slot%1/").arg(idx);
        s.setValue(k + "mode", int(o.mode));
        s.setValue(k + "scale", o.scale);
        s.setValue(k + "setup", o.setup);
        s.setValue(k + "parade", o.paradeType);
        s.setValue(k + "zoom2", o.zoom2);
        s.setValue(k + "targets", o.targets);
        s.setValue(k + "rgbHist", o.rgbHist);
        s.setValue(k + "logHist", o.logHist);
    }

private:
    int idx;
    QMenu* menu = nullptr;
    bool iconOnly = false;

    void load() {
        QSettings s;
        static const Mode defaults[kMaxSlots] = {Mode::Waveform, Mode::Vector, Mode::Hist};
        SlotOpts& o = view->opts;
        const QString k = QString("scopes/slot%1/").arg(idx);
        o.mode = Mode(std::clamp(s.value(k + "mode", int(defaults[idx % kMaxSlots])).toInt(), 0, kModeCount - 1));
        o.scale = std::clamp(s.value(k + "scale", 0).toInt(), 0, 3);
        o.setup = s.value(k + "setup", false).toBool();
        o.paradeType = std::clamp(s.value(k + "parade", 0).toInt(), 0, 1);
        o.zoom2 = s.value(k + "zoom2", false).toBool();
        o.targets = std::clamp(s.value(k + "targets", 2).toInt(), 0, 2);
        o.rgbHist = s.value(k + "rgbHist", false).toBool();
        o.logHist = s.value(k + "logHist", true).toBool();
    }
    void syncMode() {
        optBtn->setEnabled(view->opts.mode != Mode::False);
        view->refreshTip();
        view->update();
        save();
    }
    void changed() {
        view->update();
        save();
        if (onChanged) onChanged();
    }
    void radio(const QString& title, const QStringList& names, int cur, std::function<void(int)> set) {
        menu->addSection(title);
        auto* g = new QActionGroup(menu);
        for (int i = 0; i < names.size(); ++i) {
            QAction* a = menu->addAction(names[i]);
            a->setCheckable(true);
            a->setChecked(i == cur);
            g->addAction(a);
            connect(a, &QAction::triggered, a, [set, i] { set(i); });
        }
    }
    void rebuildMenu() {
        menu->clear();
        SlotOpts& o = view->opts;
        auto scaleMenu = [&] {
            radio(tr("Scale"), {tr("IRE (%)"), tr("mV (0-700)"), tr("8-bit code"), tr("10-bit code")}, o.scale, [this](int i) { view->opts.scale = i; changed(); });
        };
        switch (o.mode) {
        case Mode::Waveform:
            scaleMenu();
            menu->addSeparator();
            {
                QAction* a = menu->addAction(tr("7.5 IRE setup line"));
                a->setCheckable(true);
                a->setChecked(o.setup);
                connect(a, &QAction::toggled, a, [this](bool on) { view->opts.setup = on; changed(); });
            }
            break;
        case Mode::Parade:
            radio(tr("Parade"), {tr("RGB"), tr("YUV (Y, Cb, Cr)")}, o.paradeType, [this](int i) { view->opts.paradeType = i; changed(); });
            scaleMenu();
            break;
        case Mode::Vector:
            radio(tr("Zoom"), {tr("x1"), tr("x2")}, o.zoom2 ? 1 : 0, [this](int i) { view->opts.zoom2 = i == 1; changed(); });
            radio(tr("Colour-bar targets"), {tr("75%"), tr("100%"), tr("75% and 100%")}, o.targets, [this](int i) { view->opts.targets = i; changed(); });
            break;
        case Mode::Hist:
            radio(tr("Channels"), {tr("Luma (Y)"), tr("RGB")}, o.rgbHist ? 1 : 0, [this](int i) { view->opts.rgbHist = i == 1; changed(); });
            radio(tr("Vertical scale"), {tr("Logarithmic"), tr("Linear")}, o.logHist ? 0 : 1, [this](int i) { view->opts.logHist = i == 0; changed(); });
            break;
        case Mode::False: break;
        }
    }
};

} // namespace

struct ScopesPanel::Impl {
    ScopesPanel* q = nullptr;
    std::array<ScopeSlot*, kMaxSlots> sslots{};
    int slotCount = 2;
    std::shared_ptr<const lp::VideoFrame> pending, lastFrame;
    std::shared_ptr<const ScopeResult> result;
    bool busy = false;
    QElapsedTimer last;
    QTimer* timer = nullptr;
    QFutureWatcher<ScopeResult>* watcher = nullptr;

    Request request() const {
        Request r;
        for (int i = 0; i < slotCount; ++i) {
            const SlotOpts& o = sslots[i]->view->opts;
            switch (o.mode) {
            case Mode::Waveform: r.wave[0] = true; break;
            case Mode::Parade: r.wave[o.paradeType == 1 ? 2 : 1] = true; break;
            case Mode::Vector: r.vec = true; r.vecZoom |= o.zoom2; break;
            case Mode::Hist: r.hist = true; break;
            case Mode::False: r.fc = true; break;
            }
        }
        return r;
    }

    void publish(std::shared_ptr<const ScopeResult> r) {
        result = std::move(r);
        for (auto* s : sslots) s->view->setResult(result);
    }

    void kick() {
        if (busy || !pending) return;
        qint64 el = last.isValid() ? last.elapsed() : 1000;
        if (el < 83) {
            if (!timer->isActive()) timer->start(int(83 - el));
            return;
        }
        auto fr = std::move(pending);
        pending.reset();
        auto yuv = fr->scope;
        if (!yuv || yuv->width <= 0 || yuv->height <= 0 || yuv->y.empty()) {
            publish(nullptr);
            return;
        }
        busy = true;
        last.restart();
        const Request rq = request();
        watcher->setFuture(QtConcurrent::run([yuv, rq]() {
            ScopeResult r;
            const bool full = yuv->fullRange;
            const int matrix = yuv->matrix;
            static const lp::WaveformMode modes[3] = {lp::WaveformMode::Luma, lp::WaveformMode::RgbParade, lp::WaveformMode::YuvParade};
            for (int i = 0; i < 3; ++i) {
                if (!rq.wave[i]) continue;
                lp::ScopeImage si = lp::computeWaveform(*yuv, modes[i], i == 0 ? 640 : 768, 256);
                stripGraticule(si, i, full, matrix);
                r.wave[i] = toImage(si);
            }
            if (rq.vec) {
                lp::ScopeImage si = lp::computeVectorscope(*yuv, rq.vecZoom ? 512 : 256);
                stripGraticule(si, 3, full, matrix);
                r.vec = toImage(si);
            }
            if (rq.hist) { r.hist = lp::computeHistogram(*yuv); r.hasHist = true; }
            if (rq.fc) r.falseColor = toImage(lp::computeFalseColor(*yuv));
            r.fullRange = full;
            r.matrix = matrix;
            r.vecZoomed = rq.vecZoom;
            return r;
        }));
    }

    void recompute() {
        if (lastFrame) { pending = lastFrame; kick(); }
    }
};

ScopesPanel::ScopesPanel(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    setAccessibleName(tr("Video scopes"));
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(Theme::s2, Theme::s1, Theme::s2, Theme::s2);
    root->setSpacing(Theme::s2);
    for (int i = 0; i < kMaxSlots; ++i) {
        auto* s = new ScopeSlot(i, this);
        s->setAccessibleDescription(tr("Scope slot %1").arg(i + 1));
        s->onChanged = [this] { d->recompute(); };
        d->sslots[i] = s;
        root->addWidget(s, 1);
    }
    d->sslots[2]->setVisible(false);

    d->timer = new QTimer(this);
    d->timer->setSingleShot(true);
    connect(d->timer, &QTimer::timeout, this, [this] { d->kick(); });
    d->watcher = new QFutureWatcher<ScopeResult>(this);
    connect(d->watcher, &QFutureWatcher<ScopeResult>::finished, this, [this] {
        d->busy = false;
        d->publish(std::make_shared<ScopeResult>(d->watcher->result()));
        d->kick();
    });
}

ScopesPanel::~ScopesPanel() {
    if (d && d->watcher) d->watcher->waitForFinished();
}

// Slots are added/removed by width in resizeEvent, so the minimum is one slot. Summing the minimums of
// all visible slots would pin the dock at 3 slots (~1300 px) and the window could never become narrow enough to drop one.
QSize ScopesPanel::minimumSizeHint() const { return {300, QWidget::minimumSizeHint().height()}; }

void ScopesPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const int n = width() < 500 ? 1 : width() < 900 ? 2 : 3;
    if (n != d->slotCount) {
        d->slotCount = n;
        for (int i = 0; i < kMaxSlots; ++i) d->sslots[i]->setVisible(i < n);
        d->recompute();
    }
}

void ScopesPanel::updateFrame(std::shared_ptr<const lp::VideoFrame> f) {
    if (!f) return;
    d->lastFrame = f;
    d->pending = std::move(f);
    d->kick();
}

void ScopesPanel::clear() {
    d->pending.reset();
    d->lastFrame.reset();
    d->publish(nullptr);
}
