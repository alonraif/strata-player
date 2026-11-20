#include "DockTitleBar.h"
#include <QAction>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include "IconButton.h"
#include "theme/Theme.h"

DockTitleBar::DockTitleBar(QDockWidget* dock) : QWidget(dock), m_dock(dock) {
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(Theme::s2 + 2, 2, Theme::s1, 2);
    lay->setSpacing(2);
    m_title = new QLabel(dock->windowTitle());
    m_title->setFont(Theme::font(Theme::FontRole::BodyStrong));
    m_title->setTextInteractionFlags(Qt::NoTextInteraction);
    lay->addWidget(m_title, 1);
    m_trailing = new QHBoxLayout;
    m_trailing->setSpacing(0);
    lay->addLayout(m_trailing);
    m_more = new IconButton("ellipsis", tr("More"), this);
    m_more->setIconRole(Icons::Role::Muted);
    m_more->setIconSize(QSize(Theme::iconSm, Theme::iconSm));
    m_more->setPopupMode(QToolButton::InstantPopup);
    m_more->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0; }"));
    m_menu = new QMenu(this);
    m_more->setMenu(m_menu);
    lay->addWidget(m_more);
    connect(m_menu, &QMenu::aboutToShow, this, &DockTitleBar::rebuildMenu);
    connect(dock, &QDockWidget::windowTitleChanged, this, [this](const QString& t) { m_title->setText(t); });
    connect(&Theme::instance(), &Theme::changed, this, [this] { m_title->setFont(Theme::font(Theme::FontRole::BodyStrong)); update(); });
    setAccessibleName(dock->windowTitle());
}

DockTitleBar* DockTitleBar::install(QDockWidget* dock) {
    if (!dock) return nullptr;
    if (auto* existing = qobject_cast<DockTitleBar*>(dock->titleBarWidget())) return existing;
    auto* bar = new DockTitleBar(dock);
    dock->setTitleBarWidget(bar);
    return bar;
}

IconButton* DockTitleBar::addActionButton(QAction* a, const QString& iconName) {
    auto* b = new IconButton(iconName, {}, this);
    b->setIconRole(Icons::Role::Muted);
    b->setIconSize(QSize(Theme::iconSm, Theme::iconSm));
    b->setAction(a);
    m_trailing->addWidget(b);
    return b;
}

void DockTitleBar::addTrailingWidget(QWidget* w) { m_trailing->addWidget(w); }

void DockTitleBar::rebuildMenu() {
    for (QAction* a : std::as_const(m_builtin)) { m_menu->removeAction(a); a->deleteLater(); }
    m_builtin.clear();
    if (!m_menu->actions().isEmpty()) m_builtin << m_menu->addSeparator();
    const auto f = m_dock->features();
    if (f & QDockWidget::DockWidgetFloatable) {
        QAction* fl = m_menu->addAction(m_dock->isFloating() ? tr("Dock") : tr("Float"));
        connect(fl, &QAction::triggered, m_dock, [d = m_dock] { d->setFloating(!d->isFloating()); });
        m_builtin << fl;
    }
    if (f & QDockWidget::DockWidgetClosable) {
        QAction* cl = m_menu->addAction(tr("Close"));
        connect(cl, &QAction::triggered, m_dock, &QDockWidget::close);
        m_builtin << cl;
    }
}

QSize DockTitleBar::sizeHint() const {
    QSize s = QWidget::sizeHint();
    s.setHeight(std::max(s.height(), Theme::controlHeight + 4));
    return s;
}

QSize DockTitleBar::minimumSizeHint() const {
    return QSize(60, Theme::controlHeight + 4);
}

void DockTitleBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const Theme::Tokens& t = Theme::tok();
    p.fillRect(rect(), t.bg2);
    p.setPen(t.stroke);
    p.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
}

void DockTitleBar::mouseDoubleClickEvent(QMouseEvent*) {
    if (m_dock->features() & QDockWidget::DockWidgetFloatable) m_dock->setFloating(!m_dock->isFloating());
}
