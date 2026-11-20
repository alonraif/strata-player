#include "TimelineWidget.h"
#include <QMouseEvent>
#include <QPainterPath>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <climits>
#include <deque>
#include <map>
#include "panel_common.h"

namespace {
struct Item {
    double t0 = 0, t1 = NAN;   // t1 NaN => marker
    bool open = false;         // span still running (OUT without IN)
    QString title, id;
};
constexpr size_t kMaxItems = 20000;
constexpr size_t kMaxTicks = 200000;
constexpr size_t kMaxBins = 6 * 3600;

template <class D> void cap(D& d, size_t n) { while (d.size() > n) d.pop_front(); }
} // namespace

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

    // interaction
    bool pressed = false, dragging = false, scrubbing = false;
    QPoint pressPos;
    double pressV0 = 0, pressV1 = 0;
    int hoverX = -1;

    static constexpr int labelW = 78, rightPad = 8, rulerH = 20;
    struct RowDef { const char* name; double h; };
    const RowDef rows[6] = {{"SCTE-35", 28}, {"Captions", 18}, {"Timecode", 18}, {"Bitrate", 36}, {"TS errors", 18}, {"Keyframes", 16}};

    bool isLive() const { return std::isnan(duration); }
    QRectF plotRect() const { return QRectF(labelW, 0, std::max(10, q->width() - labelW - rightPad), q->height()); }
    double xOf(double t) const { QRectF p = plotRect(); return p.left() + (t - v0) / (v1 - v0) * p.width(); }
    double tOf(double x) const { QRectF p = plotRect(); return v0 + (x - p.left()) / p.width() * (v1 - v0); }

    QRectF rowRect(int i) const {
        double total = 0;
        for (auto& r : rows) total += r.h;
        double avail = std::max(40, q->height() - rulerH - 2);
        double k = avail / total;
        double y = rulerH;
        for (int j = 0; j < i; ++j) y += rows[j].h * k;
        return QRectF(0, y, q->width(), rows[i].h * k);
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

    // hit testing -> tooltip/selection
    struct Hit { bool ok = false; QString text; double t = NAN; bool scte = false; QString title; };
    Hit hit(const QPointF& pos) const {
        Hit h;
        auto tipFor = [&](const Item& it, const QString& kind) {
            QString s = it.title.isEmpty() ? kind : it.title;
            s += QString("\n@ %1").arg(panel::fmtTime(it.t0, 2));
            if (!std::isnan(it.t1)) s += QString("  → %1  (%2 s)").arg(panel::fmtTime(it.t1, 2)).arg(it.t1 - it.t0, 0, 'f', 2);
            else if (it.open) s += "  (open)";
            return s;
        };
        auto test = [&](const std::deque<Item>& dq, int row, const QString& kind, double tol, bool isScte) {
            QRectF rr = rowRect(row);
            if (pos.y() < rr.top() || pos.y() > rr.bottom()) return;
            for (auto it = dq.rbegin(); it != dq.rend(); ++it) {
                double end = it->open ? (std::isnan(latest) ? it->t0 : latest) : it->t1;
                double x0 = xOf(it->t0), x1 = std::isnan(end) ? x0 : xOf(end);
                if (pos.x() >= x0 - tol && pos.x() <= std::max(x1, x0) + tol) {
                    h.ok = true; h.text = tipFor(*it, kind); h.t = it->t0; h.scte = isScte; h.title = it->title;
                    return;
                }
            }
        };
        test(scte, 0, "SCTE-35", 4, true);
        if (!h.ok) test(caps, 1, "Caption", 1, false);
        if (!h.ok) test(tcs, 2, "Timecode", 4, false);
        if (!h.ok) test(errs, 4, "TS error", 3, false);
        return h;
    }

    // --- painting -----------------------------------------------------------------------------
    static double niceStep(double minStep) {
        static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 14400, 21600, 43200, 86400};
        for (double s : steps) if (s >= minStep) return s;
        return 86400;
    }

    void paint(QPainter& p) {
        const QPalette& pal = q->palette();
        QColor bg = pal.color(QPalette::Base).darker(115);
        QColor dim = panel::textDim(pal);
        QColor grid = panel::gridColor(pal);
        QRectF pr = plotRect();
        p.fillRect(q->rect(), pal.color(QPalette::Window));
        p.fillRect(QRectF(pr.left(), rulerH, pr.width(), q->height() - rulerH), bg);
        p.setFont(panel::uiFont(-1));
        QFontMetrics fm(p.font());

        // rows: stripes + labels
        for (int i = 0; i < 6; ++i) {
            QRectF rr = rowRect(i);
            if (i % 2) p.fillRect(QRectF(pr.left(), rr.top(), pr.width(), rr.height()), QColor(255, 255, 255, 8));
            p.setPen(dim);
            p.drawText(QRectF(6, rr.top(), labelW - 10, rr.height()), Qt::AlignVCenter | Qt::AlignLeft, rows[i].name);
            p.setPen(grid);
            p.drawLine(QPointF(0, rr.bottom()), QPointF(q->width(), rr.bottom()));
        }

        // ruler
        double range = v1 - v0;
        if (range <= 0) return;
        double step = niceStep(range / pr.width() * 90.0);
        double sub = step / (step >= 60 ? (step == 60 || step == 120 ? 4 : 5) : 5);
        p.save();
        p.setClipRect(QRectF(pr.left(), 0, pr.width(), q->height()));
        for (double t = std::ceil(v0 / sub) * sub; t <= v1; t += sub) {
            double x = xOf(t);
            bool major = std::fmod(std::round(t / sub), std::round(step / sub)) == 0;
            p.setPen(major ? grid : QColor(grid.red(), grid.green(), grid.blue(), 60));
            p.drawLine(QPointF(x, major ? 2 : rulerH - 5), QPointF(x, major ? q->height() : rulerH));
            if (major) {
                p.setPen(dim);
                p.drawText(QPointF(x + 3, fm.ascent() + 2), panel::fmtTime(t, step < 1 ? 1 : 0));
            }
        }
        p.restore();

        p.save();
        p.setClipRect(QRectF(pr.left(), rulerH, pr.width(), q->height() - rulerH));
        p.setRenderHint(QPainter::Antialiasing);

        // SCTE-35
        {
            QRectF rr = rowRect(0).adjusted(0, 4, 0, -4);
            for (auto& it : scte) {
                double end = it.open ? (std::isnan(latest) ? it.t0 : std::max(latest, it.t0)) : it.t1;
                bool isSel = !std::isnan(selectedT) && std::abs(it.t0 - selectedT) < 1e-6 && it.title == selectedTitle;
                if (std::isnan(it.t1) && !it.open) {
                    double x = xOf(it.t0);
                    if (x < pr.left() - 8 || x > pr.right() + 8) continue;
                    QPainterPath tri;
                    tri.moveTo(x, rr.bottom()); tri.lineTo(x - 5, rr.top()); tri.lineTo(x + 5, rr.top()); tri.closeSubpath();
                    p.setPen(isSel ? QPen(Qt::white, 1.5) : Qt::NoPen);
                    p.setBrush(panel::cAmber());
                    p.drawPath(tri);
                } else {
                    double x0 = xOf(it.t0), x1 = xOf(end);
                    if (x1 < pr.left() || x0 > pr.right()) continue;
                    QRectF b(x0, rr.top(), std::max(3.0, x1 - x0), rr.height());
                    QColor c = panel::cCoral();
                    if (it.open) c.setAlpha(190);
                    p.setPen(isSel ? QPen(Qt::white, 1.5) : QPen(c.darker(130), 1));
                    p.setBrush(c);
                    p.drawRoundedRect(b, 3, 3);
                    if (b.width() > 40) {
                        p.setPen(QColor(30, 12, 8));
                        p.setFont(panel::uiFont(-2));
                        p.drawText(b.adjusted(4, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(p.font()).elidedText(it.title, Qt::ElideRight, int(b.width() - 6)));
                        p.setFont(panel::uiFont(-1));
                    }
                    if (it.open) {  // open-ended arrow edge
                        p.setPen(QPen(Qt::white, 1, Qt::DotLine));
                        p.drawLine(QPointF(b.right(), b.top()), QPointF(b.right(), b.bottom()));
                    }
                }
            }
        }
        // captions
        {
            QRectF rr = rowRect(1).adjusted(0, 4, 0, -4);
            for (auto& it : caps) {
                double end = it.open ? (std::isnan(latest) ? it.t0 : std::max(latest, it.t0)) : it.t1;
                double x0 = xOf(it.t0), x1 = xOf(end);
                if (x1 < pr.left() || x0 > pr.right()) continue;
                QColor c = panel::cGreen(); c.setAlpha(190);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawRoundedRect(QRectF(x0, rr.top(), std::max(2.0, x1 - x0), rr.height()), 2, 2);
            }
        }
        // timecode markers (diamonds)
        {
            QRectF rr = rowRect(2);
            double cy = rr.center().y();
            p.setBrush(panel::cCyan()); p.setPen(Qt::NoPen);
            for (auto& it : tcs) {
                double x = xOf(it.t0);
                if (x < pr.left() - 6 || x > pr.right() + 6) continue;
                QPolygonF d; d << QPointF(x, cy - 5) << QPointF(x + 5, cy) << QPointF(x, cy + 5) << QPointF(x - 5, cy);
                p.drawPolygon(d);
            }
        }
        // bitrate sparkline
        {
            QRectF rr = rowRect(3).adjusted(0, 3, 0, -3);
            int n = int(pr.width());
            std::vector<double> col(n + 1, -1.0);
            double mx = 0;
            long long lastKey = std::isnan(latest) ? LLONG_MAX : (long long)std::floor(latest);
            auto lo = bins.lower_bound((long long)std::floor(v0) - 1);
            for (auto it = lo; it != bins.end() && it->first <= (long long)std::ceil(v1); ++it) {
                if (isLive() && it->first >= lastKey) continue; // incomplete bin
                double bps = it->second * 8.0;
                mx = std::max(mx, bps);
                int a = std::max(0, int(std::floor(xOf(double(it->first)) - pr.left())));
                int b = std::min(n, int(std::ceil(xOf(double(it->first + 1)) - pr.left())));
                for (int x = a; x <= b; ++x) col[x] = std::max(col[x], bps);
            }
            if (mx > 0) {
                QPainterPath path;
                bool started = false;
                double lastX = 0;
                for (int x = 0; x <= n; ++x) {
                    if (col[x] < 0) { if (started) { path.lineTo(pr.left() + lastX, rr.bottom()); path.closeSubpath(); started = false; } continue; }
                    double y = rr.bottom() - col[x] / (mx * 1.1) * rr.height();
                    if (!started) { path.moveTo(pr.left() + x, rr.bottom()); path.lineTo(pr.left() + x, y); started = true; }
                    else path.lineTo(pr.left() + x, y);
                    lastX = x;
                }
                if (started) { path.lineTo(pr.left() + lastX, rr.bottom()); path.closeSubpath(); }
                QColor c = panel::cBlue();
                QColor f = c; f.setAlpha(80);
                p.setBrush(f); p.setPen(QPen(c, 1.2));
                p.drawPath(path);
                p.setPen(dim); p.setFont(panel::monoFont(-3));
                p.setClipRect(QRectF(pr.left(), rulerH, pr.width(), q->height() - rulerH));
                p.drawText(QRectF(pr.left() + 3, rr.top() - 2, pr.width() - 6, 12), Qt::AlignLeft | Qt::AlignTop,
                           QString("max %1 Mb/s").arg(panel::fmtMbps(mx, 1)));
                p.setFont(panel::uiFont(-1));
            }
        }
        // TS errors
        {
            QRectF rr = rowRect(4).adjusted(0, 3, 0, -3);
            p.setPen(QPen(panel::cRed(), 2));
            for (auto& it : errs) {
                double x = xOf(it.t0);
                if (x < pr.left() - 2 || x > pr.right() + 2) continue;
                p.drawLine(QPointF(x, rr.top()), QPointF(x, rr.bottom()));
            }
        }
        // keyframes
        {
            QRectF rr = rowRect(5);
            p.setPen(QPen(panel::cGray(), 1));
            double lastX = -100;
            auto lo = std::lower_bound(keys.begin(), keys.end(), v0 - 1);
            for (auto it = lo; it != keys.end() && *it <= v1 + 1; ++it) {
                double x = std::floor(xOf(*it)) + 0.5;
                if (x - lastX < 1.0) continue;
                lastX = x;
                p.drawLine(QPointF(x, rr.center().y() - 4), QPointF(x, rr.center().y() + 4));
            }
        }

        // hover line
        if (hoverX >= pr.left() && hoverX <= pr.right()) {
            p.setPen(QPen(QColor(255, 255, 255, 60), 1));
            p.drawLine(QPointF(hoverX + 0.5, rulerH), QPointF(hoverX + 0.5, q->height()));
        }
        // playhead
        if (!std::isnan(position)) {
            double x = xOf(position);
            if (x >= pr.left() - 1 && x <= pr.right() + 1) {
                QColor c(255, 170, 40);
                p.setPen(QPen(c, 1.5));
                p.drawLine(QPointF(x, 0), QPointF(x, q->height()));
                QPolygonF tri; tri << QPointF(x - 5, 0) << QPointF(x + 5, 0) << QPointF(x, 7);
                p.setPen(Qt::NoPen); p.setBrush(c);
                p.drawPolygon(tri);
            }
        }
        p.restore();

        // hover time label
        if (hoverX >= pr.left() && hoverX <= pr.right()) {
            QString s = panel::fmtTime(tOf(hoverX), 1);
            QFontMetrics fm2(p.font());
            QRectF tb(hoverX + 4, 1, fm2.horizontalAdvance(s) + 8, rulerH - 3);
            if (tb.right() > q->width()) tb.moveRight(hoverX - 4);
            p.setPen(Qt::NoPen);
            p.setBrush(pal.color(QPalette::ToolTipBase));
            p.drawRoundedRect(tb, 3, 3);
            p.setPen(pal.color(QPalette::ToolTipText));
            p.drawText(tb, Qt::AlignCenter, s);
        }
        // follow-live pill
        if (isLive()) {
            QRectF b = followRect();
            p.setPen(follow ? Qt::NoPen : QPen(dim, 1));
            p.setBrush(follow ? QColor(229, 72, 77) : QColor(0, 0, 0, 90));
            p.drawRoundedRect(b, 7, 7);
            p.setPen(follow ? Qt::white : pal.color(QPalette::WindowText));
            p.setFont(panel::uiFont(-2));
            p.drawText(b, Qt::AlignCenter, follow ? QStringLiteral("● LIVE") : QStringLiteral("Follow live"));
        }
        // left label column right edge
        p.setPen(grid);
        p.drawLine(QPointF(pr.left(), rulerH), QPointF(pr.left(), q->height()));
    }

    QRectF followRect() const { return QRectF(q->width() - 82, 3, 74, 14); }
};

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    setMouseTracking(true);
    setMinimumHeight(110);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    d->timer = new QTimer(this);
    d->timer->setInterval(100);
    connect(d->timer, &QTimer::timeout, this, [this] {
        if (!d->dirty) return;
        d->dirty = false;
        d->applyFollow();
        update();
    });
    d->timer->start();
}
TimelineWidget::~TimelineWidget() = default;

QSize TimelineWidget::sizeHint() const { return QSize(700, 170); }
QSize TimelineWidget::minimumSizeHint() const { return QSize(300, 110); }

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

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    d->paint(p);
}

void TimelineWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    d->pressed = true; d->dragging = false; d->scrubbing = false;
    d->pressPos = e->pos();
    d->pressV0 = d->v0; d->pressV1 = d->v1;
    if (d->isLive() && d->followRect().contains(e->pos())) {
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
    setCursor(d->dragging ? Qt::ClosedHandCursor : Qt::ArrowCursor);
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
    double factor = std::pow(0.8, steps);   // wheel up => zoom in
    double w = d->v1 - d->v0;
    double nw = w * factor;
    double ax = e->position().x();
    double at = d->tOf(ax);
    if (d->isLive() && d->follow) {
        d->v1 = d->v1;  // keep right edge
        d->v0 = d->v1 - nw;
    } else {
        double frac = (at - d->v0) / w;
        d->v0 = at - frac * nw;
        d->v1 = d->v0 + nw;
    }
    if (d->isLive()) { nw = std::clamp(nw, 2.0, 86400.0); d->liveWin = nw; d->v1 = d->v0 + nw; if (!d->follow && !std::isnan(d->latest) && d->v1 > d->latest) { d->v1 = d->latest; d->v0 = d->v1 - nw; d->follow = true; } }
    else d->clampView();
    d->userZoomed = true;
    e->accept();
    update();
}

void TimelineWidget::leaveEvent(QEvent*) { d->hoverX = -1; update(); }

bool TimelineWidget::event(QEvent* ev) {
    if (ev->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(ev);
        auto h = d->hit(he->pos());
        if (h.ok) QToolTip::showText(he->globalPos(), h.text, this);
        else QToolTip::hideText();
        return true;
    }
    if (ev->type() == QEvent::MouseButtonDblClick) {
        // reset zoom
        if (!d->isLive()) { d->v0 = 0; d->v1 = std::max(0.5, d->duration); }
        else { d->liveWin = 120; d->follow = true; d->applyFollow(); }
        d->userZoomed = false;
        update();
        return true;
    }
    return QWidget::event(ev);
}
