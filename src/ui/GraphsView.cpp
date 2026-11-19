#include "GraphsView.h"
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainterPath>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include "panel_common.h"

namespace {
struct Frame { double pts; char type; int64_t size; };
struct Tick { double t, dts_ms, arr_ms; bool gap; };
constexpr int kGopFrames = 300;
constexpr int kMaxTicks = 1200;
constexpr size_t kMaxBins = 6 * 3600;

QColor pictColor(char t) {
    switch (t) {
    case 'I': return panel::cRed();
    case 'P': return panel::cBlue();
    case 'B': return panel::cGreen();
    default: return panel::cGray();
    }
}
double niceCeil(double v) {
    if (v <= 0) return 1;
    double e = std::pow(10.0, std::floor(std::log10(v)));
    double m = v / e;
    double n = m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10;
    return n * e;
}
} // namespace

struct GraphsView::Impl {
    GraphsView* q = nullptr;
    // bitrate
    std::map<long long, std::array<double, 4>> bins; // v,a,s,d bytes per second
    double latest = NAN;
    // GOP
    std::deque<Frame> frames;
    // timing
    std::deque<Tick> ticks;
    double lastDts = NAN, lastWall = NAN;
    bool dirty = false;
    QTimer* timer = nullptr;
    QComboBox* window = nullptr;
    panel::Canvas *cBit = nullptr, *cGop = nullptr, *cJit = nullptr;
    QLabel *gopInfo = nullptr, *jitInfo = nullptr;

    double windowSec() const { return window->currentData().toDouble(); }

    void axisFrame(QPainter& p, const QRect& plot, const QString& title, const QPalette& pal) {
        p.fillRect(plot, panel::plotBg());
        p.setPen(QColor(255, 255, 255, 50));
        p.drawRect(plot.adjusted(0, 0, -1, -1));
        (void)title; (void)pal;
    }

    void paintBitrate(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::uiFont(-1));
        QFontMetrics fm(p.font());
        QRect plot(r.left() + 46, r.top() + 22, r.width() - 56, r.height() - 22 - fm.height() - 8);
        p.setPen(pal.color(QPalette::WindowText));
        QFont bold = p.font(); bold.setBold(true); p.setFont(bold);
        p.drawText(QPointF(r.left() + 4, r.top() + 14), tr("Bitrate (Mb/s, 1 s bins)"));
        p.setFont(panel::uiFont(-1));
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, {}, pal);
        if (bins.empty() || std::isnan(latest)) {
            p.setPen(panel::cGray());
            p.drawText(plot, Qt::AlignCenter, tr("no data"));
            return;
        }
        double w = windowSec();
        long long endKey = (long long)std::floor(latest);        // newest (partial) bin excluded from scaling
        long long startKey = bins.begin()->first;
        if (w > 0) startKey = std::max(startKey, endKey - (long long)w);
        long long lastFull = endKey - 1;
        double span = double(std::max<long long>(1, lastFull - startKey + 1));
        // y scale
        double mx = 0;
        for (auto it = bins.lower_bound(startKey); it != bins.end() && it->first <= lastFull; ++it) {
            double s = 0; for (double v : it->second) s += v;
            mx = std::max(mx, s * 8.0);
        }
        double top = niceCeil(mx / 1e6 * 1.05);   // Mb/s
        if (top <= 0) top = 1;
        // grid
        p.setFont(panel::monoFont(-2));
        QFontMetrics fm2(p.font());
        for (int i = 0; i <= 4; ++i) {
            double y = plot.bottom() - double(i) / 4 * (plot.height() - 1);
            p.setPen(QColor(255, 255, 255, 26));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(panel::textDim(pal));
            QString s = QString::number(top * i / 4, 'f', top < 4 ? 2 : 1);
            p.drawText(QPointF(plot.left() - 4 - fm2.horizontalAdvance(s), y + fm2.ascent() / 2.0 - 1), s);
        }
        // x labels (relative time)
        double step = 1;
        for (double s : {1., 2., 5., 10., 15., 30., 60., 120., 300., 600., 1800., 3600.}) { step = s; if (span / s <= 8) break; }
        p.setPen(panel::textDim(pal));
        for (double t = std::ceil(startKey / step) * step; t <= lastFull + 1; t += step) {
            double x = plot.left() + (t - startKey) / span * (plot.width() - 1);
            p.setPen(QColor(255, 255, 255, 20));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            p.setPen(panel::textDim(pal));
            QString s = panel::fmtTime(t);
            p.drawText(QPointF(x - fm2.horizontalAdvance(s) / 2.0, plot.bottom() + fm2.ascent() + 3), s);
        }
        // stacked areas: v (bottom), a, other
        const QColor cols[3] = {panel::cBlue(), panel::cGreen(), panel::cPurple()};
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
        p.setClipRect(plot.adjusted(1, 1, -1, -1));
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
            QColor f = cols[layer]; f.setAlpha(150);
            p.setBrush(f);
            p.setPen(QPen(cols[layer].lighter(120), 1));
            p.drawPath(path);
        }
        p.restore();
        // legend
        p.setFont(panel::uiFont(-1));
        double lx = plot.right() - 4;
        const char* names[3] = {"video", "audio", "other"};
        for (int i = 2; i >= 0; --i) {
            int tw = p.fontMetrics().horizontalAdvance(names[i]);
            lx -= tw;
            p.setPen(panel::textDim(pal));
            p.drawText(QPointF(lx, r.top() + 14), names[i]);
            lx -= 12;
            p.fillRect(QRectF(lx, r.top() + 5, 8, 8), cols[i]);
            lx -= 10;
        }
    }

    // ---------------- GOP
    struct GopStats {
        QString pattern, summary;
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
            // pattern: first complete GOP
            QString pat;
            for (int i = iIdx[0]; i < iIdx[1] && pat.size() < 48; ++i) pat += frames[i].type;
            // M: distance between anchors (I/P) in the first GOP
            std::vector<int> anchors;
            for (int i = iIdx[0]; i < iIdx[1]; ++i) if (frames[i].type == 'I' || frames[i].type == 'P') anchors.push_back(i);
            if (anchors.size() >= 2) {
                std::vector<int> ad;
                for (size_t i = 1; i < anchors.size(); ++i) ad.push_back(anchors[i] - anchors[i - 1]);
                std::sort(ad.begin(), ad.end());
                g.M = ad[ad.size() / 2];
            } else g.M = 1;
            // compress pattern for display
            g.pattern = pat.size() > 36 ? pat.left(36) + QStringLiteral("…") : pat;
        } else if (!iIdx.empty()) {
            g.M = 0;
        }
        return g;
    }

    void paintGop(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::uiFont(-1));
        QFontMetrics fm(p.font());
        QRect plot(r.left() + 46, r.top() + 22, r.width() - 56, r.height() - 22 - 8);
        QFont bold = p.font(); bold.setBold(true); p.setFont(bold);
        p.setPen(pal.color(QPalette::WindowText));
        p.drawText(QPointF(r.left() + 4, r.top() + 14), tr("GOP structure (last %1 frames, size in KB)").arg(kGopFrames));
        p.setFont(panel::uiFont(-1));
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, {}, pal);
        if (frames.empty()) { p.setPen(panel::cGray()); p.drawText(plot, Qt::AlignCenter, tr("no video frames")); return; }
        double mx = 0;
        for (auto& f : frames) mx = std::max(mx, double(f.size));
        double top = niceCeil(mx / 1000.0 * 1.05);
        p.setFont(panel::monoFont(-2));
        QFontMetrics fm2(p.font());
        for (int i = 0; i <= 4; ++i) {
            double y = plot.bottom() - double(i) / 4 * (plot.height() - 1);
            p.setPen(QColor(255, 255, 255, 26));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(panel::textDim(pal));
            QString s = QString::number(top * i / 4, 'f', top < 8 ? 1 : 0);
            p.drawText(QPointF(plot.left() - 4 - fm2.horizontalAdvance(s), y + fm2.ascent() / 2.0 - 1), s);
        }
        int n = (int)frames.size();
        double bw = double(plot.width()) / kGopFrames;
        double x0 = plot.right() - bw * n;      // right-aligned: newest at right
        for (int i = 0; i < n; ++i) {
            const Frame& f = frames[i];
            double h = std::min(1.0, f.size / 1000.0 / top) * (plot.height() - 1);
            QColor c = pictColor(f.type);
            p.fillRect(QRectF(x0 + i * bw, plot.bottom() - h, std::max(1.0, bw - (bw > 3 ? 1 : 0)), h), c);
        }
        // legend + stats
        GopStats g = gopStats();
        p.setFont(panel::uiFont(-1));
        double lx = plot.right() - 4;
        const char types[4] = {'I', 'P', 'B', '?'};
        const char* names[4] = {"I", "P", "B", "other"};
        for (int i = 3; i >= 0; --i) {
            int tw = p.fontMetrics().horizontalAdvance(names[i]);
            lx -= tw;
            p.setPen(panel::textDim(pal));
            p.drawText(QPointF(lx, r.top() + 14), names[i]);
            lx -= 12;
            p.fillRect(QRectF(lx, r.top() + 5, 8, 8), pictColor(types[i]));
            lx -= 10;
        }
        // text block overlay in plot top-left
        QString s;
        if (g.N > 0) s = QString("N=%1  M=%2  %3").arg(g.N).arg(g.M).arg(g.pattern);
        else s = tr("GOP: n/a (need 2 I-frames)");
        QString avg = QString("avg  I %1 KB   P %2 KB   B %3 KB")
                          .arg(g.cnt[0] ? QString::number(g.avg[0] / 1000.0, 'f', 1) : "-")
                          .arg(g.cnt[1] ? QString::number(g.avg[1] / 1000.0, 'f', 1) : "-")
                          .arg(g.cnt[2] ? QString::number(g.avg[2] / 1000.0, 'f', 1) : "-");
        p.setFont(panel::monoFont(-1));
        QFontMetrics fm3(p.font());
        int bwid = std::max(fm3.horizontalAdvance(s), fm3.horizontalAdvance(avg)) + 12;
        QRect box(plot.left() + 6, plot.top() + 4, std::min(bwid, plot.width() - 12), fm3.height() * 2 + 8);
        p.fillRect(box, QColor(0, 0, 0, 150));
        p.setPen(QColor(230, 232, 236));
        p.drawText(box.adjusted(6, 3, -2, 0), Qt::AlignLeft | Qt::AlignTop, s);
        p.setPen(panel::cGray());
        p.drawText(box.adjusted(6, 3 + fm3.height(), -2, 0), Qt::AlignLeft | Qt::AlignTop, avg);
    }

    // ---------------- timing
    void paintJitter(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::uiFont(-1));
        QRect plot(r.left() + 46, r.top() + 22, r.width() - 56, r.height() - 22 - 8);
        QFont bold = p.font(); bold.setBold(true); p.setFont(bold);
        p.setPen(pal.color(QPalette::WindowText));
        p.drawText(QPointF(r.left() + 4, r.top() + 14), tr("Video frame interval (ms, DTS delta)"));
        p.setFont(panel::uiFont(-1));
        if (plot.width() < 40 || plot.height() < 20) return;
        axisFrame(p, plot, {}, pal);
        if (ticks.size() < 3) { p.setPen(panel::cGray()); p.drawText(plot, Qt::AlignCenter, tr("no video packets")); return; }
        std::vector<double> v;
        for (auto& t : ticks) v.push_back(t.dts_ms);
        std::sort(v.begin(), v.end());
        double med = v[v.size() / 2];
        double mxv = v.back();
        double top = niceCeil(std::min(mxv, std::max(med * 4, 1.0)) * 1.1);
        top = std::max(top, med * 2.2);
        p.setFont(panel::monoFont(-2));
        QFontMetrics fm2(p.font());
        for (int i = 0; i <= 4; ++i) {
            double y = plot.bottom() - double(i) / 4 * (plot.height() - 1);
            p.setPen(QColor(255, 255, 255, 26));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(panel::textDim(pal));
            QString s = QString::number(top * i / 4, 'f', top < 20 ? 1 : 0);
            p.drawText(QPointF(plot.left() - 4 - fm2.horizontalAdvance(s), y + fm2.ascent() / 2.0 - 1), s);
        }
        auto yOf = [&](double ms) { return plot.bottom() - std::min(1.0, ms / top) * (plot.height() - 1); };
        // median line
        p.setPen(QPen(QColor(255, 255, 255, 90), 1, Qt::DashLine));
        p.drawLine(QPointF(plot.left(), yOf(med)), QPointF(plot.right(), yOf(med)));
        p.setRenderHint(QPainter::Antialiasing);
        int n = (int)ticks.size();
        double dx = double(plot.width()) / kMaxTicks;
        double x0 = plot.right() - dx * n;
        // arrival interval (faint)
        QPainterPath arr;
        QPainterPath dts;
        for (int i = 0; i < n; ++i) {
            double x = x0 + i * dx;
            double ya = yOf(ticks[i].arr_ms), yd = yOf(ticks[i].dts_ms);
            if (i == 0) { arr.moveTo(x, ya); dts.moveTo(x, yd); } else { arr.lineTo(x, ya); dts.lineTo(x, yd); }
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 40), 1));
        p.drawPath(arr);
        p.setPen(QPen(panel::cCyan(), 1.2));
        p.drawPath(dts);
        int gaps = 0;
        for (int i = 0; i < n; ++i) if (ticks[i].gap) {
            ++gaps;
            double x = x0 + i * dx;
            p.setPen(QPen(QColor(229, 72, 77, 90), 1));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            p.setPen(Qt::NoPen); p.setBrush(panel::cRed());
            p.drawEllipse(QPointF(x, yOf(ticks[i].dts_ms)), 3, 3);
        }
        p.setFont(panel::monoFont(-1));
        QString s = QString("median %1 ms (%2 fps)   max %3 ms   drops/gaps %4")
                        .arg(med, 0, 'f', 2).arg(med > 0 ? 1000.0 / med : 0, 0, 'f', 2).arg(mxv, 0, 'f', 1).arg(gaps);
        QFontMetrics fm3(p.font());
        QRect box(plot.left() + 6, plot.top() + 4, std::min(fm3.horizontalAdvance(s) + 12, plot.width() - 12), fm3.height() + 6);
        p.fillRect(box, QColor(0, 0, 0, 150));
        p.setPen(gaps ? QColor(255, 130, 130) : QColor(230, 232, 236));
        p.drawText(box.adjusted(6, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, s);
    }

    static QString tr(const char* s) { return QCoreApplication::translate("GraphsView", s); }
};

GraphsView::GraphsView(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(6, 4, 6, 6);
    v->setSpacing(6);
    auto* top = new QHBoxLayout;
    top->addStretch(1);
    top->addWidget(new QLabel(tr("Bitrate window:")));
    d->window = new QComboBox;
    d->window->addItem("30 s", 30.0);
    d->window->addItem("2 min", 120.0);
    d->window->addItem("10 min", 600.0);
    d->window->addItem("1 h", 3600.0);
    d->window->addItem("All", 0.0);
    d->window->setCurrentIndex(1);
    top->addWidget(d->window);
    v->addLayout(top);
    d->cBit = new panel::Canvas; d->cGop = new panel::Canvas; d->cJit = new panel::Canvas;
    for (auto* c : {d->cBit, d->cGop, d->cJit}) { c->setMinimumHeight(110); c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding); v->addWidget(c, 1); }
    d->cBit->onPaint = [this](QPainter& p, const QRect& r) { d->paintBitrate(p, r); };
    d->cGop->onPaint = [this](QPainter& p, const QRect& r) { d->paintGop(p, r); };
    d->cJit->onPaint = [this](QPainter& p, const QRect& r) { d->paintJitter(p, r); };
    connect(d->window, &QComboBox::currentIndexChanged, this, [this] { d->cBit->update(); });
    d->timer = new QTimer(this);
    d->timer->setInterval(200);
    connect(d->timer, &QTimer::timeout, this, [this] {
        if (!d->dirty || !isVisible()) return;
        d->dirty = false;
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
    while ((int)d->frames.size() > kGopFrames) d->frames.pop_front();
    d->dirty = true;
}

void GraphsView::clear() {
    d->bins.clear(); d->frames.clear(); d->ticks.clear();
    d->latest = d->lastDts = d->lastWall = NAN;
    d->cBit->update(); d->cGop->update(); d->cJit->update();
}
