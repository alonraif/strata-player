#include "AboutDialog.h"
#include <QApplication>
#include <QClipboard>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSysInfo>
#include <QVBoxLayout>
#include "core/NdiLib.h"
#include "core/Player.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/SectionHeader.h"
#include "widgets/Toast.h"

namespace {
QString buildType() {
#ifdef NDEBUG
    return QStringLiteral("Release");
#else
    return QStringLiteral("Debug");
#endif
}
QString platformString() {
    return QStringLiteral("%1 (%2, %3)").arg(QSysInfo::prettyProductName(), QSysInfo::kernelType(), QSysInfo::currentCpuArchitecture());
}
QString ndiLine() {
    if (lp::ndiAvailable()) return QStringLiteral("NDI Runtime %1").arg(QString::fromStdString(lp::ndiVersion()));
    return QString::fromStdString(lp::ndiStatus());
}
QString ffmpegFirstLine() { return QString::fromStdString(lp::ffmpegVersionInfo()).section('\n', 0, 0); }
}

QString AboutDialog::diagnostics() {
    QStringList l;
    l << QStringLiteral("Strata Player %1 (%2 build)").arg(QApplication::applicationVersion(), buildType());
    l << QString::fromStdString(lp::ffmpegVersionInfo());
    l << QStringLiteral("Qt %1 (built with %2), platform plugin: %3").arg(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR), QGuiApplication::platformName());
    l << QStringLiteral("NDI: %1").arg(QString::fromStdString(lp::ndiStatus()));
    l << QStringLiteral("OS: %1").arg(platformString());
    l << QStringLiteral("Compiler/ABI: %1").arg(QSysInfo::buildAbi());
    for (QScreen* s : QGuiApplication::screens())
        l << QStringLiteral("Screen: %1 %2x%3 @%4x").arg(s->name()).arg(s->geometry().width()).arg(s->geometry().height()).arg(s->devicePixelRatio());
    l << QStringLiteral("Theme: %1 (%2)").arg(Theme::modeToString(Theme::instance().mode()), Theme::instance().isDark() ? "dark" : "light");
    return l.join('\n');
}

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("About Strata Player"));
    setModal(true);
    setFixedWidth(480);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(Theme::s5, Theme::s5, Theme::s5, Theme::s4);
    root->setSpacing(Theme::s3);

    // ---- identity
    auto* head = new QHBoxLayout;
    head->setSpacing(Theme::s4);
    auto* icon = new QLabel;
    icon->setFixedSize(72, 72);
    QPixmap pm(QStringLiteral(":/app/strata-player.png"));
    if (!pm.isNull()) {
        pm.setDevicePixelRatio(devicePixelRatioF());
        icon->setPixmap(pm.scaled(QSize(72, 72) * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    head->addWidget(icon, 0, Qt::AlignTop);
    auto* names = new QVBoxLayout;
    names->setSpacing(2);
    auto* name = new QLabel(tr("Strata Player"));
    name->setFont(Theme::font(Theme::FontRole::Display));
    auto* ver = new QLabel(tr("Version %1  ·  %2 build").arg(QApplication::applicationVersion(), buildType()));
    ver->setProperty("role", "muted");
    auto* tag = new QLabel(tr("Video player and stream analyzer by LiveU, for support engineers."));
    tag->setWordWrap(true);
    tag->setProperty("role", "caption");
    names->addStretch(1);
    names->addWidget(name);
    names->addWidget(ver);
    names->addSpacing(Theme::s1);
    names->addWidget(tag);
    names->addStretch(1);
    head->addLayout(names, 1);
    root->addLayout(head);
    root->addSpacing(Theme::s1);

    // ---- build info card
    auto* card = new QFrame;
    card->setProperty("surface", "panel");
    auto* g = new QGridLayout(card);
    g->setContentsMargins(Theme::s3, Theme::s3, Theme::s3, Theme::s3);
    g->setHorizontalSpacing(Theme::s4);
    g->setVerticalSpacing(Theme::s2);
    g->setColumnStretch(1, 1);
    int r = 0;
    auto row = [&](const QString& k, const QString& v) {
        auto* kl = new QLabel(k);
        kl->setProperty("role", "muted");
        auto* vl = new QLabel(v);
        vl->setProperty("role", "mono");
        vl->setWordWrap(true);
        vl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        g->addWidget(kl, r, 0, Qt::AlignTop);
        g->addWidget(vl, r, 1);
        ++r;
    };
    row(tr("FFmpeg"), ffmpegFirstLine().remove(QStringLiteral("FFmpeg ")));
    row(tr("Qt"), tr("%1 (built with %2)").arg(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR)));
    row(tr("NDI"), ndiLine());
    row(tr("Platform"), platformString());
    row(tr("Display"), QGuiApplication::platformName() + QStringLiteral(" · ") + (QGuiApplication::primaryScreen()
        ? QStringLiteral("%1x%2 @%3x").arg(QGuiApplication::primaryScreen()->geometry().width()).arg(QGuiApplication::primaryScreen()->geometry().height()).arg(QGuiApplication::primaryScreen()->devicePixelRatio()) : QString()));
    root->addWidget(card);

    // ---- FFmpeg configuration (collapsed)
    auto* cfg = new QPlainTextEdit(QString::fromStdString(lp::ffmpegVersionInfo()));
    cfg->setReadOnly(true);
    cfg->setFont(Theme::font(Theme::FontRole::Mono, -1));
    cfg->setFixedHeight(120);
    cfg->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    cfg->setAccessibleName(tr("FFmpeg build configuration"));
    root->addWidget(SectionHeader::wrap(tr("FFmpeg build configuration"), cfg, QStringLiteral("about/ffmpegCfg"), false));

    // ---- licences
    auto* lic = new QWidget;
    auto* lg = new QGridLayout(lic);
    lg->setContentsMargins(Theme::s2, Theme::s1, Theme::s2, Theme::s1);
    lg->setHorizontalSpacing(Theme::s4);
    lg->setVerticalSpacing(4);
    lg->setColumnStretch(0, 1);
    const std::pair<const char*, const char*> libs[] = {
        {"FFmpeg", "GPL v2+/v3 (as configured)"}, {"Qt 6", "LGPL v3"}, {"libsrt", "MPL 2.0"},
        {"libebur128, nlohmann/json", "MIT"}, {"Inter, JetBrains Mono NL", "SIL OFL 1.1"}, {"Lucide icons", "ISC"},
        {"NDI\u00ae Runtime (loaded at run time)", "NDI SDK licence"}};
    int lr = 0;
    for (const auto& [n, l] : libs) {
        auto* a = new QLabel(QString::fromUtf8(n));
        auto* b = new QLabel(QString::fromLatin1(l));
        b->setProperty("role", "caption");
        lg->addWidget(a, lr, 0);
        lg->addWidget(b, lr, 1);
        ++lr;
    }
    auto* note = new QLabel(tr("The bundled FFmpeg is built with GPL components, so Strata Player is for internal use unless its source is also offered under the GPL. Full notices: LICENSE-THIRD-PARTY.md."));
    note->setWordWrap(true);
    note->setProperty("role", "caption");
    lg->setRowMinimumHeight(lr, 12);
    lg->addWidget(note, lr + 1, 0, 1, 2);
    auto* tm = new QLabel(QString::fromUtf8(lp::kNdiTrademark));
    tm->setWordWrap(true);
    tm->setProperty("role", "caption");
    lg->addWidget(tm, lr + 2, 0, 1, 2);
    root->addWidget(SectionHeader::wrap(tr("Open-source licences"), lic, QStringLiteral("about/licenses"), true));

    root->addStretch(1);
    // ---- buttons
    auto* btns = new QHBoxLayout;
    auto* copy = new QPushButton(tr("Copy diagnostics"));
    copy->setIcon(Icons::get(QStringLiteral("copy")));
    copy->setIconSize(QSize(Theme::iconSm, Theme::iconSm));
    copy->setText(QStringLiteral(" ") + copy->text());
    copy->setToolTip(tr("Copy version and platform information for a support ticket"));
    auto* close = new QPushButton(tr("Close"));
    close->setProperty("variant", "primary");
    close->setDefault(true);
    btns->addWidget(copy);
    btns->addStretch(1);
    btns->addWidget(close);
    root->addLayout(btns);
    connect(copy, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(diagnostics());
        Toast::show(this, tr("Diagnostics copied to the clipboard"), Chip::Kind::Ok);
    });
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
}
