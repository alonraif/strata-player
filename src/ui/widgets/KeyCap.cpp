#include "KeyCap.h"
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include "theme/Theme.h"

namespace {
QFont capFont() {
    QFont f = Theme::font(Theme::FontRole::Mono, -1.5);
    f.setWeight(QFont::DemiBold);
    return f;
}
}

KeyCap::KeyCap(const QString& text, QWidget* parent) : QWidget(parent), m_text(text) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(text);
    connect(&Theme::instance(), &Theme::changed, this, [this] { updateGeometry(); update(); });
}

void KeyCap::setText(const QString& t) { m_text = t; setAccessibleName(t); updateGeometry(); update(); }

int KeyCap::capWidth(const QString& text) {
    const QFontMetrics fm(capFont());
    return qMax(20, fm.horizontalAdvance(text) + 12);
}

QSize KeyCap::sizeHint() const { return {capWidth(m_text), 20}; }

void KeyCap::paintCap(QPainter& p, const QRect& rect, const QString& text, bool dim) {
    const auto& t = Theme::tok();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(t.stroke);   // a faint lower edge gives the cap its "key" depth
    p.drawRoundedRect(r, Theme::rSm, Theme::rSm);
    p.setBrush(t.bg3);
    p.setPen(QPen(t.stroke, 1));
    p.drawRoundedRect(r.adjusted(0, 0, 0, -1), Theme::rSm, Theme::rSm);
    p.setFont(capFont());
    p.setPen(dim ? t.fgMuted : t.fg);
    p.drawText(r.adjusted(0, 0, 0, -1), Qt::AlignCenter, text);
    p.restore();
}

void KeyCap::paintEvent(QPaintEvent*) {
    QPainter p(this);
    paintCap(p, rect(), m_text);
}

QStringList KeyCap::split(const QString& s) {
    QStringList out;
    if (s.contains('+') && s.size() > 1) {
        QStringList parts = s.split('+');
        // "Ctrl++" => ["Ctrl", "", ""]: the empty tail is a literal plus
        for (int i = 0; i < parts.size(); ++i) {
            if (parts[i].isEmpty()) { if (i == parts.size() - 1 || (i + 1 < parts.size() && parts[i + 1].isEmpty())) { if (out.isEmpty() || out.last() != "+") out << "+"; } continue; }
            out << parts[i];
        }
        return out;
    }
    static const QString mods = QStringLiteral("⌃⌥⇧⌘");
    int i = 0;
    while (i < s.size() && mods.contains(s[i])) out << QString(s[i++]);
    const QString rest = s.mid(i);
    if (!rest.isEmpty()) out << rest;
    return out;
}

QWidget* KeyCap::sequence(const QString& nativeText, QWidget* parent) {
    auto* w = new QWidget(parent);
    w->setAttribute(Qt::WA_TranslucentBackground);
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(Theme::s1);
    for (const QString& k : split(nativeText)) l->addWidget(new KeyCap(k, w));
    w->setAccessibleName(nativeText);
    return w;
}
