#include "TimelineWidget.h"
#include <QContextMenuEvent>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <climits>
#include <deque>
#include <map>
#include "panel_common.h"
#include "theme/Icons.h"
#include "widgets/Chip.h"

namespace {
struct Item {
    double t0 = 0, t1 = NAN;   // t1 NaN => marker
    bool open = false;         // span still running (OUT without IN)
    QString title, id;
    QString label;             // short form drawn on the lane ("OUT 30.0 s · splice_insert")
    int kind = 0;              // SCTE: 0 other, 1 OUT, 2 IN, 3 cancel
    mutable double lw = -1;    // cached label width (reset on theme/font change)
};
constexpr size_t kMaxItems = 20000;
constexpr size_t kMaxTicks = 200000;
constexpr size_t kMaxBins = 6 * 3600;

template <class D> void cap(D& d, size_t n) { while (d.size() > n) d.pop_front(); }

enum Track { TScte, TCaps, TTc, TBitrate, TErrs, TKeys, kTracks };
}

struct TimelineWidget::Impl {
    TimelineWidget* q = nullptr;
    std::deque<Item> scte, caps, tcs, errs;
    std::deque<double> keys;
    std::map<long long, double> bins;   // second -> bytes (video+audio)
    double latest = NAN, firstPts = NAN, position = NAN, duration = NAN;
    double v0 = 0, v1 = 120, liveWin = 120;
    bool follow = true, userZoomed = false;
    double selectedT = NAN;
    QString selectedTitle;
    bool dirty = false;
    QTimer* timer = nullptr;
    bool hideEmpty = false;
    bool focusVisible = false;
    bool cornerHover = false;

    // interaction
    bool pressed = false, dragging = false, scrubbing = false;
    QPoint pressPos;
    double pressV0 = 0, pressV1 = 0;
    int hoverX = -1;
    QRectF followR;

    static constexpr int labelW = 100, rightPad = 8, rulerH = 24, collapsedH = 14, minRowH = 20;
    struct RowDef { const char* name; const char* icon; double h; };
    const RowDef rows[kTracks] = {
        {"SCTE-35", "scissors", 40},          {"Captions", "captions", 20},
        {"Timecode", "clock", 20},            {"Bitrate", "chart-column", 40},
        {"TS errors", "triangle-exclamation-point", 20}, {"Keyframes", "git-commit-horizontal", 16}};

    bool isLive() const { return std::isnan(duration); }
    bool rowEmpty(int i) const {
        switch (i) {
        case TScte: return scte.empty();
        case TCaps: return caps.empty();
        case TTc: return tcs.empty();
        case TBitrate: return bins.empty();
        case TErrs: return errs.empty();
        default: return keys.empty();
        }
    }
    bool noData() const {
        for (int i = 0; i < kTracks; ++i) if (!rowEmpty(i)) return false;
        return std::isnan(position) && std::isnan(latest);
    }
    QRectF plotRect() const { return QRectF(labelW, 0, std::max(10, q->width() - labelW - rightPad), q->height()); }
    double xOf(double t) const { QRectF p = plotRect(); return p.left() + (t - v0) / (v1 - v0) * p.width(); }
    double tOf(double x) const { QRectF p = plotRect(); return v0 + (x - p.left()) / p.width() * (v1 - v0); }
    double snap(double x) const {
        const double dpr = q->devicePixelRatioF();
        return (std::floor(x * dpr) + 0.5) / dpr;
    }

    // Row geometry: empty tracks collapse to a slim lane (or vanish when "Hide empty tracks" is on); the rest
    // share the remaining height and snap to the 4 px grid.
    void layoutRows(double y[kTracks], double h[kTracks]) const {
        double avail = std::max(40, q->height() - rulerH - 2);
        double sumDef = 0, fixed = 0;
        for (int i = 0; i < kTracks; ++i) {
            if (rowEmpty(i)) fixed += hideEmpty ? 0 : collapsedH;
            else sumDef += rows[i].h;
        }
        double k = sumDef > 0 ? std::clamp((avail - fixed) / sumDef, 0.5, 1.5) : 1.0;
        double cy = rulerH;
        for (int i = 0; i < kTracks; ++i) {
            double hh;
            if (rowEmpty(i)) hh = hideEmpty ? 0 : collapsedH;
            else hh = std::max(double(minRowH), std::floor(rows[i].h * k / 4.0) * 4.0);
            y[i] = cy; h[i] = hh; cy += hh;
        }
    }
    QRectF rowRect(int i) const {
        double y[kTracks], h[kTracks];
        layoutRows(y, h);
        return QRectF(0, y[i], q->width(), h[i]);
    }

    void touch() { dirty = true; }

    void clampView() {
        double w = v1 - v0;
        if (!isLive()) {
            w = std::clamp(w, 0.5, std::max(1.0, duration));
            if (v0 < 0) v0 = 0;
            if (v0 + w > duration) v0 = std::max(0.0, duration - w);
            v1 = v0 + w;
        } else
            w = std::clamp(w, 2.0, 86400.0), v1 = v0 + w;
    }

    void applyFollow() {
        if (!isLive()) return;
        double lt = latest;
        if (!std::isnan(position) && std::isnan(lt)) lt = position;
        if (std::isnan(lt)) return;
        double w = liveWin;
        if (follow) {
            if (!std::isnan(firstPts) && lt - firstPts < w) { v0 = firstPts; v1 = firstPts + w; }
            else { v1 = lt; v0 = lt - w; }
        }
    }

    void noteTime(double t) {
        if (std::isnan(t)) return;
        if (std::isnan(latest) || t > latest) latest = t;
        if (std::isnan(firstPts) || t < firstPts) firstPts = t;
    }

    double evTime(const lp::AnalysisEvent& e) const {
        if (!std::isnan(e.pts)) return e.pts;
        if (!std::isnan(latest)) return latest;
        return 0;
    }

    // ---- view operations (mouse wheel, keyboard, double-click) -------------------------------------
    void zoom(double factor, double anchorX) {
        double w = v1 - v0;
        double nw = w * factor;
        double at = tOf(anchorX);
        if (isLive() && follow) {
            v0 = v1 - nw;
        } else {
            double frac = (at - v0) / w;
            v0 = at - frac * nw;
            v1 = v0 + nw;
        }
        if (isLive()) {
            nw = std::clamp(nw, 2.0, 86400.0);
            liveWin = nw; v1 = v0 + nw;
            if (!follow && !std::isnan(latest) && v1 > latest) { v1 = latest; v0 = v1 - nw; follow = true; }
        } else clampView();
        userZoomed = true;
    }
    void panBy(double dt) {
        double w = v1 - v0;
        v0 += dt; v1 += dt;
        if (isLive()) {
            liveWin = w;
            follow = !std::isnan(latest) && v1 >= latest - 1e-3;
            if (!std::isnan(latest) && v1 > latest) { v1 = latest; v0 = v1 - w; }
        } else clampView();
        userZoomed = true;
    }
    void resetView() {
        if (!isLive()) { v0 = 0; v1 = std::max(0.5, duration); }
        else { liveWin = 120; follow = true; applyFollow(); }
        userZoomed = false;
    }

    // ---- SCTE-35 lane layout (shared by paint and hit-testing) -------------------------------------
    struct Box {
        int idx = 0;
        QRectF shape;       // span rect or marker footprint
        bool marker = false;
        bool inside = false;
        QRectF labelR;      // empty when no label fits
        QString text;       // possibly elided
    };
    std::vector<Box> scteBoxes(const QFont& font) const {
        std::vector<Box> out;
        const QRectF pr = plotRect();
        const QFontMetricsF fm(font);
        QRectF rr = rowRect(TScte);
        if (rr.height() < 8) return out;
        const int lanes = rr.height() >= 36 ? 2 : 1;
        const double laneH = lanes == 2 ? 16 : std::clamp(rr.height() - 8, 8.0, 16.0);
        const double gap = 2;
        const double top = rr.top() + (rr.height() - (lanes * laneH + (lanes - 1) * gap)) / 2;

        std::vector<Box> v;
        for (size_t i = 0; i < scte.size(); ++i) {
            const Item& it = scte[i];
            Box b; b.idx = int(i);
            if (std::isnan(it.t1) && !it.open) {
                double x = xOf(it.t0);
                if (x < pr.left() - 8 || x > pr.right() + 8) continue;
                b.marker = true; b.shape = QRectF(x - 5, 0, 10, laneH);
            } else {
                double end = it.open ? (std::isnan(latest) ? it.t0 : std::max(latest, it.t0)) : it.t1;
                double x0 = xOf(it.t0), x1 = xOf(end);
                if (x1 < pr.left() || x0 > pr.right()) continue;
                b.shape = QRectF(x0, 0, std::max(3.0, x1 - x0), laneH);
            }
            v.push_back(b);
        }
        std::sort(v.begin(), v.end(), [](const Box& a, const Box& b) { return a.shape.left() < b.shape.left(); });

        double idealEnd[2] = {-1e9, -1e9}, shapeEnd[2] = {-1e9, -1e9};
        std::vector<int> laneOf(v.size(), 0);
        const bool cheap = v.size() > 600;   // far-zoomed-out: skip text measuring
        for (size_t i = 0; i < v.size(); ++i) {
            Box& b = v[i];
            const Item& it = scte[b.idx];
            if (it.lw < 0) it.lw = fm.horizontalAdvance(it.label) + 8;
            b.inside = !b.marker && (b.shape.width() >= it.lw + 4 || b.shape.width() >= 56);
            const double ext = b.inside ? b.shape.right() : b.shape.right() + 4 + it.lw;
            int lane = -1;
            for (int l = 0; l < lanes && lane < 0; ++l) if (idealEnd[l] <= b.shape.left() - 2) lane = l;
            if (lane < 0) {
                double best = 1e18;
                for (int l = 0; l < lanes; ++l)
                    if (shapeEnd[l] <= b.shape.left() - 2 && idealEnd[l] < best) { best = idealEnd[l]; lane = l; }
            }
            if (lane < 0) {
                double best = 1e18;
                for (int l = 0; l < lanes; ++l) if (shapeEnd[l] < best) { best = shapeEnd[l]; lane = l; }
            }
            laneOf[i] = lane;
            idealEnd[lane] = std::max(ext, b.shape.right());
            shapeEnd[lane] = std::max(shapeEnd[lane], b.shape.right());
            b.shape.moveTop(top + lane * (laneH + gap));
        }
        // label extents are limited by the next shape in the same lane
        for (size_t i = 0; i < v.size(); ++i) {
            Box& b = v[i];
            const Item& it = scte[b.idx];
            if (cheap) { out.push_back(b); continue; }
            double nextLeft = 1e9;
            for (size_t j = i + 1; j < v.size(); ++j)
                if (laneOf[j] == laneOf[i]) { nextLeft = v[j].shape.left(); break; }
            double x0 = b.inside ? b.shape.left() + 5 : b.shape.right() + 5;
            double limit = b.inside ? std::min(b.shape.right() - 3, nextLeft - 3) : std::min(pr.right() + 200, nextLeft - 4);
            double avail = limit - x0;
            if (!b.inside) {
                for (size_t j = 0; j < v.size(); ++j) {
                    if (j == i || std::abs(v[j].shape.top() - b.shape.top()) > 1) continue;
                    if (v[j].shape.right() > b.shape.right() && v[j].shape.left() < b.shape.right() + 5 + 26) { avail = 0; break; }
                }
            }
            if (avail >= 26) {
                b.text = fm.horizontalAdvance(it.label) <= avail ? it.label : fm.elidedText(it.label, Qt::ElideRight, avail);
                if (b.text == QStringLiteral("…")) b.text.clear();
                if (!b.text.isEmpty()) b.labelR = QRectF(x0, b.shape.top(), std::min(avail, fm.horizontalAdvance(b.text)), laneH);
            }
            out.push_back(b);
        }
        return out;
    }

    QFont captionFont() const { return Theme::font(Theme::FontRole::Caption); }

    // hit testing -> tooltip/selection
    struct Hit { bool ok = false; QString text; double t = NAN; bool scte = false; QString title; };
    Hit hit(const QPointF& pos) const {
        Hit h;
        auto tipFor = [&](const Item& it, const QString& kind) {
            QString s = it.title.isEmpty() ? (it.label.isEmpty() ? kind : it.label) : it.title;
            if (!it.id.isEmpty()) s += QString("\nevent %1").arg(it.id);
            s += QString("\n@ %1").arg(panel::fmtTime(it.t0, 2));
            if (!std::isnan(it.t1)) s += QString("  → %1  (%2 s)").arg(panel::fmtTime(it.t1, 2)).arg(it.t1 - it.t0, 0, 'f', 2);
            else if (it.open) s += "  (open)";
            return s;
        };
        if (pos.x() < labelW || pos.y() < rulerH) return h;
        {
            QRectF rr = rowRect(TScte);
            if (pos.y() >= rr.top() && pos.y() <= rr.bottom()) {
                auto boxes = scteBoxes(captionFont());
                for (auto b = boxes.rbegin(); b != boxes.rend(); ++b) {
                    QRectF hr = b->shape.adjusted(-3, -2, 3, 2);
                    if (hr.contains(pos) || (!b->labelR.isEmpty() && b->labelR.adjusted(-2, 0, 2, 0).contains(pos))) {
                        const Item& it = scte[b->idx];
                        h.ok = true; h.text = tipFor(it, "SCTE-35"); h.t = it.t0; h.scte = true; h.title = it.title;
                        return h;
                    }
                }
            }
        }
        auto test = [&](const std::deque<Item>& dq, int row, const QString& kind, double tol) {
            QRectF rr = rowRect(row);
            if (pos.y() < rr.top() || pos.y() > rr.bottom()) return;
            for (auto it = dq.rbegin(); it != dq.rend(); ++it) {
                double end = it->open ? (std::isnan(latest) ? it->t0 : latest) : it->t1;
                double x0 = xOf(it->t0), x1 = std::isnan(end) ? x0 : xOf(end);
                if (pos.x() >= x0 - tol && pos.x() <= std::max(x1, x0) + tol) {
                    h.ok = true; h.text = tipFor(*it, kind); h.t = it->t0;
                    return;
                }
            }
        };
        test(caps, TCaps, "Caption", 1);
        if (!h.ok) test(tcs, TTc, "Timecode", 4);
        if (!h.ok) test(errs, TErrs, "TS error", 3);
        return h;
    }

    // --- painting -----------------------------------------------------------------------------
    static double niceStep(double minStep) {
        static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 14400, 21600, 43200, 86400};
        for (double s : steps) if (s >= minStep) return s;
        return 86400;
    }

    static QColor textOn(const QColor& fill) {
        const QColor dark(0x0b, 0x0d, 0x10), light(0xf5, 0xf6, 0xf8);
        return Theme::contrastRatio(fill, dark) >= Theme::contrastRatio(fill, light) ? dark : light;
    }

    QRectF cornerRect() const { return QRectF(0, 0, labelW, rulerH); }
    QRectF followRect() const { return followR; }

    static QString helpHtml() {
        return QCoreApplication::translate("TimelineWidget",
            "<b>Timeline</b><br>Wheel: zoom &nbsp;·&nbsp; Drag: pan<br>Click: seek &nbsp;·&nbsp; Double-click: reset zoom<br>"
            "Focused: + / − zoom, ← → pan, 0 reset<br>Right-click: more options");
    }

    void paintEmpty(QPainter& p, const QRectF& area) {
        const Theme::Tokens& pt = Theme::plotTokens();
        const QPixmap ic = Icons::pixmap("activity", 32, pt.plotFgDim, q->devicePixelRatioF());
        QFont tf = Theme::font(Theme::FontRole::BodyStrong), sf = Theme::font(Theme::FontRole::Caption);
        QFontMetricsF tm(tf), sm(sf);
        const QString t = QCoreApplication::translate("TimelineWidget", "No timeline data yet");
        const QString s = QCoreApplication::translate("TimelineWidget", "SCTE-35, captions, bitrate and keyframes appear here once a source is playing.");
        double totalH = 32 + 8 + tm.height() + 2 + sm.height();
        double y = area.center().y() - totalH / 2;
        p.drawPixmap(QPointF(area.center().x() - 16, y), ic);
        y += 32 + 8;
        p.setFont(tf); p.setPen(pt.plotFg);
        p.drawText(QRectF(area.left(), y, area.width(), tm.height()), Qt::AlignHCenter | Qt::AlignTop, t);
        y += tm.height() + 2;
        p.setFont(sf); p.setPen(pt.plotFgDim);
        p.drawText(QRectF(area.left() + 8, y, area.width() - 16, sm.height()), Qt::AlignHCenter | Qt::AlignTop,
                   sm.elidedText(s, Qt::ElideRight, area.width() - 16));
    }

    void paint(QPainter& p) {
        const Theme::Tokens& t = Theme::tok();
        const Theme::Tokens& pt = Theme::plotTokens();
        const QPalette& pal = q->palette();
        const QRectF pr = plotRect();
        const QFont cap = captionFont();
        const QFont num = Theme::font(Theme::FontRole::MonoNum, -1.5);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.fillRect(q->rect(), pal.color(QPalette::Window));

        // plot well (dark in both themes)
        QRectF well(pr.left(), rulerH, pr.width(), std::max(0, q->height() - rulerH - 1));
        {
            QPainterPath wp; wp.addRoundedRect(well, Theme::rSm, Theme::rSm);
            p.setRenderHint(QPainter::Antialiasing);
            p.fillPath(wp, pt.plotBg);
            p.setRenderHint(QPainter::Antialiasing, false);
        }

        // corner: help glyph
        {
            QRectF c = cornerRect();
            const QPixmap ic = Icons::pixmap("info", 14, cornerHover ? t.fg : t.fgDim, q->devicePixelRatioF());
            p.drawPixmap(QPointF(8, (c.height() - 14) / 2), ic);
            p.setFont(cap); p.setPen(cornerHover ? t.fgMuted : t.fgDim);
            p.drawText(QRectF(28, 0, c.width() - 32, c.height()), Qt::AlignVCenter | Qt::AlignLeft,
                       QCoreApplication::translate("TimelineWidget", "Help"));
        }

        const double range = v1 - v0;
        followR = QRectF();

        // follow-live pill (ruler, right)
        const QFont chipFont = Chip::defaultFont();
        if (isLive()) {
            const bool f = follow;
            const QString txt = f ? QCoreApplication::translate("TimelineWidget", "LIVE") : QCoreApplication::translate("TimelineWidget", "Follow live");
            const QString glyph = f ? QStringLiteral("●") : QString();
            const QString icon = f ? QString() : QStringLiteral("fast-forward");
            QSizeF sz = Chip::sizeFor(txt, glyph, chipFont, !icon.isEmpty());
            followR = QRectF(QPointF(pr.right() - sz.width(), (rulerH - sz.height()) / 2), sz);
            Chip::paint(p, followR.topLeft(), txt, f ? Chip::Kind::Live : Chip::Kind::Neutral, glyph, false, &chipFont, icon);
        }

        if (noData()) {
            paintEmpty(p, well);
            return;
        }

        // row labels + separators
        {
            double ry[kTracks], rh[kTracks];
            layoutRows(ry, rh);
            for (int i = 0; i < kTracks; ++i) {
                if (rh[i] <= 0) continue;
                const bool empty = rowEmpty(i);
                const double bottom = ry[i] + rh[i];
                if (i < kTracks - 1) {
                    p.setPen(QPen(Theme::mix(pal.color(QPalette::Window), t.stroke, 0.7), 1));
                    p.drawLine(QPointF(0, snap(bottom)), QPointF(labelW - 4, snap(bottom)));
                    p.setPen(QPen(Theme::mix(pt.plotBg, pt.plotGrid, 0.9), 1));
                    p.drawLine(QPointF(pr.left() + 2, snap(bottom)), QPointF(pr.right() - 2, snap(bottom)));
                }
                if (empty) {
                    // Collapsed lane: one small dim line, clipped to the lane so neighbours never overlap.
                    QFont sf = cap; sf.setPixelSize(10);
                    p.setFont(sf); p.setPen(t.fgDim);
                    const QRectF lr(28, ry[i], labelW - 32, rh[i]);
                    p.save(); p.setClipRect(lr);
                    p.drawText(lr, Qt::AlignVCenter | Qt::AlignLeft,
                               QFontMetricsF(sf).elidedText(QCoreApplication::translate("TimelineWidget", rows[i].name), Qt::ElideRight, lr.width()));
                    p.restore();
                } else {
                    const QColor c = t.fgMuted;
                    const QPixmap ic = Icons::pixmap(rows[i].icon, 14, c, q->devicePixelRatioF());
                    p.drawPixmap(QPointF(8, ry[i] + (rh[i] - 14) / 2), ic);
                    p.setFont(cap); p.setPen(c);
                    p.drawText(QRectF(28, ry[i], labelW - 32, rh[i]), Qt::AlignVCenter | Qt::AlignLeft,
                               QFontMetricsF(cap).elidedText(QCoreApplication::translate("TimelineWidget", rows[i].name), Qt::ElideRight, labelW - 32));
                }
            }
        }

        if (range <= 0) return;

        // ruler + grid
        {
            const QFontMetricsF nm(num);
            const double labelPx = nm.horizontalAdvance(QStringLiteral("0:00:00.0")) + 20;
            const double step = niceStep(range / pr.width() * labelPx);
            const double div = step >= 60 ? (step == 60 || step == 120 ? 4 : 5) : 5;
            const double sub = step / div;
            const bool showMinor = sub / range * pr.width() >= 5;
            p.save();
            p.setClipRect(QRectF(pr.left(), 0, pr.width() + 1, q->height()));
            p.setFont(num);
            for (double tt = std::ceil(v0 / sub) * sub; tt <= v1 + 1e-9; tt += sub) {
                const bool major = std::fmod(std::round(tt / sub), std::round(div)) == 0;
                if (!major && !showMinor) continue;
                const double x = snap(xOf(tt));
                p.setPen(QPen(t.strokeStrong, 1));
                p.drawLine(QPointF(x, rulerH - (major ? 8 : 4)), QPointF(x, rulerH - 1));
                if (major) {
                    p.setPen(QPen(Theme::mix(pt.plotBg, pt.plotGridStrong, 0.7), 1));
                    p.drawLine(QPointF(x, rulerH + 1), QPointF(x, q->height() - 2));
                    p.setPen(t.fgMuted);
                    p.drawText(QPointF(x + 4, rulerH - 10), panel::fmtTime(tt, step < 1 ? 1 : 0));
                } else {
                    p.setPen(QPen(Theme::mix(pt.plotBg, pt.plotGrid, 0.5), 1));
                    p.drawLine(QPointF(x, rulerH + 1), QPointF(x, rulerH + 4));
                }
            }
            p.restore();
        }

        p.save();
        QPainterPath clipP; clipP.addRoundedRect(well, Theme::rSm, Theme::rSm);
        p.setClipPath(clipP);
        p.setRenderHint(QPainter::Antialiasing);

        // SCTE-35
        if (!scte.empty()) {
            auto boxes = scteBoxes(cap);
            p.setFont(cap);
            const QFontMetricsF fm(cap);
            for (auto& b : boxes) {
                const Item& it = scte[b.idx];
                const bool isSel = !std::isnan(selectedT) && std::abs(it.t0 - selectedT) < 1e-6 && it.title == selectedTitle;
                if (b.marker) {
                    QColor c = it.kind == 2 ? pt.info : it.kind == 3 ? pt.plotFgDim : pt.accent;
                    const QRectF s = b.shape;
                    QPainterPath tri;
                    tri.moveTo(s.center().x(), s.bottom()); tri.lineTo(s.left(), s.top()); tri.lineTo(s.right(), s.top()); tri.closeSubpath();
                    p.setPen(isSel ? QPen(pt.plotFg, 1.5) : Qt::NoPen);
                    p.setBrush(c);
                    p.drawPath(tri);
                    if (it.kind == 3) { p.setPen(QPen(pt.plotBg, 1.2)); p.drawLine(s.center() - QPointF(2, 0), s.center() + QPointF(2, 0)); }
                } else {
                    QColor c = it.kind == 3 ? pt.plotFgDim : pt.scte;
                    if (it.open) c.setAlpha(200);
                    p.setPen(isSel ? QPen(pt.plotFg, 1.5) : QPen(c.darker(130), 1));
                    p.setBrush(c);
                    p.drawRoundedRect(b.shape.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
                    if (it.open) {
                        p.setPen(QPen(pt.plotFg, 1, Qt::DotLine));
                        p.drawLine(QPointF(b.shape.right() - 0.5, b.shape.top() + 2), QPointF(b.shape.right() - 0.5, b.shape.bottom() - 2));
                    }
                }
                if (!b.labelR.isEmpty()) {
                    const QColor c = b.marker ? pt.plotFg : (b.inside ? textOn(it.kind == 3 ? pt.plotFgDim : pt.scte) : pt.plotFg);
                    p.setPen(c);
                    p.drawText(QRectF(b.labelR.left(), b.labelR.top(), b.labelR.width() + 2, b.labelR.height()), Qt::AlignVCenter | Qt::AlignLeft, b.text);
                }
            }
        }
        // captions
        if (!caps.empty()) {
            QRectF rr = rowRect(TCaps).adjusted(0, 4, 0, -4);
            for (auto& it : caps) {
                double end = it.open ? (std::isnan(latest) ? it.t0 : std::max(latest, it.t0)) : it.t1;
                double x0 = xOf(it.t0), x1 = xOf(end);
                if (x1 < pr.left() || x0 > pr.right()) continue;
                QColor c = pt.ok; c.setAlpha(200);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(x0, rr.top(), std::max(2.0, x1 - x0), rr.height()), 2, 2);
            }
        }
        // timecode markers (diamonds)
        if (!tcs.empty()) {
            QRectF rr = rowRect(TTc);
            double cy = rr.center().y();
            p.setBrush(pt.cyan); p.setPen(Qt::NoPen);
            for (auto& it : tcs) {
                double x = xOf(it.t0);
                if (x < pr.left() - 6 || x > pr.right() + 6) continue;
                QPolygonF d; d << QPointF(x, cy - 4) << QPointF(x + 4, cy) << QPointF(x, cy + 4) << QPointF(x - 4, cy);
                p.drawPolygon(d);
            }
        }
        // bitrate: smooth area
        if (!bins.empty()) {
            QRectF rr = rowRect(TBitrate).adjusted(0, 4, 0, -3);
            struct Pt { double x, bps; long long key; };
            std::vector<Pt> pts;
            long long lastKey = std::isnan(latest) ? LLONG_MAX : (long long)std::floor(latest);
            const double ppb = pr.width() / range;  // pixels per second
            double mx = 0;
            auto lo = bins.lower_bound((long long)std::floor(v0) - 2);
            for (auto it = lo; it != bins.end() && it->first <= (long long)std::ceil(v1) + 1; ++it) {
                if (isLive() && it->first >= lastKey) continue; // incomplete bin
                double bps = it->second * 8.0;
                double x = xOf(double(it->first) + 0.5);
                if (ppb < 1.0 && !pts.empty() && std::floor(x) == std::floor(pts.back().x) && it->first - pts.back().key <= 1) {
                    pts.back().bps = std::max(pts.back().bps, bps);
                    pts.back().key = it->first;
                } else pts.push_back({x, bps, it->first});
            }
            for (auto& pp : pts) if (pp.x >= pr.left() - 50 && pp.x <= pr.right() + 50) mx = std::max(mx, pp.bps);
            if (mx > 0 && !pts.empty()) {
                const double scale = rr.height() / (mx * 1.1);
                auto yOf = [&](double bps) { return rr.bottom() - bps * scale; };
                QLinearGradient g(0, rr.top(), 0, rr.bottom());
                QColor top = pt.seriesVideo; top.setAlphaF(0.55);
                QColor bot = pt.seriesVideo; bot.setAlphaF(0.04);
                g.setColorAt(0, top); g.setColorAt(1, bot);
                size_t i = 0;
                while (i < pts.size()) {
                    size_t j = i;
                    while (j + 1 < pts.size() && pts[j + 1].key - pts[j].key <= 1) ++j;
                    QPainterPath line;
                    line.moveTo(pts[i].x, yOf(pts[i].bps));
                    for (size_t k = i + 1; k <= j; ++k) {
                        const double mxm = (pts[k - 1].x + pts[k].x) / 2;
                        line.cubicTo(mxm, yOf(pts[k - 1].bps), mxm, yOf(pts[k].bps), pts[k].x, yOf(pts[k].bps));
                    }
                    QPainterPath area = line;
                    area.lineTo(pts[j].x, rr.bottom());
                    area.lineTo(pts[i].x, rr.bottom());
                    area.closeSubpath();
                    p.setPen(Qt::NoPen); p.setBrush(g);
                    p.drawPath(area);
                    p.setPen(QPen(pt.seriesVideo, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush);
                    p.drawPath(line);
                    i = j + 1;
                }
                p.setFont(cap);
                const QString ml = QCoreApplication::translate("TimelineWidget", "max %1 Mb/s").arg(panel::fmtMbps(mx, 1));
                const double mw = QFontMetricsF(cap).horizontalAdvance(ml) + 8;
                QRectF mr(pr.right() - 6 - mw, rr.top() - 3, mw, 14);
                p.setPen(Qt::NoPen); p.setBrush(Theme::mix(pt.plotBg, pt.plotBg, 1.0)); QColor bgc = pt.plotBg; bgc.setAlphaF(0.75f); p.setBrush(bgc);
                p.drawRoundedRect(mr, 3, 3);
                p.setPen(pt.plotFgDim);
                p.drawText(mr, Qt::AlignCenter, ml);
            }
        }
        // TS errors
        if (!errs.empty()) {
            QRectF rr = rowRect(TErrs).adjusted(0, 3, 0, -3);
            p.setPen(QPen(pt.err, 2));
            for (auto& it : errs) {
                double x = xOf(it.t0);
                if (x < pr.left() - 2 || x > pr.right() + 2) continue;
                p.drawLine(QPointF(x, rr.top()), QPointF(x, rr.bottom()));
            }
            p.setPen(Qt::NoPen); p.setBrush(pt.err);
            for (auto& it : errs) {
                double x = xOf(it.t0);
                if (x < pr.left() - 2 || x > pr.right() + 2) continue;
                p.drawEllipse(QPointF(x, rr.top()), 2.5, 2.5);
            }
        }
        // keyframes
        if (!keys.empty()) {
            QRectF rr = rowRect(TKeys);
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(QPen(pt.plotFgDim, 1));
            double lastX = -100;
            auto lo = std::lower_bound(keys.begin(), keys.end(), v0 - 1);
            for (auto it = lo; it != keys.end() && *it <= v1 + 1; ++it) {
                double x = snap(xOf(*it));
                if (x - lastX < 2.0) continue;
                lastX = x;
                p.drawLine(QPointF(x, rr.center().y() - 4), QPointF(x, rr.center().y() + 4));
            }
            p.setRenderHint(QPainter::Antialiasing, true);
        }

        // hover line
        const bool hovering = hoverX >= pr.left() && hoverX <= pr.right();
        if (hovering) {
            QColor hc = pt.plotFg; hc.setAlphaF(0.35f);
            p.setPen(QPen(hc, 1));
            p.drawLine(QPointF(snap(hoverX), rulerH), QPointF(snap(hoverX), q->height()));
        }
        p.restore();

        // playhead (accent, 2 px, with a head in the ruler)
        if (!std::isnan(position)) {
            double x = xOf(position);
            if (x >= pr.left() - 1 && x <= pr.right() + 1) {
                p.save();
                p.setRenderHint(QPainter::Antialiasing);
                p.setClipRect(QRectF(pr.left() - 6, 0, pr.width() + 12, q->height()));
                p.setPen(QPen(t.accent, 2));
                p.drawLine(QPointF(x, rulerH - 3), QPointF(x, q->height() - 1));
                QPainterPath head;
                head.moveTo(x - 5, rulerH - 11); head.lineTo(x + 5, rulerH - 11); head.lineTo(x + 5, rulerH - 6);
                head.lineTo(x, rulerH - 1); head.lineTo(x - 5, rulerH - 6); head.closeSubpath();
                p.setPen(Qt::NoPen); p.setBrush(t.accent);
                p.drawPath(head);
                p.restore();
            }
        }

        // hover time readout
        if (hovering) {
            QFont hf = num; hf.setWeight(QFont::DemiBold);
            const QString s = panel::fmtTime(tOf(hoverX), 1);
            QSizeF sz = Chip::sizeFor(s, {}, hf);
            double x = hoverX + 8;
            if (x + sz.width() > pr.right()) x = hoverX - 8 - sz.width();
            QRectF cr(QPointF(x, (rulerH - sz.height()) / 2), sz);
            if (isLive() && cr.right() > followR.left() - 4 && cr.left() < followR.right()) cr.moveRight(followR.left() - 6);
            Chip::paint(p, cr.topLeft(), s, Chip::Kind::Neutral, {}, false, &hf);
        }

        if (focusVisible) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(t.accent, 2)); p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(q->rect()).adjusted(1, 1, -1, -1), Theme::rSm, Theme::rSm);
        }
    }
};

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(tr("Timeline"));
    setAccessibleDescription(tr("Time-based view of SCTE-35 cues, captions, timecode, bitrate, transport errors and keyframes. "
                                "Plus and minus zoom, arrow keys pan, 0 resets."));
    setMinimumHeight(148);   // ruler + 4 collapsed lanes + 3 data lanes at their minimum height
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    d->hideEmpty = QSettings().value("ui/timelineHideEmpty", false).toBool();
    d->timer = new QTimer(this);
    d->timer->setInterval(100);
    connect(d->timer, &QTimer::timeout, this, [this] {
        if (!d->dirty) return;
        d->dirty = false;
        d->applyFollow();
        update();
    });
    d->timer->start();
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        for (auto* dq : {&d->scte}) for (auto& it : *dq) it.lw = -1;
        update();
    });
}
TimelineWidget::~TimelineWidget() = default;

QSize TimelineWidget::sizeHint() const { return QSize(700, 180); }
QSize TimelineWidget::minimumSizeHint() const { return QSize(300, 148); }

void TimelineWidget::addEvent(const lp::AnalysisEvent& e) {
    using T = lp::EventType;
    d->noteTime(e.pts);
    double t = d->evTime(e);
    switch (e.type) {
    case T::Scte35: {
        auto info = panel::parseScte(e);
        Item it;
        it.t0 = t;
        it.title = QString::fromStdString(e.title);
        it.id = info.eventId;
        {
            const QString durS = (!std::isnan(info.dur) && info.dur > 0) ? QString(" %1 s").arg(info.dur, 0, 'f', 1) : QString();
            if (info.cancel) { it.kind = 3; it.label = QStringLiteral("CANCEL \u00b7 ") + info.command; }
            else if (info.dir == panel::ScteInfo::Out) { it.kind = 1; it.label = QStringLiteral("OUT") + durS + QStringLiteral(" \u00b7 ") + info.command; }
            else if (info.dir == panel::ScteInfo::In) { it.kind = 2; it.label = QStringLiteral("IN \u00b7 ") + info.command; }
            else { it.kind = 0; it.label = info.command + (info.segType.isEmpty() ? QString() : QStringLiteral(" \u00b7 ") + info.segType); }
        }
        if (info.dir == panel::ScteInfo::Out && !info.cancel) {
            if (!std::isnan(info.dur) && info.dur > 0) it.t1 = t + info.dur;
            else it.open = true;
            // an OUT supersedes any still-open span with another id? keep both
        } else if (info.dir == panel::ScteInfo::In && !info.cancel) {
            // close the matching (or latest) open span
            Item* tgt = nullptr;
            for (auto r = d->scte.rbegin(); r != d->scte.rend(); ++r)
                if (r->open && (info.eventId.isEmpty() || r->id.isEmpty() || r->id == info.eventId)) { tgt = &*r; break; }
            if (tgt) { tgt->open = false; tgt->t1 = std::max(t, tgt->t0); }
            else {
                // an IN before the planned end of a timed span truncates it
                for (auto r = d->scte.rbegin(); r != d->scte.rend(); ++r)
                    if (!std::isnan(r->t1) && r->t0 <= t && r->t1 > t && (info.eventId.isEmpty() || r->id.isEmpty() || r->id == info.eventId)) { r->t1 = t; break; }
            }
            // IN itself is a small marker
        }
        d->scte.push_back(it);
        cap(d->scte, kMaxItems);
        break;
    }
    case T::Caption: {
        QString text;
        if (e.data.is_object() && e.data.contains("text") && e.data["text"].is_string()) text = QString::fromStdString(e.data["text"].get<std::string>());
        else if (!e.detail.empty()) text = QString::fromStdString(e.detail);
        else text = QString::fromStdString(e.title);
        text = text.trimmed();
        if (!d->caps.empty() && d->caps.back().open) {
            d->caps.back().open = false;
            d->caps.back().t1 = std::max(t, d->caps.back().t0);
        }
        if (!text.isEmpty()) {
            Item it; it.t0 = t; it.open = true; it.title = text;
            d->caps.push_back(it);
            cap(d->caps, kMaxItems);
        }
        break;
    }
    case T::Timecode: {
        Item it; it.t0 = t; it.title = QString::fromStdString(e.title);
        d->tcs.push_back(it);
        cap(d->tcs, kMaxItems);
        break;
    }
    case T::TsError: {
        Item it; it.t0 = t; it.title = QString::fromStdString(e.title);
        d->errs.push_back(it);
        cap(d->errs, kMaxTicks);
        break;
    }
    default: return;
    }
    d->touch();
}

void TimelineWidget::addPacket(const lp::PacketStat& p) {
    double t = !std::isnan(p.pts) ? p.pts : !std::isnan(p.dts) ? p.dts : p.wallclock;
    if (std::isnan(t)) return;
    d->noteTime(t);
    if (p.mediaType == 'v' || p.mediaType == 'a') {
        const long long key = (long long)std::floor(t);
        // live timestamp discontinuity (source restart / wrap): start the graph over instead of
        // mixing two timelines (and evicting the newest bins)
        if (!d->bins.empty() && d->isLive() && (key < d->bins.begin()->first - 10 || key > d->bins.rbegin()->first + 600)) {
            d->bins.clear();
            d->keys.clear();
        }
        d->bins[key] += p.size;
        if (d->bins.size() > kMaxBins) {
            // evict the end farthest from the newest sample
            if (key - d->bins.begin()->first >= d->bins.rbegin()->first - key) d->bins.erase(d->bins.begin());
            else d->bins.erase(std::prev(d->bins.end()));
        }
    }
    if (p.mediaType == 'v' && p.keyframe) {
        if (d->keys.empty() || t >= d->keys.back()) d->keys.push_back(t);
        else d->keys.insert(std::upper_bound(d->keys.begin(), d->keys.end(), t), t);
        cap(d->keys, kMaxTicks);
    }
    d->touch();
}

void TimelineWidget::setPosition(double pts) {
    d->position = pts;
    if (d->isLive() && !std::isnan(pts)) d->noteTime(pts);
    d->touch();
}

void TimelineWidget::setDuration(double seconds) {
    d->duration = seconds;
    if (std::isnan(seconds)) {
        d->follow = true;
        d->userZoomed = false;
    } else {
        d->v0 = 0; d->v1 = std::max(0.5, seconds);
        d->userZoomed = false;
    }
    d->touch();
    update();
}

void TimelineWidget::clear() {
    d->scte.clear(); d->caps.clear(); d->tcs.clear(); d->errs.clear();
    d->keys.clear(); d->bins.clear();
    d->latest = d->firstPts = d->position = NAN;
    d->selectedT = NAN;
    d->follow = true;
    d->userZoomed = false;
    if (d->isLive()) { d->v0 = 0; d->v1 = d->liveWin; }
    update();
}

void TimelineWidget::setHideEmptyTracks(bool on) {
    if (d->hideEmpty == on) return;
    d->hideEmpty = on;
    QSettings().setValue("ui/timelineHideEmpty", on);
    update();
}
bool TimelineWidget::hideEmptyTracks() const { return d->hideEmpty; }

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    d->paint(p);
}

void TimelineWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    d->pressed = true; d->dragging = false; d->scrubbing = false;
    d->pressPos = e->pos();
    d->pressV0 = d->v0; d->pressV1 = d->v1;
    if (d->cornerRect().contains(e->position())) {
        d->pressed = false;
        QToolTip::showText(mapToGlobal(QPoint(4, Impl::rulerH)), Impl::helpHtml(), this, QRect(), 10000);
        return;
    }
    if (d->isLive() && d->followRect().contains(e->position())) {
        d->follow = true; d->pressed = false;
        d->applyFollow(); update();
        return;
    }
    if (!d->isLive() && e->position().y() < Impl::rulerH && e->position().x() >= Impl::labelW) {
        d->scrubbing = true;
        emit seekRequested(std::clamp(d->tOf(e->position().x()), 0.0, d->duration));
    }
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* e) {
    d->hoverX = e->pos().x();
    bool ch = d->cornerRect().contains(e->position());
    if (ch != d->cornerHover) { d->cornerHover = ch; setCursor(ch ? Qt::PointingHandCursor : Qt::ArrowCursor); }
    if (d->pressed && (e->buttons() & Qt::LeftButton)) {
        if (d->scrubbing) {
            emit seekRequested(std::clamp(d->tOf(e->position().x()), 0.0, d->duration));
        } else if (d->dragging || (e->pos() - d->pressPos).manhattanLength() > 3) {
            d->dragging = true;
            double w = d->pressV1 - d->pressV0;
            double dt = -(e->position().x() - d->pressPos.x()) / d->plotRect().width() * w;
            d->v0 = d->pressV0 + dt; d->v1 = d->pressV1 + dt;
            if (d->isLive()) {
                d->liveWin = w;
                d->follow = !std::isnan(d->latest) && d->v1 >= d->latest - 1e-3;
                if (d->v1 > d->latest && !std::isnan(d->latest)) { d->v1 = d->latest; d->v0 = d->v1 - w; }
            } else d->clampView();
            d->userZoomed = true;
        }
    }
    if (d->dragging) setCursor(Qt::ClosedHandCursor);
    else if (!ch) setCursor(d->followRect().contains(e->position()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !d->pressed) return;
    bool wasDrag = d->dragging, wasScrub = d->scrubbing;
    d->pressed = d->dragging = d->scrubbing = false;
    setCursor(Qt::ArrowCursor);
    if (wasDrag || wasScrub) return;
    // click: select item, else seek
    auto h = d->hit(e->position());
    if (h.ok && h.scte) {
        d->selectedT = h.t; d->selectedTitle = h.title;
        update();
        return;
    }
    d->selectedT = NAN;
    if (!d->isLive() && e->position().x() >= Impl::labelW)
        emit seekRequested(std::clamp(d->tOf(e->position().x()), 0.0, d->duration));
    update();
}

void TimelineWidget::wheelEvent(QWheelEvent* e) {
    double steps = e->angleDelta().y() / 120.0;
    if (steps == 0) return;
    d->zoom(std::pow(0.8, steps), e->position().x());   // wheel up => zoom in
    e->accept();
    update();
}

void TimelineWidget::leaveEvent(QEvent*) { d->hoverX = -1; d->cornerHover = false; update(); }

void TimelineWidget::keyPressEvent(QKeyEvent* e) {
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) { QWidget::keyPressEvent(e); return; }
    const double w = d->v1 - d->v0;
    const double cx = d->plotRect().center().x();
    switch (e->key()) {
    case Qt::Key_Plus: case Qt::Key_Equal: d->zoom(0.8, cx); break;
    case Qt::Key_Minus: case Qt::Key_Underscore: d->zoom(1.25, cx); break;
    case Qt::Key_0: d->resetView(); break;
    case Qt::Key_Left: d->panBy(-0.1 * w); break;
    case Qt::Key_Right: d->panBy(0.1 * w); break;
    default: QWidget::keyPressEvent(e); return;   // Space etc. keep reaching the player shortcuts
    }
    e->accept();
    update();
}

void TimelineWidget::focusInEvent(QFocusEvent* e) {
    d->focusVisible = e->reason() == Qt::TabFocusReason || e->reason() == Qt::BacktabFocusReason || e->reason() == Qt::ShortcutFocusReason;
    update();
    QWidget::focusInEvent(e);
}
void TimelineWidget::focusOutEvent(QFocusEvent* e) { d->focusVisible = false; update(); QWidget::focusOutEvent(e); }

void TimelineWidget::contextMenuEvent(QContextMenuEvent* e) {
    QMenu m(this);
    QAction* hide = m.addAction(tr("Hide empty tracks"));
    hide->setCheckable(true); hide->setChecked(d->hideEmpty);
    QAction* reset = m.addAction(tr("Reset zoom"));
    QAction* live = nullptr;
    if (d->isLive()) { live = m.addAction(tr("Follow live")); live->setEnabled(!d->follow); }
    QAction* a = m.exec(e->globalPos());
    if (a == hide) setHideEmptyTracks(hide->isChecked());
    else if (a == reset) { d->resetView(); update(); }
    else if (a && a == live) { d->follow = true; d->applyFollow(); update(); }
}

bool TimelineWidget::event(QEvent* ev) {
    if (ev->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(ev);
        if (d->cornerRect().contains(he->pos())) { QToolTip::showText(he->globalPos(), Impl::helpHtml(), this); return true; }
        auto h = d->hit(he->pos());
        if (h.ok) QToolTip::showText(he->globalPos(), h.text, this);
        else QToolTip::hideText();
        return true;
    }
    if (ev->type() == QEvent::MouseButtonDblClick) {
        if (d->cornerRect().contains(static_cast<QMouseEvent*>(ev)->position())) return true;
        d->resetView();
        update();
        return true;
    }
    return QWidget::event(ev);
}
