#pragma once
#include <QDialog>

class QMainWindow;

// Lists every keyboard shortcut, read from the main window's menu actions so it never goes stale.
class ShortcutsDialog : public QDialog {
    Q_OBJECT
public:
    explicit ShortcutsDialog(QMainWindow* mw);
};
