#include "CommandPalette.h"
#include <QAction>
#include <QApplication>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QScreen>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include "KeyCap.h"
#include "theme/Icons.h"
#include "theme/Theme.h"

namespace {
constexpr int kShadow = 20;          // transparent margin around the panel for the drop shadow
constexpr int kWidth = 640;
constexpr int kSearchH = 52;
constexpr int kRowH = 36;
constexpr int kHeaderH = 28;
constexpr int kMaxListH = 8 * kRowH + 12;
constexpr int kFooterH = 32;
constexpr int kMaxResults = 60;

enum Roles { RoleHeader = Qt::UserRole + 1, RoleShortcut, RoleMatches, RoleEnabled };

class Delegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& i) const override {
        return {0, i.data(RoleHeader).toBool() ? kHeaderH : kRowH};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& i) const override {
        const auto& t = Theme::tok();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (i.data(RoleHeader).toBool()) {
            QFont f = Theme::font(Theme::FontRole::Caption);
            f.setWeight(QFont::DemiBold);
            p->setFont(f);
            p->setPen(t.fgDim);
            p->drawText(opt.rect.adjusted(20, 6, -20, 0), Qt::AlignVCenter | Qt::AlignLeft, i.data().toString().toUpper());
            p->restore();
            return;
        }
        const bool enabled = i.data(RoleEnabled).toBool();
        const QRect row = opt.rect.adjusted(8, 1, -8, -1);
        const bool sel = opt.state & QStyle::State_Selected;
        if (sel) {
            p->setPen(Qt::NoPen);
            p->setBrush(Theme::mix(t.bg2, t.accent, t.dark ? 0.24 : 0.16));
            p->drawRoundedRect(row, Theme::rMd, Theme::rMd);
        }
        // icon
        const QIcon ic = i.data(Qt::DecorationRole).value<QIcon>();
        const QRect ir(row.left() + 10, row.center().y() - 9, 18, 18);
        if (!ic.isNull()) ic.paint(p, ir, Qt::AlignCenter, enabled ? (sel ? QIcon::Active : QIcon::Normal) : QIcon::Disabled);
        // shortcut caps (right aligned)
        int right = row.right() - 10;
        const QString sc = i.data(RoleShortcut).toString();
        if (!sc.isEmpty()) {
            const QStringList keys = KeyCap::split(sc);
            for (int k = keys.size() - 1; k >= 0; --k) {
                const int w = KeyCap::capWidth(keys[k]);
                KeyCap::paintCap(*p, QRect(right - w + 1, row.center().y() - 10, w, 20), keys[k], !enabled);
                right -= w + 4;
            }
            right -= 8;
        }
        // title with highlighted match characters
        const QString title = i.data().toString();
        const QList<int> m = i.data(RoleMatches).value<QList<int>>();
        QFont f = Theme::font(Theme::FontRole::Body, 0.5);
        QFont fb = f;
        fb.setWeight(QFont::Bold);
        const QRect tr(ir.right() + 12, row.top(), qMax(10, right - (ir.right() + 12)), row.height());
        QFontMetrics fm(f), fmb(fb);
        int x = tr.left();
        const QColor base = enabled ? t.fg : t.fgDim;
        const QColor hi = enabled ? t.accentFg : t.fgDim;
        const int baseline = tr.center().y() + (fm.ascent() - fm.descent()) / 2;
        for (int c = 0; c < title.size(); ++c) {
            const bool hit = m.contains(c);
            const QFontMetrics& use = hit ? fmb : fm;
            const int w = use.horizontalAdvance(title[c]);
            if (x + w > tr.right() - 10) { p->setFont(f); p->setPen(base); p->drawText(x, baseline, QStringLiteral("…")); break; }
            p->setFont(hit ? fb : f);
            p->setPen(hit ? hi : base);
            p->drawText(x, baseline, QString(title[c]));
            x += w;
        }
        p->restore();
    }
};

class Sep : public QWidget {
public:
    explicit Sep(QWidget* p) : QWidget(p) { setFixedHeight(1); }
protected:
    void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Theme::tok().stroke); }
};
} // namespace

// ---- fuzzy matching ---------------------------------------------------------------------------------

int CommandPalette::fuzzyScore(const QString& needleIn, const QString& text, QList<int>* positions) {
    if (positions) positions->clear();
    QString needle;
    for (QChar c : needleIn) if (!c.isSpace()) needle += c.toLower();
    if (needle.isEmpty()) return 0;
    const int n = needle.size(), m = text.size();
    if (n > m) return -1;
    const QString low = text.toLower();
    auto isWordStart = [&](int j) {
        if (j == 0) return true;
        const QChar p = text[j - 1], c = text[j];
        return !p.isLetterOrNumber() || (p.isLower() && c.isUpper());
    };
    constexpr double NEG = -1e9;
    std::vector<std::vector<double>> s(size_t(n), std::vector<double>(size_t(m), NEG));
    std::vector<std::vector<int>> from(size_t(n), std::vector<int>(size_t(m), -1));
    for (int i = 0; i < n; ++i) {
        for (int j = i; j < m; ++j) {
            if (low[j] != needle[i]) continue;
            double base = 1.0 + (isWordStart(j) ? 8.0 : 0.0);
            if (i == 0) {
                s[size_t(i)][size_t(j)] = base + (j == 0 ? 10.0 : 0.0) - 0.5 * std::min(j, 10);
                continue;
            }
            double best = NEG;
            int bk = -1;
            for (int k = i - 1; k < j; ++k) {
                const double prev = s[size_t(i - 1)][size_t(k)];
                if (prev <= NEG / 2) continue;
                const double gap = (k == j - 1) ? 8.0 : -std::min(8.0, 1.0 * (j - k - 1));
                if (prev + gap > best) { best = prev + gap; bk = k; }
            }
            if (bk >= 0) { s[size_t(i)][size_t(j)] = best + base; from[size_t(i)][size_t(j)] = bk; }
        }
    }
    double best = NEG;
    int bj = -1;
    for (int j = 0; j < m; ++j)
        if (s[size_t(n - 1)][size_t(j)] > best) { best = s[size_t(n - 1)][size_t(j)]; bj = j; }
    if (bj < 0) return -1;
    if (positions) {
        QList<int> pos;
        for (int i = n - 1, j = bj; i >= 0; --i) { pos.prepend(j); j = from[size_t(i)][size_t(j)]; }
        *positions = pos;
    }
    return int(std::lround(best * 10.0 - (m - n) * 0.2));
}

// ---- widget -----------------------------------------------------------------------------------------

CommandPalette::CommandPalette(QWidget* window) : QWidget(window, Qt::Popup | Qt::FramelessWindowHint) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating, false);
    setAccessibleName(tr("Command palette"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(kShadow, kShadow, kShadow, kShadow);
    outer->setSpacing(0);

    auto* srow = new QWidget;
    srow->setFixedHeight(kSearchH);
    auto* sl = new QHBoxLayout(srow);
    sl->setContentsMargins(20, 0, 20, 0);
    sl->setSpacing(Theme::s3);
    auto* sic = new QLabel;
    sic->setFixedSize(20, 20);
    sic->setPixmap(Icons::pixmap(QStringLiteral("search"), 20, Theme::tok().fgMuted));
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Type a command, workspace or source…"));
    m_search->setAccessibleName(tr("Search commands"));
    m_search->setFont(Theme::font(Theme::FontRole::Title));
    m_search->setStyleSheet(QStringLiteral("QLineEdit, QLineEdit:hover, QLineEdit:focus { border: none; background: transparent; padding: 0; }"));
    m_search->installEventFilter(this);
    sl->addWidget(sic);
    sl->addWidget(m_search, 1);
    outer->addWidget(srow);
    outer->addWidget(new Sep(this));

    m_list = new QListWidget;
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setStyleSheet(QStringLiteral("QListWidget { background: transparent; border: none; outline: 0; } QListWidget::item { border: none; background: transparent; }"));
    m_list->setItemDelegate(new Delegate(m_list));
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setMouseTracking(true);
    m_list->viewport()->setMouseTracking(true);
    m_list->viewport()->installEventFilter(this);
    m_list->setAccessibleName(tr("Results"));
    outer->addWidget(m_list);

    m_empty = new QLabel;
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setProperty("role", "muted");
    m_empty->setFixedHeight(96);
    m_empty->hide();
    outer->addWidget(m_empty);

    outer->addWidget(new Sep(this));
    m_footer = new QWidget;
    m_footer->setFixedHeight(kFooterH);
    auto* fl = new QHBoxLayout(m_footer);
    fl->setContentsMargins(20, 0, 20, 0);
    fl->setSpacing(Theme::s2);
    auto hint = [&](const QString& keys, const QString& text) {
        fl->addWidget(KeyCap::sequence(keys, m_footer));
        auto* l = new QLabel(text);
        l->setProperty("role", "caption");
        fl->addWidget(l);
        fl->addSpacing(Theme::s2);
    };
    hint(QStringLiteral("↑ ↓").replace(' ', QString()), tr("navigate"));
    hint(QStringLiteral("↵"), tr("run"));
    hint(QStringLiteral("Esc"), tr("close"));
    fl->addStretch(1);
    outer->addWidget(m_footer);

    connect(m_search, &QLineEdit::textChanged, this, [this] { rebuildList(); });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        if (it && (it->flags() & Qt::ItemIsSelectable)) { m_list->setCurrentItem(it); runCurrent(); }
    });
    connect(&Theme::instance(), &Theme::changed, this, [this, sic] {
        sic->setPixmap(Icons::pixmap(QStringLiteral("search"), 20, Theme::tok().fgMuted));
        update();
    });
    setFixedWidth(kWidth + 2 * kShadow);
}

void CommandPalette::addCommand(const Command& c) {
    Entry e;
    e.cmd = c;
    e.dynamic = m_inProvider;
    m_entries.append(e);
}

void CommandPalette::addActions(const QList<QAction*>& actions, const QString& category) {
    for (QAction* a : actions) {
        if (!a || a->isSeparator() || a->menu()) continue;
        bool dup = false;
        for (const Entry& e : m_entries) if (e.action == a) { dup = true; break; }
        if (dup) continue;
        Entry e;
        e.action = a;
        e.cmd.category = category;
        e.dynamic = m_inProvider;
        m_entries.append(e);
    }
}

void CommandPalette::refreshAction(Entry& e) const {
    QAction* a = e.action;
    if (!a) return;
    QString t = a->text();
    t.remove('&');
    if (t.endsWith(QStringLiteral("…"))) t.chop(1);
    if (t.endsWith(QLatin1String("..."))) t.chop(3);
    e.cmd.title = t.trimmed();
    e.cmd.icon = a->icon();
    e.cmd.shortcut = a->shortcut().isEmpty() ? QString() : a->shortcut().toString(QKeySequence::NativeText);
    e.cmd.enabled = a->isEnabled() && a->isVisible();
    e.cmd.run = [a] { if (a) a->trigger(); };
}

void CommandPalette::refreshStatic() {
    for (Entry& e : m_entries) refreshAction(e);
}

void CommandPalette::rebuildList() {
    struct Hit { int idx, score; QList<int> pos; };
    const QString q = m_search->text().trimmed();
    QList<Hit> hits;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        if (e.cmd.title.isEmpty()) continue;
        if (e.action && !e.action->isVisible()) continue;
        Hit h{i, 0, {}};
        if (!q.isEmpty()) {
            h.score = fuzzyScore(q, e.cmd.title, &h.pos);
            if (h.score < 0) continue;
        }
        hits.append(h);
    }
    // category order: first appearance (empty query) or best score (query)
    QStringList cats;
    QHash<QString, int> bestScore;
    for (const Hit& h : hits) {
        const QString c = m_entries[h.idx].cmd.category;
        if (!cats.contains(c)) cats << c;
        bestScore[c] = std::max(bestScore.value(c, -1000000), h.score);
    }
    if (!q.isEmpty())
        std::stable_sort(cats.begin(), cats.end(), [&](const QString& a, const QString& b) { return bestScore[a] > bestScore[b]; });

    m_list->clear();
    int shown = 0;
    QListWidgetItem* first = nullptr;
    for (const QString& c : cats) {
        QList<Hit> inCat;
        for (const Hit& h : hits) if (m_entries[h.idx].cmd.category == c) inCat << h;
        if (!q.isEmpty()) std::stable_sort(inCat.begin(), inCat.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
        if (shown >= kMaxResults) break;
        auto* head = new QListWidgetItem(c, m_list);
        head->setData(RoleHeader, true);
        head->setFlags(Qt::ItemIsEnabled);
        for (const Hit& h : inCat) {
            if (shown++ >= kMaxResults) break;
            const Entry& e = m_entries[h.idx];
            auto* it = new QListWidgetItem(e.cmd.icon, e.cmd.title, m_list);
            it->setData(RoleHeader, false);
            it->setData(RoleShortcut, e.cmd.shortcut);
            it->setData(RoleMatches, QVariant::fromValue(h.pos));
            it->setData(RoleEnabled, e.cmd.enabled);
            it->setData(Qt::UserRole, h.idx);
            it->setFlags(e.cmd.enabled ? (Qt::ItemIsEnabled | Qt::ItemIsSelectable) : Qt::NoItemFlags);
            if (e.cmd.enabled && !first) first = it;
        }
    }
    if (first) m_list->setCurrentItem(first);
    const bool none = shown == 0;
    m_empty->setVisible(none);
    m_list->setVisible(!none);
    if (none) m_empty->setText(q.isEmpty() ? tr("No commands") : tr("No results for “%1”").arg(q));
    relayout();
}

void CommandPalette::relayout() {
    int h = 0;
    for (int i = 0; i < m_list->count(); ++i) h += m_list->item(i)->data(RoleHeader).toBool() ? kHeaderH : kRowH;
    m_list->setFixedHeight(std::min(h + 8, kMaxListH));
    layout()->activate();
    setFixedHeight(layout()->sizeHint().height());
}

void CommandPalette::popup(QWidget* anchor) {
    QWidget* w = anchor ? anchor->window() : parentWidget();
    // drop dynamic entries from the previous opening, then ask the provider again
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return e.dynamic; }), m_entries.end());
    if (m_provider) { m_inProvider = true; m_provider(this); m_inProvider = false; }
    refreshStatic();
    m_search->clear();
    rebuildList();
    const QRect g = w ? QRect(w->mapToGlobal(QPoint(0, 0)), w->size()) : QGuiApplication::primaryScreen()->availableGeometry();
    const int x = g.center().x() - width() / 2;
    const int y = g.top() + int(g.height() * 0.16) - kShadow;
    move(x, std::max(g.top() - kShadow + 8, y));
    show();
    raise();
    m_search->setFocus();
}

void CommandPalette::setQuery(const QString& q) { m_search->setText(q); }
int CommandPalette::visibleCommandCount() const {
    int n = 0;
    for (int i = 0; i < m_list->count(); ++i) if (!m_list->item(i)->data(RoleHeader).toBool()) ++n;
    return n;
}
QString CommandPalette::currentTitle() const { return m_list->currentItem() ? m_list->currentItem()->text() : QString(); }

void CommandPalette::paintEvent(QPaintEvent*) {
    const auto& t = Theme::tok();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF panel = QRectF(rect()).adjusted(kShadow, kShadow, -kShadow, -kShadow);
    // soft shadow: stacked translucent rounded rects
    for (int i = 0; i < kShadow; ++i) {
        const double k = double(kShadow - i) / kShadow;
        QColor c(0, 0, 0, int((t.dark ? 70 : 38) * k * k * 0.5));
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(panel.adjusted(-i, -i + 6, i, i + 6), Theme::rLg + i, Theme::rLg + i);
    }
    p.setBrush(t.bg2);
    p.setPen(QPen(t.strokeStrong, 1));
    p.drawRoundedRect(panel.adjusted(0.5, 0.5, -0.5, -0.5), Theme::rLg, Theme::rLg);
}

void CommandPalette::hideEvent(QHideEvent*) { m_search->clear(); }

void CommandPalette::select(int row) {
    if (row >= 0 && row < m_list->count()) {
        m_list->setCurrentRow(row);
        m_list->scrollToItem(m_list->item(row));
        // keep the section header visible when moving to the first item of a group
        if (row > 0 && m_list->item(row - 1)->data(RoleHeader).toBool()) m_list->scrollToItem(m_list->item(row - 1));
    }
}

void CommandPalette::step(int dir) {
    int row = m_list->currentRow();
    for (int i = row + dir; i >= 0 && i < m_list->count(); i += dir) {
        if (m_list->item(i)->flags() & Qt::ItemIsSelectable) { select(i); return; }
    }
}

void CommandPalette::runCurrent() {
    QListWidgetItem* it = m_list->currentItem();
    if (!it || !(it->flags() & Qt::ItemIsSelectable)) return;
    const int idx = it->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_entries.size()) return;
    auto fn = m_entries[idx].cmd.run;
    hide();
    if (fn) QTimer::singleShot(0, qApp, fn);   // after the popup is gone, so dialogs/menus get focus
}

bool CommandPalette::eventFilter(QObject* o, QEvent* e) {
    if (!m_list) return false;   // still constructing
    if (o == m_search && e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        switch (k->key()) {
        case Qt::Key_Down: step(1); return true;
        case Qt::Key_Up: step(-1); return true;
        case Qt::Key_PageDown: for (int i = 0; i < 6; ++i) step(1); return true;
        case Qt::Key_PageUp: for (int i = 0; i < 6; ++i) step(-1); return true;
        case Qt::Key_Return: case Qt::Key_Enter: runCurrent(); return true;
        case Qt::Key_Escape: hide(); return true;
        case Qt::Key_N: if (k->modifiers() & Qt::ControlModifier) { step(1); return true; } break;
        case Qt::Key_P: if (k->modifiers() & Qt::ControlModifier) { step(-1); return true; } break;
        default: break;
        }
    } else if (o == m_list->viewport() && e->type() == QEvent::MouseMove) {
        auto* me = static_cast<QMouseEvent*>(e);
        if (QListWidgetItem* it = m_list->itemAt(me->position().toPoint()))
            if ((it->flags() & Qt::ItemIsSelectable) && it != m_list->currentItem()) m_list->setCurrentItem(it);
    }
    return QWidget::eventFilter(o, e);
}

void CommandPalette::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) { hide(); return; }
    QWidget::keyPressEvent(e);
}
