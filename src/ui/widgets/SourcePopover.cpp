#include "SourcePopover.h"
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include "SettingsDialog.h"
#include "SourcePill.h"
#include "core/NdiLib.h"
#include "theme/Icons.h"
#include "theme/Theme.h"

namespace {
constexpr int kShadow = 16;        // transparent margin for the drop shadow
constexpr int kPanelW = 560;       // panel width (clamped to the screen)
constexpr int kRowH = 44;
constexpr int kMaxRows = 6;
constexpr int kMaxNdiRows = 4;
constexpr int kPad = Theme::s4;

enum Roles { RoleUrl = Qt::UserRole + 1, RoleName, RoleDetail, RoleFile, RoleCurrent, RoleSearch, RoleIcon };

QString detailFor(const QString& url) {
    if (SourcePill::protocol(url) == QLatin1String("FILE")) {
        const QString path = url.startsWith(QLatin1String("file://")) ? QUrl(url).toLocalFile() : url;
        QString dir = QDir::toNativeSeparators(QFileInfo(path).absolutePath());
        const QString home = QDir::toNativeSeparators(QDir::homePath());
        if (dir == home || dir.startsWith(home + QDir::separator())) dir = QStringLiteral("~") + dir.mid(home.size());
        return dir;
    }
    return SourcePill::redacted(url);
}

class RowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {0, kRowH}; }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& i) const override {
        const auto& t = Theme::tok();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect row = opt.rect.adjusted(0, 1, 0, -1);
        const bool sel = opt.state & QStyle::State_Selected;
        const bool hover = opt.state & QStyle::State_MouseOver;
        if (sel || hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(sel ? Theme::mix(t.bg2, t.accent, t.dark ? 0.24 : 0.16) : t.bg3);
            p->drawRoundedRect(row, Theme::rMd, Theme::rMd);
        }
        const bool file = i.data(RoleFile).toBool();
        const bool current = i.data(RoleCurrent).toBool();
        const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
        const int ix = row.left() + Theme::s2;
        p->drawPixmap(QPoint(ix, row.center().y() - Theme::iconSm / 2),
                      Icons::pixmap(!i.data(RoleIcon).toString().isEmpty() ? i.data(RoleIcon).toString()
                                    : file ? QStringLiteral("file-video") : QStringLiteral("radio"), Theme::iconSm,
                                    current ? t.accentFg : t.fgMuted, dpr));
        int right = row.right() - Theme::s2;
        if (current) {
            QFont cf = Theme::font(Theme::FontRole::Caption);
            cf.setWeight(QFont::DemiBold);
            p->setFont(cf);
            p->setPen(t.accentFg);
            const QString tag = SourcePopover::tr("Playing");
            const int w = QFontMetrics(cf).horizontalAdvance(tag);
            p->drawText(QRect(right - w, row.top(), w, row.height()), Qt::AlignVCenter | Qt::AlignRight, tag);
            right -= w + Theme::s3;
        }
        const int tx = ix + Theme::iconSm + Theme::s3;
        const int tw = std::max(10, right - tx);
        const QFont nf = Theme::font(Theme::FontRole::Body);
        const QFont df = Theme::font(Theme::FontRole::Caption);
        const QFontMetrics nfm(nf), dfm(df);
        const int gap = 2;
        const int top = row.center().y() - (nfm.height() + gap + dfm.height()) / 2;
        p->setFont(nf);
        p->setPen(t.fg);
        p->drawText(QRect(tx, top, tw, nfm.height()), Qt::AlignVCenter | Qt::AlignLeft,
                    nfm.elidedText(i.data(RoleName).toString(), Qt::ElideMiddle, tw));
        p->setFont(df);
        p->setPen(t.fgMuted);
        p->drawText(QRect(tx, top + nfm.height() + gap, tw, dfm.height()), Qt::AlignVCenter | Qt::AlignLeft,
                    dfm.elidedText(i.data(RoleDetail).toString(), Qt::ElideMiddle, tw));
        p->restore();
    }
};

QPushButton* linkButton(const QString& icon, const QString& text, QWidget* parent) {
    auto* b = new QPushButton(Icons::get(icon), text, parent);
    b->setProperty("variant", "flat");
    b->setCursor(Qt::PointingHandCursor);
    b->setIconSize(QSize(Theme::iconSm, Theme::iconSm));
    return b;
}
}   // namespace

SourcePopover::SourcePopover(QWidget* parent) : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint) {
    setObjectName(QStringLiteral("sourcePopover"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAccessibleName(tr("Open source"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(kShadow + kPad, kShadow + kPad - 2, kShadow + kPad, kShadow + Theme::s2);
    outer->setSpacing(Theme::s2);

    auto* title = new QLabel(tr("Open source"));
    title->setFont(Theme::font(Theme::FontRole::BodyStrong));
    outer->addWidget(title);

    auto* fieldRow = new QHBoxLayout;
    fieldRow->setSpacing(Theme::s2);
    m_edit = new QLineEdit;
    m_edit->setPlaceholderText(tr("Paste a URL or file path"));
    // own clear action: macOS' native clear pixmap sits off-centre under the app stylesheet
    QAction* clear = m_edit->addAction(Icons::get(QStringLiteral("x"), Icons::Role::Muted), QLineEdit::TrailingPosition);
    clear->setToolTip(tr("Clear"));
    clear->setVisible(false);
    connect(clear, &QAction::triggered, this, [this] { m_edit->clear(); applyFilter({}); m_edit->setFocus(); });
    connect(m_edit, &QLineEdit::textChanged, clear, [clear](const QString& t) { clear->setVisible(!t.isEmpty()); });
    m_edit->setAccessibleName(tr("Source URL"));
    m_edit->installEventFilter(this);
    m_openBtn = new QPushButton(tr("Open"));
    m_openBtn->setProperty("variant", "primary");
    m_openBtn->setAutoDefault(false);
    fieldRow->addWidget(m_edit, 1);
    fieldRow->addWidget(m_openBtn);
    outer->addLayout(fieldRow);

    auto* hint = new QLabel(tr("srt://  udp://  rtp://  rtmp://  rtsp://  https://….m3u8  ndi://  or a local file"));
    hint->setProperty("role", "caption");
    outer->addWidget(hint);

    outer->addSpacing(Theme::s1);
    auto* recentRow = new QHBoxLayout;
    recentRow->setContentsMargins(0, 0, 0, 0);
    m_recentHeader = new QLabel(tr("RECENT"));
    QFont hf = Theme::font(Theme::FontRole::Caption);
    hf.setWeight(QFont::DemiBold);
    m_recentHeader->setFont(hf);
    m_recentHeader->setProperty("role", "dim");
    m_clearBtn = new QPushButton(tr("Clear"));
    m_clearBtn->setProperty("variant", "flat");
    m_clearBtn->setCursor(Qt::PointingHandCursor);
    m_clearBtn->setFont(Theme::font(Theme::FontRole::Caption));
    m_clearBtn->setToolTip(tr("Forget all recent sources"));
    recentRow->addWidget(m_recentHeader);
    recentRow->addStretch(1);
    recentRow->addWidget(m_clearBtn);
    outer->addLayout(recentRow);

    m_list = new QListWidget;
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setStyleSheet(QStringLiteral("QListWidget { background: transparent; border: none; outline: 0; }"
                                         " QListWidget::item { border: none; background: transparent; }"));
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setFocusPolicy(Qt::NoFocus);   // keyboard stays in the field; Up/Down drive the list
    m_list->setMouseTracking(true);
    m_list->setAttribute(Qt::WA_Hover);
    m_list->setCursor(Qt::PointingHandCursor);
    m_list->setAccessibleName(tr("Recent sources"));
    outer->addWidget(m_list);

    m_noMatch = new QLabel(tr("No recent source matches. Press Enter to open what you typed."));
    m_noMatch->setProperty("role", "muted");
    m_noMatch->setWordWrap(true);
    m_noMatch->hide();
    outer->addWidget(m_noMatch);

    // NDI sources on the network (only with a loaded NDI runtime)
    m_ndiHeader = new QLabel(tr("NDI SOURCES ON THE NETWORK"));
    m_ndiHeader->setFont(hf);
    m_ndiHeader->setProperty("role", "dim");
    m_ndiList = new QListWidget;
    m_ndiList->setFrameShape(QFrame::NoFrame);
    m_ndiList->setStyleSheet(m_list->styleSheet());
    m_ndiList->setItemDelegate(new RowDelegate(m_ndiList));
    m_ndiList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_ndiList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_ndiList->setFocusPolicy(Qt::NoFocus);
    m_ndiList->setMouseTracking(true);
    m_ndiList->setAttribute(Qt::WA_Hover);
    m_ndiList->setCursor(Qt::PointingHandCursor);
    m_ndiList->setAccessibleName(tr("NDI sources on the network"));
    m_ndiEmpty = new QLabel;
    m_ndiEmpty->setProperty("role", "muted");
    m_ndiEmpty->setWordWrap(true);
    outer->addSpacing(Theme::s1);
    outer->addWidget(m_ndiHeader);
    outer->addWidget(m_ndiList);
    outer->addWidget(m_ndiEmpty);
    m_ndiHeader->hide();
    m_ndiList->hide();
    m_ndiEmpty->hide();
    connect(m_ndiList, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { finish(it->data(RoleUrl).toString()); });

    auto* sep = new QFrame;
    sep->setFrameShape(QFrame::HLine);
    sep->setFixedHeight(1);
    sep->setObjectName(QStringLiteral("sourcePopoverSep"));
    outer->addSpacing(Theme::s1);
    outer->addWidget(sep);

    auto* footer = new QHBoxLayout;
    footer->setSpacing(Theme::s1);
    auto* browse = linkButton(QStringLiteral("folder-open"), tr("Browse files…"), this);
    browse->setToolTip(tr("Pick a local media file"));
    auto* more = linkButton(QStringLiteral("settings"), tr("More options…"), this);
    more->setToolTip(tr("Protocol presets, latency, passphrase, listener mode…"));
    footer->addWidget(browse);
    footer->addWidget(more);
    footer->addStretch(1);
    outer->addLayout(footer);

    auto restyle = [sep] { sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(Theme::tok().stroke.name())); };
    restyle();
    connect(&Theme::instance(), &Theme::changed, this, [this, restyle] { restyle(); update(); });

    connect(m_edit, &QLineEdit::returnPressed, this, &SourcePopover::openText);
    connect(m_edit, &QLineEdit::textEdited, this, &SourcePopover::applyFilter);
    connect(m_openBtn, &QPushButton::clicked, this, [this] { finish(fieldUrl()); });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { openRow(m_list->row(it)); });
    connect(m_clearBtn, &QPushButton::clicked, this, [this] {
        emit clearHistoryRequested();
        m_edit->setFocus();
    });
    connect(browse, &QPushButton::clicked, this, [this] { hide(); emit browseRequested(); });
    connect(more, &QPushButton::clicked, this, [this] {
        const QString u = fieldUrl();
        hide();
        emit moreOptionsRequested(u);
    });
}

SourcePopover::~SourcePopover() {
    if (m_ndiListener) lp::NdiDiscovery::shared().removeListener(m_ndiListener);
}

void SourcePopover::startNdi() {
    if (m_ndiListener || !lp::ndiAvailable()) return;
    SettingsDialog::startNdiDiscovery();
    QPointer<SourcePopover> self(this);
    m_ndiListener = lp::NdiDiscovery::shared().addListener([self](const std::vector<lp::NdiSourceInfo>&) {
        QMetaObject::invokeMethod(qApp, [self] { if (self) self->rebuildNdi(); }, Qt::QueuedConnection);
    });
}

void SourcePopover::rebuildNdi() {
    const bool avail = lp::ndiAvailable();
    m_ndiHeader->setVisible(avail);
    if (!avail) {
        m_ndiList->hide();
        m_ndiEmpty->hide();
        return;
    }
    const auto list = lp::NdiDiscovery::shared().sources();
    m_ndiList->clear();
    for (const auto& src : list) {
        const QString name = QString::fromStdString(src.name);
        const QString u = QStringLiteral("ndi://") + name;
        auto* it = new QListWidgetItem(m_ndiList);
        it->setData(RoleUrl, u);
        it->setData(RoleName, name);
        it->setData(RoleDetail, src.urlAddress.empty() ? u : QString::fromStdString(src.urlAddress));
        it->setData(RoleIcon, QStringLiteral("monitor"));
        it->setData(RoleCurrent, !m_current.isEmpty() && u == m_current);
        it->setData(Qt::AccessibleTextRole, name);
        it->setToolTip(u);
    }
    const int n = m_ndiList->count();
    m_ndiList->setVisible(n > 0);
    m_ndiList->setFixedHeight(std::min(n, kMaxNdiRows) * kRowH + (n > 0 ? 2 : 0));
    m_ndiEmpty->setVisible(n == 0);
    m_ndiEmpty->setText(lp::NdiDiscovery::shared().searchingSeconds() < 5 ? tr("Searching\u2026") : tr("No NDI sources found."));
    if (isVisible()) adjustSize();
}

void SourcePopover::setHistory(const QStringList& realUrls, const QString& currentUrl) {
    m_history = realUrls;
    m_current = currentUrl;
    // the playing source always appears (first) even if it never made it into history
    if (!m_current.isEmpty() && !m_history.contains(m_current)) m_history.prepend(m_current);
    rebuildList();
}

void SourcePopover::rebuildList() {
    m_list->clear();
    for (const QString& u : m_history) {
        auto* it = new QListWidgetItem(m_list);
        const QString red = SourcePill::redacted(u);
        it->setData(RoleUrl, u);
        it->setData(RoleName, SourcePill::shortName(u));
        it->setData(RoleDetail, detailFor(u));
        it->setData(RoleFile, SourcePill::protocol(u) == QLatin1String("FILE"));
        it->setData(RoleCurrent, !m_current.isEmpty() && u == m_current);
        it->setData(RoleSearch, red);
        it->setData(Qt::AccessibleTextRole, SourcePill::shortName(u));
        it->setToolTip(red);
    }
    const bool any = !m_history.isEmpty();
    m_recentHeader->setVisible(any);
    m_clearBtn->setVisible(any);
    m_list->setVisible(any);
    m_noMatch->hide();
    updateListHeight();
}

int SourcePopover::visibleRowCount() const {
    int n = 0;
    for (int i = 0; i < m_list->count(); ++i) n += m_list->item(i)->isHidden() ? 0 : 1;
    return n;
}

void SourcePopover::updateListHeight() {
    const int n = visibleRowCount();
    m_list->setFixedHeight(std::min(n, kMaxRows) * kRowH + (n > 0 ? 2 : 0));
    if (isVisible()) adjustSize();
}

void SourcePopover::applyFilter(const QString& text) {
    const QString q = text.trimmed();
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem* it = m_list->item(i);
        it->setHidden(!q.isEmpty() && !it->data(RoleSearch).toString().contains(q, Qt::CaseInsensitive));
    }
    m_list->clearSelection();
    m_list->setCurrentRow(-1);
    const bool any = !m_history.isEmpty();
    const int n = visibleRowCount();
    m_list->setVisible(any && n > 0);
    m_noMatch->setVisible(any && n == 0);
    updateListHeight();
}

void SourcePopover::reset(const QString& currentUrl) {
    m_done = false;
    m_edit->setText(currentUrl.isEmpty() ? QString() : SourcePill::redacted(currentUrl));
    applyFilter({});
}

void SourcePopover::popupBelow(QWidget* anchor) {
    startNdi();
    rebuildNdi();
    int w = kPanelW + 2 * kShadow;
    QScreen* s = anchor->screen();
    const QRect g = s ? s->availableGeometry() : QRect(0, 0, 1920, 1080);
    w = std::min(w, g.width() - 8 + 2 * kShadow);
    setFixedWidth(w);
    adjustSize();
    // panel's left edge lines up with the pill; shadow margin hangs outside it
    QPoint pos = anchor->mapToGlobal(QPoint(0, anchor->height() + Theme::s1)) - QPoint(kShadow, kShadow);
    pos.setX(std::clamp(pos.x(), g.left() + 4 - kShadow, std::max(g.left() + 4 - kShadow, g.right() - width() + kShadow - 4)));
    move(pos);
    show();
    raise();
    activateWindow();
    m_edit->setFocus(Qt::PopupFocusReason);
    m_edit->selectAll();
}

QString SourcePopover::fieldUrl() const {
    const QString s = m_edit->text().trimmed();
    if (s.isEmpty()) return {};
    // the field shows redacted text; map it back to the real URL when it is an unedited history entry
    if (!m_current.isEmpty() && s == SourcePill::redacted(m_current)) return m_current;
    for (const QString& u : m_history)
        if (SourcePill::redacted(u) == s) return u;
    return s;
}

void SourcePopover::finish(const QString& url) {
    if (m_done || url.isEmpty()) return;
    m_done = true;
    hide();
    emit openRequested(url);
}

void SourcePopover::openText() {
    if (QListWidgetItem* it = m_list->currentItem(); it && it->isSelected() && !it->isHidden()) {
        openRow(m_list->row(it));
        return;
    }
    finish(fieldUrl());
}

void SourcePopover::openRow(int row) {
    if (QListWidgetItem* it = m_list->item(row)) finish(it->data(RoleUrl).toString());
}

void SourcePopover::moveSelection(int delta) {
    QList<int> rows;
    for (int i = 0; i < m_list->count(); ++i) if (!m_list->item(i)->isHidden()) rows << i;
    if (rows.isEmpty()) return;
    QListWidgetItem* cur = m_list->currentItem();
    const int at = (cur && cur->isSelected()) ? int(rows.indexOf(m_list->row(cur))) : -1;
    const int next = at + delta;
    if (next < 0) {   // Up from the first row returns to "open what's typed"
        m_list->clearSelection();
        m_list->setCurrentRow(-1);
        return;
    }
    const int r = rows[std::min<int>(next, int(rows.size()) - 1)];
    m_list->setCurrentRow(r);
    m_list->scrollToItem(m_list->item(r));
}

bool SourcePopover::eventFilter(QObject* o, QEvent* e) {
    if (o == m_edit && e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        switch (k->key()) {
        case Qt::Key_Down: moveSelection(1); return true;
        case Qt::Key_Up: moveSelection(-1); return true;
        case Qt::Key_PageDown: moveSelection(kMaxRows); return true;
        case Qt::Key_PageUp: moveSelection(-kMaxRows); return true;
        case Qt::Key_Escape: hide(); return true;
        default: break;
        }
    }
    return QWidget::eventFilter(o, e);
}

void SourcePopover::paintEvent(QPaintEvent*) {
    const auto& t = Theme::tok();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF panel = QRectF(rect()).adjusted(kShadow, kShadow, -kShadow, -kShadow);
    for (int i = 0; i < kShadow; ++i) {   // soft shadow: stacked translucent rounded rects
        const double k = double(kShadow - i) / kShadow;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, int((t.dark ? 70 : 38) * k * k * 0.5)));
        p.drawRoundedRect(panel.adjusted(-i, -i + 4, i, i + 4), Theme::rLg + i, Theme::rLg + i);
    }
    p.setBrush(t.bg2);
    p.setPen(QPen(t.strokeStrong, 1));
    p.drawRoundedRect(panel.adjusted(0.5, 0.5, -0.5, -0.5), Theme::rLg, Theme::rLg);
}
