#pragma once
#include <QDialog>

class QMainWindow;
class QLineEdit;
class QLabel;
class QVBoxLayout;

// Searchable keyboard cheat sheet. Groups (one card per menu) are generated from the main window's menu
// actions so they never go stale; the multiviewer, timeline and mouse gestures that have no menu entry are a
// static list below them. Key combinations are drawn as "kbd" key caps.
class ShortcutsDialog : public QDialog {
    Q_OBJECT
public:
    explicit ShortcutsDialog(QMainWindow* mw);
    void setFilter(const QString& text);   // also used by the self test
private:
    struct Row { QWidget* w; QString haystack; };
    struct Card { QWidget* w; QList<Row> rows; };
    QList<Card> m_cards;
    QLabel* m_none = nullptr;
    QLineEdit* m_search = nullptr;
};
