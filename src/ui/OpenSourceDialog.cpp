#include "OpenSourceDialog.h"
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkInterface>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>
#include "SettingsDialog.h"
#include "core/NdiLib.h"
#include "theme/Icons.h"
#include "theme/Theme.h"
#include "widgets/IconButton.h"
#include "widgets/SectionHeader.h"
#include "widgets/Segmented.h"
#include "widgets/SourcePill.h"
#include "widgets/Toast.h"

using streamurl::Proto;

namespace {
struct ProtoInfo { Proto p; const char* name; const char* icon; const char* hint; };
const ProtoInfo kProtos[] = {
    {Proto::SrtCaller, QT_TRANSLATE_NOOP("OpenSourceDialog", "SRT caller"), "radio", QT_TRANSLATE_NOOP("OpenSourceDialog", "Connect to a remote SRT listener (encoder or relay).")},
    {Proto::SrtListener, QT_TRANSLATE_NOOP("OpenSourceDialog", "SRT listener"), "signal", QT_TRANSLATE_NOOP("OpenSourceDialog", "Wait for a remote SRT caller to connect to this port.")},
    {Proto::Udp, QT_TRANSLATE_NOOP("OpenSourceDialog", "UDP"), "zap", QT_TRANSLATE_NOOP("OpenSourceDialog", "MPEG-TS over unicast UDP. 0.0.0.0 listens on every interface.")},
    {Proto::UdpMulticast, QT_TRANSLATE_NOOP("OpenSourceDialog", "Multicast"), "audio-waveform", QT_TRANSLATE_NOOP("OpenSourceDialog", "MPEG-TS over UDP multicast (224.0.0.0 to 239.255.255.255). The interface is passed as localaddr=.")},
    {Proto::Rtp, QT_TRANSLATE_NOOP("OpenSourceDialog", "RTP"), "activity", QT_TRANSLATE_NOOP("OpenSourceDialog", "RTP stream, unicast or multicast.")},
    {Proto::Rtmp, QT_TRANSLATE_NOOP("OpenSourceDialog", "RTMP"), "monitor-play", QT_TRANSLATE_NOOP("OpenSourceDialog", "Pull an RTMP stream: server, then application / stream key.")},
    {Proto::Hls, QT_TRANSLATE_NOOP("OpenSourceDialog", "HLS"), "list", QT_TRANSLATE_NOOP("OpenSourceDialog", "HTTP Live Streaming playlist. Port 443 uses https, 80 uses http.")},
    {Proto::Rtsp, QT_TRANSLATE_NOOP("OpenSourceDialog", "RTSP"), "file-video-camera", QT_TRANSLATE_NOOP("OpenSourceDialog", "Camera or media server over RTSP.")},
    {Proto::Ndi, QT_TRANSLATE_NOOP("OpenSourceDialog", "NDI"), "monitor", QT_TRANSLATE_NOOP("OpenSourceDialog", "NDI® source on the network. Pick a discovered source or type its name as MACHINE (Source).")},
    {Proto::Custom, QT_TRANSLATE_NOOP("OpenSourceDialog", "Custom URL"), "link", QT_TRANSLATE_NOOP("OpenSourceDialog", "Any file path or URL FFmpeg can read. Paste it in the field above.")},
};
const ProtoInfo& info(Proto p) {
    for (const auto& i : kProtos) if (i.p == p) return i;
    return kProtos[0];
}
QString protoName(Proto p) { return QCoreApplication::translate("OpenSourceDialog", info(p).name); }
QString iconForUrl(const QString& url) {
    const auto f = streamurl::parse(url);
    return f.proto == Proto::Custom ? (SourcePill::protocol(url) == QLatin1String("FILE") ? QStringLiteral("file-video") : QStringLiteral("link"))
                                    : QString::fromLatin1(info(f.proto).icon);
}
constexpr int kLabelW = 120;
}

QStringList OpenSourceDialog::favourites() { return QSettings().value("open/favourites").toStringList(); }

OpenSourceDialog::FieldRow OpenSourceDialog::makeRow(const QString& label, QWidget* field) {
    FieldRow r;
    r.box = new QWidget;
    auto* g = new QGridLayout(r.box);
    g->setContentsMargins(0, 0, 0, 0);
    g->setHorizontalSpacing(Theme::s3);
    g->setVerticalSpacing(2);
    r.label = new QLabel(label);
    r.label->setProperty("role", "muted");
    r.label->setFixedWidth(kLabelW);
    r.label->setMinimumHeight(Theme::controlHeight);
    r.err = new QLabel;
    r.err->setProperty("tone", "err");
    r.err->setWordWrap(true);
    r.err->hide();
    r.field = field;
    field->setMinimumHeight(Theme::controlHeight);
    r.label->setBuddy(field);
    g->addWidget(r.label, 0, 0, Qt::AlignTop);
    g->addWidget(field, 0, 1);
    g->addWidget(r.err, 1, 1);
    g->setColumnStretch(1, 1);
    return r;
}

OpenSourceDialog::OpenSourceDialog(QWidget* parent, const QString& initialUrl) : QDialog(parent) {
    setWindowTitle(tr("Open stream"));
    setModal(true);
    setMinimumSize(860, 560);
    resize(900, 600);
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // =========================== main column
    auto* main = new QWidget;
    auto* ml = new QVBoxLayout(main);
    ml->setContentsMargins(Theme::s5, Theme::s5, Theme::s5, Theme::s4);
    ml->setSpacing(Theme::s3);

    auto* title = new QLabel(tr("Open stream"));
    title->setProperty("role", "title");
    title->setFont(Theme::font(Theme::FontRole::Display, -2));
    auto* subtitle = new QLabel(tr("Pick a protocol and fill in the details, or paste a full URL."));
    subtitle->setProperty("role", "caption");
    ml->addWidget(title);
    ml->addWidget(subtitle);
    ml->addSpacing(Theme::s1);

    // URL (input + preview)
    m_url = new QLineEdit;
    m_url->setFont(Theme::font(Theme::FontRole::Mono));
    m_url->setPlaceholderText(tr("Paste a URL, or fill in the fields below"));
    m_url->setClearButtonEnabled(false);
    m_url->setAccessibleName(tr("Stream URL"));
    m_url->setMinimumHeight(Theme::controlHeight + 4);
    m_paste = new IconButton(QStringLiteral("clipboard-copy"), tr("Paste URL from the clipboard"), this);
    m_copy = new IconButton(QStringLiteral("copy"), tr("Copy URL"), this);
    m_fav = new IconButton(QStringLiteral("star"), tr("Add to favourites"), this);
    auto* urlRow = new QHBoxLayout;
    urlRow->setSpacing(Theme::s1);
    urlRow->addWidget(m_url, 1);
    urlRow->addWidget(m_paste);
    urlRow->addWidget(m_copy);
    urlRow->addWidget(m_fav);
    ml->addLayout(urlRow);
    m_detected = new QLabel;
    m_detected->setProperty("role", "caption");
    m_detected->setMinimumHeight(16);
    ml->addWidget(m_detected);

    // Protocol chips (2 x 5)
    auto* grid = new QGridLayout;
    grid->setSpacing(Theme::s2);
    m_protoGroup = new QButtonGroup(this);
    m_protoGroup->setExclusive(true);
    int idx = 0;
    for (const auto& pi : kProtos) {
        auto* b = new QToolButton;
        b->setProperty("chip", true);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setIcon(Icons::get(QString::fromLatin1(pi.icon)));
        b->setIconSize(QSize(Theme::iconSm, Theme::iconSm));
        b->setText(tr(pi.name));
        b->setToolTip(tr(pi.hint));
        b->setFixedHeight(32);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setAccessibleName(tr("Protocol %1").arg(tr(pi.name)));
        grid->addWidget(b, idx / 5, idx % 5);
        m_protoGroup->addButton(b, int(pi.p));
        m_protoBtns << b;
        ++idx;
    }
    for (int c = 0; c < 5; ++c) grid->setColumnStretch(c, 1);
    ml->addLayout(grid);
    m_hint = new QLabel;
    m_hint->setProperty("role", "caption");
    m_hint->setWordWrap(true);
    m_hint->setMinimumHeight(16);
    ml->addWidget(m_hint);

    // Fields
    m_details = new QWidget;
    auto* dl = new QVBoxLayout(m_details);
    dl->setContentsMargins(0, Theme::s1, 0, 0);
    dl->setSpacing(Theme::s2);
    m_host = new QLineEdit;
    m_port = new QLineEdit;
    m_port->setMaxLength(5);
    m_port->setFixedWidth(96);
    m_path = new QLineEdit;
    m_latency = new QLineEdit(QStringLiteral("120"));
    m_latency->setMaxLength(5);
    m_pass = new QLineEdit;
    m_pass->setEchoMode(QLineEdit::Password);
    m_pass->setPlaceholderText(tr("none (10 to 79 characters)"));
    auto* eye = new IconButton(QStringLiteral("eye"), tr("Show passphrase"), this);
    eye->setCheckable(false);
    connect(eye, &QToolButton::clicked, this, [this, eye] {
        const bool show = m_pass->echoMode() == QLineEdit::Password;
        m_pass->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
        eye->setIconName(show ? QStringLiteral("eye-off") : QStringLiteral("eye"));
        eye->setToolTip(show ? tr("Hide passphrase") : tr("Show passphrase"));
    });
    auto* passHost = new QWidget;
    auto* pl = new QHBoxLayout(passHost);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(Theme::s1);
    pl->addWidget(m_pass, 1);
    pl->addWidget(eye);
    m_iface = new QComboBox;
    m_iface->addItem(tr("(default interface)"), QString());
    for (const auto& ni : QNetworkInterface::allInterfaces())
        for (const auto& e : ni.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol && !e.ip().isLoopback())
                m_iface->addItem(QStringLiteral("%1 (%2)").arg(ni.humanReadableName(), e.ip().toString()), e.ip().toString());
    auto* latHost = new QWidget;
    auto* lh = new QHBoxLayout(latHost);
    lh->setContentsMargins(0, 0, 0, 0);
    lh->setSpacing(Theme::s2);
    m_latency->setFixedWidth(96);
    lh->addWidget(m_latency);
    auto* ms = new QLabel(tr("ms"));
    ms->setProperty("role", "muted");
    lh->addWidget(ms);
    lh->addStretch(1);
    m_rHost = makeRow(tr("Host / address"), m_host);
    auto* portHost = new QWidget;
    auto* ph = new QHBoxLayout(portHost);
    ph->setContentsMargins(0, 0, 0, 0);
    ph->addWidget(m_port);
    ph->addStretch(1);
    m_rPort = makeRow(tr("Port"), portHost);
    m_rPath = makeRow(tr("Path / stream key"), m_path);
    m_rLatency = makeRow(tr("Latency"), latHost);
    m_rPass = makeRow(tr("Passphrase"), passHost);
    m_rIface = makeRow(tr("Interface"), m_iface);
    // NDI: editable source combo (discovered sources) + refresh + status line
    auto* ndiHost = new QWidget;
    auto* nv = new QVBoxLayout(ndiHost);
    nv->setContentsMargins(0, 0, 0, 0);
    nv->setSpacing(Theme::s1);
    auto* nh = new QHBoxLayout;
    nh->setContentsMargins(0, 0, 0, 0);
    nh->setSpacing(Theme::s1);
    m_ndiSource = new QComboBox;
    m_ndiSource->setEditable(true);
    m_ndiSource->setInsertPolicy(QComboBox::NoInsert);
    m_ndiSource->setMinimumHeight(Theme::controlHeight);
    m_ndiSource->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_ndiSource->setAccessibleName(tr("NDI source name"));
    m_ndiSource->lineEdit()->setPlaceholderText(tr("MACHINE (Source name)"));
    auto* ndiRefresh = new IconButton(QStringLiteral("refresh-cw"), tr("Search the network for NDI sources again"), this);
    nh->addWidget(m_ndiSource, 1);
    nh->addWidget(ndiRefresh);
    nv->addLayout(nh);
    m_ndiStatus = new QLabel;
    m_ndiStatus->setProperty("role", "caption");
    m_ndiStatus->setWordWrap(true);
    m_ndiStatus->setTextFormat(Qt::RichText);
    m_ndiStatus->setOpenExternalLinks(true);
    m_ndiStatus->setTextInteractionFlags(Qt::TextBrowserInteraction);
    nv->addWidget(m_ndiStatus);
    m_rNdi = makeRow(tr("Source name"), ndiHost);
    m_ndiSource->setMinimumHeight(Theme::controlHeight);
    connect(ndiRefresh, &QToolButton::clicked, this, [this] {
        if (!lp::ndiAvailable()) return;
        startNdi();
        lp::NdiDiscovery::shared().refresh();
        ndiSourcesChanged();
    });
    for (FieldRow* r : {&m_rHost, &m_rNdi, &m_rPort, &m_rPath, &m_rLatency, &m_rPass, &m_rIface}) dl->addWidget(r->box);
    dl->addStretch(1);
    m_details->setMinimumHeight(4 * (Theme::controlHeight + Theme::s2) + Theme::s3);
    ml->addWidget(m_details, 1);

    // Advanced
    auto* adv = new QWidget;
    auto* af = new QFormLayout(adv);
    af->setContentsMargins(Theme::s2, Theme::s1, 0, Theme::s1);
    af->setHorizontalSpacing(Theme::s3);
    af->setVerticalSpacing(Theme::s2);
    af->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_hw = new QCheckBox(tr("Hardware decoding"));
    m_hw->setChecked(m_hwAtOpen = SettingsDialog::hwaccel());
    m_deint = new QComboBox;
    m_deint->addItem(tr("Auto (interlaced frames only)"), -1);
    m_deint->addItem(tr("Off"), 0);
    m_deint->addItem(tr("Always"), 1);
    m_deintAtOpen = SettingsDialog::deinterlace();
    m_deint->setCurrentIndex(std::max(0, m_deint->findData(m_deintAtOpen)));
    m_remember = new QCheckBox(tr("Remember as default"));
    m_remember->setToolTip(tr("Without this, hardware decoding and deinterlace apply to this open only."));
    af->addRow(QString(), m_hw);
    af->addRow(tr("Deinterlace"), m_deint);
    af->addRow(QString(), m_remember);
    ml->addWidget(SectionHeader::wrap(tr("Advanced"), adv, QStringLiteral("open/advanced"), false));

    // Footer
    auto* foot = new QHBoxLayout;
    foot->setSpacing(Theme::s2);
    foot->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"));
    m_open = new QPushButton(tr("Open"));
    m_open->setProperty("variant", "primary");
    m_open->setDefault(true);
    m_open->setMinimumWidth(96);
    foot->addWidget(cancel);
    foot->addWidget(m_open);
    ml->addLayout(foot);
    root->addWidget(main, 1);

    // =========================== side column
    auto* side = new QFrame;
    side->setProperty("surface", "panel");
    side->setFixedWidth(272);
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(Theme::s3, Theme::s5, Theme::s3, Theme::s3);
    sl->setSpacing(Theme::s2);
    m_sideTabs = new Segmented;
    m_sideTabs->addItem(tr("Recent"), QStringLiteral("history"));
    m_sideTabs->addItem(tr("Favourites"), QStringLiteral("star"));
    m_sideTabs->setAccessibleName(tr("Source list"));
    sl->addWidget(m_sideTabs, 0, Qt::AlignLeft);
    m_sideList = new QListWidget;
    m_sideList->setFrameShape(QFrame::NoFrame);
    m_sideList->setStyleSheet(QStringLiteral("QListWidget { background: transparent; } QListWidget::item { border-radius: 6px; }"));
    m_sideList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_sideList->setAccessibleName(tr("Recent and favourite sources"));
    m_sideList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sl->addWidget(m_sideList, 1);
    m_sideEmpty = new QLabel;
    m_sideEmpty->setAlignment(Qt::AlignCenter);
    m_sideEmpty->setWordWrap(true);
    m_sideEmpty->setProperty("role", "muted");
    sl->addWidget(m_sideEmpty);
    root->addWidget(side);

    // =========================== wiring
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_open, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_protoGroup, &QButtonGroup::idClicked, this, [this](int id) { selectProtocol(Proto(id), true); });
    auto touch = [this](QLineEdit* e, FieldRow* r) {
        connect(e, &QLineEdit::textEdited, this, [r] { r->touched = true; });
        connect(e, &QLineEdit::editingFinished, this, [r, this] { r->touched = true; revalidate(); });
        connect(e, &QLineEdit::textChanged, this, [this] { if (m_updating) return; rebuildUrl(); revalidate(); });
    };
    touch(m_host, &m_rHost); touch(m_port, &m_rPort); touch(m_path, &m_rPath);
    touch(m_latency, &m_rLatency); touch(m_pass, &m_rPass);
    connect(m_iface, &QComboBox::currentIndexChanged, this, [this] { if (m_updating) return; rebuildUrl(); revalidate(); });
    touch(m_ndiSource->lineEdit(), &m_rNdi);
    connect(m_ndiSource, &QComboBox::activated, this, [this](int) { m_rNdi.touched = true; if (m_updating) return; rebuildUrl(); revalidate(); });
    connect(m_url, &QLineEdit::textEdited, this, &OpenSourceDialog::urlEdited);
    connect(m_paste, &QToolButton::clicked, this, [this] {
        const QString t = QApplication::clipboard()->text().trimmed();
        if (t.isEmpty()) { Toast::show(this, tr("The clipboard has no text"), Chip::Kind::Warn); return; }
        m_url->setText(t);
        urlEdited(t);
    });
    connect(m_copy, &QToolButton::clicked, this, [this] {
        QApplication::clipboard()->setText(url());
        Toast::show(this, tr("URL copied"), Chip::Kind::Ok, 1800);
    });
    connect(m_fav, &QToolButton::clicked, this, [this] { if (!url().isEmpty()) toggleFavourite(url()); });
    connect(m_sideTabs, &Segmented::currentChanged, this, [this](int) { refreshSide(); });
    connect(m_sideList, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { loadUrl(it->data(Qt::UserRole).toString()); });
    connect(m_sideList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
        loadUrl(it->data(Qt::UserRole).toString());
        if (isValid()) accept();
    });
    connect(&Theme::instance(), &Theme::changed, this, [this] { applyChipStyle(); refreshSide(); });
    applyChipStyle();

    // =========================== initial state
    m_updating = true;
    m_port->setText(QStringLiteral("9000"));
    m_updating = false;
    if (!initialUrl.isEmpty()) {
        loadUrl(initialUrl);
    } else {
        const int saved = QSettings().value("open/protocol", int(Proto::SrtCaller)).toInt();
        selectProtocol(saved >= 0 && saved <= int(Proto::Custom) ? Proto(saved) : Proto::SrtCaller, true);
    }
    m_sideTabs->setCurrentIndex(0);
    refreshSide();
    (m_proto == Proto::Custom ? m_url : m_host)->setFocus();
}

OpenSourceDialog::~OpenSourceDialog() {
    if (m_ndiListener) lp::NdiDiscovery::shared().removeListener(m_ndiListener);
}

// ---- NDI ------------------------------------------------------------------------------------------

void OpenSourceDialog::startNdi() {
    if (!m_ndiTimer) {
        m_ndiTimer = new QTimer(this);
        m_ndiTimer->setInterval(1000);
        connect(m_ndiTimer, &QTimer::timeout, this, &OpenSourceDialog::updateNdiStatus);
    }
    if (lp::ndiAvailable() && !m_ndiListener) {
        SettingsDialog::startNdiDiscovery();
        // discovery thread -> GUI thread
        QPointer<OpenSourceDialog> self(this);
        m_ndiListener = lp::NdiDiscovery::shared().addListener([self](const std::vector<lp::NdiSourceInfo>&) {
            QMetaObject::invokeMethod(qApp, [self] { if (self) self->ndiSourcesChanged(); }, Qt::QueuedConnection);
        });
        ndiSourcesChanged();
    }
    if (lp::ndiAvailable()) m_ndiTimer->start();
    updateNdiStatus();
}

void OpenSourceDialog::ndiSourcesChanged() {
    const auto list = lp::NdiDiscovery::shared().sources();
    const QString text = m_ndiSource->currentText();
    {
        QSignalBlocker b(m_ndiSource);
        const bool was = m_updating;
        m_updating = true;
        m_ndiSource->clear();
        for (const auto& s : list) {
            const QString name = QString::fromStdString(s.name);
            m_ndiSource->addItem(Icons::get(QStringLiteral("monitor")), name, name);
            m_ndiSource->setItemData(m_ndiSource->count() - 1, QString::fromStdString(s.urlAddress), Qt::ToolTipRole);
        }
        m_ndiSource->setEditText(text);
        m_updating = was;
    }
    // nothing typed yet: offer the first discovered source
    if (text.isEmpty() && !list.empty() && m_proto == Proto::Ndi && !m_rNdi.touched) {
        m_ndiSource->setCurrentIndex(0);
        rebuildUrl();
        revalidate();
    }
    updateNdiStatus();
}

void OpenSourceDialog::updateNdiStatus() {
    if (!m_ndiStatus) return;
    QString t;
    if (!lp::ndiAvailable()) {
        t = tr("%1. <a href=\"%2\">Get NDI Tools / Runtime</a>")
                .arg(QString::fromStdString(lp::ndiStatus()).toHtmlEscaped(), QString::fromLatin1(lp::kNdiToolsUrl));
        if (m_ndiTimer) m_ndiTimer->stop();
    } else {
        auto& d = lp::NdiDiscovery::shared();
        const int n = (int)d.sources().size();
        if (n > 0) t = tr("%n NDI source(s) on the network", nullptr, n);
        else if (d.searchingSeconds() < 5) t = tr("Searching\u2026");
        else t = tr("No NDI sources found yet. Sources on other subnets need extra IPs or a discovery server (Settings \u203a General).");
    }
    m_ndiStatus->setText(t);
}

void OpenSourceDialog::applyChipStyle() {
    const auto& t = Theme::tok();
    setStyleSheet(QStringLiteral(
        "QToolButton[chip=\"true\"] { border: 1px solid %1; padding: 4px 10px; }"
        "QToolButton[chip=\"true\"]:checked { border-color: %2; font-weight: 600; }"
        "QLineEdit[invalid=\"true\"] { border: 1px solid %3; }")
        .arg(t.stroke.name(), t.accent.name(), t.err.name()));
}

streamurl::Fields OpenSourceDialog::fields() const {
    streamurl::Fields f;
    f.proto = m_proto;
    f.host = m_proto == Proto::Ndi ? m_ndiSource->currentText() : m_host->text();
    f.port = m_port->text();
    f.path = m_path->text();
    f.latencyMs = m_latency->text();
    f.pass = m_pass->text();
    f.iface = m_iface->currentData().toString();
    f.custom = m_url->text();
    return f;
}

void OpenSourceDialog::applyFields(const streamurl::Fields& f) {
    m_updating = true;
    m_proto = f.proto;
    if (auto* b = m_protoGroup->button(int(f.proto))) b->setChecked(true);
    if (f.proto != Proto::Custom) {
        m_host->setText(f.host);
        if (f.proto == Proto::Ndi) m_ndiSource->setEditText(f.host);
        m_port->setText(f.port);
        m_path->setText(f.path);
        m_latency->setText(f.latencyMs);
        m_pass->setText(f.pass);
        if (f.iface.isEmpty()) m_iface->setCurrentIndex(0);
        else {
            int i = m_iface->findData(f.iface);
            if (i < 0) { m_iface->addItem(f.iface, f.iface); i = m_iface->count() - 1; }
            m_iface->setCurrentIndex(i);
        }
    }
    m_updating = false;
    updateVisibility();
}

void OpenSourceDialog::selectProtocol(Proto p, bool defaults) {
    m_proto = p;
    if (auto* b = m_protoGroup->button(int(p))) b->setChecked(true);
    if (defaults && p != Proto::Custom) {
        m_updating = true;
        m_host->setText(streamurl::defaultHost(p));
        if (p == Proto::Ndi && m_ndiSource->currentText().isEmpty() && m_ndiSource->count() > 0) m_ndiSource->setCurrentIndex(0);
        m_port->setText(streamurl::defaultPort(p));
        m_path->clear();
        m_updating = false;
        for (FieldRow* r : {&m_rHost, &m_rNdi, &m_rPort, &m_rPath, &m_rLatency, &m_rPass}) r->touched = false;
    }
    updateVisibility();
    if (p != Proto::Custom) rebuildUrl();
    else m_url->setFocus();
    m_detected->setText(p == Proto::Custom ? QString() : QString());
    revalidate();
}

void OpenSourceDialog::setProtocol(Proto p) { selectProtocol(p, true); }

void OpenSourceDialog::setFields(const streamurl::Fields& f) {
    applyFields(f);
    for (FieldRow* r : {&m_rHost, &m_rNdi, &m_rPort, &m_rPath, &m_rLatency, &m_rPass}) r->touched = true;
    rebuildUrl();
    revalidate();
}

void OpenSourceDialog::updateVisibility() {
    const Proto p = m_proto;
    m_rHost.box->setVisible(streamurl::usesHost(p) && p != Proto::Ndi);
    m_rNdi.box->setVisible(p == Proto::Ndi);
    if (p == Proto::Ndi) startNdi();
    m_rPort.box->setVisible(streamurl::usesPort(p));
    m_rPath.box->setVisible(streamurl::usesPath(p));
    m_rLatency.box->setVisible(streamurl::usesLatency(p));
    m_rPass.box->setVisible(streamurl::usesPass(p));
    m_rIface.box->setVisible(streamurl::usesIface(p));
    m_hint->setText(tr(info(p).hint));
    switch (p) {
    case Proto::SrtCaller: m_host->setPlaceholderText(tr("encoder.example.com")); break;
    case Proto::Rtmp: m_host->setPlaceholderText(tr("server.example.com")); m_path->setPlaceholderText(tr("live/streamkey")); break;
    case Proto::Hls: m_host->setPlaceholderText(tr("cdn.example.com")); m_path->setPlaceholderText(tr("path/index.m3u8")); break;
    case Proto::Rtsp: m_host->setPlaceholderText(tr("camera.local")); m_path->setPlaceholderText(tr("stream1")); break;
    case Proto::Ndi: m_host->setPlaceholderText(tr("MACHINE (Source name)")); break;
    case Proto::UdpMulticast: m_host->setPlaceholderText(tr("239.1.1.1")); break;
    default: m_host->setPlaceholderText(QString()); break;
    }
    m_rHost.label->setText(p == Proto::Ndi ? tr("Source name") : p == Proto::SrtListener || p == Proto::Udp ? tr("Bind address")
                           : p == Proto::UdpMulticast ? tr("Multicast group") : tr("Host / address"));
    m_rPath.label->setText(p == Proto::Rtmp ? tr("App / stream key") : p == Proto::Hls ? tr("Playlist path") : tr("Stream path"));
}

void OpenSourceDialog::rebuildUrl() {
    if (m_updating || m_proto == Proto::Custom) return;
    m_url->setText(streamurl::build(fields()));
    m_url->setCursorPosition(0);
    m_urlTouched = false;
}

void OpenSourceDialog::urlEdited(const QString& text) {
    m_urlTouched = true;
    const auto f = streamurl::parse(text);
    if (f.proto != Proto::Custom) {
        applyFields(f);
        m_detected->setText(Theme::statusGlyph(Theme::Status::Ok) + QStringLiteral(" ") + tr("Recognised as %1").arg(protoName(f.proto)));
        m_detected->setProperty("tone", "ok");
    } else {
        m_proto = Proto::Custom;
        if (auto* b = m_protoGroup->button(int(Proto::Custom))) b->setChecked(true);
        updateVisibility();
        m_detected->setText(text.trimmed().isEmpty() ? QString() : tr("Custom URL or file path"));
        m_detected->setProperty("tone", "muted");
    }
    Theme::repolish(m_detected);
    revalidate();
}

void OpenSourceDialog::loadUrl(const QString& u) {
    m_url->setText(u);
    m_url->setCursorPosition(0);
    urlEdited(u);
    m_urlTouched = false;
    m_url->setFocus();
}

void OpenSourceDialog::revalidate() {
    const auto f = fields();
    const auto v = streamurl::validate(f);
    auto show = [](FieldRow& r, QLineEdit* e, const streamurl::Issue& i) {
        const bool vis = !r.box->isHidden();
        const bool showErr = vis && !i.ok() && !(i.required && !r.touched);
        r.err->setText(showErr ? Theme::statusGlyph(Theme::Status::Err) + QStringLiteral(" ") + i.msg : QString());
        r.err->setVisible(showErr);
        if (e->property("invalid").toBool() != showErr) { e->setProperty("invalid", showErr); Theme::repolish(e); }
    };
    show(m_rHost, m_host, v.host); show(m_rNdi, m_ndiSource->lineEdit(), v.host);
    show(m_rPort, m_port, v.port); show(m_rPath, m_path, v.path);
    show(m_rLatency, m_latency, v.latency); show(m_rPass, m_pass, v.pass);
    if (m_proto == Proto::Custom) {
        const bool bad = !v.custom.ok() && m_urlTouched;
        if (bad) { m_detected->setText(Theme::statusGlyph(Theme::Status::Err) + QStringLiteral(" ") + v.custom.msg); m_detected->setProperty("tone", "err"); Theme::repolish(m_detected); }
    }
    const QString u = url();
    const bool fav = !u.isEmpty() && favourites().contains(u);
    m_fav->setIconName(fav ? QStringLiteral("star-filled") : QStringLiteral("star"));
    m_fav->setIconRole(fav ? Icons::Role::Warn : Icons::Role::Normal);
    m_fav->setToolTip(fav ? tr("Remove from favourites") : tr("Add to favourites"));
    m_fav->setEnabled(!u.isEmpty());
    m_copy->setEnabled(!u.isEmpty());
    m_open->setEnabled(v.valid());
}

bool OpenSourceDialog::isValid() const { return streamurl::validate(fields()).valid(); }

// ---- recent / favourites -----------------------------------------------------------------------

void OpenSourceDialog::refreshSide() {
    const bool favTab = m_sideTabs->currentIndex() == 1;
    const QStringList list = favTab ? favourites() : QSettings().value("history").toStringList();
    const QStringList favs = favourites();
    m_sideList->clear();
    m_sideEmpty->setVisible(list.isEmpty());
    m_sideList->setVisible(!list.isEmpty());
    m_sideEmpty->setText(favTab ? tr("No favourites yet.\nClick the star next to a URL to keep it here.") : tr("No recent sources yet."));
    const QFontMetrics fmT(Theme::font(Theme::FontRole::BodyStrong)), fmS(Theme::font(Theme::FontRole::Caption));
    for (const QString& u : list) {
        auto* it = new QListWidgetItem(m_sideList);
        it->setData(Qt::UserRole, u);
        it->setSizeHint(QSize(0, 48));
        it->setToolTip(SourcePill::redacted(u));
        auto* w = new QWidget;
        auto* h = new QHBoxLayout(w);
        h->setContentsMargins(Theme::s2, 0, Theme::s1, 0);
        h->setSpacing(Theme::s2);
        auto* ic = new QLabel;
        ic->setFixedSize(Theme::iconMd, Theme::iconMd);
        ic->setPixmap(Icons::pixmap(iconForUrl(u), Theme::iconMd, Theme::tok().fgMuted));
        auto* col = new QVBoxLayout;
        col->setSpacing(0);
        auto* t = new QLabel(fmT.elidedText(SourcePill::shortName(u), Qt::ElideMiddle, 150));
        t->setFont(Theme::font(Theme::FontRole::BodyStrong));
        auto* s = new QLabel(fmS.elidedText(SourcePill::protocol(u) + QStringLiteral("  ·  ") + SourcePill::redacted(u), Qt::ElideMiddle, 150));
        s->setProperty("role", "caption");
        col->addStretch(1);
        col->addWidget(t);
        col->addWidget(s);
        col->addStretch(1);
        auto* star = new IconButton(favs.contains(u) ? QStringLiteral("star-filled") : QStringLiteral("star"),
                                    favs.contains(u) ? tr("Remove from favourites") : tr("Add to favourites"), w);
        star->setIconRole(favs.contains(u) ? Icons::Role::Warn : Icons::Role::Muted);
        connect(star, &QToolButton::clicked, this, [this, u] { toggleFavourite(u); });
        h->addWidget(ic);
        h->addLayout(col, 1);
        h->addWidget(star);
        m_sideList->setItemWidget(it, w);
    }
}

void OpenSourceDialog::toggleFavourite(const QString& u) {
    QStringList f = favourites();
    if (!f.removeOne(u)) f.prepend(u);
    QSettings().setValue("open/favourites", f);
    refreshSide();
    revalidate();
}

// ---- result ---------------------------------------------------------------------------------------

QString OpenSourceDialog::url() const { return m_url->text().trimmed(); }

void OpenSourceDialog::accept() {
    if (!isValid()) return;
    QSettings().setValue("open/protocol", int(m_proto));
    if (m_remember->isChecked()) {
        SettingsDialog::setDeinterlace(m_deint->currentData().toInt());
        SettingsDialog::setHwaccel(m_hw->isChecked());
        emit SettingsDialog::notifier().changed();
    }
    QDialog::accept();
}

lp::OpenOptions OpenSourceDialog::options() const {
    lp::OpenOptions o;
    o.url = url().toStdString();
    o.hwaccel = m_hw->isChecked();
    o.deinterlace = m_deint->currentData().toInt();   // per open only; the global default is changed by "Remember as default"
    o.prerollSeconds = SettingsDialog::prerollSeconds();
    o.openTimeoutSec = SettingsDialog::openTimeout();
    return o;
}
