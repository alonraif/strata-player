#include "SettingsDialog.h"
#include "core/NdiLib.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <algorithm>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QVBoxLayout>
#include "RecorderPanel.h"
#include "theme/Icons.h"
#include "theme/MeterScale.h"
#include "theme/Theme.h"
#include "widgets/IconButton.h"
#include "widgets/Segmented.h"

bool SettingsDialog::hwaccel() { return QSettings().value("settings/hwaccel", true).toBool(); }
void SettingsDialog::setHwaccel(bool on) { QSettings().setValue("settings/hwaccel", on); }
double SettingsDialog::prerollSeconds() { return QSettings().value("settings/preroll", 60.0).toDouble(); }
bool SettingsDialog::startNdiDiscovery() {
    if (!lp::ndiAvailable()) return false;
    auto& d = lp::NdiDiscovery::shared();
    d.setExtraIps(ndiExtraIps().toStdString());
    return d.start();
}
QString SettingsDialog::ndiExtraIps() { return QSettings().value("settings/ndiExtraIps").toString().trimmed(); }
double SettingsDialog::openTimeout() { return QSettings().value("settings/openTimeout", 10.0).toDouble(); }
int SettingsDialog::remoteMaxFps() { return std::clamp(QSettings().value("settings/remoteMaxFps", 15).toInt(), 1, 60); }
bool SettingsDialog::smoothScaling() { return QSettings().value("settings/smooth", true).toBool(); }
int SettingsDialog::deinterlace() { return QSettings().value("settings/deinterlace", -1).toInt(); }
void SettingsDialog::setDeinterlace(int mode) { QSettings().setValue("settings/deinterlace", mode); }
QString SettingsDialog::recordDir() { return QSettings().value("recorder/dir", RecorderPanel::defaultDir()).toString(); }
int SettingsDialog::recordSplitMB() { return QSettings().value("recorder/splitMB", 0).toInt(); }
int SettingsDialog::meterScale() { return QSettings().value("audio/scale", 9).toInt() >= 18 ? 18 : 9; }

double SettingsDialog::loudnessTargetLufs() {
    QSettings s;
    const QString id = s.value("audio/target", "ebu").toString();
    for (const auto& t : meter::kTargets)
        if (id == QLatin1String(t.id)) return t.lufs;
    return std::clamp(s.value("audio/targetCustom", -23.0).toDouble(), -70.0, 0.0);
}

namespace {
struct OverlayDef { const char* id; const char* label; bool def; const char* caption; };
const OverlayDef kOverlays[] = {
    {"timecode", QT_TRANSLATE_NOOP("SettingsDialog", "Timecode"), true, QT_TRANSLATE_NOOP("SettingsDialog", "Embedded or computed timecode in the corner of the video.")},
    {"scte", QT_TRANSLATE_NOOP("SettingsDialog", "SCTE-35 badge"), true, QT_TRANSLATE_NOOP("SettingsDialog", "Flashes an OUT / IN badge when a splice cue arrives.")},
    {"captions", QT_TRANSLATE_NOOP("SettingsDialog", "Captions"), true, QT_TRANSLATE_NOOP("SettingsDialog", "CEA-608/708 closed captions over the picture.")},
    {"format", QT_TRANSLATE_NOOP("SettingsDialog", "Format"), true, QT_TRANSLATE_NOOP("SettingsDialog", "Resolution, frame rate and codec readout.")},
    {"safeAreas", QT_TRANSLATE_NOOP("SettingsDialog", "Safe areas"), false, QT_TRANSLATE_NOOP("SettingsDialog", "Action-safe and title-safe guides.")},
    {"centerCross", QT_TRANSLATE_NOOP("SettingsDialog", "Centre cross"), false, QT_TRANSLATE_NOOP("SettingsDialog", "A crosshair at the centre of the frame.")},
};

class Sep : public QWidget {
public:
    explicit Sep(QWidget* p) : QWidget(p) { setFixedHeight(1); }
protected:
    void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Theme::tok().stroke); }
};

// A grouped card of rows: [label + caption] ........ [control], hairlines between rows.
class Group : public QFrame {
public:
    explicit Group(QWidget* parent = nullptr) : QFrame(parent) {
        setProperty("surface", "panel");
        m_lay = new QVBoxLayout(this);
        m_lay->setContentsMargins(Theme::s4, 0, Theme::s4, 0);
        m_lay->setSpacing(0);
    }
    QWidget* addRow(const QString& label, const QString& caption, QWidget* control, const QString& accessible = {}) {
        if (m_lay->count() > 0) m_lay->addWidget(new Sep(this));
        auto* row = new QWidget(this);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, Theme::s3, 0, Theme::s3);
        h->setSpacing(Theme::s5);
        auto* text = new QVBoxLayout;
        text->setSpacing(2);
        auto* l = new QLabel(label);
        text->addWidget(l);
        if (!caption.isEmpty()) {
            auto* c = new QLabel(caption);
            c->setProperty("role", "caption");
            c->setWordWrap(true);
            text->addWidget(c);
        }
        h->addLayout(text, 1);
        control->setMinimumHeight(Theme::controlHeight);
        h->addWidget(control, 0, Qt::AlignVCenter | Qt::AlignRight);
        control->setAccessibleName(accessible.isEmpty() ? label : accessible);
        m_rows << row;
        m_lay->addWidget(row);
        return row;
    }
    QList<QWidget*> m_rows;
private:
    QVBoxLayout* m_lay;
};

QPointer<SettingsDialog> g_instance;

QWidget* pageShell(const QString& title, const QString& subtitle, QWidget* body) {
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(Theme::s5, Theme::s5, Theme::s5, Theme::s5);
    l->setSpacing(Theme::s3);
    auto* t = new QLabel(title);
    t->setProperty("role", "title");
    t->setFont(Theme::font(Theme::FontRole::Display, -2));
    l->addWidget(t);
    if (!subtitle.isEmpty()) {
        auto* s = new QLabel(subtitle);
        s->setProperty("role", "caption");
        s->setWordWrap(true);
        l->addWidget(s);
    }
    l->addSpacing(Theme::s2);
    l->addWidget(body);
    l->addStretch(1);
    scroll->setWidget(w);
    return scroll;
}
} // namespace

bool SettingsDialog::overlayDefault(const QString& id) {
    for (const auto& o : kOverlays)
        if (id == QLatin1String(o.id)) return QSettings().value(QStringLiteral("overlay/") + id, o.def).toBool();
    return false;
}

SettingsNotifier& SettingsDialog::notifier() {
    static SettingsNotifier n;
    return n;
}

SettingsDialog* SettingsDialog::showSettings(QWidget* parent, std::function<void()> openShortcuts, int page) {
    if (!g_instance) g_instance = new SettingsDialog(parent);
    else if (parent && g_instance->parentWidget() != parent->window()) {
        const bool vis = g_instance->isVisible();
        g_instance->setParent(parent->window(), g_instance->windowFlags());
        if (vis) g_instance->show();
    }
    if (openShortcuts) g_instance->m_openShortcuts = std::move(openShortcuts);
    if (page >= 0) g_instance->setPage(page);
    g_instance->show();
    g_instance->raise();
    g_instance->activateWindow();
    return g_instance;
}

SettingsDialog::SettingsDialog(QWidget* parent) : QDialog(parent ? parent->window() : nullptr) {
    setWindowFlag(Qt::Window, true);
    setModal(false);
    setWindowTitle(tr("Settings"));
    setStyleSheet(QStringLiteral("QAbstractSpinBox { padding-left: 8px; }"));
    setMinimumSize(680, 460);
    resize(780, 560);
    const QByteArray geo = QSettings().value("settings/geometry").toByteArray();
    if (!geo.isEmpty()) restoreGeometry(geo);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_side = new QListWidget;
    m_side->setFixedWidth(200);
    m_side->setFrameShape(QFrame::NoFrame);
    m_side->setIconSize(QSize(Theme::iconMd, Theme::iconMd));
    m_side->setFocusPolicy(Qt::StrongFocus);
    m_side->setAccessibleName(tr("Settings sections"));
    m_side->setSpacing(1);
    m_side->setStyleSheet(QStringLiteral("QListWidget { padding: 12px 8px; } QListWidget::item { padding: 6px 8px; min-height: 20px; border-radius: 6px; }"));
    const struct { const char* icon; const char* name; } sections[] = {
        {"sliders-horizontal", QT_TR_NOOP("General")}, {"play", QT_TR_NOOP("Playback")}, {"circle-dot", QT_TR_NOOP("Recording")},
        {"audio-lines", QT_TR_NOOP("Audio")}, {"eye", QT_TR_NOOP("Overlays")}, {"keyboard", QT_TR_NOOP("Shortcuts")}};
    m_stack = new QStackedWidget;
    for (int i = 0; i < 6; ++i) {
        auto* it = new QListWidgetItem(Icons::get(QString::fromLatin1(sections[i].icon)), tr(sections[i].name), m_side);
        it->setSizeHint(QSize(0, 32));
        m_stack->addWidget(buildPage(i));
    }
    // Sidebar surface = bg2 so the page (bg1) reads as the content area.
    auto* sideHost = new QFrame;
    sideHost->setProperty("surface", "panel");
    auto* sl = new QVBoxLayout(sideHost);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->addWidget(m_side);
    sideHost->setFixedWidth(200);
    root->addWidget(sideHost);
    root->addWidget(m_stack, 1);
    connect(m_side, &QListWidget::currentRowChanged, this, [this](int r) {
        if (r < 0) return;
        m_stack->setCurrentIndex(r);
        QSettings().setValue("settings/page", r);
    });
    m_side->setCurrentRow(std::clamp(QSettings().value("settings/page", 0).toInt(), 0, 5));
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        static const char* icons[] = {"sliders-horizontal", "play", "circle-dot", "audio-lines", "eye", "keyboard"};
        for (int i = 0; i < m_side->count(); ++i) m_side->item(i)->setIcon(Icons::get(QString::fromLatin1(icons[i])));
    });
}

void SettingsDialog::setPage(int p) { m_side->setCurrentRow(std::clamp(p, 0, m_side->count() - 1)); }
int SettingsDialog::page() const { return m_side->currentRow(); }

void SettingsDialog::showEvent(QShowEvent* e) {
    QDialog::showEvent(e);
    reload();
}
void SettingsDialog::hideEvent(QHideEvent* e) {
    QSettings().setValue("settings/geometry", saveGeometry());
    QDialog::hideEvent(e);
}
void SettingsDialog::reload() {
    if (m_reload) { m_loading = true; m_reload(); m_loading = false; }
}

QWidget* SettingsDialog::buildPage(int pageIdx) {
    auto* n = &notifier();
    auto* group = new Group;
    std::function<void()> reloadHere;
    auto addReload = [&](std::function<void()> f) {
        auto old = reloadHere;
        reloadHere = [old, f] { if (old) old(); f(); };
    };
    QString title, sub;

    switch (pageIdx) {
    case General: {
        title = tr("General");
        sub = tr("Appearance and connection defaults.");
        auto* seg = new Segmented;
        seg->setAccessibleName(tr("Theme"));
        seg->addItem(tr("Dark"), QStringLiteral("moon"));
        seg->addItem(tr("Light"), QStringLiteral("sun"));
        seg->addItem(tr("System"), QStringLiteral("monitor"),
                     Theme::systemModeSupported() ? tr("Follow the operating system appearance")
                                                  : tr("Needs Qt 6.5 or newer: this build cannot follow the system appearance"));
        if (!Theme::systemModeSupported()) seg->setItemEnabled(2, false);
        group->addRow(tr("Theme"), tr("Dark is easiest on the eyes in a control room; Light suits bright offices. The video well stays dark in both."), seg, tr("Theme"));
        auto syncTheme = [seg] {
            const auto m = Theme::instance().mode();
            seg->setCurrentIndex(m == Theme::Mode::Dark ? 0 : m == Theme::Mode::Light ? 1 : 2);
        };
        syncTheme();
        connect(seg, &Segmented::currentChanged, this, [this, n](int i) {
            if (m_loading) return;
            Theme::instance().setMode(i == 0 ? Theme::Mode::Dark : i == 1 ? Theme::Mode::Light : Theme::Mode::System);
            emit n->changed();
        });
        addReload([syncTheme] { syncTheme(); });
        auto* to = new QDoubleSpinBox;
        to->setRange(1, 120); to->setSuffix(tr(" s")); to->setDecimals(0); to->setFixedWidth(96);
        group->addRow(tr("Open timeout"), tr("How long to wait for a network source to connect before giving up."), to);
        addReload([to] { QSignalBlocker b(to); to->setValue(openTimeout()); });
        connect(to, &QDoubleSpinBox::valueChanged, this, [this, n](double v) {
            if (m_loading) return;
            QSettings().setValue("settings/openTimeout", v);
            emit n->changed();
        });
        auto* ndi = new QLineEdit;
        ndi->setPlaceholderText(tr("e.g. 10.0.0.5, 192.168.20.12"));
        ndi->setMinimumWidth(240);
        ndi->setAccessibleName(tr("NDI extra IPs"));
        group->addRow(tr("NDI extra IPs / discovery"),
                      lp::ndiAvailable() ? tr("Comma separated addresses of machines (or an NDI Discovery Server) to ask for NDI sources outside this subnet, where mDNS can't reach.")
                                         : tr("NDI unavailable: %1").arg(QString::fromStdString(lp::ndiStatus())),
                      ndi, tr("NDI extra IPs"));
        addReload([ndi] { QSignalBlocker b(ndi); ndi->setText(ndiExtraIps()); });
        connect(ndi, &QLineEdit::editingFinished, this, [this, n, ndi] {
            if (m_loading) return;
            const QString v = ndi->text().trimmed();
            if (v == ndiExtraIps()) return;
            QSettings().setValue("settings/ndiExtraIps", v);
            lp::NdiDiscovery::shared().setExtraIps(v.toStdString()); // recreates the finder if it runs
            emit n->changed();
        });
        break;
    }
    case Playback: {
        title = tr("Playback");
        sub = tr("How video is decoded and drawn.");
        auto* hw = new QCheckBox;
        group->addRow(tr("Hardware decoding"), tr("Use VideoToolbox, VAAPI, D3D11VA or NVDEC when available. Applies to the next opened source."), hw);
        auto* sm = new QCheckBox;
        group->addRow(tr("Smooth scaling"), tr("Bilinear filtering when the video is not shown at 1:1. Turn off for pixel-exact inspection."), sm);
        auto* de = new QComboBox;
        de->addItem(tr("Auto (interlaced frames only)"), -1);
        de->addItem(tr("Off"), 0);
        de->addItem(tr("Always"), 1);
        de->setFixedWidth(240);
        group->addRow(tr("Deinterlace by default"), tr("Used when a source is opened without choosing in Open stream. Switch live from the Playback menu."), de);
        auto* rf = new QSpinBox;
        rf->setRange(1, 60); rf->setSuffix(tr(" fps")); rf->setFixedWidth(96);
        group->addRow(tr("Remote display max fps"), tr("When the window is shown over SSH / X11 forwarding, the picture is limited to this many frames per second and to the window size. Meters and analysis still see every frame."), rf);
        addReload([=] {
            QSignalBlocker b1(hw), b2(sm), b3(de), b4(rf);
            hw->setChecked(hwaccel()); sm->setChecked(smoothScaling()); rf->setValue(remoteMaxFps());
            de->setCurrentIndex(std::max(0, de->findData(deinterlace())));
        });
        connect(hw, &QCheckBox::toggled, this, [this, n](bool v) { if (m_loading) return; setHwaccel(v); emit n->changed(); });
        connect(sm, &QCheckBox::toggled, this, [this, n](bool v) { if (m_loading) return; QSettings().setValue("settings/smooth", v); emit n->changed(); });
        connect(rf, &QSpinBox::valueChanged, this, [this, n](int v) { if (m_loading) return; QSettings().setValue("settings/remoteMaxFps", v); emit n->changed(); });
        connect(de, &QComboBox::activated, this, [this, n, de](int) {
            if (m_loading) return;
            const int m = de->currentData().toInt();
            setDeinterlace(m);
            emit n->deinterlaceChanged(m);
            emit n->changed();
        });
        break;
    }
    case Recording: {
        title = tr("Recording");
        sub = tr("Where recordings go and how they are split. The Recorder panel uses the same values.");
        auto* host = new QWidget;
        auto* hl = new QHBoxLayout(host);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(Theme::s1);
        auto* dir = new QLineEdit;
        dir->setMinimumWidth(260);
        dir->setPlaceholderText(RecorderPanel::defaultDir());
        auto* browse = new IconButton(QStringLiteral("folder"), tr("Choose folder..."), host);
        auto* reset = new IconButton(QStringLiteral("rotate-ccw-clock"), tr("Reset to the default folder"), host);
        hl->addWidget(dir, 1);
        hl->addWidget(browse);
        hl->addWidget(reset);
        group->addRow(tr("Folder"), tr("Default: %1").arg(RecorderPanel::defaultDir()), host, tr("Recording folder"));
        auto* pre = new QDoubleSpinBox;
        pre->setRange(0, 600); pre->setDecimals(0); pre->setSuffix(tr(" s")); pre->setFixedWidth(96);
        group->addRow(tr("Pre-roll"), tr("Seconds of video kept in memory so a recording can start before you press record. 0 disables it. Applies to the next opened source."), pre);
        auto* sp = new QComboBox;
        sp->addItem(tr("No split"), 0);
        for (int mb : {100, 500, 1000, 2000, 4000}) sp->addItem(tr("%1 MB").arg(mb), mb);
        sp->setFixedWidth(140);
        group->addRow(tr("Split size"), tr("Start a new file after this much data."), sp);
        addReload([=] {
            QSignalBlocker b1(dir), b2(pre), b3(sp);
            dir->setText(recordDir()); pre->setValue(prerollSeconds());
            sp->setCurrentIndex(std::max(0, sp->findData(recordSplitMB())));
        });
        auto setDir = [this, n](const QString& d) {
            if (m_loading) return;
            QSettings().setValue("recorder/dir", d.isEmpty() ? RecorderPanel::defaultDir() : d);
            emit n->recorderChanged();
            emit n->changed();
        };
        connect(dir, &QLineEdit::editingFinished, this, [dir, setDir] { setDir(dir->text().trimmed()); });
        connect(browse, &QToolButton::clicked, this, [this, dir, setDir] {
            const QString d = QFileDialog::getExistingDirectory(this, tr("Recording folder"), dir->text());
            if (!d.isEmpty()) { dir->setText(d); setDir(d); }
        });
        connect(reset, &QToolButton::clicked, this, [dir, setDir] { dir->setText(RecorderPanel::defaultDir()); setDir(RecorderPanel::defaultDir()); });
        connect(pre, &QDoubleSpinBox::valueChanged, this, [this, n](double v) {
            if (m_loading) return;
            QSettings().setValue("settings/preroll", v);
            emit n->recorderChanged(); emit n->changed();
        });
        connect(sp, &QComboBox::activated, this, [this, n, sp](int) {
            if (m_loading) return;
            QSettings().setValue("recorder/splitMB", sp->currentData().toInt());
            emit n->recorderChanged(); emit n->changed();
        });
        break;
    }
    case Audio: {
        title = tr("Audio");
        sub = tr("Loudness measurement and meter scale. The Audio panel and the health strip share these.");
        auto* tg = new QComboBox;
        for (const auto& t : meter::kTargets)
            tg->addItem(QStringLiteral("%1  ·  %2 %3").arg(tr(t.name)).arg(t.lufs, 0, 'f', 0).arg(t.unit), QString::fromLatin1(t.id));
        tg->addItem(tr("Custom"), QStringLiteral("custom"));
        tg->setFixedWidth(240);
        group->addRow(tr("Loudness target"), tr("Integrated loudness is judged against this: green within 1 LU, amber to 3 LU, red beyond."), tg);
        auto* cu = new QDoubleSpinBox;
        cu->setRange(-70, 0); cu->setDecimals(1); cu->setSuffix(tr(" LUFS")); cu->setFixedWidth(120);
        auto* cuRow = group->addRow(tr("Custom target"), tr("Used when the loudness target is Custom."), cu);
        auto* sc = new Segmented;
        sc->setAccessibleName(tr("Meter scale"));
        sc->addItem(tr("EBU +9"));
        sc->addItem(tr("EBU +18"));
        group->addRow(tr("Meter scale"), tr("EBU Tech 3341 loudness scale: +9 spans -18 to +9 LU, +18 spans -36 to +18 LU."), sc);
        addReload([=] {
            QSignalBlocker b1(tg), b2(cu), b3(sc);
            const QString id = QSettings().value("audio/target", "ebu").toString();
            int i = tg->findData(id);
            tg->setCurrentIndex(i < 0 ? tg->count() - 1 : i);
            cu->setValue(std::clamp(QSettings().value("audio/targetCustom", -23.0).toDouble(), -70.0, 0.0));
            cuRow->setVisible(tg->currentData().toString() == QLatin1String("custom"));
            sc->setCurrentIndex(meterScale() >= 18 ? 1 : 0);
        });
        connect(tg, &QComboBox::activated, this, [this, n, tg, cuRow](int) {
            if (m_loading) return;
            const QString id = tg->currentData().toString();
            QSettings().setValue("audio/target", id);
            cuRow->setVisible(id == QLatin1String("custom"));
            emit n->audioChanged(); emit n->changed();
        });
        connect(cu, &QDoubleSpinBox::valueChanged, this, [this, n](double v) {
            if (m_loading) return;
            QSettings().setValue("audio/targetCustom", v);
            emit n->audioChanged(); emit n->changed();
        });
        connect(sc, &Segmented::currentChanged, this, [this, n](int i) {
            if (m_loading) return;
            QSettings().setValue("audio/scale", i == 1 ? 18 : 9);
            emit n->audioChanged(); emit n->changed();
        });
        break;
    }
    case Overlays: {
        title = tr("Overlays");
        sub = tr("What is drawn on the video. These are the same switches as View > Overlays and are remembered.");
        QList<std::pair<QString, QCheckBox*>> boxes;
        for (const auto& o : kOverlays) {
            auto* cb = new QCheckBox;
            group->addRow(tr(o.label), tr(o.caption), cb);
            boxes.append({QString::fromLatin1(o.id), cb});
            const QString id = QString::fromLatin1(o.id);
            connect(cb, &QCheckBox::toggled, this, [this, n, id](bool v) {
                if (m_loading) return;
                QSettings().setValue(QStringLiteral("overlay/") + id, v);
                emit n->overlayChanged(id, v);
                emit n->changed();
            });
        }
        addReload([boxes] {
            for (const auto& [id, cb] : boxes) { QSignalBlocker b(cb); cb->setChecked(overlayDefault(id)); }
        });
        break;
    }
    case Shortcuts: {
        title = tr("Shortcuts");
        sub = tr("Every keyboard shortcut, including the multiviewer, timeline and mouse gestures.");
        auto* btn = new QPushButton(tr("Open keyboard shortcuts"));
        btn->setIcon(Icons::get(QStringLiteral("keyboard")));
        group->addRow(tr("Keyboard shortcuts"), tr("A searchable cheat sheet. Press F1 at any time."), btn);
        connect(btn, &QPushButton::clicked, this, [this] { if (m_openShortcuts) m_openShortcuts(); });
        auto* pal = new QLabel(tr("Tip: press %1 to search every command, workspace and recent source.").arg(QKeySequence(Qt::CTRL | Qt::Key_K).toString(QKeySequence::NativeText)));
        pal->setProperty("role", "caption");
        pal->setWordWrap(true);
        auto* host = new QWidget;
        auto* hl = new QVBoxLayout(host);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(Theme::s3);
        hl->addWidget(group);
        hl->addWidget(pal);
        auto* page = pageShell(title, sub, host);
        return page;
    }
    }
    // chain this page's reload into the dialog-wide one
    auto chained = m_reload;
    m_reload = [chained, reloadHere] { if (chained) chained(); if (reloadHere) reloadHere(); };
    m_loading = true;
    reloadHere();   // initial values
    m_loading = false;
    return pageShell(title, sub, group);
}
