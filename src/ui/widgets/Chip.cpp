#include "Chip.h"
#include <QEnterEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include "theme/Icons.h"
#include "theme/Theme.h"

namespace {
constexpr qreal kPadX = 8, kPadY = 3, kGap = 5;
}

Chip::Colors Chip::colors(Kind k, bool onVideo) {
    const Theme::Tokens& t = onVideo ? Theme::plotTokens() : Theme::tok();
    const QColor base = onVideo ? Theme::scrim(1) : t.bg2;
    const double a = onVideo ? 0.0 : (t.dark ? 0.20 : 0.12);
    auto tinted = [&](const QColor& c) -> Colors {
        if (onVideo) { QColor b = c; b.setAlpha(150); return {Theme::scrim(0.67), c, b}; }
        QColor b = c; b.setAlphaF(0.45f);
        return {Theme::mix(base, c, a), c, b};
    };
    switch (k) {
    case Kind::Neutral:
        if (onVideo) return {Theme::scrim(0.63), Theme::onVideo(), Theme::onVideo(0.16)};
        return {t.bg3, t.fgMuted, t.stroke};
    case Kind::Accent: return tinted(t.accentFg);
    case Kind::Ok: return tinted(t.ok);
    case Kind::Warn: return tinted(t.warn);
    case Kind::Err: return tinted(t.err);
    case Kind::Info: return tinted(t.info);
    case Kind::Live: return {t.live, QColor(Qt::white), t.live};
    case Kind::Rec: return {t.rec, QColor(Qt::white), t.rec};
    }
    return {t.bg3, t.fgMuted, t.stroke};
}

QFont Chip::defaultFont() {
    QFont f = Theme::font(Theme::FontRole::Caption);
    f.setWeight(QFont::DemiBold);
    return f;
}

Chip::Chip(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::NoFocus);
    connect(&Theme::instance(), &Theme::changed, this, [this] { refresh(); });
}

Chip::Chip(const QString& text, Kind kind, QWidget* parent) : Chip(parent) {
    m_text = text;
    m_kind = kind;
    setAccessibleName(text);
}

void Chip::refresh() { updateGeometry(); update(); }

void Chip::setText(const QString& t) {
    if (t == m_text) return;
    m_text = t;
    setAccessibleName(t);
    refresh();
}

void Chip::setKind(Kind k) { if (k != m_kind) { m_kind = k; update(); } }
// Early returns: the health strip calls these at 10 Hz; refresh() requests a relayout of the window.
void Chip::setGlyph(const QString& g) { if (g == m_glyph && m_icon.isEmpty()) return; m_glyph = g; m_icon.clear(); refresh(); }
void Chip::setIconName(const QString& n) { if (n == m_icon && m_glyph.isEmpty()) return; m_icon = n; m_glyph.clear(); refresh(); }

void Chip::setClickable(bool on) {
    m_clickable = on;
    setFocusPolicy(on ? Qt::TabFocus : Qt::NoFocus);
    setCursor(on ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

QSizeF Chip::sizeFor(const QString& text, const QString& glyph, const QFont& font, bool hasIcon) {
    QFontMetricsF fm(font);
    qreal w = kPadX * 2 + fm.horizontalAdvance(text);
    if (hasIcon) w += fm.height() * 0.9 + (text.isEmpty() ? 0 : kGap);
    else if (!glyph.isEmpty()) w += fm.horizontalAdvance(glyph) + (text.isEmpty() ? 0 : kGap);
    return {std::ceil(w), std::ceil(fm.height() + kPadY * 2)};
}

void Chip::paintIn(QPainter& p, const QRectF& r, const QString& text, Kind kind, const QString& glyph, bool onVideo,
                   const QFont& font, const QString& iconName, bool hover) {
    Colors c = colors(kind, onVideo);
    if (hover) c.bg = c.bg.lighter(Theme::tok().dark ? 125 : 96);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal rad = std::min<qreal>(Theme::rSm + 2, r.height() / 2);
    QPainterPath path;
    path.addRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), rad, rad);
    p.fillPath(path, c.bg);
    p.setPen(QPen(c.border, 1));
    p.drawPath(path);
    p.setFont(font);
    QFontMetricsF fm(font);
    const QSizeF content = sizeFor(text, glyph, font, !iconName.isEmpty()) - QSizeF(kPadX * 2, kPadY * 2);
    qreal x = r.left() + (r.width() - content.width()) / 2;
    const qreal baseline = r.top() + (r.height() - fm.height()) / 2 + fm.ascent();
    p.setPen(c.fg);
    if (!iconName.isEmpty()) {
        const int px = int(std::round(fm.height() * 0.9));
        const QPixmap pm = Icons::pixmap(iconName, px, c.fg, p.device() ? p.device()->devicePixelRatioF() : 1.0);
        p.drawPixmap(QPointF(x, r.top() + (r.height() - px) / 2), pm);
        x += px + (text.isEmpty() ? 0 : kGap);
    } else if (!glyph.isEmpty()) {
        p.drawText(QPointF(x, baseline), glyph);
        x += fm.horizontalAdvance(glyph) + (text.isEmpty() ? 0 : kGap);
    }
    p.drawText(QPointF(x, baseline), text);
    p.restore();
}

QRectF Chip::paint(QPainter& p, const QPointF& topLeft, const QString& text, Kind kind, const QString& glyph, bool onVideo,
                   const QFont* font, const QString& iconName) {
    const QFont f = font ? *font : defaultFont();
    const QRectF r(topLeft, sizeFor(text, glyph, f, !iconName.isEmpty()));
    paintIn(p, r, text, kind, glyph, onVideo, f, iconName);
    return r;
}

QSize Chip::sizeHint() const {
    return sizeFor(m_text, m_glyph, defaultFont(), !m_icon.isEmpty()).toSize();
}

void Chip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRectF r = QRectF(rect());
    paintIn(p, r, m_text, m_kind, m_glyph, false, defaultFont(), m_icon, m_clickable && m_hover);
    if (hasFocus()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Theme::tok().accent, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(1, 1, -1, -1), Theme::rSm + 1, Theme::rSm + 1);
    }
}

void Chip::enterEvent(QEnterEvent* e) { m_hover = true; update(); QWidget::enterEvent(e); }
void Chip::leaveEvent(QEvent* e) { m_hover = false; update(); QWidget::leaveEvent(e); }

void Chip::mouseReleaseEvent(QMouseEvent* e) {
    if (m_clickable && e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) emit clicked();
    QWidget::mouseReleaseEvent(e);
}

void Chip::keyPressEvent(QKeyEvent* e) {
    if (m_clickable && (e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) {
        emit clicked();
        return;
    }
    QWidget::keyPressEvent(e);
}
