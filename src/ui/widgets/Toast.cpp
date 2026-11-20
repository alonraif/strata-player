#include "Toast.h"
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QVariantAnimation>
#include <algorithm>
#include "theme/Theme.h"

namespace {
constexpr int kMargin = Theme::s4, kGap = Theme::s2, kMaxW = 420;
quint64 gSeq = 0;

Theme::Status statusFor(Chip::Kind k) {
    switch (k) {
    case Chip::Kind::Ok: return Theme::Status::Ok;
    case Chip::Kind::Warn: return Theme::Status::Warn;
    case Chip::Kind::Err: case Chip::Kind::Live: case Chip::Kind::Rec: return Theme::Status::Err;
    case Chip::Kind::Info: case Chip::Kind::Accent: return Theme::Status::Info;
    case Chip::Kind::Neutral: return Theme::Status::Neutral;
    }
    return Theme::Status::Neutral;
}
} // namespace

Toast::Toast(QWidget* window, const QString& text, Chip::Kind kind, const QString& actionText, std::function<void()> action)
    : QWidget(window), m_kind(kind), m_cb(std::move(action)), m_seq(++gSeq) {
    setAttribute(Qt::WA_DeleteOnClose);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    setAccessibleName(text);
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(Theme::s3, Theme::s2, Theme::s3, Theme::s2);
    lay->setSpacing(Theme::s2);
    m_glyph = new QLabel(Theme::statusGlyph(statusFor(kind)));
    m_glyph->setFont(Theme::font(Theme::FontRole::BodyStrong));
    m_text = new QLabel(text);
    m_text->setWordWrap(true);
    m_text->setMaximumWidth(kMaxW - 120);
    m_text->setFont(Theme::font(Theme::FontRole::Body));
    lay->addWidget(m_glyph, 0, Qt::AlignTop);
    lay->addWidget(m_text, 1);
    if (!actionText.isEmpty()) {
        m_action = new QPushButton(actionText);
        m_action->setProperty("variant", "flat");
        m_action->setFocusPolicy(Qt::NoFocus);
        m_action->setCursor(Qt::PointingHandCursor);
        connect(m_action, &QPushButton::clicked, this, [this] { if (m_cb) m_cb(); dismiss(); });
        lay->addWidget(m_action);
    }
    auto colorize = [this] {
        const Theme::Tokens& t = Theme::tok();
        QPalette p = m_text->palette();
        p.setColor(QPalette::WindowText, t.fg);
        m_text->setPalette(p);
        QPalette g = m_glyph->palette();
        g.setColor(QPalette::WindowText, m_kind == Chip::Kind::Neutral ? t.fgMuted : Chip::colors(m_kind).fg);
        if (m_kind == Chip::Kind::Live || m_kind == Chip::Kind::Rec) g.setColor(QPalette::WindowText, t.err);
        m_glyph->setPalette(g);
        if (m_action) {
            m_action->setStyleSheet(QStringLiteral("color:%1;").arg(t.accentFg.name()));
        }
        update();
    };
    colorize();
    connect(&Theme::instance(), &Theme::changed, this, colorize);
    m_fx = new QGraphicsOpacityEffect(this);
    m_fx->setOpacity(0.0);
    setGraphicsEffect(m_fx);
    window->installEventFilter(this);
}

Toast* Toast::show(QWidget* host, const QString& text, Chip::Kind kind, int ms, const QString& actionText,
                   std::function<void()> action) {
    if (!host) return nullptr;
    QWidget* win = host->window();
    auto* t = new Toast(win, text, kind, actionText, std::move(action));
    const auto live = stackOf(win);
    for (int i = 3; i < live.size(); ++i) live[i]->dismiss();   // keep at most 4 (incl. the new one)
    t->adjustSize();
    t->QWidget::show();
    t->raise();
    relayout(win);
    t->fadeTo(1.0);
    if (ms > 0) QTimer::singleShot(ms, t, [t] { t->dismiss(); });
    return t;
}

void Toast::clear(QWidget* host) {
    if (!host) return;
    for (Toast* t : stackOf(host->window())) t->deleteLater();
}

QList<Toast*> Toast::stackOf(QWidget* win) {
    QList<Toast*> s;
    for (Toast* t : win->findChildren<Toast*>(QString(), Qt::FindDirectChildrenOnly))
        if (!t->m_dismissing) s << t;
    std::sort(s.begin(), s.end(), [](Toast* a, Toast* b) { return a->m_seq > b->m_seq; });  // newest first (bottom)
    return s;
}

void Toast::relayout(QWidget* win) {
    int y = win->height() - kMargin;
    for (Toast* t : stackOf(win)) {
        const QSize sz = t->sizeHint().boundedTo(QSize(kMaxW, 400));
        t->resize(sz);
        y -= sz.height();
        t->move(win->width() - kMargin - sz.width(), y);
        t->raise();
        y -= kGap;
    }
}

void Toast::fadeTo(qreal target, std::function<void()> done) {
    if (m_anim) m_anim->stop(), m_anim->deleteLater();
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(m_fx->opacity());
    m_anim->setEndValue(target);
    m_anim->setDuration(180);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { m_fx->setOpacity(v.toReal()); });
    if (done) connect(m_anim, &QVariantAnimation::finished, this, std::move(done));
    m_anim->start();
}

void Toast::dismiss() {
    if (m_dismissing) return;
    m_dismissing = true;
    QWidget* win = parentWidget();
    fadeTo(0.0, [this, win] {
        close();
        if (win) relayout(win);
    });
}

void Toast::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Theme::Tokens& t = Theme::tok();
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), Theme::rLg, Theme::rLg);
    p.fillPath(path, t.dark ? t.bg3 : t.bg2);
    p.setPen(QPen(t.strokeStrong, 1));
    p.drawPath(path);
    // kind accent bar on the left edge
    if (m_kind != Chip::Kind::Neutral) {
        QColor c = Chip::colors(m_kind).fg;
        if (m_kind == Chip::Kind::Live || m_kind == Chip::Kind::Rec) c = t.err;
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(3, 8, 3, height() - 16), 1.5, 1.5);
    }
}

void Toast::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) dismiss();
    QWidget::mouseReleaseEvent(e);
}

bool Toast::eventFilter(QObject* o, QEvent* e) {
    if (o == parentWidget() && e->type() == QEvent::Resize) relayout(parentWidget());
    return QWidget::eventFilter(o, e);
}
