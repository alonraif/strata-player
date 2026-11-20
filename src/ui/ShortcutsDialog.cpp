#include "ShortcutsDialog.h"
#include <QAction>
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QScrollArea>
#include <QSet>
#include <QVBoxLayout>
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/KeyCap.h"

namespace {
struct Item { QString label; QStringList keys; QString native; };   // native: a shortcut string to split, else keys
struct Group { QString title; QList<Item> items; };

void collect(QMenu* m, QList<Item>& out, QSet<const QAction*>& seen) {
    for (QAction* a : m->actions()) {
        if (a->isSeparator()) continue;
        if (a->menu()) { collect(a->menu(), out, seen); continue; }
        if (a->shortcut().isEmpty() || seen.contains(a)) continue;
        seen.insert(a);
        QString text = a->text();
        text.remove('&');
        if (text.endsWith(QStringLiteral("…"))) text.chop(1);
        out.append({text, {}, a->shortcut().toString(QKeySequence::NativeText)});
    }
}

QWidget* makeRow(const Item& it, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(Theme::s3);
    auto* t = new QLabel(it.label);
    t->setMinimumHeight(Theme::controlHeight);
    l->addWidget(t, 1);
    if (!it.native.isEmpty()) l->addWidget(KeyCap::sequence(it.native, w));
    else {
        auto* box = new QWidget(w);
        auto* bl = new QHBoxLayout(box);
        bl->setContentsMargins(0, 0, 0, 0);
        bl->setSpacing(Theme::s1);
        for (const QString& k : it.keys) bl->addWidget(new KeyCap(k, box));
        l->addWidget(box);
    }
    return w;
}
}

ShortcutsDialog::ShortcutsDialog(QMainWindow* mw) : QDialog(mw) {
    setWindowTitle(tr("Keyboard shortcuts"));
    resize(560, 640);
    setMinimumSize(420, 360);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(Theme::s5, Theme::s4, Theme::s5, Theme::s4);
    root->setSpacing(Theme::s3);

    auto* title = new QLabel(tr("Keyboard shortcuts"));
    title->setProperty("role", "title");
    root->addWidget(title);
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search shortcuts"));
    m_search->setClearButtonEnabled(true);
    m_search->setAccessibleName(tr("Search shortcuts"));
    m_search->setMinimumHeight(Theme::controlHeight);
    root->addWidget(m_search);

    // ---- groups
    QList<Group> groups;
    QSet<const QAction*> seen;
    for (QAction* top : mw->menuBar()->actions()) {
        if (!top->menu()) continue;
        Group g{top->menu()->title().remove('&'), {}};
        collect(top->menu(), g.items, seen);
        if (!g.items.isEmpty()) groups << g;
    }
    groups << Group{tr("Multiviewer"), {
        {tr("Play / pause all tiles"), {QStringLiteral("Space")}, {}},
        {tr("Select tile 1 to 4 (audio follows the selection)"), {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4")}, {}},
        {tr("Fullscreen"), {QStringLiteral("F")}, {}},
        {tr("Leave solo or fullscreen"), {QStringLiteral("Esc")}, {}},
        {tr("Solo a tile"), {tr("Double-click")}, {}}}};
    groups << Group{tr("Timeline"), {
        {tr("Zoom in / out"), {QStringLiteral("+"), QStringLiteral("-")}, {}},
        {tr("Zoom at the pointer"), {tr("Scroll")}, {}},
        {tr("Pan left / right"), {QStringLiteral("←"), QStringLiteral("→")}, {}},
        {tr("Reset view"), {QStringLiteral("0")}, {}}}};
    groups << Group{tr("Mouse and gestures"), {
        {tr("Toggle fullscreen"), {tr("Double-click video")}, {}},
        {tr("Jump to a position"), {tr("Click seek bar")}, {}},
        {tr("Open a file or stream URL"), {tr("Drop on window")}, {}}}};

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* host = new QWidget;
    auto* hl = new QVBoxLayout(host);
    hl->setContentsMargins(0, 0, Theme::s2, 0);
    hl->setSpacing(Theme::s3);
    for (const Group& g : groups) {
        auto* card = new QFrame;
        card->setProperty("surface", "panel");
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(Theme::s4, Theme::s3, Theme::s4, Theme::s2);
        cl->setSpacing(0);
        auto* gt = new QLabel(g.title.toUpper());
        gt->setProperty("role", "caption");
        QFont f = gt->font();
        f.setWeight(QFont::DemiBold);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
        gt->setFont(f);
        cl->addWidget(gt);
        cl->addSpacing(Theme::s1);
        Card c{card, {}};
        for (const Item& it : g.items) {
            QWidget* r = makeRow(it, card);
            cl->addWidget(r);
            c.rows.append({r, (it.label + ' ' + g.title + ' ' + it.keys.join(' ') + ' ' + it.native).toLower()});
        }
        hl->addWidget(card);
        m_cards.append(c);
    }
    m_none = new QLabel(tr("No shortcuts match"));
    m_none->setAlignment(Qt::AlignCenter);
    m_none->setProperty("role", "muted");
    m_none->hide();
    hl->addWidget(m_none);
    hl->addStretch(1);
    scroll->setWidget(host);
    root->addWidget(scroll, 1);

    connect(m_search, &QLineEdit::textChanged, this, &ShortcutsDialog::setFilter);
    m_search->setFocus();
}

void ShortcutsDialog::setFilter(const QString& text) {
    const QStringList terms = text.toLower().split(' ', Qt::SkipEmptyParts);
    bool any = false;
    for (Card& c : m_cards) {
        int vis = 0;
        for (Row& r : c.rows) {
            bool ok = true;
            for (const QString& t : terms) if (!r.haystack.contains(t)) { ok = false; break; }
            r.w->setVisible(ok);
            vis += ok;
        }
        c.w->setVisible(vis > 0);
        any = any || vis > 0;
    }
    m_none->setVisible(!any);
    if (m_search->text() != text) m_search->setText(text);
}
