#include "AudioMetersPanel.h"
#include <QActionGroup>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QPainterPath>
#include <QMouseEvent>
#include <QSettings>
#include "SettingsDialog.h"
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <deque>
#include "panel_common.h"
#include "theme/Icons.h"
#include "theme/MeterScale.h"
#include "widgets/Chip.h"
#include "widgets/IconButton.h"

namespace {
constexpr float kFloorDb = float(meter::kPeakFloorDb);
inline float clampDb(float v) { return std::isnan(v) ? -120.f : std::max(-120.f, v); }
inline double dbFrac(double db, double lo = meter::kPeakFloorDb) { return std::clamp((db - lo) / (0.0 - lo), 0.0, 1.0); }
inline QColor withAlpha(QColor c, double a) { c.setAlphaF(a); return c; }
inline bool validLoud(float v) { return !std::isnan(v) && v > -99.f; }
QString fmtNum(double v, int dec = 1) { return QString::number(v, 'f', dec); }
QString fmtSigned(double v, int dec = 1) { return (v >= 0 ? "+" : "") + QString::number(v, 'f', dec); }

constexpr int kTitleH = 18;
}

struct AudioMetersPanel::Impl {
    AudioMetersPanel* q = nullptr;
    lp::MeterSnapshot snap;
    bool have = false;
    // animated display values
    std::vector<float> dPeak, dRms, dHold;
    std::vector<float> dSpec;
    float dCorr = 0, dM = -120, dS = -120;
    QElapsedTimer clock;
    qint64 lastTick = 0;
    QTimer* timer = nullptr;
    std::deque<std::vector<float>> gonioTrail;

    // settings
    QString targetId = "ebu";
    double customLufs = -23.0;
    double targetLufs = -23.0;
    QString targetName = "EBU R128", unit = "LUFS";
    int scalePlus = 9;
    bool peakTrue = false;
    // true-peak latch
    bool tpLatched = false;
    float tpAcked = -120.f, tpMax = -120.f;

    panel::Canvas *levels = nullptr, *readouts = nullptr, *stereo = nullptr, *spec = nullptr;
    QLabel* lFmt = nullptr;
    Chip* targetChip = nullptr;
    IconButton *resetBtn = nullptr, *optBtn = nullptr;
    QMenu* menu = nullptr;
    QGridLayout* grid = nullptr;
    int layoutMode = -1;
    QRect tpCell;

    // ---------------------------------------------------------------- settings
    void applyTarget() {
        for (const auto& t : meter::kTargets)
            if (targetId == t.id) {
                targetLufs = t.lufs; targetName = t.name; unit = t.unit;
                refreshChip();
                return;
            }
        targetId = "custom";
        targetLufs = customLufs;
        targetName = q->tr("Custom");
        unit = "LUFS";
        refreshChip();
    }
    void refreshChip() {
        if (!targetChip) return;
        targetChip->setText(QString("%1 · %2 %3").arg(targetName, fmtNum(targetLufs), unit));
        targetChip->setToolTip(q->tr("Loudness target: %1 %2 (%3). Click to change.").arg(fmtNum(targetLufs), unit, targetName));
        targetChip->setAccessibleName(q->tr("Loudness target %1 %2").arg(fmtNum(targetLufs), unit));
    }
    void saveSettings() {
        QSettings s;
        s.setValue("audio/target", targetId);
        s.setValue("audio/targetCustom", customLufs);
        s.setValue("audio/scale", scalePlus);
        s.setValue("audio/peakType", peakTrue ? 1 : 0);
    }
    void loadSettings() {
        QSettings s;
        targetId = s.value("audio/target", "ebu").toString();
        customLufs = std::clamp(s.value("audio/targetCustom", -23.0).toDouble(), -70.0, 0.0);
        scalePlus = s.value("audio/scale", 9).toInt() >= 18 ? 18 : 9;
        peakTrue = s.value("audio/peakType", 0).toInt() == 1;
    }
    void changedSettings() {
        saveSettings();
        emit SettingsDialog::notifier().audioChanged();   // other views (health strip) cache the target
        applyTarget();
        updateReadouts();
        levels->update(); readouts->update();
    }
    void rebuildMenu() {
        menu->clear();
        auto radio = [&](const QString& title, const QStringList& names, int cur, std::function<void(int)> set) {
            menu->addSection(title);
            auto* g = new QActionGroup(menu);
            for (int i = 0; i < names.size(); ++i) {
                QAction* a = menu->addAction(names[i]);
                a->setCheckable(true);
                a->setChecked(i == cur);
                g->addAction(a);
                QObject::connect(a, &QAction::triggered, a, [set, i] { set(i); });
            }
        };
        QStringList tn;
        int cur = meter::kTargetCount;  // custom
        for (int i = 0; i < meter::kTargetCount; ++i) {
            tn << QString("%1  (%2 %3)").arg(meter::kTargets[i].name).arg(meter::kTargets[i].lufs, 0, 'f', 0).arg(meter::kTargets[i].unit);
            if (targetId == meter::kTargets[i].id) cur = i;
        }
        tn << q->tr("Custom... (%1 LUFS)").arg(fmtNum(customLufs));
        radio(q->tr("Loudness target"), tn, cur, [this](int i) {
            if (i < meter::kTargetCount) {
                targetId = meter::kTargets[i].id;
            } else {
                bool ok = false;
                double v = QInputDialog::getDouble(q, q->tr("Custom loudness target"), q->tr("Target (LUFS):"), customLufs, -70.0, 0.0, 1, &ok);
                if (!ok) return;
                customLufs = v;
                targetId = "custom";
            }
            changedSettings();
        });
        radio(q->tr("Loudness scale"), {q->tr("EBU +9  (-18 to +9 LU)"), q->tr("EBU +18  (-36 to +18 LU)")}, scalePlus >= 18 ? 1 : 0,
              [this](int i) { scalePlus = i == 1 ? 18 : 9; changedSettings(); });
        radio(q->tr("Peak hold marker"), {q->tr("Sample peak (dBFS)"), q->tr("True peak, since reset (dBTP)")}, peakTrue ? 1 : 0,
              [this](int i) { peakTrue = i == 1; changedSettings(); });
    }

    // ---------------------------------------------------------------- painting helpers
    static QRect drawCard(QPainter& p, const QRect& r, const QString& title) {
        const auto& tk = Theme::tok();
        p.save();
        p.setFont(Theme::font(Theme::FontRole::Caption));
        QFontMetrics fm(p.font());
        p.setPen(tk.fgMuted);
        p.drawText(QRect(r.left() + 2, r.top(), r.width() - 4, kTitleH), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(title, Qt::ElideRight, r.width() - 4));
        p.restore();
        QRect well(r.left(), r.top() + kTitleH, r.width(), r.height() - kTitleH);
        QPainterPath pp;
        pp.addRoundedRect(QRectF(well), Theme::rMd, Theme::rMd);
        p.fillPath(pp, Theme::plotTokens().plotBg);
        return well;
    }
    void paintEmptyOverlay(QPainter& p, const QRect& r, const QString& text) {
        const auto& t = Theme::plotTokens();
        p.save();
        p.setRenderHint(QPainter::Antialiasing, false);
        QPixmap pm = Icons::pixmap("volume-x", 28, t.plotFgDim, q->devicePixelRatioF());
        p.setFont(Theme::font(Theme::FontRole::Caption));
        QFontMetrics fm(p.font());
        int total = 28 + 4 + fm.height();
        int y0 = r.top() + (r.height() - total) / 2;
        p.drawPixmap(r.left() + (r.width() - 28) / 2, y0, pm);
        p.setPen(t.plotFgDim);
        p.drawText(QRect(r.left(), y0 + 32, r.width(), fm.height()), Qt::AlignHCenter | Qt::AlignTop, text);
        p.restore();
    }

    // ---------------------------------------------------------------- peak bars + loudness bar
    void paintLevels(QPainter& p, const QRect& r) {
        const int gap = Theme::s2;
        const int loudW = std::clamp(r.width() / 4, 60, 96);
        QRect peakR(r.left(), r.top(), r.width() - loudW - gap, r.height());
        QRect loudR(peakR.right() + 1 + gap, r.top(), loudW, r.height());
        QRect wp = drawCard(p, peakR, peakTrue ? q->tr("True peak · dBTP") : q->tr("Peak · dBFS"));
        QRect wl = drawCard(p, loudR, q->tr("LU"));
        p.setRenderHint(QPainter::Antialiasing, false);
        paintPeakBars(p, wp);
        paintLoudBar(p, wl);
        if (!have) paintEmptyOverlay(p, wp, q->tr("No audio"));
    }

    void paintPeakBars(QPainter& p, const QRect& well) {
        const auto& t = Theme::plotTokens();
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -2));
        QFontMetrics fm(p.font());
        const int n = std::max(1, have ? snap.channels : 2);
        const int scaleW = fm.horizontalAdvance("-60") + 8;
        const int numH = fm.height() + 4, labH = fm.height() + 6;
        QRect area(well.left() + scaleW, well.top() + numH + 2, well.width() - scaleW - 6, well.height() - numH - labH - 8);
        if (area.height() < 20 || area.width() < 10) return;
        double colW = std::min(36.0, double(area.width()) / n);
        double gap = std::max(2.0, colW * 0.18);
        double totalW = colW * n;
        double x0 = area.left() + (area.width() - totalW) / 2.0;

        // Grid lines always; labels by priority (ends and alignment level first) so they never crowd when short.
        const int ticks[] = {0, -60, -18, -12, -30, -6, -24, -40, -50};
        QVector<double> labelled;
        for (int tk : ticks) {
            double y = std::round(area.bottom() - dbFrac(tk) * area.height()) + 0.5;
            p.setPen(withAlpha(t.plotGrid, 0.8));
            p.drawLine(QPointF(area.left() - 3, y), QPointF(area.right(), y));
            bool room = true;
            for (double ly : labelled) room = room && std::fabs(ly - y) >= fm.height() + 2;
            if (!room) continue;
            labelled.push_back(y);
            p.setPen(t.plotFgDim);
            QString s = QString::number(tk);
            p.drawText(QPointF(area.left() - 6 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
        }
        static const char* dflt6[] = {"L", "R", "C", "LFE", "Ls", "Rs"};
        for (int c = 0; c < n; ++c) {
            QRectF bar(x0 + c * colW + gap / 2, area.top(), colW - gap, area.height());
            p.fillRect(bar, withAlpha(t.bg0, 0.35));
            float pk = have && c < (int)dPeak.size() ? dPeak[c] : -120.f;
            float rms = have && c < (int)dRms.size() ? dRms[c] : -120.f;
            float hold = have && c < (int)dHold.size() ? dHold[c] : -120.f;
            if (peakTrue && have && c < (int)snap.truePeakDb.size()) hold = clampDb(snap.truePeakDb[c]);
            const double segH = 3.0, segGap = 1.0;
            int nseg = int(area.height() / (segH + segGap));
            for (int s = 0; s < nseg; ++s) {
                double db = meter::kPeakFloorDb + (s + 0.5) / nseg * -meter::kPeakFloorDb;
                double y = area.bottom() - (s + 1) * (segH + segGap) + segGap;
                bool lit = db <= pk;
                QColor col = meter::peakColor(db, t);
                if (!lit) col.setAlphaF(0.14);
                p.fillRect(QRectF(bar.left() + 1, y, bar.width() - 2, segH), col);
            }
            if (rms > kFloorDb) {
                double y = std::round(area.bottom() - dbFrac(rms) * area.height());
                p.setPen(QPen(withAlpha(t.plotFg, 0.9), 1.5));
                p.drawLine(QPointF(bar.left() - 1, y), QPointF(bar.left() + bar.width() * 0.3, y));
                p.drawLine(QPointF(bar.right() - bar.width() * 0.3, y), QPointF(bar.right() + 1, y));
            }
            if (hold > kFloorDb) {
                double y = std::round(area.bottom() - dbFrac(hold) * area.height());
                p.setPen(QPen(meter::peakColor(hold, t).lighter(125), 2));
                p.drawLine(QPointF(bar.left() + 1, y), QPointF(bar.right() - 1, y));
            }
            // numeric hold above the bar
            QString num = hold > kFloorDb ? fmtNum(hold) : QStringLiteral("—");
            p.setPen(hold > kFloorDb ? meter::peakColor(hold, t) : t.plotFgDim);
            p.drawText(QRectF(bar.left() - 6, well.top() + 2, bar.width() + 12, numH), Qt::AlignHCenter | Qt::AlignVCenter, num);
            // channel label
            QString name;
            if (have && c < (int)snap.channelNames.size() && !snap.channelNames[c].empty()) name = QString::fromStdString(snap.channelNames[c]);
            else if (have && snap.channels == 6) name = dflt6[c];
            else if (n == 2 || (!have)) name = c == 0 ? "L" : "R";
            else name = QString::number(c + 1);
            p.setPen(t.plotFg);
            p.drawText(QRectF(bar.left() - 6, area.bottom() + 3, bar.width() + 12, labH), Qt::AlignHCenter | Qt::AlignTop, name);
        }
    }

    void paintLoudBar(QPainter& p, const QRect& well) {
        const auto& t = Theme::plotTokens();
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -2));
        QFontMetrics fm(p.font());
        const meter::ScaleRange sr = meter::scaleRange(scalePlus);
        const int labW = fm.horizontalAdvance("+18") + 8;
        const int footH = fm.height() + 6;
        QRect area(well.left() + labW, well.top() + 8, well.width() - labW - 8, well.height() - 8 - footH - 4);
        if (area.height() < 20 || area.width() < 8) return;
        auto yAt = [&](double lu) { return area.bottom() - (std::clamp(lu, sr.lo, sr.hi) - sr.lo) / (sr.hi - sr.lo) * area.height(); };
        const int railW = 4;
        QRect barR(area.left(), area.top(), area.width() - railW - 3, area.height());
        // zone rail (target zones: ok +-1, warn +-1..3, over > +3)
        struct Band { double a, b; meter::Zone z; };
        for (Band b : {Band{sr.lo, -meter::kLoudWarnLu, meter::Zone::Warn}, Band{-meter::kLoudWarnLu, -meter::kLoudOkLu, meter::Zone::Warn},
                       Band{-meter::kLoudOkLu, meter::kLoudOkLu, meter::Zone::Ok}, Band{meter::kLoudOkLu, meter::kLoudWarnLu, meter::Zone::Warn},
                       Band{meter::kLoudWarnLu, sr.hi, meter::Zone::Over}}) {
            double y1 = yAt(b.b), y0 = yAt(b.a);
            QColor c = meter::zoneColor(b.z, t);
            if (b.a < -meter::kLoudWarnLu + 0.01 && b.b <= -meter::kLoudWarnLu + 0.01) c.setAlphaF(0.35);
            p.fillRect(QRectF(area.right() - railW + 1, y1, railW, y0 - y1), c);
        }
        // ticks + labels (labels skipped where they would collide at small heights; 0 LU is always labelled)
        double lastLabelY = 1e9;
        const double zeroY = std::round(yAt(0)) + 0.5;
        for (double v = std::ceil(sr.lo / sr.tick) * sr.tick; v <= sr.hi + 0.001; v += sr.tick) {
            double y = std::round(yAt(v)) + 0.5;
            bool major = std::fabs(std::fmod(v - sr.lo, sr.label)) < 0.001 || std::fabs(std::fmod(v - sr.lo, sr.label) - sr.label) < 0.001;
            p.setPen(withAlpha(t.plotGrid, major ? 1.0 : 0.6));
            p.drawLine(QPointF(barR.left() - (major ? 4 : 2), y), QPointF(barR.left() - 1, y));
            if (major) {
                p.setPen(withAlpha(t.plotGrid, 0.8));
                p.drawLine(QPointF(barR.left(), y), QPointF(barR.right(), y));
                const bool zero = std::fabs(v) < 0.001;
                const double minGap = fm.height() + 2;
                if (!zero && (std::fabs(y - lastLabelY) < minGap || std::fabs(y - zeroY) < minGap)) continue;
                lastLabelY = y;
                p.setPen(zero ? t.plotFg : t.plotFgDim);
                QString s = v == 0 ? QStringLiteral("0") : fmtSigned(v, 0);
                p.drawText(QPointF(barR.left() - 6 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
            }
        }
        // momentary bar (segmented, zone coloured)
        p.fillRect(barR, withAlpha(t.bg0, 0.35));
        const double lvM = validLoud(snap.momentaryLufs) && have ? dM - targetLufs : sr.lo - 1;
        const double segH = 3.0, segGap = 1.0;
        int nseg = int(barR.height() / (segH + segGap));
        for (int s = 0; s < nseg; ++s) {
            double lu = sr.lo + (s + 0.5) / nseg * (sr.hi - sr.lo);
            double y = barR.bottom() - (s + 1) * (segH + segGap) + segGap;
            QColor col = meter::zoneColor(meter::loudnessZone(lu), t);
            if (lu > lvM) col.setAlphaF(0.14);
            p.fillRect(QRectF(barR.left() + 1, y, barR.width() - 2, segH), col);
        }
        // short-term marker
        if (have && validLoud(snap.shortTermLufs)) {
            double y = std::round(yAt(dS - targetLufs));
            p.setPen(QPen(t.plotFg, 2));
            p.drawLine(QPointF(barR.left() - 1, y), QPointF(barR.right() + 1, y));
            QPolygonF tri;
            tri << QPointF(barR.left() - 1, y - 3) << QPointF(barR.left() - 1, y + 3) << QPointF(barR.left() + 4, y);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(t.plotFg);
            p.drawPolygon(tri);
            p.setRenderHint(QPainter::Antialiasing, false);
        }
        // target line
        {
            double y = std::round(yAt(0)) + 0.5;
            p.setPen(QPen(t.plotFg, 1));
            p.drawLine(QPointF(barR.left() - 5, y), QPointF(area.right() + 1, y));
        }
        p.setPen(t.plotFgDim);
        // Bar = momentary, line = short-term (spelled out in the panel tooltip); short enough to never elide.
        QString foot = QStringLiteral("M / S");
        if (fm.horizontalAdvance(foot) > well.width() - 4) foot = QStringLiteral("M/S");
        p.drawText(QRect(well.left(), well.bottom() - footH, well.width(), footH), Qt::AlignCenter, foot);
    }

    // ---------------------------------------------------------------- readouts
    struct Cell { QRect r; };
    static void layoutCells(const QRect& r, QRect out[5]) {
        // Choose the column count (1,2,3,5) giving readable cells; prefer fewer columns.
        int bestCols = 3;
        double bestScore = -1;
        for (int cols : {1, 2, 3, 5}) {
            int rows = (5 + cols - 1) / cols;
            double cw = double(r.width()) / cols, ch = double(r.height()) / rows;
            double score = std::min(cw / 96.0, ch / 44.0);
            if (score >= 1.0) { bestCols = cols; bestScore = 1e9; break; }
            if (score > bestScore) { bestScore = score; bestCols = cols; }
        }
        int rows = (5 + bestCols - 1) / bestCols;
        double cw = double(r.width()) / bestCols, ch = double(r.height()) / rows;
        for (int i = 0; i < 5; ++i) {
            int cx = i % bestCols, cy = i / bestCols;
            out[i] = QRect(r.left() + int(cx * cw), r.top() + int(cy * ch), int(cw), int(ch));
        }
    }

    void drawCell(QPainter& p, const QRect& cell, const QString& label, const QString& value, const QString& unitTxt,
                  const QString& delta, const QColor& valueColor, bool dim) {
        const auto& t = Theme::plotTokens();
        QRect r = cell.adjusted(Theme::s2, 4, -Theme::s2, -4);
        QFont cap = Theme::font(Theme::FontRole::Caption);
        QFont big = Theme::font(r.height() < 38 ? Theme::FontRole::Title : Theme::FontRole::Display);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        big.setFeature("tnum", 1);              // tabular figures so readouts don't jitter
#else
        big.setFamily(Theme::monoFamily());     // no OpenType feature API before Qt 6.7
#endif
        p.setFont(cap);
        QFontMetrics cm(cap);
        p.setPen(t.plotFgDim);
        p.drawText(QRect(r.left(), r.top(), r.width(), cm.height()), Qt::AlignLeft | Qt::AlignVCenter, label);
        p.drawText(QRect(r.left(), r.top(), r.width(), cm.height()), Qt::AlignRight | Qt::AlignVCenter, unitTxt);
        p.setFont(big);
        QFontMetrics bm(big);
        QRect vr(r.left(), r.top() + cm.height(), r.width(), r.bottom() - r.top() - cm.height() + 1);
        p.setPen(dim ? t.plotFgDim : valueColor);
        p.drawText(vr, Qt::AlignLeft | Qt::AlignVCenter, value);
        if (!delta.isEmpty()) {
            p.setFont(cap);
            int vw = bm.horizontalAdvance(value);
            int dw = cm.horizontalAdvance(delta);
            if (vw + dw + 8 <= r.width()) {
                p.setPen(dim ? t.plotFgDim : valueColor);
                p.drawText(vr, Qt::AlignRight | Qt::AlignVCenter, delta);
            } else {
                // not enough room: keep just the zone glyph (first word)
                QString g = delta.section(' ', 0, 0);
                if (vw + cm.horizontalAdvance(g) + 8 <= r.width()) {
                    p.setPen(valueColor);
                    p.drawText(vr, Qt::AlignRight | Qt::AlignVCenter, g);
                }
            }
        }
    }

    void paintReadouts(QPainter& p, const QRect& r) {
        const auto& t = Theme::plotTokens();
        QRect well = drawCard(p, r, q->tr("Loudness"));
        p.setRenderHint(QPainter::Antialiasing, false);
        QRect cells[5];
        layoutCells(well.adjusted(0, 2, 0, -2), cells);
        // separators
        p.setPen(withAlpha(t.plotGrid, 0.8));
        for (int i = 1; i < 5; ++i) {
            if (cells[i].top() == cells[i - 1].top())
                p.drawLine(cells[i].left(), cells[i].top() + 8, cells[i].left(), cells[i].bottom() - 8);
            else
                p.drawLine(cells[i].left() + 8, cells[i].top(), cells[i].right() - 8, cells[i].top());
        }
        struct L { const char* name; float v; };
        const L loud[3] = {{"Momentary (M)", snap.momentaryLufs}, {"Short-term (S)", snap.shortTermLufs}, {"Integrated (I)", snap.integratedLufs}};
        for (int i = 0; i < 3; ++i) {
            const bool ok = have && validLoud(loud[i].v);
            double rel = ok ? loud[i].v - targetLufs : 0;
            meter::Zone z = meter::loudnessZone(rel);
            QString delta = ok ? meter::zoneGlyph(z) + " " + fmtSigned(rel) + " LU" : QString();
            drawCell(p, cells[i], q->tr(loud[i].name), ok ? fmtNum(loud[i].v) : QStringLiteral("—"), unit, delta,
                     ok ? meter::zoneColor(z, t) : t.plotFgDim, !ok);
        }
        {   // LRA
            const bool ok = have && snap.lra > 0.f;
            drawCell(p, cells[3], q->tr("Loudness range (LRA)"), ok ? fmtNum(snap.lra) : QStringLiteral("—"), "LU", {}, t.plotFg, !ok);
        }
        {   // true peak
            const bool ok = have && tpMax > -99.f;
            meter::Zone z = meter::truePeakZone(tpMax);
            QString delta = ok && z != meter::Zone::Ok ? meter::zoneGlyph(z) : QString();
            drawCell(p, cells[4], q->tr("True peak"), ok ? fmtNum(tpMax) : QStringLiteral("—"), "dBTP", delta,
                     ok ? (z == meter::Zone::Ok ? t.plotFg : meter::zoneColor(z, t)) : t.plotFgDim, !ok);
            tpCell = cells[4];
            if (tpLatched) {
                QFont cf = Chip::defaultFont();
                QRectF cr = Chip::sizeFor(q->tr("CLIP"), Theme::statusGlyph(Theme::Status::Err), cf) .isValid() ? QRectF() : QRectF();
                (void)cr;
                QSizeF sz = Chip::sizeFor(q->tr("CLIP"), Theme::statusGlyph(Theme::Status::Err), cf);
                QPointF tl(cells[4].right() - Theme::s2 - sz.width() - 1, cells[4].bottom() - 4 - sz.height() - 2);
                p.setRenderHint(QPainter::Antialiasing, true);
                Chip::paint(p, tl, q->tr("CLIP"), Chip::Kind::Err, Theme::statusGlyph(Theme::Status::Err), true);
            }
        }
    }

    // ---------------------------------------------------------------- stereo (goniometer + phase)
    void paintStereo(QPainter& p, const QRect& r) {
        const auto& t = Theme::plotTokens();
        const int phaseH = r.height() >= 120 ? kTitleH + 24 : 0;
        QRect gr(r.left(), r.top(), r.width(), r.height() - phaseH - (phaseH ? Theme::s2 : 0));
        QRect well = drawCard(p, gr, q->tr("L / R"));
        p.setRenderHint(QPainter::Antialiasing, false);
        paintGonio(p, well);
        if (phaseH) {
            QRect pr(r.left(), r.bottom() - phaseH + 1, r.width(), phaseH);
            QRect pw = drawCard(p, pr, q->tr("Phase"));
            p.setRenderHint(QPainter::Antialiasing, false);
            paintCorr(p, pw);
        } else if (r.height() > 0) {
            // too short for a separate Phase card: nothing (the correlation value stays in the tooltip)
        }
        (void)t;
    }

    void paintCorr(QPainter& p, const QRect& well) {
        const auto& t = Theme::plotTokens();
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -3));
        QFontMetrics fm(p.font());
        QRect bar(well.left() + 8, well.top() + 4, well.width() - 16, well.height() - fm.height() - 8);
        if (bar.width() < 20 || bar.height() < 4) return;
        QRect neg(bar.left(), bar.top(), bar.width() / 2, bar.height());
        QRect pos(bar.center().x(), bar.top(), bar.width() - bar.width() / 2, bar.height());
        p.fillRect(neg, withAlpha(t.err, 0.16));
        p.fillRect(pos, withAlpha(t.ok, 0.16));
        double x = bar.left() + (std::clamp<double>(dCorr, -1, 1) + 1) / 2 * bar.width();
        double cx = bar.center().x();
        QColor c = !have ? t.plotFgDim : dCorr < 0 ? t.err : dCorr < 0.3 ? t.warn : t.ok;
        if (have) p.fillRect(QRectF(std::min(x, cx), bar.top() + 2, std::abs(x - cx), bar.height() - 4), c);
        p.setPen(t.plotGridStrong);
        p.drawLine(QPointF(cx, bar.top()), QPointF(cx, bar.bottom()));
        if (have) {
            p.setPen(QPen(t.plotFg, 2));
            p.drawLine(QPointF(x, bar.top()), QPointF(x, bar.bottom()));
        }
        p.setPen(t.plotFgDim);
        QRect lr(well.left() + 4, bar.bottom() + 1, well.width() - 8, fm.height());
        p.drawText(lr, Qt::AlignLeft, "-1");
        p.drawText(lr, Qt::AlignHCenter, "0");
        p.drawText(lr, Qt::AlignRight, "+1");
        if (have) {
            QString v = fmtSigned(dCorr, 2);
            p.setPen(c);
            p.drawText(QRect(well.left(), bar.bottom() + 1, well.width(), fm.height()), Qt::AlignHCenter, "");
        }
    }

    void paintGonio(QPainter& p, const QRect& well) {
        const auto& t = Theme::plotTokens();
        int side = std::min(well.width(), well.height()) - 12;
        if (side < 24) return;
        QPointF c(well.center().x() + 0.5, well.center().y() + 0.5);
        double rad = side / 2.0;
        QRectF sq(c.x() - rad, c.y() - rad, side, side);
        p.setPen(withAlpha(t.plotGrid, 0.9));
        p.drawLine(QPointF(sq.left(), c.y()), QPointF(sq.right(), c.y()));
        p.drawLine(QPointF(c.x(), sq.top()), QPointF(c.x(), sq.bottom()));
        p.setPen(withAlpha(t.plotGrid, 0.6));
        p.drawLine(sq.topLeft(), sq.bottomRight());
        p.drawLine(sq.topRight(), sq.bottomLeft());
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, rad * 0.5, rad * 0.5);
        p.setPen(withAlpha(t.plotGridStrong, 0.9));
        p.drawEllipse(c, rad * 0.98, rad * 0.98);
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -3));
        QFontMetrics fm(p.font());
        p.setPen(t.plotFgDim);
        // 45 degree rotated: L is up-left, R up-right, M (mono, in phase) straight up, S side
        p.drawText(QPointF(sq.left() + 3, sq.top() + fm.ascent() + 1), "L");
        p.drawText(QPointF(sq.right() - 3 - fm.horizontalAdvance("R"), sq.top() + fm.ascent() + 1), "R");
        p.drawText(QPointF(c.x() - fm.horizontalAdvance("M") / 2.0, sq.top() + fm.ascent() + 1), "M");
        p.drawText(QPointF(sq.left() + 3, c.y() - 2), "S");
        int age = 0;
        for (auto it = gonioTrail.rbegin(); it != gonioTrail.rend(); ++it, ++age) {
            const auto& pts = *it;
            double alpha = age == 0 ? 0.67 : age == 1 ? 0.31 : 0.14;
            p.setPen(QPen(withAlpha(t.ok, alpha), 1.4, Qt::SolidLine, Qt::RoundCap));
            QVector<QPointF> v;
            v.reserve(int(pts.size() / 2));
            for (size_t i = 0; i + 1 < pts.size(); i += 2) {
                double l = pts[i], rr = pts[i + 1];
                double xs = (rr - l) * 0.70710678, ys = (rr + l) * 0.70710678;
                v.push_back(QPointF(c.x() + std::clamp(xs, -1.0, 1.0) * rad * 0.98, c.y() - std::clamp(ys, -1.0, 1.0) * rad * 0.98));
            }
            p.drawPoints(v.constData(), int(v.size()));
        }
    }

    // ---------------------------------------------------------------- spectrum
    void paintSpectrum(QPainter& p, const QRect& r) {
        const auto& t = Theme::plotTokens();
        QRect well = drawCard(p, r, q->tr("Spectrum · dBFS"));
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setFont(Theme::font(Theme::FontRole::MonoNum, -3));
        QFontMetrics fm(p.font());
        QRect plot(well.left() + fm.horizontalAdvance("-80") + 8, well.top() + 6, well.width() - fm.horizontalAdvance("-80") - 14, well.height() - fm.height() - 12);
        if (plot.width() < 30 || plot.height() < 10) return;
        const double lo = -90.0;
        for (int db : {0, -20, -40, -60, -80}) {
            double y = std::round(plot.bottom() - dbFrac(db, lo) * plot.height()) + 0.5;
            p.setPen(withAlpha(t.plotGrid, 0.9));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setPen(t.plotFgDim);
            QString s = QString::number(db);
            p.drawText(QPointF(plot.left() - 4 - fm.horizontalAdvance(s), y + fm.ascent() / 2.0 - 1), s);
        }
        int n = std::max<int>(64, (int)dSpec.size());
        double bw = double(plot.width()) / n;
        struct F { double hz; const char* s; };
        const F freqs[] = {{50, "50"}, {100, "100"}, {200, "200"}, {500, "500"}, {1000, "1k"}, {2000, "2k"}, {5000, "5k"}, {10000, "10k"}, {20000, "20k"}};
        // vertical grid at the labelled frequencies
        for (const F& f : freqs) {
            double x = std::round(plot.left() + n * std::log10(f.hz / 20.0) / 3.0 * bw) + 0.5;
            p.setPen(withAlpha(t.plotGrid, 0.5));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }
        QLinearGradient g(0, plot.bottom(), 0, plot.top());
        g.setColorAt(0, withAlpha(t.ok, 0.55));
        g.setColorAt(0.62, t.ok);
        g.setColorAt(0.85, t.warn);
        g.setColorAt(1, t.err);
        for (int i = 0; i < (int)dSpec.size(); ++i) {
            double h = dbFrac(dSpec[i], lo) * plot.height();
            if (h < 1) continue;
            p.fillRect(QRectF(plot.left() + i * bw + 0.5, plot.bottom() - h, std::max(1.0, bw - 1.0), h), g);
        }
        // frequency labels (skip any that would touch the previous one)
        p.setPen(t.plotFgDim);
        double lastEnd = -1e9;
        for (const F& f : freqs) {
            double x = plot.left() + n * std::log10(f.hz / 20.0) / 3.0 * bw;
            int w = fm.horizontalAdvance(f.s);
            double tx = std::clamp(x - w / 2.0, double(plot.left()), double(plot.right() - w));
            if (tx < lastEnd + 5) continue;
            p.drawLine(QPointF(std::round(x) + 0.5, plot.bottom()), QPointF(std::round(x) + 0.5, plot.bottom() + 2));
            p.drawText(QPointF(tx, plot.bottom() + fm.ascent() + 3), f.s);
            lastEnd = tx + w;
        }
        p.drawText(QPointF(plot.right() - fm.horizontalAdvance("Hz") - 1, plot.top() + fm.ascent() + 1), "Hz");
        if (!have) paintEmptyOverlay(p, well, q->tr("No audio"));
    }

    // ---------------------------------------------------------------- state
    void updateReadouts() {
        float tp = -120;
        for (float v : snap.truePeakDb) tp = std::max(tp, clampDb(v));
        tpMax = tp;
        if (have && tp > meter::kTruePeakLimitDb && tp > tpAcked + 0.01f) tpLatched = true;
        if (!have) tpLatched = false;
        lFmt->setText(snap.channels > 0 ? QString("%1 ch · %2 kHz").arg(snap.channels).arg(snap.sampleRate / 1000.0, 0, 'f', 1) : QString());
        auto lufs = [&](float v) { return validLoud(v) ? QString("%1 %2").arg(fmtNum(v), unit) : QStringLiteral("—"); };
        readouts->setAccessibleDescription(q->tr("Momentary %1, short-term %2, integrated %3, range %4 LU, true peak %5 dBTP%6")
            .arg(lufs(snap.momentaryLufs), lufs(snap.shortTermLufs), lufs(snap.integratedLufs), have ? fmtNum(snap.lra) : "-",
                 tp > -99 ? fmtNum(tp) : "-", tpLatched ? q->tr(", clipped") : QString()));
        readouts->setToolTip(q->tr("EBU R128 / Tech 3341 loudness readouts.\nColour vs target (%1 %2): green within 1 LU, amber 1 to 3 LU, red above +3 LU.\nTrue peak above -1 dBTP latches a CLIP marker; click the true peak cell or Reset to clear it.")
                                 .arg(fmtNum(targetLufs), unit));
    }

    void ackClip() {
        tpAcked = tpMax;
        tpLatched = false;
        readouts->update();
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
            auto ease = [&](float& d, float target) {
                if (!validLoud(target)) { d = std::max(-120.f, d - float(60 * dt)); return; }
                if (d < -99.f) d = target;
                d += (target - d) * float(std::min(1.0, dt * 10));
            };
            ease(dM, snap.momentaryLufs);
            ease(dS, snap.shortTermLufs);
        } else {
            for (auto* v : {&dPeak, &dRms, &dHold, &dSpec}) for (auto& x : *v) x = std::max(-120.f, x - float(60 * dt));
            dCorr *= 0.9f;
            dM = dS = -120.f;
        }
        levels->update(); readouts->update(); stereo->update(); spec->update();
    }

    void reflow(int w) {
        const int mode = w >= 900 ? 0 : w >= 620 ? 1 : w >= 380 ? 2 : 3;
        if (mode == layoutMode) return;
        layoutMode = mode;
        for (QWidget* x : {static_cast<QWidget*>(levels), static_cast<QWidget*>(readouts), static_cast<QWidget*>(stereo), static_cast<QWidget*>(spec)}) grid->removeWidget(x);
        for (int i = 0; i < 6; ++i) { grid->setColumnStretch(i, 0); grid->setRowStretch(i, 0); }
        grid->setColumnMinimumWidth(0, 0);
        switch (mode) {
        case 0:  // all in one row
            grid->addWidget(levels, 0, 0); grid->addWidget(readouts, 0, 1); grid->addWidget(stereo, 0, 2); grid->addWidget(spec, 0, 3);
            grid->setColumnStretch(0, 3); grid->setColumnStretch(1, 4); grid->setColumnStretch(2, 2); grid->setColumnStretch(3, 5);
            grid->setRowStretch(0, 1);
            break;
        case 1:  // no spectrum
            grid->addWidget(levels, 0, 0); grid->addWidget(readouts, 0, 1); grid->addWidget(stereo, 0, 2);
            grid->setColumnStretch(0, 3); grid->setColumnStretch(1, 4); grid->setColumnStretch(2, 2);
            grid->setRowStretch(0, 1);
            break;
        case 2:  // narrow: readouts stacked under the bars
            grid->addWidget(levels, 0, 0); grid->addWidget(stereo, 0, 1); grid->addWidget(readouts, 1, 0, 1, 2);
            grid->setColumnStretch(0, 3); grid->setColumnStretch(1, 2);
            grid->setRowStretch(0, 3); grid->setRowStretch(1, 2);
            break;
        default:  // very narrow: bars over readouts only
            grid->addWidget(levels, 0, 0); grid->addWidget(readouts, 1, 0);
            grid->setColumnStretch(0, 1);
            grid->setRowStretch(0, 3); grid->setRowStretch(1, 2);
            break;
        }
        spec->setVisible(mode == 0);
        stereo->setVisible(mode < 3);
    }
};

AudioMetersPanel::AudioMetersPanel(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    d->clock.start();
    d->loadSettings();
    setAccessibleName(tr("Audio meters"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(Theme::s2, Theme::s1, Theme::s2, Theme::s2);
    root->setSpacing(Theme::s1);

    // header: target chip, format, reset, options
    auto* head = new QHBoxLayout;
    head->setSpacing(Theme::s2);
    d->targetChip = new Chip(QString(), Chip::Kind::Neutral);
    d->targetChip->setClickable(true);
    d->lFmt = new QLabel;
    d->lFmt->setProperty("role", "muted");
    d->lFmt->setFont(Theme::font(Theme::FontRole::MonoNum, -1));
    d->resetBtn = new IconButton("refresh-cw", tr("Reset loudness (integrated, LRA, true peak)"));
    d->resetBtn->setAccessibleName(tr("Reset loudness"));
    d->optBtn = new IconButton("sliders-horizontal", tr("Meter settings: target, scale, peak type"));
    d->optBtn->setAccessibleName(tr("Meter settings"));
    d->optBtn->setPopupMode(QToolButton::InstantPopup);
    d->menu = new QMenu(d->optBtn);
    d->optBtn->setMenu(d->menu);
    connect(d->menu, &QMenu::aboutToShow, this, [this] { d->rebuildMenu(); });
    connect(d->targetChip, &Chip::clicked, this, [this] {
        d->rebuildMenu();
        d->menu->popup(d->targetChip->mapToGlobal(QPoint(0, d->targetChip->height() + 2)));
    });
    connect(d->resetBtn, &QToolButton::clicked, this, [this] {
        d->tpAcked = -120.f;
        d->tpLatched = false;
        emit resetLoudnessRequested();
    });
    head->addWidget(d->targetChip);
    head->addWidget(d->lFmt);
    head->addStretch(1);
    head->addWidget(d->resetBtn);
    head->addWidget(d->optBtn);
    root->addLayout(head);

    d->grid = new QGridLayout;
    d->grid->setContentsMargins(0, 0, 0, 0);
    d->grid->setHorizontalSpacing(Theme::s3);
    d->grid->setVerticalSpacing(Theme::s2);
    root->addLayout(d->grid, 1);

    auto mk = [&](QSize minSz, const QString& name, std::function<void(QPainter&, const QRect&)> fn) {
        auto* c = new panel::Canvas;
        c->setMinimumSize(minSz);
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        c->setAccessibleName(name);
        c->onPaint = std::move(fn);
        connect(&Theme::instance(), &Theme::changed, c, [c] { c->update(); });
        return c;
    };
    d->levels = mk({190, 130}, tr("Peak and loudness bars"), [this](QPainter& p, const QRect& r) { d->paintLevels(p, r); });
    d->readouts = mk({150, 96}, tr("Loudness readouts"), [this](QPainter& p, const QRect& r) { d->paintReadouts(p, r); });
    d->stereo = mk({110, 110}, tr("Stereo image and phase"), [this](QPainter& p, const QRect& r) { d->paintStereo(p, r); });
    d->spec = mk({170, 110}, tr("Spectrum"), [this](QPainter& p, const QRect& r) { d->paintSpectrum(p, r); });
    d->levels->setToolTip(tr("Peak bars with numeric hold above each channel; the loudness bar shows momentary (bar) and short-term (line) loudness in LU relative to the target."));
    d->stereo->setToolTip(tr("Goniometer (L / R) and phase correlation: +1 mono-compatible, 0 wide, -1 out of phase."));
    d->readouts->onPress = [this](QMouseEvent* e) {
        if (d->tpLatched && d->tpCell.contains(e->pos())) d->ackClip();
    };
    d->reflow(width() > 0 ? width() : 700);

    d->applyTarget();
    d->updateReadouts();

    d->timer = new QTimer(this);
    d->timer->setInterval(33);
    connect(d->timer, &QTimer::timeout, this, [this] { d->tick(); });
    d->timer->start();
}

AudioMetersPanel::~AudioMetersPanel() = default;

void AudioMetersPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    d->reflow(width());
}

void AudioMetersPanel::setSnapshot(const lp::MeterSnapshot& s) {
    d->snap = s;
    d->have = s.channels > 0;
    if (!s.goniometer.empty()) {
        d->gonioTrail.push_back(s.goniometer);
        while (d->gonioTrail.size() > 3) d->gonioTrail.pop_front();
    }
    d->updateReadouts();
}

void AudioMetersPanel::reloadSettings() {
    d->loadSettings();
    d->applyTarget();
    d->updateReadouts();
    d->levels->update();
    d->readouts->update();
}

void AudioMetersPanel::clear() {
    d->snap = lp::MeterSnapshot{};
    d->have = false;
    d->gonioTrail.clear();
    d->dPeak.clear(); d->dRms.clear(); d->dHold.clear(); d->dSpec.clear();
    d->dCorr = 0;
    d->dM = d->dS = -120.f;
    d->tpAcked = -120.f;
    d->tpLatched = false;
    d->updateReadouts();
    d->lFmt->clear();
    d->levels->update(); d->readouts->update(); d->stereo->update(); d->spec->update();
}
