#pragma once
// IconButton: a flat QToolButton with a themed Lucide icon (18 px), a 28 px hit target, and a tooltip that
// automatically includes the keyboard shortcut ("Play (Space)").
//
//   auto* b = new IconButton("camera", tr("Snapshot"), this);
//   b->setShortcutHint(QKeySequence("S"));             // tooltip: "Snapshot (S)"
//   auto* p = new IconButton("play", {}, this); p->setAction(m_actPlay);   // text/shortcut/checked from action
//
// Checkable buttons (setCheckable(true)) render the icon in the accent colour when on (QSS tint + icon engine).
#include <QKeySequence>
#include <QToolButton>
#include "theme/Icons.h"

class IconButton : public QToolButton {
    Q_OBJECT
public:
    explicit IconButton(QWidget* parent = nullptr);
    IconButton(const QString& iconName, const QString& toolTip, QWidget* parent = nullptr);

    QString iconName() const { return m_iconName; }
    void setIconName(const QString& name);
    void setIconRole(Icons::Role role);
    // Use an action (QToolButton::setDefaultAction). If the action has no icon, this button's icon is given
    // to it. The tooltip shows the action's tool tip/text plus its shortcut.
    void setAction(QAction* a);
    // Shortcut shown in the tooltip when no action is set (or the action has no shortcut).
    void setShortcutHint(const QKeySequence& ks);
    // "Text (Shortcut)" in the platform's native shortcut notation; text mnemonics (&) are stripped.
    static QString tooltipWithShortcut(const QString& text, const QKeySequence& ks);
    QString fullToolTip() const;

    QSize sizeHint() const override;

protected:
    bool event(QEvent* e) override;

private:
    void applyIcon();
    QString m_iconName;
    Icons::Role m_role = Icons::Role::Normal;
    QKeySequence m_hint;
};
