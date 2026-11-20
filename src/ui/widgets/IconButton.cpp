#include "IconButton.h"
#include <QAction>
#include <QHelpEvent>
#include <QToolTip>
#include "theme/Theme.h"

IconButton::IconButton(QWidget* parent) : QToolButton(parent) {
    setAutoRaise(true);
    setIconSize(QSize(Theme::iconMd, Theme::iconMd));
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::PointingHandCursor);
    // Icons re-render themselves (themed icon engine); only the size hint may change with fonts.
    connect(&Theme::instance(), &Theme::changed, this, [this] { update(); });
}

IconButton::IconButton(const QString& iconName, const QString& toolTip, QWidget* parent) : IconButton(parent) {
    setToolTip(toolTip);
    setAccessibleName(toolTip);
    setIconName(iconName);
}

void IconButton::setIconName(const QString& name) {
    m_iconName = name;
    applyIcon();
}

void IconButton::setIconRole(Icons::Role role) {
    m_role = role;
    applyIcon();
}

void IconButton::applyIcon() {
    if (m_iconName.isEmpty()) return;
    const QIcon ic = Icons::get(m_iconName, m_role);
    setIcon(ic);
    if (QAction* a = defaultAction()) a->setIcon(ic);
}

void IconButton::setAction(QAction* a) {
    if (a && a->icon().isNull() && !m_iconName.isEmpty()) a->setIcon(Icons::get(m_iconName, m_role));
    setDefaultAction(a);
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    if (a && accessibleName().isEmpty()) setAccessibleName(QString(a->text()).remove(QLatin1Char('&')));
}

void IconButton::setShortcutHint(const QKeySequence& ks) { m_hint = ks; }

QString IconButton::tooltipWithShortcut(const QString& text, const QKeySequence& ks) {
    QString t = text;
    t.remove(QLatin1Char('&'));
    if (t.endsWith(QLatin1String("..."))) t.chop(3);
    if (ks.isEmpty()) return t;
    const QString k = ks.toString(QKeySequence::NativeText);
    return t.isEmpty() ? k : QStringLiteral("%1 (%2)").arg(t, k);
}

QString IconButton::fullToolTip() const {
    QString text = toolTip();
    QKeySequence ks = m_hint;
    if (QAction* a = defaultAction()) {
        if (text.isEmpty() || text == a->text()) text = a->toolTip().isEmpty() ? a->text() : a->toolTip();
        if (!a->shortcut().isEmpty()) ks = a->shortcut();
    }
    // Qt sets the action's tool tip to "Text" by default; don't double the shortcut if already present.
    if (!ks.isEmpty() && text.contains(ks.toString(QKeySequence::NativeText))) return text;
    return tooltipWithShortcut(text, ks);
}

bool IconButton::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        const QString t = fullToolTip();
        if (t.isEmpty()) { QToolTip::hideText(); e->ignore(); }
        else QToolTip::showText(he->globalPos(), t, this);
        return true;
    }
    return QToolButton::event(e);
}

QSize IconButton::sizeHint() const {
    QSize s = QToolButton::sizeHint();
    return s.expandedTo(QSize(Theme::controlHeight, Theme::controlHeight));
}
