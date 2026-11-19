#include "AudioMetersPanel.h"
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <deque>
#include "panel_common.h"

namespace {
constexpr float kFloorDb = -60.f;
inline float clampDb(float v) { return std::isnan(v) ? -120.f : std::max(-120.f, v); }
inline double dbFrac(double db, double lo = -60.0) { return std::clamp((db - lo) / (0.0 - lo), 0.0, 1.0); }

QColor zoneColor(double db) {
    if (db > -9) return panel::cRed();
    if (db >= -18) return panel::cAmber();
    return panel::cGreen();
}
} // namespace

struct AudioMetersPanel::Impl {
    AudioMetersPanel* q = nullptr;
    lp::MeterSnapshot snap;
    bool have = false;
    // animated display values
    std::vector<float> dPeak, dRms, dHold;
    std::vector<float> dSpec;
    float dCorr = 0;
    QElapsedTimer clock;
    qint64 lastTick = 0;
    QTimer* timer = nullptr;
    std::deque<std::vector<float>> gonioTrail;

    panel::Canvas *bars = nullptr, *corr = nullptr, *gonio = nullptr, *spec = nullptr;
    QLabel *lM = nullptr, *lS = nullptr, *lI = nullptr, *lLra = nullptr, *lTp = nullptr, *lFmt = nullptr;
    QPushButton* reset = nullptr;

    void paintBars(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::monoFont(-2));
        QFontMetrics fm(p.font());
        const int n = std::max(1, have ? snap.channels : 2);
        const int scaleW = fm.horizontalAdvance("-60") + 8;
        const int labelH = fm.height() + 3;
        QRect area(r.left() + scaleW, r.top() + 6, r.width() - scaleW - 2, r.height() - labelH - 8);
        if (area.height() < 20 || area.width() < 10) return;
        double colW = std::min(34.0, double(area.width()) / n);
        double gap = std::max(2.0, colW * 0.18);
        double totalW = colW * n;
        double x0 = area.left() + (area.width() - totalW) / 2.0;

        // scale ticks
        const int ticks[] = {0, -6, -12, -18, -24, -30, -40, -50, -60};
        for (int t : ticks) {
            double y = area.bottom() - dbFrac(t) * area.height();
            p.setPen(panel::gridColor(pal));
            p.drawLine(QPointF(area.left() - 3, y), QPointF(area.right(), y));
            p.setPen(panel::textDim(pal));
            QString s = QString::number(t);
            p.drawText(QPointF(area.left() - 5 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
        }
        for (int c = 0; c < n; ++c) {
            QRectF bar(x0 + c * colW + gap / 2, area.top(), colW - gap, area.height());
            p.fillRect(bar, QColor(0, 0, 0, 90));
            float pk = have && c < (int)dPeak.size() ? dPeak[c] : -120.f;
            float rms = have && c < (int)dRms.size() ? dRms[c] : -120.f;
            float hold = have && c < (int)dHold.size() ? dHold[c] : -120.f;
            // segmented PPM-style fill
            const double segH = 3.0, segGap = 1.0;
            int nseg = int(area.height() / (segH + segGap));
            for (int s = 0; s < nseg; ++s) {
                double db = -60.0 + (s + 0.5) / nseg * 60.0;
                double y = area.bottom() - (s + 1) * (segH + segGap) + segGap;
                bool lit = db <= pk;
                QColor col = zoneColor(db);
                if (!lit) col.setAlpha(34);
                p.fillRect(QRectF(bar.left() + 1, y, bar.width() - 2, segH), col);
            }
            // RMS marker (white triangle strip on the sides)
            if (rms > kFloorDb) {
                double y = area.bottom() - dbFrac(rms) * area.height();
                p.setPen(QPen(QColor(255, 255, 255, 230), 1.5));
                p.drawLine(QPointF(bar.left() - 1, y), QPointF(bar.left() + bar.width() * 0.3, y));
                p.drawLine(QPointF(bar.right() - bar.width() * 0.3, y), QPointF(bar.right() + 1, y));
            }
            // peak hold
            if (hold > kFloorDb) {
                double y = area.bottom() - dbFrac(hold) * area.height();
                p.setPen(QPen(zoneColor(hold).lighter(130), 2));
                p.drawLine(QPointF(bar.left() + 1, y), QPointF(bar.right() - 1, y));
            }
            // label
            QString name = (have && c < (int)snap.channelNames.size()) ? QString::fromStdString(snap.channelNames[c]) : QString::number(c + 1);
            p.setPen(pal.color(QPalette::WindowText));
            p.drawText(QRectF(bar.left() - 4, area.bottom() + 3, bar.width() + 8, labelH), Qt::AlignHCenter | Qt::AlignTop, name);
        }
    }

    void paintCorr(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::monoFont(-2));
        QFontMetrics fm(p.font());
        QRect bar(r.left() + 2, r.top() + 2, r.width() - 4, r.height() - fm.height() - 4);
        p.fillRect(bar, QColor(0, 0, 0, 90));
        // gradient zones: red (-1..0) -> green (0..1)
        QRect neg(bar.left(), bar.top(), bar.width() / 2, bar.height());
        QRect pos(bar.center().x(), bar.top(), bar.width() - bar.width() / 2, bar.height());
        p.fillRect(neg, QColor(229, 72, 77, 40));
        p.fillRect(pos, QColor(63, 193, 108, 40));
        double x = bar.left() + (std::clamp<double>(dCorr, -1, 1) + 1) / 2 * bar.width();
        double cx = bar.center().x();
        QColor c = dCorr < 0 ? panel::cRed() : dCorr < 0.3 ? panel::cAmber() : panel::cGreen();
        p.fillRect(QRectF(std::min(x, cx), bar.top() + 2, std::abs(x - cx), bar.height() - 4), c);
        p.setPen(pal.color(QPalette::WindowText));
        p.drawLine(QPointF(cx, bar.top()), QPointF(cx, bar.bottom()));
        p.setPen(QPen(QColor(255, 255, 255), 2));
        p.drawLine(QPointF(x, bar.top()), QPointF(x, bar.bottom()));
        p.setPen(panel::textDim(pal));
        p.drawText(QRect(r.left(), bar.bottom() + 1, r.width(), fm.height()), Qt::AlignLeft, "-1");
        p.drawText(QRect(r.left(), bar.bottom() + 1, r.width(), fm.height()), Qt::AlignHCenter, "0");
        p.drawText(QRect(r.left(), bar.bottom() + 1, r.width(), fm.height()), Qt::AlignRight, "+1");
    }

    void paintGonio(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        int side = std::min(r.width(), r.height()) - 2;
        if (side < 20) return;
        QPointF c(r.center().x(), r.center().y());
        double rad = side / 2.0;
        QRectF sq(c.x() - rad, c.y() - rad, side, side);
        p.fillRect(sq, panel::plotBg());
        p.setPen(QColor(255, 255, 255, 36));
        p.drawLine(QPointF(sq.left(), c.y()), QPointF(sq.right(), c.y()));
        p.drawLine(QPointF(c.x(), sq.top()), QPointF(c.x(), sq.bottom()));
        p.setPen(QColor(255, 255, 255, 22));
        p.drawLine(sq.topLeft(), sq.bottomRight());
        p.drawLine(sq.topRight(), sq.bottomLeft());
        p.drawEllipse(c, rad * 0.5, rad * 0.5);
        p.drawEllipse(c, rad * 0.98, rad * 0.98);
        p.setFont(panel::monoFont(-3));
        p.setPen(panel::cGray());
        p.drawText(QRectF(sq.left() + 2, sq.top() + 1, 20, 12), "L");
        p.drawText(QRectF(sq.right() - 12, sq.top() + 1, 12, 12), "R");
        p.drawText(QRectF(c.x() - 6, sq.top() + 1, 40, 12), "M");
        // points: rotate 45deg: x=(R-L)/sqrt2.. use L->up-left, R->up-right
        p.setRenderHint(QPainter::Antialiasing, true);
        int age = 0;
        for (auto it = gonioTrail.rbegin(); it != gonioTrail.rend(); ++it, ++age) {
            const auto& pts = *it;
            int alpha = age == 0 ? 170 : age == 1 ? 80 : 35;
            p.setPen(QPen(QColor(80, 255, 140, alpha), 1.4, Qt::SolidLine, Qt::RoundCap));
            QVector<QPointF> v;
            v.reserve(int(pts.size() / 2));
            for (size_t i = 0; i + 1 < pts.size(); i += 2) {
                double l = pts[i], rr = pts[i + 1];
                double xs = (rr - l) * 0.70710678, ys = (rr + l) * 0.70710678;
                v.push_back(QPointF(c.x() + std::clamp(xs, -1.0, 1.0) * rad * 0.98, c.y() - std::clamp(ys, -1.0, 1.0) * rad * 0.98));
            }
            p.drawPoints(v.constData(), int(v.size()));
        }
        p.setPen(QColor(255, 255, 255, 60));
        p.setBrush(Qt::NoBrush);
        p.drawRect(sq);
        (void)pal;
    }

    void paintSpectrum(QPainter& p, const QRect& r) {
        const QPalette& pal = q->palette();
        p.setFont(panel::monoFont(-3));
        QFontMetrics fm(p.font());
        QRect plot(r.left() + 24, r.top() + 4, r.width() - 28, r.height() - fm.height() - 6);
        if (plot.width() < 20 || plot.height() < 10) return;
        p.fillRect(plot, panel::plotBg());
        const double lo = -90.0;
        for (int db : {0, -20, -40, -60, -80}) {
            double y = plot.bottom() - dbFrac(db, lo) * plot.height();
            p.setPen(QColor(255, 255, 255, 26));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(panel::textDim(pal));
            QString s = QString::number(db);
            p.drawText(QPointF(plot.left() - 3 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
        }
        int n = std::max<int>(64, (int)dSpec.size());
        double bw = double(plot.width()) / n;
        QLinearGradient g(0, plot.bottom(), 0, plot.top());
        g.setColorAt(0, QColor(40, 150, 90));
        g.setColorAt(0.6, panel::cGreen());
        g.setColorAt(0.85, panel::cAmber());
        g.setColorAt(1, panel::cRed());
        for (int i = 0; i < (int)dSpec.size(); ++i) {
            double h = dbFrac(dSpec[i], lo) * plot.height();
            if (h < 1) continue;
            p.fillRect(QRectF(plot.left() + i * bw + 0.5, plot.bottom() - h, std::max(1.0, bw - 1.0), h), g);
        }
        // freq labels
        p.setPen(panel::textDim(pal));
        struct F { double hz; const char* s; };
        for (F f : {F{50, "50"}, F{100, "100"}, F{1000, "1k"}, F{10000, "10k"}}) {
            double idx = n * std::log10(f.hz / 20.0) / 3.0;
            double x = plot.left() + idx * bw;
            p.drawLine(QPointF(x, plot.bottom()), QPointF(x, plot.bottom() + 2));
            p.drawText(QPointF(x - fm.horizontalAdvance(f.s) / 2.0, plot.bottom() + fm.ascent() + 2), f.s);
        }
    }

    void updateReadouts() {
        auto lufs = [](float v) { return v <= -99 ? QStringLiteral("-inf") : QString::number(v, 'f', 1); };
        lM->setText(lufs(snap.momentaryLufs));
        lS->setText(lufs(snap.shortTermLufs));
        lI->setText(lufs(snap.integratedLufs));
        lLra->setText(QString::number(snap.lra, 'f', 1));
        float tp = -120;
        for (float v : snap.truePeakDb) tp = std::max(tp, clampDb(v));
        lTp->setText(tp <= -99 ? QStringLiteral("-inf") : QString::number(tp, 'f', 1));
        QString col = tp > -1.f ? "#e5484d" : QString();
        lTp->setStyleSheet(col.isEmpty() ? QString() : QString("color:%1;font-weight:bold;").arg(col));
        lFmt->setText(snap.channels > 0 ? QString("%1 ch  %2 kHz").arg(snap.channels).arg(snap.sampleRate / 1000.0, 0, 'f', 1) : QString());
    }

    void tick() {
        if (!q->isVisible()) { lastTick = clock.elapsed(); return; }
        qint64 now = clock.elapsed();
        double dt = std::clamp((now - lastTick) / 1000.0, 0.0, 0.25);
        lastTick = now;
        auto relax = [&](std::vector<float>& disp, const std::vector<float>& tgt, double rate) {
            disp.resize(tgt.size(), -120.f);
            for (size_t i = 0; i < tgt.size(); ++i) {
                float t = clampDb(tgt[i]);
                if (t >= disp[i]) disp[i] = t;
                else disp[i] = std::max(t, disp[i] - float(rate * dt));
            }
        };
        if (have) {
            relax(dPeak, snap.peakDb, 26.0);
            relax(dRms, snap.rmsDb, 12.0);
            relax(dHold, snap.peakHoldDb, 8.0);
            relax(dSpec, snap.spectrumDb, 45.0);
            dCorr += (snap.phaseCorrelation - dCorr) * float(std::min(1.0, dt * 8));
        } else {
            for (auto* v : {&dPeak, &dRms, &dHold, &dSpec}) for (auto& x : *v) x = std::max(-120.f, x - float(60 * dt));
            dCorr *= 0.9f;
        }
        bars->update(); corr->update(); gonio->update(); spec->update();
    }
};

AudioMetersPanel::AudioMetersPanel(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    d->clock.start();
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(8);

    d->bars = new panel::Canvas;
    d->bars->setMinimumSize(110, 90);
    d->bars->onPaint = [this](QPainter& p, const QRect& r) { d->paintBars(p, r); };
    root->addWidget(d->bars, 3);

    // readouts column
    auto* col = new QWidget;
    auto* cv = new QVBoxLayout(col);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(2);
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(1);
    auto mkName = [](const QString& s) { auto* l = new QLabel(s); l->setFont(panel::uiFont(-1)); l->setEnabled(false); return l; };
    auto mkVal = [](const QString& unit) {
        auto* l = new QLabel("-inf");
        QFont f = panel::monoFont(1); f.setBold(true);
        l->setFont(f);
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        l->setMinimumWidth(l->fontMetrics().horizontalAdvance("-120.0") + 2);
        l->setToolTip(unit);
        return l;
    };
    d->lM = mkVal("LUFS"); d->lS = mkVal("LUFS"); d->lI = mkVal("LUFS"); d->lLra = mkVal("LU"); d->lTp = mkVal("dBTP");
    d->lLra->setText("0.0");
    struct Row { const char* name; QLabel* val; const char* unit; };
    int row = 0;
    for (Row rw : {Row{"Momentary", d->lM, "LUFS"}, Row{"Short-term", d->lS, "LUFS"}, Row{"Integrated", d->lI, "LUFS"}, Row{"LRA", d->lLra, "LU"}, Row{"True peak", d->lTp, "dBTP"}}) {
        grid->addWidget(mkName(rw.name), row, 0);
        grid->addWidget(rw.val, row, 1);
        grid->addWidget(mkName(rw.unit), row, 2);
        ++row;
    }
    cv->addLayout(grid);
    d->lFmt = new QLabel;
    d->lFmt->setFont(panel::uiFont(-2));
    d->lFmt->setEnabled(false);
    cv->addWidget(d->lFmt);
    cv->addStretch(1);
    auto* cl = new QLabel(tr("Phase correlation"));
    cl->setFont(panel::uiFont(-2));
    cl->setEnabled(false);
    cv->addWidget(cl);
    d->corr = new panel::Canvas;
    d->corr->setFixedHeight(26);
    d->corr->setMinimumWidth(150);
    d->corr->onPaint = [this](QPainter& p, const QRect& r) { d->paintCorr(p, r); };
    cv->addWidget(d->corr);
    d->reset = new QPushButton(tr("Reset loudness"));
    d->reset->setFont(panel::uiFont(-1));
    connect(d->reset, &QPushButton::clicked, this, &AudioMetersPanel::resetLoudnessRequested);
    cv->addWidget(d->reset);
    root->addWidget(col, 0);

    d->gonio = new panel::Canvas;
    d->gonio->setMinimumSize(90, 90);
    d->gonio->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    d->gonio->onPaint = [this](QPainter& p, const QRect& r) { d->paintGonio(p, r); };
    root->addWidget(d->gonio, 2);

    d->spec = new panel::Canvas;
    d->spec->setMinimumSize(140, 90);
    d->spec->onPaint = [this](QPainter& p, const QRect& r) { d->paintSpectrum(p, r); };
    root->addWidget(d->spec, 4);

    d->timer = new QTimer(this);
    d->timer->setInterval(33);
    connect(d->timer, &QTimer::timeout, this, [this] { d->tick(); });
    d->timer->start();
}

AudioMetersPanel::~AudioMetersPanel() = default;

void AudioMetersPanel::setSnapshot(const lp::MeterSnapshot& s) {
    d->snap = s;
    d->have = s.channels > 0;
    if (!s.goniometer.empty()) {
        d->gonioTrail.push_back(s.goniometer);
        while (d->gonioTrail.size() > 3) d->gonioTrail.pop_front();
    }
    d->updateReadouts();
}

void AudioMetersPanel::clear() {
    d->snap = lp::MeterSnapshot{};
    d->have = false;
    d->gonioTrail.clear();
    d->dPeak.clear(); d->dRms.clear(); d->dHold.clear(); d->dSpec.clear();
    d->dCorr = 0;
    d->updateReadouts();
    d->lFmt->clear();
    d->bars->update(); d->corr->update(); d->gonio->update(); d->spec->update();
}
