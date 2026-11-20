#include "EmptyState.h"
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include "theme/Icons.h"
#include "theme/Theme.h"

EmptyState::EmptyState(QWidget* parent) : QWidget(parent) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(Theme::s5, Theme::s5, Theme::s5, Theme::s5);
    v->setSpacing(Theme::s2);
    v->addStretch(1);
    m_icon = new QLabel;
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setFixedHeight(48);
    m_title = new QLabel;
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setWordWrap(true);
    m_sub = new QLabel;
    m_sub->setAlignment(Qt::AlignCenter);
    m_sub->setWordWrap(true);
    m_sub->setProperty("role", "muted");
    m_sub->hide();
    m_btn = new QPushButton;
    m_btn->setProperty("variant", "primary");
    m_btn->hide();
    connect(m_btn, &QPushButton::clicked, this, [this] { if (m_cb) m_cb(); emit actionTriggered(); });
    v->addWidget(m_icon);
    v->addSpacing(Theme::s1);
    v->addWidget(m_title);
    v->addWidget(m_sub);
    v->addSpacing(Theme::s2);
    v->addWidget(m_btn, 0, Qt::AlignHCenter);
    v->addStretch(1);
    auto applyFonts = [this] {
        m_title->setFont(Theme::font(Theme::FontRole::Title));
        refreshIcon();
    };
    applyFonts();
    connect(&Theme::instance(), &Theme::changed, this, applyFonts);
}

EmptyState::EmptyState(const QString& iconName, const QString& title, const QString& subtitle, QWidget* parent)
    : EmptyState(parent) {
    setIconName(iconName);
    setTitle(title);
    setSubtitle(subtitle);
}

void EmptyState::setIconName(const QString& name) { m_iconName = name; refreshIcon(); }

void EmptyState::refreshIcon() {
    if (m_iconName.isEmpty()) { m_icon->clear(); m_icon->hide(); return; }
    m_icon->setPixmap(Icons::pixmap(m_iconName, 48, Theme::tok().fgDim, devicePixelRatioF()));
    m_icon->show();
}

void EmptyState::setTitle(const QString& t) { m_title->setText(t); setAccessibleName(t); }

void EmptyState::setSubtitle(const QString& s) {
    m_sub->setText(s);
    m_sub->setVisible(!s.isEmpty());
    setAccessibleDescription(s);
}

void EmptyState::setAction(const QString& text, std::function<void()> cb) {
    m_cb = std::move(cb);
    m_btn->setText(text);
    m_btn->setVisible(!text.isEmpty());
}
