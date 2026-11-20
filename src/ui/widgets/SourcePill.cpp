#include "SourcePill.h"
#include <QComboBox>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QUrl>
#include <QVBoxLayout>
#include "core/Player.h"
#include "theme/Icons.h"
#include "theme/Theme.h"

namespace {
constexpr int kPadX = Theme::s2, kGap = Theme::s2, kMinW = 220, kMaxW = 440;
}

SourcePill::SourcePill(QWidget* parent) : QAbstractButton(parent) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    setAccessibleName(tr("Source"));
    connect(this, &QAbstractButton::clicked, this, &SourcePill::showPopover);
    connect(&Theme::instance(), &Theme::changed, this, [this] { updateGeometry(); update(); });
    setSource({});
}

QString SourcePill::redacted(const QString& url) { return QString::fromStdString(lp::redactUrl(url.toStdString())); }

QString SourcePill::protocol(const QString& url) {
    const QString u = url.trimmed();
    if (u.isEmpty()) return {};
    const int i = u.indexOf(QLatin1String("://"));
    if (i <= 1) return QStringLiteral("FILE");   // also "C:\..." drive letters
    QString s = u.left(i).toUpper();
    if (s == QLatin1String("FILE")) return s;
    if ((s == QLatin1String("HTTP") || s == QLatin1String("HTTPS")) && u.contains(QLatin1String(".m3u8"), Qt::CaseInsensitive))
        return QStringLiteral("HLS");
    return s;
}

QString SourcePill::shortName(const QString& urlIn) {
    const QString url = urlIn.trimmed();
    if (url.isEmpty()) return {};
    const QString proto = protocol(url);
    if (proto == QLatin1String("FILE")) {
        const QString path = url.startsWith(QLatin1String("file://")) ? QUrl(url).toLocalFile() : url;
        const QString n = QFileInfo(path).fileName();
        return n.isEmpty() ? path : n;
    }
    const QString r = redacted(url);
    const QUrl q(r);
    if (q.isValid() && !q.host().isEmpty()) {
        QString s = q.scheme() + QStringLiteral("://") + q.host();
        if (q.port() > 0) s += QLatin1Char(':') + QString::number(q.port());
        else if (proto == QLatin1String("HLS") || proto == QLatin1String("HTTP") || proto == QLatin1String("HTTPS")) {
            const QString f = QFileInfo(q.path()).fileName();
            if (!f.isEmpty()) s += QStringLiteral("/\u2026/") + f;
        }
        return s;
    }
    // ndi://Source Name, udp://@:5000 ...
    QString s = r;
    const int qm = s.indexOf(QLatin1Char('?'));
    if (qm > 0) s = s.left(qm);
    return s;
}

void SourcePill::setSource(const QString& url) {
    m_url = url;
    m_name = url.isEmpty() ? tr("Open a file or stream\u2026") : shortName(url);
    m_proto = protocol(url);
    setToolTip(url.isEmpty() ? tr("Click to enter a stream URL or file path (Ctrl+L)") : redacted(url) + tr("\nClick to change source"));
    setAccessibleDescription(url.isEmpty() ? QString() : redacted(url));
    updateGeometry();
    update();
}

void SourcePill::setState(const QString& text, Chip::Kind kind, const QString& glyph) {
    if (text == m_stateText && kind == m_stateKind && glyph == m_stateGlyph) return;
    m_stateText = text;
    m_stateKind = kind;
    m_stateGlyph = glyph;
    updateGeometry();
    update();
}

void SourcePill::setHistory(const QStringList& realUrls) {
    m_history = realUrls;
    if (m_combo) {
        m_combo->clear();
        for (const auto& u : m_history) m_combo->addItem(redacted(u), u);
        m_combo->setCurrentIndex(-1);
    }
}

QSize SourcePill::sizeHint() const {
    const QFont body = Theme::font(Theme::FontRole::Body);
    const QFontMetrics fm(body);
    int w = kPadX * 2 + Theme::iconSm + kGap + fm.horizontalAdvance(m_name);
    if (!m_proto.isEmpty() && m_proto != QLatin1String("FILE")) w += int(Chip::sizeFor(m_proto, {}, Chip::defaultFont()).width()) + kGap;
    if (!m_stateText.isEmpty()) w += int(Chip::sizeFor(m_stateText, m_stateGlyph, Chip::defaultFont()).width()) + kGap;
    w += 12 + kGap;   // chevron
    return {std::clamp(w, kMinW, kMaxW), Theme::controlHeight + 2};
}

QSize SourcePill::minimumSizeHint() const { return {160, Theme::controlHeight + 2}; }

void SourcePill::enterEvent(QEnterEvent* e) { m_hover = true; update(); QAbstractButton::enterEvent(e); }
void SourcePill::leaveEvent(QEvent* e) { m_hover = false; update(); QAbstractButton::leaveEvent(e); }

void SourcePill::paintEvent(QPaintEvent*) {
    const Theme::Tokens& t = Theme::tok();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath path;
    path.addRoundedRect(r, Theme::rMd + 1, Theme::rMd + 1);
    p.fillPath(path, isDown() ? t.bg4 : m_hover ? t.bg3 : t.bg2);
    p.setPen(QPen(hasFocus() ? t.accent : t.stroke, hasFocus() ? 2 : 1));
    p.drawPath(path);

    qreal x = r.left() + kPadX;
    const qreal cy = r.center().y();
    const QString icon = m_url.isEmpty() ? QStringLiteral("link") : m_proto == QLatin1String("FILE") ? QStringLiteral("file-video") : QStringLiteral("radio");
    p.drawPixmap(QPointF(x, cy - Theme::iconSm / 2.0), Icons::pixmap(icon, Theme::iconSm, m_url.isEmpty() ? t.fgDim : t.fgMuted, devicePixelRatioF()));
    x += Theme::iconSm + kGap;

    const QFont cf = Chip::defaultFont();
    if (!m_proto.isEmpty() && m_proto != QLatin1String("FILE")) {   // files: the state chip already says FILE
        const QSizeF s = Chip::sizeFor(m_proto, {}, cf);
        Chip::paintIn(p, QRectF(QPointF(x, cy - s.height() / 2), s), m_proto, Chip::Kind::Neutral, {}, false, cf);
        x += s.width() + kGap;
    }
    // right side: chevron + state chip, then the name elided into what remains
    qreal right = r.right() - kPadX;
    p.drawPixmap(QPointF(right - 12, cy - 6), Icons::pixmap(QStringLiteral("chevron-down"), 12, t.fgMuted, devicePixelRatioF()));
    right -= 12 + kGap;
    if (!m_stateText.isEmpty()) {
        const QSizeF s = Chip::sizeFor(m_stateText, m_stateGlyph, cf);
        Chip::paintIn(p, QRectF(QPointF(right - s.width(), cy - s.height() / 2), s), m_stateText, m_stateKind, m_stateGlyph, false, cf);
        right -= s.width() + kGap;
    }
    const QFont body = Theme::font(Theme::FontRole::Body);
    p.setFont(body);
    p.setPen(m_url.isEmpty() ? t.fgMuted : t.fg);
    const QFontMetricsF fm(body);
    const QString name = fm.elidedText(m_name, Qt::ElideMiddle, std::max<qreal>(0, right - x));
    p.drawText(QRectF(x, r.top(), right - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft, name);
}

QString SourcePill::comboUrl() const {
    if (!m_combo) return {};
    const QString s = m_combo->currentText().trimmed();
    const int i = m_combo->findText(s);
    if (i >= 0 && m_combo->itemData(i).isValid()) return m_combo->itemData(i).toString();
    return s;
}

void SourcePill::buildPopover() {
    m_pop = new QFrame(this, Qt::Popup);
    m_pop->setObjectName(QStringLiteral("sourcePopover"));
    m_pop->setAttribute(Qt::WA_StyledBackground);
    auto restyle = [this] {
        const Theme::Tokens& t = Theme::tok();
        m_pop->setStyleSheet(QStringLiteral("#sourcePopover { background: %1; border: 1px solid %2; border-radius: %3px; }")
                                 .arg(t.bg2.name(), t.strokeStrong.name()).arg(Theme::rLg));
    };
    restyle();
    connect(&Theme::instance(), &Theme::changed, m_pop, restyle);
    auto* v = new QVBoxLayout(m_pop);
    v->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    v->setSpacing(Theme::s2);
    auto* title = new QLabel(tr("Open source"));
    title->setFont(Theme::font(Theme::FontRole::BodyStrong));
    auto* hint = new QLabel(tr("File path or URL: srt://, udp://, rtp://, rtmp://, rtsp://, https://\u2026.m3u8, ndi://"));
    hint->setProperty("role", "caption");
    hint->setWordWrap(true);
    m_combo = new QComboBox;
    m_combo->setEditable(true);
    m_combo->setInsertPolicy(QComboBox::NoInsert);
    m_combo->setMinimumWidth(460);
    m_combo->lineEdit()->setPlaceholderText(tr("Paste a URL or path, Enter to open"));
    m_combo->lineEdit()->setClearButtonEnabled(true);
    m_combo->setAccessibleName(tr("Source URL"));
    for (const auto& u : m_history) m_combo->addItem(redacted(u), u);
    m_combo->setCurrentIndex(-1);
    auto* row = new QHBoxLayout;
    row->setSpacing(Theme::s2);
    auto* more = new QPushButton(tr("More options\u2026"));
    more->setProperty("variant", "flat");
    more->setToolTip(tr("Protocol presets, latency, passphrase, listener mode\u2026"));
    auto* open = new QPushButton(tr("Open"));
    open->setProperty("variant", "primary");
    open->setDefault(true);
    row->addWidget(more);
    row->addStretch(1);
    row->addWidget(open);
    v->addWidget(title);
    v->addWidget(m_combo);
    v->addWidget(hint);
    v->addLayout(row);

    auto doOpen = [this] {
        const QString u = comboUrl();
        if (u.isEmpty()) return;
        m_pop->hide();
        emit openRequested(u);
    };
    connect(m_combo->lineEdit(), &QLineEdit::returnPressed, this, doOpen);
    connect(m_combo, qOverload<int>(&QComboBox::activated), this, doOpen);
    connect(open, &QPushButton::clicked, this, doOpen);
    connect(more, &QPushButton::clicked, this, [this] {
        const QString u = comboUrl();
        m_pop->hide();
        emit moreOptionsRequested(u);
    });
}

void SourcePill::showPopover() {
    if (!m_pop) buildPopover();
    m_combo->setEditText(m_url.isEmpty() ? QString() : redacted(m_url));
    // keep the real URL reachable when the text is the redacted current source
    if (!m_url.isEmpty() && m_combo->findText(redacted(m_url)) < 0) m_combo->insertItem(0, redacted(m_url), m_url);
    m_pop->adjustSize();
    QPoint pos = mapToGlobal(QPoint(0, height() + Theme::s1));
    if (QScreen* s = screen()) {
        const QRect g = s->availableGeometry();
        pos.setX(std::clamp(pos.x(), g.left() + 4, std::max(g.left() + 4, g.right() - m_pop->width() - 4)));
    }
    m_pop->move(pos);
    m_pop->show();
    m_combo->lineEdit()->selectAll();
    m_combo->setFocus(Qt::PopupFocusReason);
}
