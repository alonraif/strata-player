#pragma once
// WorkspaceManager: named dock layouts for a QMainWindow ("Watch", "Analyze", ...).
//
// A workspace = QMainWindow::saveState() blob (dock visibility / placement / sizes) + a central page index.
// Built-in workspaces are defined by a builder function that arranges the docks programmatically (no hand-made
// blobs); the user's changes to any workspace are stored in QSettings when switching away / on save(), and
// "Reset" rebuilds the preset. Custom workspaces ("Save workspace as...") snapshot the current layout.
//
//   WorkspaceManager ws(mainWindow, kLayoutVersion);
//   ws.setDocks(docks);                                   // all docks the workspaces may show
//   ws.setPageAccess([]{ return page(); }, [](int p){ setPage(p); });
//   ws.addBuiltin("watch", tr("Watch"), "monitor-play", 0, [&]{ ws.resetDocks(); ws.show(inspector, Qt::RightDockWidgetArea); });
//   ws.activate("watch");
//
// Settings layout (version-scoped, so bumping the layout version discards old states):
//   workspaces/v<N>/current, workspaces/v<N>/state/<id>, workspaces/v<N>/page/<id>,
//   workspaces/v<N>/custom = [ids], workspaces/v<N>/custom/<id>/{name,state,page}
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

class QDockWidget;
class QMainWindow;

class WorkspaceManager : public QObject {
    Q_OBJECT
public:
    WorkspaceManager(QMainWindow* window, int layoutVersion, QObject* parent = nullptr);

    void setDocks(const QList<QDockWidget*>& docks);   // records each dock's current area as its default
    void setPageAccess(std::function<int()> get, std::function<void(int)> set);
    void addBuiltin(const QString& id, const QString& name, const QString& icon, int page, std::function<void()> build);

    QStringList ids() const;          // built-ins (in insertion order), then custom ones
    QStringList builtinIds() const;
    QStringList customIds() const;
    QString name(const QString& id) const;
    QString icon(const QString& id) const;
    bool isBuiltin(const QString& id) const;
    bool contains(const QString& id) const;
    QString current() const { return m_current; }
    QString savedCurrent() const;     // last active workspace from QSettings ("" if none)

    // Store the current layout under the current workspace, then show `id` (its saved state if any, else its
    // preset). Returns false for an unknown id.
    bool activate(const QString& id);
    void saveCurrent();               // persist the current workspace's layout + page
    void resetCurrent();              // forget the user's changes and rebuild the preset / custom snapshot
    QString saveAs(const QString& name);   // new custom workspace from the current layout; returns its id
    void removeCustom(const QString& id);

    // Builder helpers ------------------------------------------------------------------------------
    // Hide every dock and put it back (docked, hidden) in its default area, so builders start clean.
    void resetDocks();
    // Dock `d` in `area` and show it.
    void show(QDockWidget* d, Qt::DockWidgetArea area);
    // Run `fn` once the window is laid out (resizeDocks needs real geometry).
    void afterLayout(std::function<void()> fn);

signals:
    void currentChanged(const QString& id);
    void workspacesChanged();

private:
    struct Def { QString id, name, icon; int page = 0; std::function<void()> build; };
    const Def* def(const QString& id) const;
    QString key(const QString& sub) const;
    void applyPreset(const QString& id);

    QMainWindow* m_win;
    int m_version;
    QList<Def> m_builtins;
    QList<QDockWidget*> m_docks;
    QList<Qt::DockWidgetArea> m_defaultAreas;
    std::function<int()> m_getPage;
    std::function<void(int)> m_setPage;
    QString m_current;
};
