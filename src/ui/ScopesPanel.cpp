#include "ScopesPanel.h"
#include <QComboBox>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainterPath>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include "analysis/Scopes.h"
#include "panel_common.h"

namespace {

QImage toImage(const lp::ScopeImage& s) {
    if (s.width <= 0 || s.height <= 0 || s.argb.size() < size_t(s.width) * s.height) return {};
    QImage img(s.width, s.height, QImage::Format_ARGB32);
    for (int y = 0; y < s.height; ++y) memcpy(img.scanLine(y), &s.argb[size_t(y) * s.width], size_t(s.width) * 4);
    return img;
}

struct ScopeResult {
    QImage wave, vec, falseColor;
    lp::Histogram hist;
    bool hasHist = false;
    bool fullRange = false;
    bool vecZoomed = false;
};

enum class Kind { Waveform, Vector, Hist, False };

class ScopeView : public QWidget {
public:
    ScopeView(Kind k, QWidget* parent = nullptr) : QWidget(parent), kind(k) {
        setMinimumSize(90, 70);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    Kind kind;
    QImage image;
    lp::Histogram hist;
    bool hasHist = false, fullRange = false, rgbHist = false, zoom2 = false;
    int labelMode = 0; // 0 IRE, 1 8-bit, 2 10-bit

    void clearData() { image = QImage(); hasHist = false; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), panel::plotBg());
        p.setFont(panel::monoFont(-2));
        bool have = (kind == Kind::Hist) ? hasHist : !image.isNull();
        if (!have) {
            p.setPen(panel::cGray());
            p.drawText(rect(), Qt::AlignCenter, tr("no scope data"));
            return;
        }
        switch (kind) {
        case Kind::Waveform: paintWave(p); break;
        case Kind::Vector: paintVec(p); break;
        case Kind::Hist: paintHist(p); break;
        case Kind::False: paintFalse(p); break;
        }
    }

private:
    void paintWave(QPainter& p) {
        const int left = 34;
        QRect plot(left, 6, width() - left - 6, height() - 12);
        if (plot.width() < 10 || plot.height() < 10) return;
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(plot, image);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        QFontMetrics fm(p.font());
        for (int i = 0; i <= 4; ++i) {
            double ire = i * 25.0;
            double code = fullRange ? 255.0 * ire / 100.0 : 16.0 + 219.0 * ire / 100.0;
            double frac = code / 255.0;
            int y = plot.bottom() - int(frac * (plot.height() - 1));
            QString txt;
            if (labelMode == 0) txt = QString::number(int(ire));
            else if (labelMode == 1) txt = QString::number(int(std::lround(code)));
            else txt = QString::number(int(std::lround(code * 4)));
            p.setPen(QColor(255, 255, 255, 40));
            p.drawLine(plot.left() - 4, y, plot.left() - 1, y);
            p.setPen(panel::cGray());
            int ty = std::clamp(y + fm.ascent() / 2 - 1, plot.top() + fm.ascent() - 2, plot.bottom() + 2);
            p.drawText(plot.left() - 7 - fm.horizontalAdvance(txt), ty, txt);
        }
        p.setPen(QColor(255, 255, 255, 50));
        p.setBrush(Qt::NoBrush);
        p.drawRect(plot.adjusted(0, 0, -1, -1));
    }
    void paintVec(QPainter& p) {
        int side = std::min(width(), height()) - 8;
        if (side < 20) return;
        QRect r((width() - side) / 2, (height() - side) / 2, side, side);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (zoom2) {
            QRect src(image.width() / 4, image.height() / 4, image.width() / 2, image.height() / 2);
            p.drawImage(r, image, src);
        } else
            p.drawImage(r, image);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        p.setPen(QColor(255, 255, 255, 45));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r.adjusted(0, 0, -1, -1));
    }
    void paintFalse(QPainter& p) {
        QRect box = rect().adjusted(6, 6, -6, -6);
        QSize sz = image.size().scaled(box.size(), Qt::KeepAspectRatio);
        QRect r(QPoint(box.center().x() - sz.width() / 2, box.center().y() - sz.height() / 2), sz);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, image);
    }
    void paintHist(QPainter& p) {
        QRect plot(8, 6, width() - 16, height() - 22);
        if (plot.width() < 20 || plot.height() < 10) return;
        // grid
        p.setPen(QColor(255, 255, 255, 28));
        for (int i = 0; i <= 4; ++i) {
            int x = plot.left() + i * (plot.width() - 1) / 4;
            p.drawLine(x, plot.top(), x, plot.bottom());
        }
        for (int i = 1; i < 4; ++i) {
            int y = plot.top() + i * plot.height() / 4;
            p.drawLine(plot.left(), y, plot.right(), y);
        }
        auto series = [&](const std::array<uint32_t, 256>& h, QColor c, bool plus) {
            double mx = 1;
            for (int i = 1; i < 255; ++i) mx = std::max<double>(mx, h[i]);
            double norm = 1.0 / std::log1p(mx * 1.1);
            QPainterPath path;
            path.moveTo(plot.left(), plot.bottom());
            for (int px = 0; px < plot.width(); ++px) {
                int bin = std::clamp(int(std::lround(double(px) / (plot.width() - 1) * 255.0)), 0, 255);
                double v = std::min(1.0, std::log1p(double(h[bin])) * norm);
                path.lineTo(plot.left() + px, plot.bottom() - v * (plot.height() - 1));
            }
            path.lineTo(plot.right(), plot.bottom());
            path.closeSubpath();
            p.save();
            if (plus) p.setCompositionMode(QPainter::CompositionMode_Plus);
            QColor f = c; f.setAlpha(plus ? 120 : 150);
            p.fillPath(path, f);
            QColor l = c; l.setAlpha(plus ? 200 : 230);
            p.setPen(QPen(l, 1));
            p.drawPath(path);
            p.restore();
        };
        p.setRenderHint(QPainter::Antialiasing);
        if (rgbHist) {
            series(hist.r, QColor(235, 60, 60), true);
            series(hist.g, QColor(60, 220, 90), true);
            series(hist.b, QColor(70, 110, 250), true);
        } else
            series(hist.y, QColor(215, 218, 224), false);
        p.setRenderHint(QPainter::Antialiasing, false);
        // clip indicators
        auto total = [&](const std::array<uint32_t, 256>& h) { uint64_t s = 0; for (auto v : h) s += v; return double(std::max<uint64_t>(s, 1)); };
        double tot = total(hist.y);
        bool blackClip = hist.y[0] / tot > 0.01, whiteClip = hist.y[255] / tot > 0.01;
        if (blackClip) p.fillRect(QRect(plot.left(), plot.top(), 3, plot.height()), panel::cBlue());
        if (whiteClip) p.fillRect(QRect(plot.right() - 2, plot.top(), 3, plot.height()), panel::cRed());
        p.setPen(panel::cGray());
        QFontMetrics fm(p.font());
        const char* labs[] = {"0", "64", "128", "192", "255"};
        for (int i = 0; i <= 4; ++i) {
            int x = plot.left() + i * (plot.width() - 1) / 4;
            QString t = labs[i];
            int tx = std::clamp(x - fm.horizontalAdvance(t) / 2, 2, width() - fm.horizontalAdvance(t) - 2);
            p.drawText(tx, height() - 4, t);
        }
    }
};

} // namespace

struct ScopesPanel::Impl {
    ScopesPanel* q = nullptr;
    ScopeView *wave = nullptr, *vec = nullptr, *hist = nullptr, *fc = nullptr;
    QComboBox *waveMode = nullptr, *scaleMode = nullptr, *vecZoom = nullptr, *histMode = nullptr;
    QToolButton* fcBtn = nullptr;
    QWidget* fcCol = nullptr;
    std::shared_ptr<const lp::VideoFrame> pending, lastFrame;
    bool busy = false;
    QElapsedTimer last;
    QTimer* timer = nullptr;
    QFutureWatcher<ScopeResult>* watcher = nullptr;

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
            wave->clearData(); vec->clearData(); hist->clearData(); fc->clearData();
            return;
        }
        busy = true;
        last.restart();
        int wm = waveMode->currentIndex();
        bool zoom2 = vecZoom->currentIndex() == 1;
        bool doFc = fcBtn->isChecked();
        watcher->setFuture(QtConcurrent::run([yuv, wm, zoom2, doFc]() {
            ScopeResult r;
            lp::WaveformMode mode = wm == 1 ? lp::WaveformMode::RgbParade : wm == 2 ? lp::WaveformMode::YuvParade : lp::WaveformMode::Luma;
            r.wave = toImage(lp::computeWaveform(*yuv, mode, wm == 0 ? 640 : 768, 256));
            r.vec = toImage(lp::computeVectorscope(*yuv, zoom2 ? 512 : 256));
            r.hist = lp::computeHistogram(*yuv);
            r.hasHist = true;
            if (doFc) r.falseColor = toImage(lp::computeFalseColor(*yuv));
            r.fullRange = yuv->fullRange;
            r.vecZoomed = zoom2;
            return r;
        }));
    }

    void applyResult(const ScopeResult& r) {
        wave->image = r.wave;
        wave->fullRange = r.fullRange;
        vec->image = r.vec;
        vec->zoom2 = r.vecZoomed;
        hist->hist = r.hist;
        hist->hasHist = r.hasHist;
        fc->image = r.falseColor;
        wave->update(); vec->update(); hist->update(); fc->update();
    }

    void recompute() {
        if (lastFrame) { pending = lastFrame; kick(); }
    }
};

ScopesPanel::ScopesPanel(QWidget* parent) : QWidget(parent), d(std::make_unique<Impl>()) {
    d->q = this;
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(4, 2, 4, 4);
    root->setSpacing(6);

    auto makeCol = [&](const QString& title, ScopeView* view, std::initializer_list<QWidget*> extras, int stretch) {
        auto* col = new QWidget(this);
        auto* v = new QVBoxLayout(col);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(2);
        auto* h = new QHBoxLayout;
        h->setSpacing(4);
        auto* lab = new QLabel(title);
        QFont f = panel::uiFont(-1); f.setBold(true);
        lab->setFont(f);
        h->addWidget(lab);
        h->addStretch(1);
        for (auto* w : extras) h->addWidget(w);
        v->addLayout(h);
        v->addWidget(view, 1);
        root->addWidget(col, stretch);
        return col;
    };
    auto mkCombo = [&](std::initializer_list<const char*> items) {
        auto* c = new QComboBox;
        c->setFont(panel::uiFont(-1.5));
        for (auto* i : items) c->addItem(i);
        c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        return c;
    };

    d->wave = new ScopeView(Kind::Waveform);
    d->vec = new ScopeView(Kind::Vector);
    d->hist = new ScopeView(Kind::Hist);
    d->fc = new ScopeView(Kind::False);
    d->waveMode = mkCombo({"Luma", "RGB parade", "YUV parade"});
    d->scaleMode = mkCombo({"IRE", "8-bit", "10-bit"});
    d->vecZoom = mkCombo({"x1", "x2"});
    d->histMode = mkCombo({"Y", "RGB"});
    d->fcBtn = new QToolButton;
    d->fcBtn->setText(tr("False color"));
    d->fcBtn->setCheckable(true);
    d->fcBtn->setFont(panel::uiFont(-1.5));
    d->fcBtn->setAutoRaise(false);

    makeCol(tr("Waveform"), d->wave, {d->waveMode, d->scaleMode}, 5);
    makeCol(tr("Vectorscope"), d->vec, {d->vecZoom}, 3);
    makeCol(tr("Histogram"), d->hist, {d->histMode, d->fcBtn}, 3);
    d->fcCol = makeCol(tr("False color"), d->fc, {}, 3);
    d->fcCol->setVisible(false);

    d->timer = new QTimer(this);
    d->timer->setSingleShot(true);
    connect(d->timer, &QTimer::timeout, this, [this] { d->kick(); });
    d->watcher = new QFutureWatcher<ScopeResult>(this);
    connect(d->watcher, &QFutureWatcher<ScopeResult>::finished, this, [this] {
        d->busy = false;
        d->applyResult(d->watcher->result());
        d->kick();
    });

    connect(d->waveMode, &QComboBox::currentIndexChanged, this, [this] { d->recompute(); });
    connect(d->scaleMode, &QComboBox::currentIndexChanged, this, [this](int i) { d->wave->labelMode = i; d->wave->update(); });
    connect(d->vecZoom, &QComboBox::currentIndexChanged, this, [this] { d->recompute(); });
    connect(d->histMode, &QComboBox::currentIndexChanged, this, [this](int i) { d->hist->rgbHist = (i == 1); d->hist->update(); });
    connect(d->fcBtn, &QToolButton::toggled, this, [this](bool on) { d->fcCol->setVisible(on); d->recompute(); });
}

ScopesPanel::~ScopesPanel() {
    if (d && d->watcher) d->watcher->waitForFinished();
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
    d->wave->clearData(); d->vec->clearData(); d->hist->clearData(); d->fc->clearData();
}
