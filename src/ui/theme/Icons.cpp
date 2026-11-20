#include "Icons.h"
#include "Theme.h"
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QScreen>
#include <QSvgRenderer>
#include <cmath>

namespace {

// Requested name -> canonical file in :/icons (Lucide renames + the names used in the design plan).
const QHash<QString, QString>& aliases() {
    static const QHash<QString, QString> m = {
        {"more-horizontal", "ellipsis"},
        {"check-circle-2", "circle-check"},
        {"check-circle", "circle-check"},
        {"alert-triangle", "triangle-exclamation-point"},
        {"triangle-alert", "triangle-exclamation-point"},
        {"x-circle", "circle-x"},
        {"octagon-alert", "octagon-exclamation-point"},
        {"alert-octagon", "octagon-exclamation-point"},
        {"bar-chart-3", "chart-column"},
        {"git-commit", "git-commit-horizontal"},
        {"keyframe", "git-commit-horizontal"},
        {"filter", "funnel"},
        {"waves", "audio-waveform"},
        {"history", "rotate-ccw-clock"},
        {"file-video", "file-video-camera"},
        {"stop", "square"},
        {"rec", "circle"},
        {"live", "radio"},
    };
    return m;
}

QHash<QString, QByteArray>& svgCache() { static QHash<QString, QByteArray> c; return c; }
QHash<QString, QPixmap>& pixCache() { static QHash<QString, QPixmap> c; return c; }

void hookTheme() {
    static bool hooked = false;
    if (hooked) return;
    hooked = true;
    QObject::connect(&Theme::instance(), &Theme::changed, [] { Icons::clearCache(); });
}

QByteArray svgData(const QString& canonical) {
    auto& c = svgCache();
    auto it = c.find(canonical);
    if (it != c.end()) return *it;
    QFile f(QStringLiteral(":/icons/%1.svg").arg(canonical));
    QByteArray d;
    if (f.open(QIODevice::ReadOnly)) d = f.readAll();
    c.insert(canonical, d);
    return d;
}

QPixmap render(const QString& canonical, int px, const QColor& color, qreal dpr) {
    if (canonical.isEmpty() || px <= 0) return {};
    hookTheme();
    const QString key = QStringLiteral("%1|%2|%3|%4").arg(canonical).arg(px).arg(color.rgba(), 8, 16).arg(dpr);
    auto& pc = pixCache();
    if (auto it = pc.constFind(key); it != pc.constEnd()) return *it;
    QByteArray svg = svgData(canonical);
    if (svg.isEmpty()) return {};
    svg.replace("currentColor", color.name(QColor::HexRgb).toLatin1());
    // Lucide is drawn on a 24 grid with 2 px strokes; at small sizes slightly lighter strokes read cleaner.
    if (px <= 18) svg.replace("stroke-width=\"2\"", "stroke-width=\"1.85\"");
    QSvgRenderer r(svg);
    const int dev = int(std::ceil(px * dpr));
    QImage img(dev, dev, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(color.alphaF());
        r.render(&p, QRectF(0, 0, dev, dev));
    }
    QPixmap pm = QPixmap::fromImage(std::move(img));
    pm.setDevicePixelRatio(dpr);
    if (pc.size() > 2000) pc.clear();
    pc.insert(key, pm);
    return pm;
}

class ThemedIconEngine : public QIconEngine {
public:
    ThemedIconEngine(QString canonical, Icons::Role role) : m_name(std::move(canonical)), m_role(role) {}
    QIconEngine* clone() const override { return new ThemedIconEngine(m_name, m_role); }
    QString key() const override { return QStringLiteral("liveu-themed"); }
    bool isNull() override { return m_name.isEmpty(); }
    QString iconName() override { return m_name; }

    QColor colorFor(QIcon::Mode mode, QIcon::State state) const {
        const Theme::Tokens& t = Theme::tok();
        if (mode == QIcon::Disabled) return m_role == Icons::Role::OnVideo ? QColor(255, 255, 255, 110) : t.fgDim;
        const bool fixedRole = m_role != Icons::Role::Normal && m_role != Icons::Role::Muted;
        if (!fixedRole && (mode == QIcon::Selected || state == QIcon::On)) return t.accentFg;
        if (m_role == Icons::Role::Muted && mode == QIcon::Active) return t.fg;
        return Icons::roleColor(m_role);
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : qreal(1);
        const int px = std::min(rect.width(), rect.height());
        const QPixmap pm = render(m_name, px, colorFor(mode, state), dpr);
        if (pm.isNull()) return;
        painter->drawPixmap(QRect(rect.x() + (rect.width() - px) / 2, rect.y() + (rect.height() - px) / 2, px, px), pm);
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        const int px = std::min(size.width(), size.height());
        return render(m_name, px, colorFor(mode, state), scale > 0 ? scale : 1.0);
    }
    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override {
        const int px = std::min(size.width(), size.height());
        return QSize(px, px);
    }
    QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override {
        return {QSize(16, 16), QSize(18, 18), QSize(20, 20), QSize(24, 24), QSize(32, 32), QSize(48, 48)};
    }

private:
    QString m_name;
    Icons::Role m_role;
};

} // namespace

namespace Icons {

QString resolve(const QString& name) {
    // Cached: called per paint (e.g. per video frame by overlay chips); the qrc set never changes at runtime.
    static QHash<QString, QString> cache;
    if (auto it = cache.constFind(name); it != cache.constEnd()) return *it;
    QString n = aliases().value(name, name);
    if (QFile::exists(QStringLiteral(":/icons/%1.svg").arg(n))) { cache.insert(name, n); return n; }
    cache.insert(name, QString());
    static QHash<QString, bool> warned;
    if (!warned.contains(name)) { warned.insert(name, true); qWarning("Icons: unknown icon '%s'", qPrintable(name)); }
    return {};
}

QStringList available() {
    QStringList out;
    for (const QString& f : QDir(QStringLiteral(":/icons")).entryList({QStringLiteral("*.svg")}, QDir::Files))
        out << f.chopped(4);
    return out;
}

QColor roleColor(Role role) {
    const Theme::Tokens& t = Theme::tok();
    switch (role) {
    case Role::Normal: return t.fg;
    case Role::Muted: return t.fgMuted;
    case Role::Accent: return t.accentFg;
    case Role::OnAccent: return t.onAccent;
    case Role::Ok: return t.ok;
    case Role::Warn: return t.warn;
    case Role::Err: return t.err;
    case Role::Info: return t.info;
    case Role::OnVideo: return QColor(0xf2, 0xf4, 0xf7);
    }
    return t.fg;
}

QIcon get(const QString& name, Role role) {
    const QString c = resolve(name);
    if (c.isEmpty()) return {};
    return QIcon(new ThemedIconEngine(c, role));
}

QPixmap pixmap(const QString& name, int px, const QColor& color, qreal dpr) {
    if (dpr <= 0) dpr = (qGuiApp && qGuiApp->primaryScreen()) ? qGuiApp->primaryScreen()->devicePixelRatio() : 1.0;
    return render(resolve(name), px, color, dpr);
}

void clearCache() { pixCache().clear(); }

} // namespace Icons
