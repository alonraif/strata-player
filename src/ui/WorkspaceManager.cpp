#include "WorkspaceManager.h"
#include <QDockWidget>
#include <QMainWindow>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>

WorkspaceManager::WorkspaceManager(QMainWindow* window, int layoutVersion, QObject* parent)
    : QObject(parent ? parent : window), m_win(window), m_version(layoutVersion) {}

QString WorkspaceManager::key(const QString& sub) const { return QStringLiteral("workspaces/v%1/%2").arg(m_version).arg(sub); }

void WorkspaceManager::setDocks(const QList<QDockWidget*>& docks) {
    m_docks = docks;
    m_defaultAreas.clear();
    for (QDockWidget* d : docks) {
        Qt::DockWidgetArea a = m_win->dockWidgetArea(d);
        m_defaultAreas << (a == Qt::NoDockWidgetArea ? Qt::RightDockWidgetArea : a);
    }
}

void WorkspaceManager::setPageAccess(std::function<int()> get, std::function<void(int)> set) {
    m_getPage = std::move(get);
    m_setPage = std::move(set);
}

void WorkspaceManager::addBuiltin(const QString& id, const QString& name, const QString& icon, int page, std::function<void()> build) {
    m_builtins.push_back({id, name, icon, page, std::move(build)});
    emit workspacesChanged();
}

QStringList WorkspaceManager::builtinIds() const {
    QStringList l;
    for (const Def& d : m_builtins) l << d.id;
    return l;
}

QStringList WorkspaceManager::customIds() const { return QSettings().value(key(QStringLiteral("custom"))).toStringList(); }

QStringList WorkspaceManager::ids() const { return builtinIds() + customIds(); }

const WorkspaceManager::Def* WorkspaceManager::def(const QString& id) const {
    for (const Def& d : m_builtins)
        if (d.id == id) return &d;
    return nullptr;
}

bool WorkspaceManager::isBuiltin(const QString& id) const { return def(id) != nullptr; }
bool WorkspaceManager::contains(const QString& id) const { return isBuiltin(id) || customIds().contains(id); }

QString WorkspaceManager::name(const QString& id) const {
    if (const Def* d = def(id)) return d->name;
    return QSettings().value(key(QStringLiteral("custom/%1/name").arg(id)), id).toString();
}

QString WorkspaceManager::icon(const QString& id) const {
    if (const Def* d = def(id)) return d->icon;
    return QStringLiteral("layout-dashboard");
}

QString WorkspaceManager::savedCurrent() const { return QSettings().value(key(QStringLiteral("current"))).toString(); }

void WorkspaceManager::saveCurrent() {
    if (m_current.isEmpty()) return;
    QSettings s;
    s.setValue(key(QStringLiteral("state/%1").arg(m_current)), m_win->saveState(m_version));
    if (m_getPage) s.setValue(key(QStringLiteral("page/%1").arg(m_current)), m_getPage());
    s.setValue(key(QStringLiteral("current")), m_current);
}

void WorkspaceManager::resetDocks() {
    for (int i = 0; i < m_docks.size(); ++i) {
        QDockWidget* d = m_docks[i];
        d->setFloating(false);
        m_win->removeDockWidget(d);
        m_win->addDockWidget(m_defaultAreas[i], d);
        d->hide();
    }
}

void WorkspaceManager::show(QDockWidget* d, Qt::DockWidgetArea area) {
    m_win->removeDockWidget(d);
    m_win->addDockWidget(area, d);
    d->setFloating(false);
    d->show();
}

void WorkspaceManager::afterLayout(std::function<void()> fn) {
    // Run now (works once shown) and again after the event loop has laid the window out.
    fn();
    QPointer<QMainWindow> w(m_win);
    QTimer::singleShot(0, m_win, [w, fn] { if (w) fn(); });
}

void WorkspaceManager::applyPreset(const QString& id) {
    if (const Def* d = def(id)) {
        if (d->build) d->build();
        if (m_setPage) m_setPage(d->page);
        return;
    }
    QSettings s;
    const QByteArray st = s.value(key(QStringLiteral("custom/%1/state").arg(id))).toByteArray();
    if (!st.isEmpty()) m_win->restoreState(st, m_version);
    if (m_setPage) m_setPage(s.value(key(QStringLiteral("custom/%1/page").arg(id)), 0).toInt());
}

bool WorkspaceManager::activate(const QString& id) {
    if (!contains(id)) return false;
    if (!m_current.isEmpty() && m_current != id) saveCurrent();
    m_current = id;
    QSettings s;
    const QByteArray st = s.value(key(QStringLiteral("state/%1").arg(id))).toByteArray();
    if (st.isEmpty() || !m_win->restoreState(st, m_version)) {
        applyPreset(id);
    } else if (m_setPage) {
        const int fallback = def(id) ? def(id)->page : 0;
        m_setPage(s.value(key(QStringLiteral("page/%1").arg(id)), fallback).toInt());
    }
    s.setValue(key(QStringLiteral("current")), id);
    emit currentChanged(id);
    return true;
}

void WorkspaceManager::resetCurrent() {
    if (m_current.isEmpty()) return;
    QSettings s;
    s.remove(key(QStringLiteral("state/%1").arg(m_current)));
    s.remove(key(QStringLiteral("page/%1").arg(m_current)));
    applyPreset(m_current);
    emit currentChanged(m_current);
}

QString WorkspaceManager::saveAs(const QString& nm) {
    const QString n = nm.trimmed();
    if (n.isEmpty()) return {};
    QString base = n.toLower();
    base.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    base = QStringLiteral("custom-") + base;
    QStringList custom = customIds();
    QString id = base;
    for (int i = 2; custom.contains(id) && name(id) != n; ++i) id = base + QString::number(i);
    QSettings s;
    if (!custom.contains(id)) { custom << id; s.setValue(key(QStringLiteral("custom")), custom); }
    s.setValue(key(QStringLiteral("custom/%1/name").arg(id)), n);
    s.setValue(key(QStringLiteral("custom/%1/state").arg(id)), m_win->saveState(m_version));
    s.setValue(key(QStringLiteral("custom/%1/page").arg(id)), m_getPage ? m_getPage() : 0);
    s.remove(key(QStringLiteral("state/%1").arg(id)));
    m_current = id;
    s.setValue(key(QStringLiteral("current")), id);
    emit workspacesChanged();
    emit currentChanged(id);
    return id;
}

void WorkspaceManager::removeCustom(const QString& id) {
    if (isBuiltin(id)) return;
    QSettings s;
    QStringList custom = customIds();
    custom.removeAll(id);
    s.setValue(key(QStringLiteral("custom")), custom);
    s.remove(key(QStringLiteral("custom/%1").arg(id)));
    s.remove(key(QStringLiteral("state/%1").arg(id)));
    s.remove(key(QStringLiteral("page/%1").arg(id)));
    emit workspacesChanged();
    if (m_current == id && !m_builtins.isEmpty()) { m_current.clear(); activate(m_builtins.first().id); }
}
