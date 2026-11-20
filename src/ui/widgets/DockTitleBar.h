#pragma once
// DockTitleBar: compact title bar for QDockWidget - title in BodyStrong, a trailing slot for panel actions
// (icon buttons), and a "more" (⋯) menu with Float/Dock and Close. Double-click toggles floating.
//
//   auto* bar = DockTitleBar::install(dock);                // replaces the native title bar
//   bar->addAction(Icons::get("copy"), tr("Copy all"), ...)  // or bar->addActionButton(action)
//   bar->moreMenu()->addAction(...);                          // extra panel-specific menu items (above Float/Close)
//
// The title follows the dock's windowTitle. Dragging the bar moves/undocks the dock as usual.
#include <QWidget>

class QDockWidget;
class QHBoxLayout;
class QLabel;
class QMenu;
class IconButton;

class DockTitleBar : public QWidget {
    Q_OBJECT
public:
    explicit DockTitleBar(QDockWidget* dock);
    static DockTitleBar* install(QDockWidget* dock);

    // Trailing action buttons (shown left of the ⋯ button, in insertion order).
    IconButton* addActionButton(QAction* a, const QString& iconName = {});
    void addTrailingWidget(QWidget* w);
    // Panel-specific items go here; Float/Close are appended after a separator when the menu opens.
    QMenu* moreMenu() const { return m_menu; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;

private:
    void rebuildMenu();
    QDockWidget* m_dock;
    QLabel* m_title = nullptr;
    QHBoxLayout* m_trailing = nullptr;
    IconButton* m_more = nullptr;
    QMenu* m_menu = nullptr;
    QList<QAction*> m_builtin;
};
