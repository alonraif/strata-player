#include "TransportHud.h"
#include <QAbstractButton>
#include <QApplication>
#include <QEnterEvent>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <algorithm>
#include <functional>
#include "Chip.h"
#include "IconButton.h"
#include "theme/Format.h"
#include "theme/Theme.h"

namespace {
constexpr int kIdleMs = 2500, kFadeInMs = 150, kFadeOutMs = 300, kMaxWidth = 760, kMargin = Theme::s4;
inline QColor kOnVideoInk() { return Theme::onVideo(); }

} // namespace

// ------------------------------------------------------------------------------------------------ HudSlider
// Custom-painted slider for the dark HUD: the scrubber (0..1 with tick marks + hover time) and the volume.
class HudSlider : public QWidget {
public:
    struct Mark { double t; TransportHud::MarkKind kind; QString label; };

    HudSlider(bool scrubber, QWidget* parent) : QWidget(parent), m_scrubber(scrubber) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(scrubber ? QSizePolicy::Expanding : QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
    }

    std::function<void(double)> onMoved;      // during drag (value 0..1)
    std::function<void(double)> onReleased;   // scrub end / click / Home / End
    std::function<void(int)> onStepKey;       // scrubber: Left/Right (-1/+1)
    std::function<void(double)> onValueChanged; // volume: any user change

    void setValue(double v) {
        if (m_drag) return;
        v = std::isnan(v) ? 0 : std::clamp(v, 0.0, 1.0);
        if (std::abs(v - m_value) * width() < 0.25 && v != 0 && v != 1) { m_value = v; return; }
        m_value = v;
        update();
    }
    double value() const { return m_value; }
    bool dragging() const { return m_drag; }
    void setDuration(double d) { m_duration = d; update(); }

    void addKeyframe(double t) {
        if (std::isnan(t) || t < 0) return;
        if (m_keys.size() > 50000) return;
        if (m_keys.insert(qint64(std::llround(t * 100))).second) scheduleUpdate();
    }
    void addMark(const Mark& m) { m_marks.push_back(m); scheduleUpdate(); }
    void clearMarks() { m_keys.clear(); m_marks.clear(); update(); }

    QSize sizeHint() const override { return m_scrubber ? QSize(320, 20) : QSize(84, 20); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Theme::Tokens& pt = Theme::plotTokens();
        const bool hot = m_hover || m_drag || hasFocus();
        const qreal th = m_scrubber ? (hot ? 6 : 4) : 4;
        const qreal x0 = inset(), x1 = width() - inset();
        const qreal cy = height() / 2.0;
        const QRectF track(x0, cy - th / 2, x1 - x0, th);
        const bool en = isEnabled();
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::onVideo(en ? 0.22 : 0.12));
        p.drawRoundedRect(track, th / 2, th / 2);
        const qreal hx = x0 + m_value * (x1 - x0);
        if (en) {
            QRectF played = track;
            played.setRight(hx);
            p.setBrush(m_scrubber ? pt.accent : Theme::onVideo(0.95));
            p.drawRoundedRect(played, th / 2, th / 2);
        }
        if (m_scrubber && en && !std::isnan(m_duration) && m_duration > 0) {
            // keyframe ticks: one per device pixel at most
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(Theme::onVideo(0.42));
            int lastX = -1;
            for (qint64 k : m_keys) {
                const double t = k / 100.0;
                if (t > m_duration) break;
                const int x = int(std::round(x0 + t / m_duration * (x1 - x0)));
                if (x == lastX) continue;
                lastX = x;
                p.drawLine(QPointF(x, cy + th / 2 + 1), QPointF(x, cy + th / 2 + 3));
            }
            p.setRenderHint(QPainter::Antialiasing, true);
            for (const Mark& m : m_marks) {
                if (m.t < 0 || m.t > m_duration) continue;
                const qreal x = x0 + m.t / m_duration * (x1 - x0);
                QColor c = m.kind == TransportHud::MarkKind::ScteIn ? pt.info : pt.scte;
                p.setPen(Qt::NoPen);
                p.setBrush(c);
                p.drawRect(QRectF(x - 1, cy - th / 2 - 4, 2, th + 8));
                QPainterPath tri;   // small flag above the track
                tri.moveTo(x - 3.5, cy - th / 2 - 8);
                tri.lineTo(x + 3.5, cy - th / 2 - 8);
                tri.lineTo(x, cy - th / 2 - 4);
                tri.closeSubpath();
                p.drawPath(tri);
            }
        }
        if (en && (hot || !m_scrubber)) {
            const qreal r = m_scrubber ? (m_drag ? 7 : 6) : 5;
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::scrim(0.35));
            p.drawEllipse(QPointF(hx, cy + 0.5), r + 1, r + 1);
            p.setBrush(kOnVideoInk());
            p.drawEllipse(QPointF(hx, cy), r, r);
            if (hasFocus()) {
                p.setPen(QPen(pt.accent, 2));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(QPointF(hx, cy), r + 2.5, r + 2.5);
            }
        }
        if (m_scrubber && m_hover && !m_drag && en) {
            p.setPen(Theme::onVideo(0.6));
            p.drawLine(QPointF(m_hoverX, cy - th / 2 - 3), QPointF(m_hoverX, cy + th / 2 + 3));
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton || !isEnabled()) return;
        m_drag = true;
        m_value = valueAt(e->position().x());
        update();
        if (onMoved) onMoved(m_value);
        if (!m_scrubber && onValueChanged) onValueChanged(m_value);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        m_hoverX = std::clamp(e->position().x(), inset(), width() - inset());
        if (m_drag) {
            m_value = valueAt(e->position().x());
            if (onMoved) onMoved(m_value);
            if (!m_scrubber && onValueChanged) onValueChanged(m_value);
        }
        if (m_scrubber && !std::isnan(m_duration) && m_duration > 0) {
            const double t = valueAt(e->position().x()) * m_duration;
            QString tip = Format::time(t, 1);
            for (const Mark& m : m_marks) {
                const qreal mx = inset() + m.t / m_duration * (width() - 2 * inset());
                if (std::abs(mx - e->position().x()) <= 4 && !m.label.isEmpty()) { tip += QStringLiteral("\n") + m.label; break; }
            }
            QToolTip::showText(mapToGlobal(QPoint(int(m_hoverX), -Theme::s5)), tip, this, {}, 4000);
        } else if (!m_scrubber) {
            QToolTip::showText(mapToGlobal(QPoint(int(m_hoverX), -Theme::s5)),
                               QStringLiteral("%1%").arg(int(std::round((m_drag ? m_value : valueAt(e->position().x())) * 100))), this);
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton || !m_drag) return;
        m_drag = false;
        m_value = valueAt(e->position().x());
        update();
        if (onReleased) onReleased(m_value);
    }
    void wheelEvent(QWheelEvent* e) override {
        if (m_scrubber) { e->ignore(); return; }
        const double d = e->angleDelta().y() / 120.0 * 0.05;
        if (d == 0) return;
        m_value = std::clamp(m_value + d, 0.0, 1.0);
        update();
        if (onValueChanged) onValueChanged(m_value);
    }
    void keyPressEvent(QKeyEvent* e) override {
        const int k = e->key();
        if (m_scrubber) {
            if (k == Qt::Key_Left || k == Qt::Key_Right) { if (onStepKey) onStepKey(k == Qt::Key_Left ? -1 : 1); return; }
            if (k == Qt::Key_Home || k == Qt::Key_End) { if (onReleased) onReleased(k == Qt::Key_Home ? 0.0 : 0.999); return; }
        } else {
            double d = 0;
            if (k == Qt::Key_Left || k == Qt::Key_Down) d = -0.05;
            else if (k == Qt::Key_Right || k == Qt::Key_Up) d = 0.05;
            else if (k == Qt::Key_PageDown) d = -0.2;
            else if (k == Qt::Key_PageUp) d = 0.2;
            if (d != 0) {
                m_value = std::clamp(m_value + d, 0.0, 1.0);
                update();
                if (onValueChanged) onValueChanged(m_value);
                return;
            }
        }
        QWidget::keyPressEvent(e);
    }
    bool event(QEvent* e) override {
        // Arrow keys belong to the focused slider, not to the window's single-key shortcuts.
        if (e->type() == QEvent::ShortcutOverride) {
            auto* ke = static_cast<QKeyEvent*>(e);
            const int k = ke->key();
            if ((ke->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier &&
                (k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Home || k == Qt::Key_End ||
                 (!m_scrubber && (k == Qt::Key_Up || k == Qt::Key_Down || k == Qt::Key_PageUp || k == Qt::Key_PageDown)))) {
                e->accept();
                return true;
            }
        }
        if (e->type() == QEvent::HoverEnter) { m_hover = true; update(); }
        if (e->type() == QEvent::HoverLeave) { m_hover = false; QToolTip::hideText(); update(); }
        return QWidget::event(e);
    }
    void focusInEvent(QFocusEvent* e) override { update(); QWidget::focusInEvent(e); }
    void focusOutEvent(QFocusEvent* e) override { update(); QWidget::focusOutEvent(e); }

private:
    qreal inset() const { return 8; }
    double valueAt(qreal x) const {
        const qreal w = width() - 2 * inset();
        return w <= 0 ? 0 : std::clamp((x - inset()) / w, 0.0, 1.0);
    }
    void scheduleUpdate() {
        if (m_updatePending) return;
        m_updatePending = true;
        QTimer::singleShot(250, this, [this] { m_updatePending = false; update(); });
    }

    bool m_scrubber;
    double m_value = 0, m_duration = NAN;
    bool m_drag = false, m_hover = false, m_updatePending = false;
    qreal m_hoverX = 0;
    std::set<qint64> m_keys;   // keyframe times in 10 ms units
    QVector<Mark> m_marks;
};

// ------------------------------------------------------------------------------------------------ HudLivePill
class HudLivePill : public QAbstractButton {
public:
    explicit HudLivePill(QWidget* parent) : QAbstractButton(parent) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setText(TransportHud::tr("LIVE"));
        setAccessibleName(TransportHud::tr("Jump to live"));
    }
    void setAtEdge(bool on) {
        if (on == m_atEdge) return;
        m_atEdge = on;
        setToolTip(on ? TransportHud::tr("Playing at the live edge") : TransportHud::tr("Behind live - click to jump to live"));
        update();
    }
    QSize sizeHint() const override { return Chip::sizeFor(text(), QStringLiteral("●"), Chip::defaultFont()).toSize() + QSize(0, 2); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QSizeF s = Chip::sizeFor(text(), QStringLiteral("●"), Chip::defaultFont());
        const QRectF r(QPointF(0, (height() - s.height()) / 2), s);
        Chip::paintIn(p, r, text(), m_atEdge ? Chip::Kind::Live : Chip::Kind::Neutral, QStringLiteral("●"), true,
                      Chip::defaultFont(), {}, underMouse());
        if (hasFocus()) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Theme::plotTokens().accent, 2));
            p.drawRoundedRect(r.adjusted(-1, -1, 1, 1), Theme::rSm + 2, Theme::rSm + 2);
        }
    }

private:
    bool m_atEdge = true;
};

// ------------------------------------------------------------------------------------------------ TransportHud

TransportHud::TransportHud(QWidget* area) : QWidget(area), m_area(area) {
    setObjectName(QStringLiteral("transportHud"));
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    setAccessibleName(tr("Transport controls"));
    setStyleSheet(QStringLiteral(
        "QToolButton { background: transparent; color: %2; border: 1px solid transparent; border-radius: 6px; padding: 4px; }"
        "QToolButton:hover { background: %3; }"
        "QToolButton:pressed { background: %4; }"
        "QToolButton:disabled { color: %5; }"
        "QToolButton:focus { border-color: %1; }"
        "QToolButton::menu-indicator { image: none; width: 0; }"
        "QToolButton#hudTime { padding: 4px 8px; }")
                      .arg(Theme::plotTokens().accent.name(), Theme::css(Theme::onVideo()), Theme::css(Theme::onVideo(0.12)),
                           Theme::css(Theme::onVideo(0.20)), Theme::css(Theme::onVideo(0.35))));

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(Theme::s3, Theme::s2, Theme::s3, Theme::s2);
    v->setSpacing(2);

    m_scrubRow = new QWidget(this);
    auto* sr = new QHBoxLayout(m_scrubRow);
    sr->setContentsMargins(0, 0, 0, 0);
    m_scrub = new HudSlider(true, m_scrubRow);
    m_scrub->setAccessibleName(tr("Seek"));
    sr->addWidget(m_scrub);
    v->addWidget(m_scrubRow);

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(Theme::s1);
    auto mk = [this](const QString& icon, const QString& tip) {
        auto* b = new IconButton(icon, tip, this);
        b->setIconRole(Icons::Role::OnVideo);
        return b;
    };
    m_play = mk(QStringLiteral("play"), tr("Play"));
    m_play->setIconSize(QSize(22, 22));
    m_play->setFixedSize(36, 36);
    m_play->setShortcutHint(QKeySequence(Qt::Key_Space));
    m_back = mk(QStringLiteral("rewind"), tr("Back 5 s"));
    m_back->setShortcutHint(QKeySequence(Qt::Key_Left));
    m_fwd = mk(QStringLiteral("fast-forward"), tr("Forward 5 s"));
    m_fwd->setShortcutHint(QKeySequence(Qt::Key_Right));
    m_frameBack = mk(QStringLiteral("step-back"), tr("Previous frame"));
    m_frameBack->setShortcutHint(QKeySequence(Qt::Key_Comma));
    m_frameFwd = mk(QStringLiteral("step-forward"), tr("Next frame"));
    m_frameFwd->setShortcutHint(QKeySequence(Qt::Key_Period));
    m_time = new QToolButton(this);
    m_time->setObjectName(QStringLiteral("hudTime"));
    m_time->setFont(Theme::font(Theme::FontRole::MonoNum));
    m_time->setCursor(Qt::PointingHandCursor);
    m_time->setFocusPolicy(Qt::TabFocus);
    m_time->setToolTip(tr("Click to switch between elapsed, remaining and timecode"));
    m_time->setAccessibleName(tr("Time"));
    row->addWidget(m_play);
    row->addWidget(m_back);
    row->addWidget(m_fwd);
    row->addWidget(m_frameBack);
    row->addWidget(m_frameFwd);
    row->addSpacing(Theme::s1);
    row->addWidget(m_time);
    row->addStretch(1);
    m_livePill = new HudLivePill(this);
    m_livePill->hide();
    row->addWidget(m_livePill);
    row->addSpacing(Theme::s2);
    m_mute = mk(QStringLiteral("volume-2"), tr("Mute"));
    m_mute->setShortcutHint(QKeySequence(Qt::Key_M));
    m_vol = new HudSlider(false, this);
    m_vol->setFixedWidth(88);
    m_vol->setAccessibleName(tr("Volume"));
    m_vol->setToolTip(tr("Volume (Up / Down)"));
    m_opts = mk(QStringLiteral("sliders-horizontal"), tr("Picture & overlays"));
    m_opts->setPopupMode(QToolButton::InstantPopup);
    m_opts->setEnabled(false);
    m_fs = mk(QStringLiteral("maximize"), tr("Fullscreen"));
    m_fs->setShortcutHint(QKeySequence(Qt::Key_F));
    row->addWidget(m_mute);
    row->addWidget(m_vol);
    row->addSpacing(Theme::s1);
    row->addWidget(m_opts);
    row->addWidget(m_fs);
    v->addLayout(row);

    connect(m_play, &QToolButton::clicked, this, &TransportHud::playPauseClicked);
    connect(m_back, &QToolButton::clicked, this, [this] { emit stepRequested(-5); });
    connect(m_fwd, &QToolButton::clicked, this, [this] { emit stepRequested(5); });
    connect(m_frameBack, &QToolButton::clicked, this, [this] { emit frameStepRequested(-1); });
    connect(m_frameFwd, &QToolButton::clicked, this, [this] { emit frameStepRequested(1); });
    connect(m_fs, &QToolButton::clicked, this, &TransportHud::fullscreenClicked);
    connect(m_livePill, &QAbstractButton::clicked, this, &TransportHud::jumpToLiveClicked);
    connect(m_mute, &QToolButton::clicked, this, [this] {
        setMuted(!m_muted);
        emit muteToggled(m_muted);
    });
    connect(m_time, &QToolButton::clicked, this, [this] {
        auto next = [](TimeMode m) {
            switch (m) {
            case TimeMode::Elapsed: return TimeMode::Remaining;
            case TimeMode::Remaining: return TimeMode::Timecode;
            case TimeMode::Timecode: return TimeMode::Elapsed;
            }
            return TimeMode::Elapsed;
        };
        TimeMode m = next(m_timeMode);
        for (int i = 0; i < 3; ++i) {
            const bool ok = (m == TimeMode::Elapsed) || (m == TimeMode::Remaining && !m_live && !std::isnan(m_duration)) ||
                            (m == TimeMode::Timecode && (!m_tc.isEmpty() || m_fps > 0));
            if (ok) break;
            m = next(m);
        }
        setTimeMode(m);
        emit timeModeChanged(m);
    });
    m_scrub->onMoved = [this](double v01) {
        if (!std::isnan(m_duration)) { m_position = v01 * m_duration; updateTimeText(); }
    };
    m_scrub->onReleased = [this](double v01) {
        if (!std::isnan(m_duration) && m_duration > 0) emit seekRequested(v01 * m_duration);
        updateVisibilityRules();
    };
    m_scrub->onStepKey = [this](int dir) { emit stepRequested(dir * 5.0); wake(); };
    m_vol->onValueChanged = [this](double v01) {
        if (m_muted && v01 > 0) { setMuted(false); emit muteToggled(false); }
        updateMuteIcon();
        emit volumeChanged(v01);
        wake();
    };

    m_fx = new QGraphicsOpacityEffect(this);
    m_fx->setOpacity(0);
    setGraphicsEffect(m_fx);
    m_anim = new QVariantAnimation(this);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { m_fx->setOpacity(v.toReal()); });
    connect(m_anim, &QVariantAnimation::finished, this, [this] {
        if (m_fx->opacity() <= 0.001) { hide(); m_shown = false; }
        else m_fx->setEnabled(false);   // fully opaque: render directly (no offscreen pass)
    });
    m_idle = new QTimer(this);
    m_idle->setSingleShot(true);
    m_idle->setInterval(kIdleMs);
    connect(m_idle, &QTimer::timeout, this, &TransportHud::onIdle);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (now && isAncestorOf(now)) wake();
        else if (m_shown) m_idle->start(kIdleMs);
    });

    area->setMouseTracking(true);
    area->installEventFilter(this);
    for (QWidget* c : area->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        if (c != this) watch(c);
    hide();
    updateTimeText();
    updateMuteIcon();
    setLive(false);
}

TransportHud::~TransportHud() { setCursorHidden(false); }

void TransportHud::watch(QWidget* w) {
    if (!w) return;
    w->setMouseTracking(true);
    w->installEventFilter(this);
}

QSize TransportHud::sizeHint() const {
    QSize s = layout() ? layout()->sizeHint() : QSize(480, 64);
    return {std::max(s.width(), 360), s.height()};
}

void TransportHud::reposition() {
    if (!m_area) return;
    const int aw = m_area->width(), ah = m_area->height();
    const int margin = aw < 520 ? Theme::s2 : kMargin;
    int w = std::min(kMaxWidth, aw - 2 * margin);
    w = std::max(w, std::min(aw, 300));
    const int h = sizeHint().height();
    setGeometry((aw - w) / 2, ah - h - margin, w, h);
    raise();
}

void TransportHud::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = Theme::plotTokens().bg1;
    bg = bg.darker(115);
    bg.setAlphaF(0.84f);
    p.setPen(QPen(Theme::onVideo(0.10), 1));
    p.setBrush(bg);
    p.drawRoundedRect(r, Theme::rLg + 2, Theme::rLg + 2);
}

void TransportHud::enterEvent(QEnterEvent* e) { m_hover = true; wake(); QWidget::enterEvent(e); }
void TransportHud::leaveEvent(QEvent* e) { m_hover = false; m_idle->start(kIdleMs); QWidget::leaveEvent(e); }

bool TransportHud::eventFilter(QObject* o, QEvent* e) {
    switch (e->type()) {
    case QEvent::Resize:
        if (o == m_area) reposition();
        break;
    case QEvent::MouseMove:
    case QEvent::HoverMove:
    case QEvent::Enter:
    case QEvent::MouseButtonPress:
        wake();
        break;
    case QEvent::Leave:
        if (o == m_area && !mustStay()) m_idle->start(900);   // quick hide when the pointer leaves the area
        break;
    case QEvent::ChildAdded:
        if (o == m_area) {
            auto* ce = static_cast<QChildEvent*>(e);
            if (auto* w = qobject_cast<QWidget*>(ce->child()); w && w != this)
                QTimer::singleShot(0, this, [this, wp = QPointer<QWidget>(w)] { if (wp) watch(wp); raise(); });
        }
        break;
    default:
        break;
    }
    return QWidget::eventFilter(o, e);
}

bool TransportHud::isScrubbing() const { return m_scrub->dragging() || m_vol->dragging(); }

bool TransportHud::mustStay() const {
    if (!m_autoHide || !m_playing || m_hover || isScrubbing() || m_menuOpen) return true;
    QWidget* f = QApplication::focusWidget();
    return f && isAncestorOf(f);
}

void TransportHud::wake() {
    if (!m_open) return;
    setCursorHidden(false);
    if (!m_shown) {
        m_shown = true;
        reposition();
        show();
        raise();
        fadeTo(1);
    } else if (m_anim->state() == QAbstractAnimation::Running && m_anim->endValue().toReal() < 0.5) {
        fadeTo(1);
    }
    m_idle->start(kIdleMs);
}

void TransportHud::onIdle() {
    if (!m_open) return;
    if (mustStay()) return;   // re-armed by the next mouse move / state change
    fadeTo(0);
    if (m_area && m_area->underMouse()) setCursorHidden(true);
}

void TransportHud::fadeTo(qreal target) {
    m_anim->stop();
    m_fx->setEnabled(true);
    const qreal cur = m_fx->opacity();
    if (std::abs(cur - target) < 0.001) {
        if (target <= 0.001) { hide(); m_shown = false; }
        else m_fx->setEnabled(false);
        return;
    }
    m_anim->setStartValue(cur);
    m_anim->setEndValue(target);
    m_anim->setDuration(target > cur ? kFadeInMs : kFadeOutMs);
    m_anim->setEasingCurve(target > cur ? QEasingCurve::OutCubic : QEasingCurve::InOutQuad);
    m_anim->start();
}

void TransportHud::setCursorHidden(bool hidden) {
    if (!m_area || hidden == m_cursorHidden) return;
    m_cursorHidden = hidden;
    if (hidden) m_area->setCursor(Qt::BlankCursor);
    else m_area->unsetCursor();
}

void TransportHud::updateVisibilityRules() {
    if (!m_open) return;
    if (mustStay()) wake();
    else if (m_shown) m_idle->start(kIdleMs);
}

void TransportHud::setOpen(bool open) {
    if (open == m_open) return;
    m_open = open;
    if (!open) {
        m_anim->stop();
        m_fx->setEnabled(true);
        m_fx->setOpacity(0);
        hide();
        m_shown = false;
        setCursorHidden(false);
        m_idle->stop();
        m_position = NAN;
        m_tc.clear();
        m_scrub->setValue(0);
        updateTimeText();
        return;
    }
    wake();
}

void TransportHud::setPlaying(bool playing) {
    if (playing == m_playing) return;
    m_playing = playing;
    m_play->setIconName(playing ? QStringLiteral("pause") : QStringLiteral("play"));
    m_play->setToolTip(playing ? tr("Pause") : tr("Play"));
    m_play->setAccessibleName(playing ? tr("Pause") : tr("Play"));
    updateVisibilityRules();
}

void TransportHud::setLive(bool live) {
    if (m_liveKnown && live == m_live) return;   // called at 10 Hz by the multiviewer: only relayout on change
    m_liveKnown = true;
    m_live = live;
    m_scrubRow->setVisible(!live);
    m_back->setVisible(!live);
    m_fwd->setVisible(!live);
    m_frameBack->setVisible(!live && m_frameStep);
    m_frameFwd->setVisible(!live && m_frameStep);
    m_livePill->setVisible(live);
    if (live && m_timeMode == TimeMode::Remaining) m_timeMode = TimeMode::Elapsed;
    updateTimeText();
    if (layout()) layout()->activate();
    reposition();
}

void TransportHud::setFrameStepAvailable(bool on) {
    m_frameStep = on;
    m_frameBack->setVisible(!m_live && on);
    m_frameFwd->setVisible(!m_live && on);
    if (layout()) layout()->activate();
    reposition();
}

void TransportHud::setAtLiveEdge(bool atEdge) { m_livePill->setAtEdge(atEdge); }

void TransportHud::setDuration(double sec) {
    if ((std::isnan(sec) && std::isnan(m_duration)) || sec == m_duration) return;
    m_duration = sec;
    m_scrub->setDuration(sec);
    m_scrub->setEnabled(!std::isnan(sec) && sec > 0);
    updateTimeText();
}

void TransportHud::setPosition(double sec) {
    if (m_scrub->dragging()) return;
    m_position = sec;
    if (!std::isnan(m_duration) && m_duration > 0 && !std::isnan(sec)) m_scrub->setValue(sec / m_duration);
    updateTimeText();
}

void TransportHud::setTimecode(const QString& tc) {
    if (tc == m_tc) return;
    m_tc = tc;
    if (m_timeMode == TimeMode::Timecode) updateTimeText();
}

void TransportHud::setFrameRate(double fps) { m_fps = fps; }

void TransportHud::setTimeMode(TimeMode m) {
    m_timeMode = m;
    updateTimeText();
}

void TransportHud::updateTimeText() {
    QString t;
    const bool haveDur = !std::isnan(m_duration) && m_duration > 0;
    switch (m_timeMode) {
    case TimeMode::Elapsed:
        t = Format::time(m_position);
        if (haveDur && !m_live) t += QStringLiteral("  /  ") + Format::time(m_duration);
        break;
    case TimeMode::Remaining:
        if (haveDur && !std::isnan(m_position)) t = QStringLiteral("-") + Format::time(std::max(0.0, m_duration - m_position));
        else t = Format::time(m_position);
        if (haveDur) t += QStringLiteral("  /  ") + Format::time(m_duration);
        break;
    case TimeMode::Timecode:
        t = !m_tc.isEmpty() ? m_tc : Format::timecode(m_position, m_fps);
        break;
    }
    if (m_time->text() != t) m_time->setText(t);
}

void TransportHud::addMark(double sec, MarkKind kind, const QString& label) {
    if (kind == MarkKind::Keyframe) m_scrub->addKeyframe(sec);
    else m_scrub->addMark({sec, kind, label});
}

void TransportHud::clearMarks() { m_scrub->clearMarks(); }

void TransportHud::setVolume(double v01) {
    m_vol->setValue(v01);
    updateMuteIcon();
}

double TransportHud::volume() const { return m_vol->value(); }

void TransportHud::setMuted(bool muted) {
    m_muted = muted;
    updateMuteIcon();
}

void TransportHud::updateMuteIcon() {
    const double v = m_vol->value();
    m_mute->setIconName(m_muted || v <= 0.001 ? QStringLiteral("volume-x") : v < 0.5 ? QStringLiteral("volume-1") : QStringLiteral("volume-2"));
    m_mute->setToolTip(m_muted ? tr("Unmute") : tr("Mute"));
    m_mute->setAccessibleName(m_muted ? tr("Unmute") : tr("Mute"));
}

void TransportHud::setFullscreen(bool fs) {
    m_fs->setIconName(fs ? QStringLiteral("minimize") : QStringLiteral("maximize"));
    m_fs->setToolTip(fs ? tr("Exit fullscreen") : tr("Fullscreen"));
    m_fs->setShortcutHint(fs ? QKeySequence(Qt::Key_Escape) : QKeySequence(Qt::Key_F));
}

void TransportHud::setOptionsMenu(QMenu* menu) {
    m_opts->setMenu(menu);
    m_opts->setEnabled(menu != nullptr);
    if (menu) {
        connect(menu, &QMenu::aboutToShow, this, [this] { m_menuOpen = true; wake(); });
        connect(menu, &QMenu::aboutToHide, this, [this] { m_menuOpen = false; updateVisibilityRules(); });
    }
}

void TransportHud::setAutoHide(bool on) {
    m_autoHide = on;
    updateVisibilityRules();
}
