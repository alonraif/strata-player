#include "GraphsView.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include "panel_common.h"
#include "theme/Icons.h"
#include "widgets/Chip.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"
#include "widgets/Toast.h"

namespace {
struct Frame { double pts; char type; int64_t size; };
struct Tick { double t, dts_ms, arr_ms; bool gap; };
constexpr int kGopFrames = 300;
constexpr int kMaxTicks = 1200;
constexpr size_t kMaxBins = 6 * 3600;

QColor pictColor(char t) {
    const Theme::Tokens& p = Theme::plotTokens();
    switch (t) {
    case 'I': return p.gopI;
    case 'P': return p.gopP;
    case 'B': return p.gopB;
    default: return p.plotFgDim;
    }
}
double niceCeil(double v) {
    if (v <= 0) return 1;
    double e = std::pow(10.0, std::floor(std::log10(v)));
    double m = v / e;
    double n = m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10;
    return n * e;
}

// Plot surface: reports hover position (invalid = (-1,-1)) to the paint callback.
class Plot : public QWidget {
public:
    std::function<void(QPainter&, const QRect&, const QPointF&)> onPaint;
    QPointF hover{-1, -1};
    Plot() {
        setMouseTracking(true);
        setMinimumHeight(96);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::TextAntialiasing);
        if (onPaint) onPaint(p, rect(), hover);
    }
    void mouseMoveEvent(QMouseEvent* e) override { hover = e->position(); update(); }
    void leaveEvent(QEvent*) override { hover = QPointF(-1, -1); update(); }
};

// Legend entry: a neutral pill with a series-coloured swatch.
class SeriesChip : public QWidget {
public:
    SeriesChip(const QString& text, std::function<QColor()> color, bool dashed = false, QWidget* parent = nullptr)
        : QWidget(parent), m_text(text), m_color(std::move(color)), m_dashed(dashed) {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAccessibleName(tr("Legend: %1").arg(text));
        connect(&Theme::instance(), &Theme::changed, this, [this] { updateGeometry(); update(); });
    }
    QSize sizeHint() const override {
        QFontMetricsF fm(Chip::defaultFont());
        return QSizeF(8 * 2 + 10 + 5 + std::ceil(fm.horizontalAdvance(m_text)), std::ceil(fm.height() + 6)).toSize();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Chip::Colors c = Chip::colors(Chip::Kind::Neutral);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(c.border, 1)); p.setBrush(c.bg);
        p.drawRoundedRect(r, Theme::rSm + 2, Theme::rSm + 2);
        const QColor sw = m_color();
        const double cy = height() / 2.0;
        if (m_dashed) {
            p.setPen(QPen(sw, 2)); p.drawLine(QPointF(8, cy), QPointF(18, cy));
        } else {
            p.setPen(Qt::NoPen); p.setBrush(sw);
            p.drawRoundedRect(QRectF(8, cy - 4, 10, 8), 2, 2);
        }
        p.setFont(Chip::defaultFont()); p.setPen(c.fg);
        p.drawText(QRectF(8 + 10 + 5, 0, width() - 8 * 2 - 15, height()), Qt::AlignVCenter | Qt::AlignLeft, m_text);
    }
private:
    QString m_text;
    std::function<QColor()> m_color;
    bool m_dashed;
};
} // namespace

struct GraphsView::Impl {
    GraphsView* q = nullptr;
    // bitrate
    std::map<long long, std::array<double, 4>> bins; // v,a,s,d bytes per second
    double latest = NAN;
    // GOP
    std::deque<Frame> frames;
    quint64 frameSeq = 0;
    // timing
    std::deque<Tick> ticks;
    double lastDts = NAN, lastWall = NAN;
    bool dirty = false;
    QTimer* timer = nullptr;
    Segmented* window = nullptr;
    QFrame *fBit = nullptr, *fGop = nullptr, *fJit = nullptr;
    Plot *cBit = nullptr, *cGop = nullptr, *cJit = nullptr;
    // stats chips
    Chip *gopN = nullptr, *gopM = nullptr, *gopPat = nullptr, *gopI = nullptr, *gopP = nullptr, *gopB = nullptr;
    Chip *jitMed = nullptr, *jitMax = nullptr, *jitDrops = nullptr;

    static constexpr double kWindows[5] = {30.0, 120.0, 600.0, 3600.0, 0.0};
    double windowSec() const { return kWindows[std::clamp(window->currentIndex(), 0, 4)]; }

    // ---- shared plot helpers -----------------------------------------------------------------------
    static QFont numFont() { return Theme::font(Theme::FontRole::MonoNum, -1.5); }
    static double snapTo(double v, double dpr) { return (std::floor(v * dpr) + 0.5) / dpr; }
    static QRect plotOf(const QRect& r) { return QRect(r.left() + 46, r.top() + 18, r.width() - 46 - 10, r.height() - 18 - 20); }

    // Dark well + the y-axis unit label above the tick labels.
    void axisFrame(QPainter& p, const QRect& plot, const QString& unit, const QString& /*unused*/ = {}) {
        const Theme::Tokens& t = Theme::tok();
        const Theme::Tokens& pt = Theme::plotTokens();
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath wp; wp.addRoundedRect(QRectF(plot), Theme::rSm, Theme::rSm);
        p.fillPath(wp, pt.plotBg);
        p.setRenderHint(QPainter::Antialiasing, false);
        if (!unit.isEmpty()) {
            p.setFont(Theme::font(Theme::FontRole::Caption));
            p.setPen(t.fgDim);
            p.drawText(QRectF(0, plot.top() - 19, plot.left() - 6, 11), Qt::AlignRight | Qt::AlignVCenter, unit);
        }
    }

    void yGrid(QPainter& p, const QRect& plot, double top, int decimals) {
        const Theme::Tokens& t = Theme::tok();
        const Theme::Tokens& pt = Theme::plotTokens();
        const double dpr = p.device()->devicePixelRatioF();
        p.setFont(numFont());
        QFontMetricsF fm(p.font());
        for (int i = 0; i <= 4; ++i) {
            double y = snapTo(plot.bottom() - double(i) / 4 * (plot.height() - 1), dpr);
            if (i > 0 && i < 4) { p.setPen(QPen(pt.plotGrid, 1)); p.drawLine(QPointF(plot.left() + 1, y), QPointF(plot.right() - 1, y)); }
            else if (i == 0) { p.setPen(QPen(pt.plotGridStrong, 1)); p.drawLine(QPointF(plot.left() + 1, y), QPointF(plot.right() - 1, y)); }
            const QString s = QString::number(top * i / 4, 'f', decimals);
            p.setPen(t.fgMuted);
            p.drawText(QPointF(plot.left() - 6 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
        }
    }

    void xLabel(QPainter& p, const QRect& plot, double x, const QString& s, bool grid) {
        const Theme::Tokens& t = Theme::tok();
        const Theme::Tokens& pt = Theme::plotTokens();
        const double dpr = p.device()->devicePixelRatioF();
        p.setFont(numFont());
        QFontMetricsF fm(p.font());
        const double sx = snapTo(x, dpr);
        if (grid) { p.setPen(QPen(pt.plotGrid, 1)); p.drawLine(QPointF(sx, plot.top() + 1), QPointF(sx, plot.bottom() - 1)); }
        p.setPen(t.fgMuted);
        double tx = std::clamp(x - fm.horizontalAdvance(s) / 2.0, double(plot.left() - 6), double(plot.right() + 10 - fm.horizontalAdvance(s)));
        p.drawText(QPointF(tx, plot.bottom() + fm.ascent() + 5), s);
    }

    void emptyState(QPainter& p, const QRect& plot, const char* icon, const QString& title, const QString& sub) {
        const Theme::Tokens& pt = Theme::plotTokens();
        const qreal dpr = p.device()->devicePixelRatioF();
        const bool big = plot.height() >= 90;
        const int isz = big ? 28 : 18;
        QFont tf = Theme::font(Theme::FontRole::BodyStrong), sf = Theme::font(Theme::FontRole::Caption);
        QFontMetricsF tm(tf), sm(sf);
        const double th = tm.height() + (big ? sm.height() + 2 : 0);
        double totalH = (big ? isz + 6 : 0) + th;
        double y = plot.center().y() - totalH / 2.0;
        if (big) {
            p.drawPixmap(QPointF(plot.center().x() - isz / 2.0, y), Icons::pixmap(icon, isz, pt.plotFgDim, dpr));
            y += isz + 6;
        }
        p.setFont(tf); p.setPen(pt.plotFg);
        p.drawText(QRectF(plot.left(), y, plot.width(), tm.height()), Qt::AlignHCenter | Qt::AlignTop, title);
        if (big) {
            p.setFont(sf); p.setPen(pt.plotFgDim);
            p.drawText(QRectF(plot.left() + 8, y + tm.height() + 2, plot.width() - 16, sm.height()), Qt::AlignHCenter | Qt::AlignTop,
                       sm.elidedText(sub, Qt::ElideRight, plot.width() - 16));
        }
    }

    // Vertical crosshair plus a value readout chip pinned near the top of the plot.
    void crosshair(QPainter& p, const QRect& plot, double x, const QString& text) {
        const Theme::Tokens& pt = Theme::plotTokens();
        const double dpr = p.device()->devicePixelRatioF();
        QColor c = pt.plotFg; c.setAlphaF(0.4f);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(c, 1));
        p.drawLine(QPointF(snapTo(x, dpr), plot.top() + 1), QPointF(snapTo(x, dpr), plot.bottom() - 1));
        QFont f = numFont(); f.setWeight(QFont::DemiBold);
        const QSizeF sz = Chip::sizeFor(text, {}, f);
        double cx = x + 10;
        if (cx + sz.width() > plot.right() - 4) cx = x - 10 - sz.width();
        cx = std::max<double>(cx, plot.left() + 4);
        p.setRenderHint(QPainter::Antialiasing, true);
        Chip::paint(p, QPointF(cx, plot.top() + 6), text, Chip::Kind::Neutral, {}, true, &f);
    }

    // Filled-area path helper for the stacked bitrate graph.
    // ---------------- bitrate
    void paintBitrate(QPainter& p, const QRect& r, const QPointF& hover) {
        const Theme::Tokens& pt = Theme::plotTokens();
        const QRect plot = plotOf(r);
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, QStringLiteral("Mb/s"), tr("Bitrate"));
        if (bins.empty() || std::isnan(latest)) {
            emptyState(p, plot, "chart-column", tr("No bitrate data yet"), tr("Bitrate appears here once packets arrive."));
            return;
        }
        double w = windowSec();
        long long endKey = (long long)std::floor(latest);        // newest (partial) bin excluded from scaling
        long long startKey = bins.begin()->first;
        if (w > 0) startKey = std::max(startKey, endKey - (long long)w);
        long long lastFull = endKey - 1;
        double span = double(std::max<long long>(1, lastFull - startKey + 1));
        double mx = 0;
        for (auto it = bins.lower_bound(startKey); it != bins.end() && it->first <= lastFull; ++it) {
            double s = 0; for (double v : it->second) s += v;
            mx = std::max(mx, s * 8.0);
        }
        double top = niceCeil(mx / 1e6 * 1.05);   // Mb/s
        if (top <= 0) top = 1;
        yGrid(p, plot, top, top < 4 ? 2 : 1);
        double step = 1;
        for (double s : {1., 2., 5., 10., 15., 30., 60., 120., 300., 600., 1800., 3600.}) { step = s; if (span / s <= 6) break; }
        for (double t = std::ceil(startKey / step) * step; t <= lastFull + 1; t += step)
            xLabel(p, plot, plot.left() + (t - startKey) / span * (plot.width() - 1), panel::fmtTime(t), true);
        // stacked areas: v (bottom), a, other
        const QColor cols[3] = {pt.seriesVideo, pt.seriesAudio, pt.seriesOther};
        int n = plot.width();
        std::vector<std::array<double, 3>> col(n, {0, 0, 0});
        std::vector<char> has(n, 0);
        for (auto it = bins.lower_bound(startKey); it != bins.end() && it->first <= lastFull; ++it) {
            int a = int(std::floor((it->first - startKey) / span * (n - 1)));
            int b = int(std::ceil((it->first + 1 - startKey) / span * (n - 1)));
            for (int x = std::max(0, a); x <= std::min(n - 1, b); ++x) {
                auto& c = col[x];
                c[0] = std::max(c[0], it->second[0] * 8e-6);
                c[1] = std::max(c[1], it->second[1] * 8e-6);
                c[2] = std::max(c[2], (it->second[2] + it->second[3]) * 8e-6);
                has[x] = 1;
            }
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.save();
        QPainterPath clip; clip.addRoundedRect(QRectF(plot).adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
        p.setClipPath(clip);
        for (int layer = 2; layer >= 0; --layer) {
            QPainterPath path;
            bool started = false; int lx = 0;
            for (int x = 0; x < n; ++x) {
                if (!has[x]) { if (started) { path.lineTo(plot.left() + lx, plot.bottom()); path.closeSubpath(); started = false; } continue; }
                double cum = 0; for (int k = 0; k <= layer; ++k) cum += col[x][k];
                double y = plot.bottom() - std::min(1.0, cum / top) * (plot.height() - 1);
                if (!started) { path.moveTo(plot.left() + x, plot.bottom()); path.lineTo(plot.left() + x, y); started = true; }
                else path.lineTo(plot.left() + x, y);
                lx = x;
            }
            if (started) { path.lineTo(plot.left() + lx, plot.bottom()); path.closeSubpath(); }
            QColor f = cols[layer]; f.setAlphaF(0.55f);
            p.setBrush(f);
            p.setPen(QPen(cols[layer].lighter(115), 1));
            p.drawPath(path);
        }
        p.restore();
        // hover readout
        if (plot.contains(hover.toPoint())) {
            long long key = startKey + (long long)std::floor((hover.x() - plot.left()) / double(plot.width() - 1) * span);
            key = std::clamp(key, startKey, std::max(startKey, lastFull));
            auto it = bins.find(key);
            QString text;
            if (it != bins.end()) {
                const auto& b = it->second;
                const double v = b[0] * 8e-6, a = b[1] * 8e-6, o = (b[2] + b[3]) * 8e-6;
                text = QStringLiteral("%1   V %2 · A %3 · other %4 · Σ %5 Mb/s")
                           .arg(panel::fmtTime(double(key), 0)).arg(v, 0, 'f', 2).arg(a, 0, 'f', 2).arg(o, 0, 'f', 2).arg(v + a + o, 0, 'f', 2);
            } else text = QStringLiteral("%1   —").arg(panel::fmtTime(double(key), 0));
            crosshair(p, plot, hover.x(), text);
        }
    }

    // ---------------- GOP
    struct GopStats {
        QString pattern;
        double avg[3] = {0, 0, 0};
        int cnt[3] = {0, 0, 0};
        int N = 0, M = 0;
    };
    GopStats gopStats() const {
        GopStats g;
        std::vector<int> iIdx;
        for (int i = 0; i < (int)frames.size(); ++i) {
            char t = frames[i].type;
            int k = t == 'I' ? 0 : t == 'P' ? 1 : t == 'B' ? 2 : -1;
            if (k >= 0) { g.avg[k] += double(frames[i].size); g.cnt[k]++; }
            if (t == 'I') iIdx.push_back(i);
        }
        for (int k = 0; k < 3; ++k) if (g.cnt[k]) g.avg[k] /= g.cnt[k];
        if (iIdx.size() >= 2) {
            std::vector<int> dist;
            for (size_t i = 1; i < iIdx.size(); ++i) dist.push_back(iIdx[i] - iIdx[i - 1]);
            std::sort(dist.begin(), dist.end());
            g.N = dist[dist.size() / 2];
            QString pat;
            for (int i = iIdx[0]; i < iIdx[1] && pat.size() < 48; ++i) pat += frames[i].type;
            std::vector<int> anchors;
            for (int i = iIdx[0]; i < iIdx[1]; ++i) if (frames[i].type == 'I' || frames[i].type == 'P') anchors.push_back(i);
            if (anchors.size() >= 2) {
                std::vector<int> ad;
                for (size_t i = 1; i < anchors.size(); ++i) ad.push_back(anchors[i] - anchors[i - 1]);
                std::sort(ad.begin(), ad.end());
                g.M = ad[ad.size() / 2];
            } else g.M = 1;
            g.pattern = pat.size() > 24 ? pat.left(24) + QStringLiteral("…") : pat;
        } else if (!iIdx.empty()) {
            g.M = 0;
        }
        return g;
    }

    void paintGop(QPainter& p, const QRect& r, const QPointF& hover) {
        const QRect plot = plotOf(r);
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, QStringLiteral("KB"), tr("GOP structure"));
        if (frames.empty()) { emptyState(p, plot, "monitor-play", tr("No video frames yet"), tr("Frame sizes appear here as video is decoded.")); return; }
        double mx = 0;
        for (auto& f : frames) mx = std::max(mx, double(f.size));
        double top = niceCeil(mx / 1000.0 * 1.05);
        yGrid(p, plot, top, top < 8 ? 1 : 0);
        int n = (int)frames.size();
        double bw = double(plot.width() - 2) / kGopFrames;
        double x0 = plot.right() - 1 - bw * n;      // right-aligned: newest at right
        int hov = -1;
        if (plot.contains(hover.toPoint())) hov = std::clamp(int(std::floor((hover.x() - x0) / bw)), 0, n - 1);
        if (hover.x() < x0 && plot.contains(hover.toPoint())) hov = -1;
        for (int k = 0; k <= 4; ++k) {   // x labels from frame timestamps
            int idx = std::clamp(int(std::round(double(k) / 4 * (n - 1))), 0, n - 1);
            if (std::isnan(frames[idx].pts)) continue;
            xLabel(p, plot, x0 + idx * bw + bw / 2, panel::fmtTime(frames[idx].pts, 0), false);
        }
        p.save();
        QPainterPath clip; clip.addRoundedRect(QRectF(plot).adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
        p.setClipPath(clip);
        p.setRenderHint(QPainter::Antialiasing, false);
        for (int i = 0; i < n; ++i) {
            const Frame& f = frames[i];
            double h = std::min(1.0, f.size / 1000.0 / top) * (plot.height() - 1);
            QColor c = pictColor(f.type);
            if (hov >= 0 && i != hov) c.setAlphaF(0.7f);
            p.fillRect(QRectF(x0 + i * bw, plot.bottom() - h, std::max(1.0, bw - (bw > 3 ? 1 : 0)), h), c);
        }
        p.restore();
        if (hov >= 0) {
            const Frame& f = frames[hov];
            const QString name = f.type == 'I' || f.type == 'P' || f.type == 'B' ? QString(QChar(f.type)) : tr("other");
            crosshair(p, plot, x0 + hov * bw + bw / 2,
                      QStringLiteral("#%1 · %2-frame · %3 KB · %4")
                          .arg(frameSeq - quint64(n) + quint64(hov)).arg(name).arg(f.size / 1000.0, 0, 'f', 1)
                          .arg(std::isnan(f.pts) ? QStringLiteral("—") : panel::fmtTime(f.pts, 2)));
        }
    }

    // ---------------- timing
    struct JitStats { double med = 0, mx = 0; int gaps = 0; bool ok = false; };
    JitStats jitStats() const {
        JitStats s;
        if (ticks.size() < 3) return s;
        std::vector<double> v;
        for (auto& t : ticks) { v.push_back(t.dts_ms); if (t.gap) ++s.gaps; }
        std::sort(v.begin(), v.end());
        s.med = v[v.size() / 2];
        s.mx = v.back();
        s.ok = true;
        return s;
    }

    void paintJitter(QPainter& p, const QRect& r, const QPointF& hover) {
        const Theme::Tokens& pt = Theme::plotTokens();
        const QRect plot = plotOf(r);
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, QStringLiteral("ms"), tr("Frame interval"));
        const JitStats js = jitStats();
        if (!js.ok) { emptyState(p, plot, "activity", tr("No video packets yet"), tr("Frame intervals appear here once video packets arrive.")); return; }
        const double med = js.med, mxv = js.mx;
        double top = niceCeil(std::min(mxv, std::max(med * 4, 1.0)) * 1.1);
        top = std::max(top, med * 2.2);
        yGrid(p, plot, top, top < 20 ? 1 : 0);
        const double dpr = p.device()->devicePixelRatioF();
        auto yOf = [&](double ms) { return plot.bottom() - std::min(1.0, ms / top) * (plot.height() - 1); };
        int n = (int)ticks.size();
        double dx = double(plot.width() - 2) / kMaxTicks;
        double x0 = plot.right() - 1 - dx * n;
        for (int k = 0; k <= 4; ++k) {
            int idx = std::clamp(int(std::round(double(k) / 4 * (n - 1))), 0, n - 1);
            xLabel(p, plot, x0 + idx * dx, panel::fmtTime(ticks[idx].t, 0), false);
        }
        p.save();
        QPainterPath clip; clip.addRoundedRect(QRectF(plot).adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
        p.setClipPath(clip);
        // median line
        QColor mc = pt.plotFg; mc.setAlphaF(0.4f);
        p.setPen(QPen(mc, 1, Qt::DashLine));
        p.drawLine(QPointF(plot.left(), snapTo(yOf(med), dpr)), QPointF(plot.right(), snapTo(yOf(med), dpr)));
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath arr, dts;
        for (int i = 0; i < n; ++i) {
            double x = x0 + i * dx;
            double ya = yOf(ticks[i].arr_ms), yd = yOf(ticks[i].dts_ms);
            if (i == 0) { arr.moveTo(x, ya); dts.moveTo(x, yd); } else { arr.lineTo(x, ya); dts.lineTo(x, yd); }
        }
        p.setBrush(Qt::NoBrush);
        QColor ac = pt.plotFgDim; ac.setAlphaF(0.6f);
        p.setPen(QPen(ac, 1));
        p.drawPath(arr);
        p.setPen(QPen(pt.cyan, 1.3));
        p.drawPath(dts);
        for (int i = 0; i < n; ++i) if (ticks[i].gap) {
            double x = x0 + i * dx;
            QColor gc = pt.err; gc.setAlphaF(0.35f);
            p.setPen(QPen(gc, 1));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            p.setPen(Qt::NoPen); p.setBrush(pt.err);
            p.drawEllipse(QPointF(x, yOf(ticks[i].dts_ms)), 3, 3);
        }
        p.restore();
        if (plot.contains(hover.toPoint()) && hover.x() >= x0 - 2) {
            int i = std::clamp(int(std::round((hover.x() - x0) / dx)), 0, n - 1);
            const Tick& t = ticks[i];
            crosshair(p, plot, x0 + i * dx,
                      QStringLiteral("%1 · DTS Δ %2 ms · arrival Δ %3 ms%4")
                          .arg(panel::fmtTime(t.t, 1)).arg(t.dts_ms, 0, 'f', 1).arg(t.arr_ms, 0, 'f', 1)
                          .arg(t.gap ? QStringLiteral(" · ▲ gap") : QString()));
        }
    }

    // ---------------- stats chips
    void refreshStats() {
        {
            GopStats g = gopStats();
            const bool have = g.N > 0;
            gopN->setText(have ? QStringLiteral("N %1").arg(g.N) : tr("GOP n/a (need 2 I-frames)"));
            gopM->setVisible(have); gopPat->setVisible(have);
            gopM->setText(QStringLiteral("M %1").arg(g.M));
            gopPat->setText(g.pattern);
            auto kb = [&](int k) { return g.cnt[k] ? QString::number(g.avg[k] / 1000.0, 'f', 1) : QStringLiteral("-"); };
            gopI->setText(QStringLiteral("avg I %1 KB").arg(kb(0)));
            gopP->setText(QStringLiteral("P %1 KB").arg(kb(1)));
            gopB->setText(QStringLiteral("B %1 KB").arg(kb(2)));
        }
        {
            JitStats j = jitStats();
            jitMed->setText(j.ok ? tr("median %1 ms (%2 fps)").arg(j.med, 0, 'f', 2).arg(j.med > 0 ? 1000.0 / j.med : 0, 0, 'f', 2) : tr("median —"));
            jitMax->setText(j.ok ? tr("max %1 ms").arg(j.mx, 0, 'f', 1) : tr("max —"));
            jitDrops->setKind(!j.ok ? Chip::Kind::Neutral : j.gaps ? Chip::Kind::Err : Chip::Kind::Ok);
            jitDrops->setGlyph(!j.ok ? QString() : Theme::statusGlyph(j.gaps ? Theme::Status::Err : Theme::Status::Ok));
            jitDrops->setText(!j.ok ? tr("drops —") : j.gaps ? tr("%1 drop(s)/gap(s)").arg(j.gaps) : tr("no drops"));
        }
    }

    // ---------------- export
    QString exportPath(const QString& stem, const QString& ext, const QString& filter) {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        if (dir.isEmpty()) dir = QDir::homePath();
        return QFileDialog::getSaveFileName(q, tr("Export graph"), dir + "/" + stem + "." + ext, filter);
    }
    void exportPng(QWidget* card, Plot* pl, const QString& stem) {
        const QString path = exportPath(stem, "png", tr("PNG image (*.png)"));
        if (path.isEmpty()) return;
        const QPointF keep = pl ? pl->hover : QPointF();
        if (pl) pl->hover = QPointF(-1, -1);
        const QPixmap pm = card->grab();
        if (pl) pl->hover = keep;
        if (pm.save(path)) Toast::show(q, tr("Saved %1").arg(QFileInfo(path).fileName()), Chip::Kind::Ok);
        else Toast::show(q, tr("Could not save %1").arg(path), Chip::Kind::Err);
    }
    void exportCsv(const QString& stem, const std::function<void(QTextStream&)>& write) {
        const QString path = exportPath(stem, "csv", tr("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) { Toast::show(q, tr("Could not save %1").arg(path), Chip::Kind::Err); return; }
        QTextStream s(&f);
        write(s);
        Toast::show(q, tr("Saved %1").arg(QFileInfo(path).fileName()), Chip::Kind::Ok);
    }
    void csvBitrate(QTextStream& s) const {
        s << "time_s,video_mbps,audio_mbps,subtitle_mbps,other_mbps,total_mbps\n";
        for (auto& [k, b] : bins) {
            s << k << ',' << QString::number(b[0] * 8e-6, 'f', 4) << ',' << QString::number(b[1] * 8e-6, 'f', 4) << ','
              << QString::number(b[2] * 8e-6, 'f', 4) << ',' << QString::number(b[3] * 8e-6, 'f', 4) << ','
              << QString::number((b[0] + b[1] + b[2] + b[3]) * 8e-6, 'f', 4) << '\n';
        }
    }
    void csvGop(QTextStream& s) const {
        s << "index,pts_s,type,size_bytes\n";
        const quint64 base = frameSeq - quint64(frames.size());
        for (size_t i = 0; i < frames.size(); ++i)
            s << (base + i) << ',' << (std::isnan(frames[i].pts) ? QString() : QString::number(frames[i].pts, 'f', 4)) << ',' << frames[i].type << ',' << qint64(frames[i].size) << '\n';
    }
    void csvJitter(QTextStream& s) const {
        s << "time_s,dts_interval_ms,arrival_interval_ms,gap\n";
        for (auto& t : ticks)
            s << QString::number(t.t, 'f', 4) << ',' << QString::number(t.dts_ms, 'f', 3) << ',' << QString::number(t.arr_ms, 'f', 3) << ',' << (t.gap ? 1 : 0) << '\n';
    }

    // ---------------- card construction
    struct Legend { QString text; std::function<QColor()> color; bool dashed = false; };
    QFrame* makeCard(const QString& title, const QString& unit, const std::vector<Legend>& legend, QWidget* extra, Plot*& plotOut,
                     const QString& stem, std::function<void(QTextStream&)> csv, QHBoxLayout** statsOut = nullptr) {
        auto* card = new QFrame;
        card->setProperty("surface", "panel");
        card->setAccessibleName(title);
        auto* v = new QVBoxLayout(card);
        v->setContentsMargins(Theme::s3, Theme::s2, Theme::s3, Theme::s2);
        v->setSpacing(Theme::s1 + 2);
        auto* h = new QHBoxLayout;
        h->setSpacing(Theme::s2);
        auto* tl = new QLabel(title);
        tl->setFont(Theme::font(Theme::FontRole::BodyStrong));
        auto* ul = new QLabel(unit);
        ul->setProperty("role", "caption");
        h->addWidget(tl);
        h->addWidget(ul);
        h->addStretch(1);
        for (auto& l : legend) h->addWidget(new SeriesChip(l.text, l.color, l.dashed));
        if (extra) h->addWidget(extra);
        auto* dl = new IconButton("download", tr("Export graph"));
        dl->setPopupMode(QToolButton::InstantPopup);
        dl->setAccessibleName(tr("Export %1").arg(title));
        auto* m = new QMenu(dl);
        QAction* png = m->addAction(tr("Save PNG…"));
        QAction* csvA = m->addAction(tr("Save CSV…"));
        Plot** pp = &plotOut;
        connect(png, &QAction::triggered, q, [this, card, pp, stem] { exportPng(card, *pp, stem); });
        connect(csvA, &QAction::triggered, q, [this, stem, csv] { exportCsv(stem, csv); });
        dl->setMenu(m);
        h->addWidget(dl);
        v->addLayout(h);
        if (statsOut) {
            auto* sr = new QHBoxLayout;
            sr->setSpacing(Theme::s1 + 2);
            v->addLayout(sr);
            *statsOut = sr;
        }
        plotOut = new Plot;
        plotOut->setAccessibleName(tr("%1 plot").arg(title));
        v->addWidget(plotOut, 1);
        return card;
    }
};
constexpr double GraphsView::Impl::kWindows[5];

GraphsView::GraphsView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    setAccessibleName(tr("Graphs"));
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(Theme::s2, Theme::s2, Theme::s2, Theme::s2);
    v->setSpacing(Theme::s2);

    d->window = new Segmented;
    for (const char* t : {"30 s", "2 min", "10 min", "1 h", "All"}) d->window->addItem(QString::fromLatin1(t));
    d->window->setCurrentIndex(1);
    d->window->setAccessibleName(tr("Bitrate window"));
    d->window->setToolTip(tr("Bitrate window"));

    QHBoxLayout* gopRow = nullptr;
    QHBoxLayout* jitRow = nullptr;
    auto tok = [](auto m) { return [m] { return Theme::plotTokens().*m; }; };
    d->fBit = d->makeCard(tr("Bitrate"), tr("Mb/s · 1 s bins · stacked"),
                          {{tr("video"), tok(&Theme::Tokens::seriesVideo)}, {tr("audio"), tok(&Theme::Tokens::seriesAudio)}, {tr("other"), tok(&Theme::Tokens::seriesOther)}},
                          d->window, d->cBit, "bitrate", [this](QTextStream& s) { d->csvBitrate(s); });
    d->fGop = d->makeCard(tr("GOP structure"), tr("KB per frame · last %1 frames").arg(kGopFrames),
                          {{"I", tok(&Theme::Tokens::gopI)}, {"P", tok(&Theme::Tokens::gopP)}, {"B", tok(&Theme::Tokens::gopB)}},
                          nullptr, d->cGop, "gop", [this](QTextStream& s) { d->csvGop(s); }, &gopRow);
    d->fJit = d->makeCard(tr("Frame interval"), tr("ms · video DTS delta"),
                          {{"DTS", tok(&Theme::Tokens::cyan), true}, {tr("arrival"), tok(&Theme::Tokens::plotFgDim), true}, {tr("gap"), tok(&Theme::Tokens::err)}},
                          nullptr, d->cJit, "frame-interval", [this](QTextStream& s) { d->csvJitter(s); }, &jitRow);

    auto mk = [](QHBoxLayout* l, Chip*& c) { c = new Chip; l->addWidget(c); };
    mk(gopRow, d->gopN); mk(gopRow, d->gopM); mk(gopRow, d->gopPat); mk(gopRow, d->gopI); mk(gopRow, d->gopP); mk(gopRow, d->gopB);
    gopRow->addStretch(1);
    mk(jitRow, d->jitMed); mk(jitRow, d->jitMax); mk(jitRow, d->jitDrops);
    jitRow->addStretch(1);
    d->gopN->setKind(Chip::Kind::Accent);
    d->gopI->setToolTip(tr("Average I-frame size")); d->gopP->setToolTip(tr("Average P-frame size")); d->gopB->setToolTip(tr("Average B-frame size"));
    d->gopN->setToolTip(tr("N: median distance between I-frames (GOP length)"));
    d->gopM->setToolTip(tr("M: median distance between anchor (I/P) frames"));
    d->gopPat->setToolTip(tr("First complete GOP in display order"));
    d->jitMed->setToolTip(tr("Median video DTS interval and the implied frame rate"));
    d->jitDrops->setToolTip(tr("Intervals more than 1.5x the recent median"));
    d->refreshStats();

    for (auto* c : {d->fBit, d->fGop, d->fJit}) v->addWidget(c, 1);
    d->cBit->onPaint = [this](QPainter& p, const QRect& r, const QPointF& h) { d->paintBitrate(p, r, h); };
    d->cGop->onPaint = [this](QPainter& p, const QRect& r, const QPointF& h) { d->paintGop(p, r, h); };
    d->cJit->onPaint = [this](QPainter& p, const QRect& r, const QPointF& h) { d->paintJitter(p, r, h); };
    connect(d->window, &Segmented::currentChanged, this, [this] { d->cBit->update(); });
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        d->cBit->update(); d->cGop->update(); d->cJit->update();
        for (QLabel* l : findChildren<QLabel*>()) if (l->property("role").isNull()) l->setFont(Theme::font(Theme::FontRole::BodyStrong));
    });
    d->timer = new QTimer(this);
    d->timer->setInterval(200);
    connect(d->timer, &QTimer::timeout, this, [this] {
        if (!d->dirty || !isVisible()) return;
        d->dirty = false;
        d->refreshStats();
        d->cBit->update(); d->cGop->update(); d->cJit->update();
    });
    d->timer->start();
}

GraphsView::~GraphsView() = default;

void GraphsView::addPacket(const lp::PacketStat& p) {
    double t = !std::isnan(p.dts) ? p.dts : !std::isnan(p.pts) ? p.pts : p.wallclock;
    if (std::isnan(t)) return;
    if (std::isnan(d->latest) || t > d->latest) d->latest = t;
    int k = p.mediaType == 'v' ? 0 : p.mediaType == 'a' ? 1 : p.mediaType == 's' ? 2 : 3;
    d->bins[(long long)std::floor(t)][k] += p.size;
    if (d->bins.size() > kMaxBins) d->bins.erase(d->bins.begin());
    if (p.mediaType == 'v') {
        if (!std::isnan(d->lastDts)) {
            double dt = (t - d->lastDts) * 1000.0;
            double arr = std::isnan(d->lastWall) ? dt : (p.wallclock - d->lastWall) * 1000.0;
            if (dt >= 0 && dt < 5000) {
                double ref = 0;
                if (d->ticks.size() >= 8) {
                    std::vector<double> tmp;
                    int cnt = 0;
                    for (auto it = d->ticks.rbegin(); it != d->ticks.rend() && cnt < 31; ++it, ++cnt) tmp.push_back(it->dts_ms);
                    std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
                    ref = tmp[tmp.size() / 2];
                }
                bool gap = ref > 0 && dt > ref * 1.5;
                d->ticks.push_back({t, dt, std::clamp(arr, 0.0, 5000.0), gap});
                while ((int)d->ticks.size() > kMaxTicks) d->ticks.pop_front();
            }
        }
        d->lastDts = t;
        d->lastWall = p.wallclock;
    }
    d->dirty = true;
}

void GraphsView::addVideoFrameInfo(double pts, char pictType, int64_t size) {
    d->frames.push_back({pts, pictType, size});
    ++d->frameSeq;
    while ((int)d->frames.size() > kGopFrames) d->frames.pop_front();
    d->dirty = true;
}

void GraphsView::clear() {
    d->bins.clear(); d->frames.clear(); d->ticks.clear();
    d->frameSeq = 0;
    d->latest = d->lastDts = d->lastWall = NAN;
    d->refreshStats();
    d->cBit->update(); d->cGop->update(); d->cJit->update();
}
