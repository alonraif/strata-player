#include "ShortcutsDialog.h"
#include <QAction>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
void collect(QMenu* m, const QString& path, QTreeWidget* tree, QSet<const QAction*>& seen) {
    QTreeWidgetItem* group = nullptr;
    for (QAction* a : m->actions()) {
        if (a->isSeparator()) continue;
        if (a->menu()) { collect(a->menu(), path + " > " + a->menu()->title().remove('&'), tree, seen); continue; }
        if (a->shortcut().isEmpty() || seen.contains(a)) continue;
        seen.insert(a);
        if (!group) {
            group = new QTreeWidgetItem(tree, {path});
            QFont f = group->font(0);
            f.setBold(true);
            group->setFont(0, f);
            group->setFirstColumnSpanned(true);
        }
        QString text = a->text();
        text.remove('&');
        if (a->isCheckable()) text += QObject::tr("  (toggle)");
        new QTreeWidgetItem(group, {text, a->shortcut().toString(QKeySequence::NativeText)});
    }
}
}

ShortcutsDialog::ShortcutsDialog(QMainWindow* mw) : QDialog(mw) {
    setWindowTitle(tr("Keyboard shortcuts"));
    resize(480, 520);
    auto* lay = new QVBoxLayout(this);
    auto* tree = new QTreeWidget;
    tree->setColumnCount(2);
    tree->setHeaderLabels({tr("Action"), tr("Shortcut")});
    tree->setRootIsDecorated(false);
    tree->setAlternatingRowColors(true);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lay->addWidget(tree);
    QSet<const QAction*> seen;
    for (QAction* top : mw->menuBar()->actions())
        if (top->menu()) collect(top->menu(), top->menu()->title().remove('&'), tree, seen);
    auto* mouse = new QTreeWidgetItem(tree, {tr("Mouse")});
    QFont f = mouse->font(0);
    f.setBold(true);
    mouse->setFont(0, f);
    new QTreeWidgetItem(mouse, {tr("Double-click video"), tr("Toggle fullscreen")});
    new QTreeWidgetItem(mouse, {tr("Click seek bar"), tr("Jump to position")});
    tree->expandAll();
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
}
