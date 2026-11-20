#include "OpenSourceDialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QSpinBox>
#include <QUrl>
#include "SettingsDialog.h"

namespace {
enum Preset { Custom, SrtCaller, SrtListener, UdpUnicast, UdpMulticast, Rtp, Rtmp, Hls, Rtsp, Ndi };
}

OpenSourceDialog::OpenSourceDialog(QWidget* parent, const QString& initialUrl) : QDialog(parent) {
    setWindowTitle(tr("Open source"));
    setMinimumWidth(520);
    m_form = new QFormLayout(this);
    m_preset = new QComboBox;
    m_preset->addItems({tr("Custom URL"), tr("SRT (caller)"), tr("SRT (listener)"), tr("UDP unicast (MPEG-TS)"),
                        tr("UDP multicast (MPEG-TS)"), tr("RTP"), tr("RTMP"), tr("HLS"), tr("RTSP"), tr("NDI")});
    m_mode = new QComboBox; m_mode->addItems({"caller", "listener", "rendezvous"});
    m_host = new QLineEdit; m_port = new QSpinBox; m_port->setRange(0, 65535);
    m_path = new QLineEdit;
    m_latency = new QSpinBox; m_latency->setRange(0, 60000); m_latency->setSuffix(" ms"); m_latency->setValue(120);
    m_pass = new QLineEdit; m_pass->setEchoMode(QLineEdit::Password); m_pass->setPlaceholderText(tr("none (10-79 chars)"));
    m_iface = new QComboBox;
    m_iface->addItem(tr("(default interface)"), QString());
    for (const auto& ni : QNetworkInterface::allInterfaces())
        for (const auto& e : ni.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol && !e.ip().isLoopback())
                m_iface->addItem(QString("%1 (%2)").arg(ni.humanReadableName(), e.ip().toString()), e.ip().toString());
    m_url = new QLineEdit(initialUrl);
    m_url->setPlaceholderText(tr("file path or URL"));
    m_hw = new QCheckBox(tr("Hardware decoding"));
    m_hw->setChecked(SettingsDialog::hwaccel());
    m_hint = new QLabel; m_hint->setWordWrap(true); m_hint->setStyleSheet("color: gray");

    m_form->addRow(tr("Preset"), m_preset);
    m_form->addRow(tr("Mode"), m_mode);
    m_form->addRow(tr("Host / address"), m_host);
    m_form->addRow(tr("Port"), m_port);
    m_form->addRow(tr("Path / stream key"), m_path);
    m_form->addRow(tr("Latency"), m_latency);
    m_form->addRow(tr("Passphrase"), m_pass);
    m_form->addRow(tr("Interface"), m_iface);
    m_form->addRow(m_hint);
    m_form->addRow(tr("URL"), m_url);
    m_form->addRow(m_hw);
    m_deint = new QComboBox;
    m_deint->addItem(tr("Auto (interlaced frames only)"), -1);
    m_deint->addItem(tr("Off"), 0);
    m_deint->addItem(tr("Always"), 1);
    m_deint->setCurrentIndex(std::max(0, m_deint->findData(SettingsDialog::deinterlace())));
    m_form->addRow(tr("Deinterlace"), m_deint);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_preset, &QComboBox::currentIndexChanged, this, [this] { presetChanged(); });
    for (auto* w : {static_cast<QWidget*>(m_host), static_cast<QWidget*>(m_path), static_cast<QWidget*>(m_pass)})
        connect(qobject_cast<QLineEdit*>(w), &QLineEdit::textChanged, this, [this] { rebuild(); });
    connect(m_port, &QSpinBox::valueChanged, this, [this] { rebuild(); });
    connect(m_latency, &QSpinBox::valueChanged, this, [this] { rebuild(); });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] { rebuild(); });
    connect(m_iface, &QComboBox::currentIndexChanged, this, [this] { rebuild(); });
    presetChanged();
    if (!initialUrl.isEmpty()) { m_preset->setCurrentIndex(Custom); m_url->setText(initialUrl); }
}

void OpenSourceDialog::setRowVisible(QWidget* w, bool v) {
    w->setVisible(v);
    if (auto* l = m_form->labelForField(w)) l->setVisible(v);
}

void OpenSourceDialog::presetChanged() {
    const int p = m_preset->currentIndex();
    m_updating = true;
    m_host->clear(); m_path->clear();
    setRowVisible(m_mode, false);   // mode is implied by the preset (caller / listener); rendezvous via Custom URL
    setRowVisible(m_host, p != Custom);
    setRowVisible(m_port, p != Custom && p != Ndi);
    setRowVisible(m_path, p == Rtmp || p == Hls || p == Rtsp || p == Ndi);
    setRowVisible(m_latency, p == SrtCaller || p == SrtListener);
    setRowVisible(m_pass, p == SrtCaller || p == SrtListener);
    setRowVisible(m_iface, p == UdpMulticast || p == Rtp);
    m_hint->clear();
    switch (p) {
    case SrtCaller: m_host->setPlaceholderText("encoder.example.com"); m_port->setValue(9000); m_hint->setText(tr("Connect to a remote SRT listener.")); break;
    case SrtListener: m_host->setText("0.0.0.0"); m_port->setValue(9000); m_hint->setText(tr("Wait for a remote SRT caller on this port.")); break;
    case UdpUnicast: m_host->setText("0.0.0.0"); m_port->setValue(5000); break;
    case UdpMulticast: m_host->setText("239.1.1.1"); m_port->setValue(5000); m_hint->setText(tr("Interface selection is passed as localaddr= (FFmpeg udp protocol).")); break;
    case Rtp: m_host->setText("239.1.1.1"); m_port->setValue(5004); break;
    case Rtmp: m_host->setPlaceholderText("server.example.com"); m_port->setValue(1935); m_path->setPlaceholderText("live/streamkey"); break;
    case Hls: m_host->setPlaceholderText("cdn.example.com"); m_port->setValue(443); m_path->setPlaceholderText("path/index.m3u8"); m_hint->setText(tr("Port 443 uses https, 80 http.")); break;
    case Rtsp: m_host->setPlaceholderText("camera.local"); m_port->setValue(554); m_path->setPlaceholderText("stream1"); break;
    case Ndi: m_host->setPlaceholderText(tr("SOURCE NAME (MACHINE)")); m_hint->setText(tr("Requires the NDI Runtime; source name as shown by NDI Studio Monitor.")); break;
    default: break;
    }
    m_updating = false;
    rebuild();
}

void OpenSourceDialog::rebuild() {
    if (m_updating) return;
    const int p = m_preset->currentIndex();
    if (p == Custom) return;
    const QString host = m_host->text().trimmed();
    const QString path = m_path->text().trimmed();
    const QString port = QString::number(m_port->value());
    QString u;
    switch (p) {
    case SrtCaller:
    case SrtListener: {
        u = QString("srt://%1:%2?mode=%3&latency=%4").arg(host, port, p == SrtCaller ? "caller" : "listener").arg(m_latency->value() * 1000);
        if (!m_pass->text().isEmpty()) u += "&passphrase=" + QString::fromLatin1(QUrl::toPercentEncoding(m_pass->text()));
        break;
    }
    case UdpUnicast: u = QString("udp://%1:%2?fifo_size=5000000&overrun_nonfatal=1").arg(host, port); break;
    case UdpMulticast:
    case Rtp: {
        u = QString("%1://%2:%3").arg(p == Rtp ? "rtp" : "udp", host, port);
        QStringList q;
        if (p == UdpMulticast) q << "fifo_size=5000000" << "overrun_nonfatal=1";
        const QString ifc = m_iface->currentData().toString();
        if (!ifc.isEmpty()) q << "localaddr=" + ifc;
        if (!q.isEmpty()) u += "?" + q.join('&');
        break;
    }
    case Rtmp: u = QString("rtmp://%1:%2/%3").arg(host, port, path); break;
    case Hls: {
        int pt = m_port->value();
        u = QString("%1://%2%3/%4").arg(pt == 80 ? "http" : "https", host, (pt == 80 || pt == 443) ? QString() : ":" + port, path);
        break;
    }
    case Rtsp: u = QString("rtsp://%1:%2/%3").arg(host, port, path); break;
    case Ndi: u = QString("ndi://%1").arg(host); break;
    }
    m_url->setText(u);
}

QString OpenSourceDialog::url() const { return m_url->text().trimmed(); }

lp::OpenOptions OpenSourceDialog::options() const {
    lp::OpenOptions o;
    o.url = url().toStdString();
    o.hwaccel = m_hw->isChecked();
    o.deinterlace = m_deint->currentData().toInt();
    SettingsDialog::setDeinterlace(o.deinterlace);
    o.prerollSeconds = SettingsDialog::prerollSeconds();
    o.openTimeoutSec = SettingsDialog::openTimeout();
    return o;
}
