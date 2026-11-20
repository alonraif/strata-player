#pragma once
// CommandPalette: Raycast-style Ctrl/Cmd+K popup - search field + fuzzy-filtered, categorised command list.
//
//   auto* pal = new CommandPalette(this);
//   pal->addActions(menuActions, tr("Actions"));                       // live: text/icon/shortcut/enabled
//   pal->addCommand({"theme.dark", tr("Theme: Dark"), tr("Appearance"), Icons::get("moon"), {}, [] { ... }});
//   pal->setProvider([this](CommandPalette* p) { /* add dynamic items (workspaces, recent sources) */ });
//   pal->popup(this);                                                   // centred in the top third of `this`
//
// Keys: Up/Down (PageUp/PageDown/Home/End) move, Enter runs, Esc closes; a click runs too. Matching is a
// subsequence match with word-start / prefix / consecutive bonuses (see CommandPalette::fuzzyScore).
#include <QIcon>
#include <QList>
#include <QPointer>
#include <QWidget>
#include <functional>

class QAction;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;

class CommandPalette : public QWidget {
    Q_OBJECT
public:
    struct Command {
        QString id, title, category;
        QIcon icon;
        QString shortcut;               // native text shown as key caps ("⌘K")
        std::function<void()> run;
        bool enabled = true;
    };

    explicit CommandPalette(QWidget* window);

    void addCommand(const Command& c);
    // Menu / toolbar actions: separators and submenu actions are skipped; title = text without '&', icon,
    // shortcut and enabled state are read each time the palette opens. Duplicates are ignored.
    void addActions(const QList<QAction*>& actions, const QString& category);
    // Called every time the palette opens, after dynamic commands from the previous opening were dropped;
    // use addCommand() inside it.
    void setProvider(std::function<void(CommandPalette*)> provider) { m_provider = std::move(provider); }

    void popup(QWidget* anchor = nullptr);
    void setQuery(const QString& q);
    int visibleCommandCount() const;
    QString currentTitle() const;

    // Subsequence match: returns -1 for no match, else a score (higher is better). `positions` receives the
    // matched character indices of `text`. Empty needle matches with score 0.
    static int fuzzyScore(const QString& needle, const QString& text, QList<int>* positions = nullptr);

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void hideEvent(QHideEvent*) override;

private:
    struct Entry { Command cmd; QPointer<QAction> action; bool dynamic = false; };
    void rebuildList();
    void refreshAction(Entry& e) const;
    void runCurrent();
    void step(int dir);
    void select(int row);
    void relayout();
    void refreshStatic();

    QList<Entry> m_entries;
    std::function<void(CommandPalette*)> m_provider;
    bool m_inProvider = false;
    QWidget* m_panel = nullptr;
    QLineEdit* m_search = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_empty = nullptr;
    QWidget* m_footer = nullptr;
};
