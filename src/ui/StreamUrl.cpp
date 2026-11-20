#include "StreamUrl.h"
#include <algorithm>
#include <QCoreApplication>
#include <QUrl>
#include <QUrlQuery>

namespace streamurl {
namespace {
QString tr(const char* s) { return QCoreApplication::translate("StreamUrl", s); }

// IPv6 literals need brackets in a URL authority.
QString hostPart(const QString& h) {
    return h.contains(QLatin1Char(':')) && !h.startsWith(QLatin1Char('[')) ? QStringLiteral("[%1]").arg(h) : h;
}

// Appends the user's extra query items to `base` ("k=v" list); an extra item replaces a base item with the same key.
QString joinQuery(QStringList base, const QString& extra) {
    const QStringList ex = extra.split(QLatin1Char('&'), Qt::SkipEmptyParts);
    for (const QString& e : ex) {
        const QString key = e.section(QLatin1Char('='), 0, 0);
        base.erase(std::remove_if(base.begin(), base.end(), [&](const QString& b) { return b.section(QLatin1Char('='), 0, 0) == key; }), base.end());
    }
    base += ex;
    return base.join(QLatin1Char('&'));
}

// Query items of `u` whose keys are not in `known`, re-encoded as "k=v&...".
QString extraItems(const QUrlQuery& q, std::initializer_list<const char*> known) {
    QStringList out;
    for (const auto& [k, v] : q.queryItems(QUrl::FullyEncoded)) {
        bool isKnown = false;
        for (const char* kn : known) isKnown = isKnown || k == QLatin1String(kn);
        if (!isKnown) out << (v.isEmpty() ? k : k + QLatin1Char('=') + v);
    }
    return out.join(QLatin1Char('&'));
}

bool allDigits(const QString& s) {
    if (s.isEmpty()) return false;
    for (QChar c : s) if (!c.isDigit()) return false;
    return true;
}
}

bool usesHost(Proto p) { return p != Proto::Custom; }
bool usesPort(Proto p) { return p != Proto::Custom && p != Proto::Ndi; }
bool usesPath(Proto p) { return p == Proto::Rtmp || p == Proto::Hls || p == Proto::Rtsp; }
bool usesLatency(Proto p) { return p == Proto::SrtCaller || p == Proto::SrtListener; }
bool usesPass(Proto p) { return p == Proto::SrtCaller || p == Proto::SrtListener; }
bool usesIface(Proto p) { return p == Proto::UdpMulticast || p == Proto::Rtp; }

QString defaultHost(Proto p) {
    switch (p) {
    case Proto::SrtListener: case Proto::Udp: return QStringLiteral("0.0.0.0");
    case Proto::UdpMulticast: case Proto::Rtp: return QStringLiteral("239.1.1.1");
    default: return {};
    }
}
QString defaultPort(Proto p) {
    switch (p) {
    case Proto::SrtCaller: case Proto::SrtListener: return QStringLiteral("9000");
    case Proto::Udp: case Proto::UdpMulticast: return QStringLiteral("5000");
    case Proto::Rtp: return QStringLiteral("5004");
    case Proto::Rtmp: return QStringLiteral("1935");
    case Proto::Hls: return QStringLiteral("443");
    case Proto::Rtsp: return QStringLiteral("554");
    default: return {};
    }
}

bool isMulticastAddress(const QString& host) {
    const QStringList p = host.trimmed().split('.');
    if (p.size() != 4) return false;
    int first = -1;
    for (int i = 0; i < 4; ++i) {
        if (!allDigits(p[i]) || p[i].size() > 3 || p[i].toInt() > 255) return false;
        if (i == 0) first = p[i].toInt();
    }
    return first >= 224 && first <= 239;
}

QString build(const Fields& f) {
    const QString host = hostPart(f.host.trimmed()), path = f.path.trimmed(), port = f.port.trimmed();
    switch (f.proto) {
    case Proto::SrtCaller:
    case Proto::SrtListener: {
        bool ok = false;
        const int ms = f.latencyMs.toInt(&ok);
        QStringList q{QStringLiteral("mode=") + (f.proto == Proto::SrtCaller ? "caller" : "listener"),
                      QStringLiteral("latency=%1").arg(ok ? qlonglong(ms) * 1000 : 0)};
        if (!f.pass.isEmpty()) q << "passphrase=" + QString::fromLatin1(QUrl::toPercentEncoding(f.pass));
        return QStringLiteral("srt://%1:%2?").arg(host, port) + joinQuery(q, f.extraQuery);
    }
    case Proto::Udp:
        return QStringLiteral("udp://%1:%2?").arg(host, port) +
               joinQuery({QStringLiteral("fifo_size=5000000"), QStringLiteral("overrun_nonfatal=1")}, f.extraQuery);
    case Proto::UdpMulticast:
    case Proto::Rtp: {
        QString u = QStringLiteral("%1://%2:%3").arg(f.proto == Proto::Rtp ? "rtp" : "udp", host, port);
        QStringList q;
        if (f.proto == Proto::UdpMulticast) q << "fifo_size=5000000" << "overrun_nonfatal=1";
        if (!f.iface.isEmpty()) q << "localaddr=" + f.iface;
        const QString qs = joinQuery(q, f.extraQuery);
        if (!qs.isEmpty()) u += "?" + qs;
        return u;
    }
    case Proto::Rtmp: return QStringLiteral("rtmp://%1:%2/%3").arg(host, port, path);
    case Proto::Hls: {
        const int pt = port.toInt();
        return QStringLiteral("%1://%2%3/%4").arg(pt == 80 ? "http" : "https", host,
                                                 (pt == 80 || pt == 443) ? QString() : ":" + port, path);
    }
    case Proto::Rtsp: return QStringLiteral("rtsp://%1:%2/%3").arg(host, port, path);
    case Proto::Ndi: return QStringLiteral("ndi://%1").arg(f.host.trimmed());
    case Proto::Custom: return f.custom.trimmed();
    }
    return {};
}

Fields parse(const QString& urlIn) {
    Fields f;
    f.proto = Proto::Custom;
    const QString s = urlIn.trimmed();
    f.custom = s;
    if (s.startsWith(QLatin1String("ndi://"), Qt::CaseInsensitive)) {
        f.proto = Proto::Ndi;
        f.host = QUrl::fromPercentEncoding(s.mid(6).toUtf8());
        return f;
    }
    QString authFixed = s;
    // udp://@239.1.1.1:5000 is the classic multicast spelling; QUrl treats '@' as empty user-info, drop it.
    authFixed.replace(QLatin1String("://@"), QLatin1String("://"));
    const QUrl u(authFixed, QUrl::StrictMode);
    if (!u.isValid() || u.scheme().isEmpty() || u.host().isEmpty()) {
        // srt://:9000?mode=listener has an empty host: still SRT
        if (!(u.isValid() && u.scheme() == QLatin1String("srt") && u.port() > 0)) return f;
    }
    const QString scheme = u.scheme().toLower();
    const QUrlQuery q(u);
    const QString host = u.host();
    const int port = u.port(-1);
    auto setHP = [&](const QString& defPort) {
        f.host = host;
        f.port = port > 0 ? QString::number(port) : defPort;
    };
    if (scheme == QLatin1String("srt")) {
        const QString mode = q.queryItemValue("mode").toLower();
        if (!mode.isEmpty() && mode != QLatin1String("caller") && mode != QLatin1String("listener")) return f;   // rendezvous
        f.proto = mode == QLatin1String("listener") ? Proto::SrtListener : Proto::SrtCaller;
        setHP(QStringLiteral("9000"));
        bool ok = false;
        const qlonglong v = q.queryItemValue("latency").toLongLong(&ok);
        // microseconds (FFmpeg); values below 1000 can only sensibly be milliseconds
        f.latencyMs = !ok || v < 0 ? QStringLiteral("120") : QString::number(v < 1000 ? v : v / 1000);
        f.pass = QUrl::fromPercentEncoding(q.queryItemValue("passphrase", QUrl::FullyEncoded).toUtf8());
        f.extraQuery = extraItems(q, {"mode", "latency", "passphrase"});
        return f;
    }
    if (scheme == QLatin1String("udp")) {
        f.proto = isMulticastAddress(host) ? Proto::UdpMulticast : Proto::Udp;
        setHP(QStringLiteral("5000"));
        f.iface = q.queryItemValue("localaddr");
        // fifo_size / overrun_nonfatal are rebuilt with the defaults unless the URL set its own values
        QString ex = extraItems(q, {"localaddr"});
        for (const char* def : {"fifo_size=5000000", "overrun_nonfatal=1"}) {
            QStringList items = ex.split(QLatin1Char('&'), Qt::SkipEmptyParts);
            items.removeAll(QLatin1String(def));
            ex = items.join(QLatin1Char('&'));
        }
        f.extraQuery = ex;
        return f;
    }
    if (scheme == QLatin1String("rtp")) {
        f.proto = Proto::Rtp;
        setHP(QStringLiteral("5004"));
        f.iface = q.queryItemValue("localaddr");
        f.extraQuery = extraItems(q, {"localaddr"});
        return f;
    }
    if (scheme == QLatin1String("rtmp") || scheme == QLatin1String("rtsp")) {
        f.proto = scheme == QLatin1String("rtmp") ? Proto::Rtmp : Proto::Rtsp;
        setHP(f.proto == Proto::Rtmp ? QStringLiteral("1935") : QStringLiteral("554"));
        QString p = u.path(QUrl::FullyEncoded);
        if (p.startsWith('/')) p.remove(0, 1);
        if (u.hasQuery()) p += "?" + u.query(QUrl::FullyEncoded);
        f.path = p;
        return f;
    }
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        if (!u.path().contains(QLatin1String("m3u8"), Qt::CaseInsensitive)) return f;
        const bool https = scheme == QLatin1String("https");
        if (port > 0 && !(https ? port == 443 : port == 80) && (port == 80 || port == 443)) return f;
        if (!https && port > 0 && port != 80) return f;   // http on a custom port cannot be expressed by the preset
        f.proto = Proto::Hls;
        f.host = host;
        f.port = port > 0 ? QString::number(port) : (https ? QStringLiteral("443") : QStringLiteral("80"));
        QString p = u.path(QUrl::FullyEncoded);
        if (p.startsWith('/')) p.remove(0, 1);
        if (u.hasQuery()) p += "?" + u.query(QUrl::FullyEncoded);
        f.path = p;
        return f;
    }
    return f;
}

Validation validate(const Fields& f) {
    Validation v;
    if (f.proto == Proto::Custom) {
        if (f.custom.trimmed().isEmpty()) v.custom = {tr("Enter a file path or URL"), true};
        return v;
    }
    const QString host = f.host.trimmed();
    if (host.isEmpty()) v.host = {f.proto == Proto::Ndi ? tr("Enter the NDI source name") : tr("Host or address is required"), true};
    else if (f.proto == Proto::UdpMulticast && !isMulticastAddress(host))
        v.host = {tr("Multicast address must be 224.0.0.0 to 239.255.255.255"), false};
    else if (host.contains(' ') || host.contains('/'))
        if (f.proto != Proto::Ndi) v.host = {tr("Host must not contain spaces or slashes"), false};
    if (usesPort(f.proto)) {
        const QString p = f.port.trimmed();
        if (p.isEmpty()) v.port = {tr("Port is required"), true};
        else if (!allDigits(p) || p.toInt() < 1 || p.toInt() > 65535) v.port = {tr("Port must be 1 to 65535"), false};
    }
    if (usesPath(f.proto) && f.path.trimmed().isEmpty() && f.proto != Proto::Hls)
        v.path = {f.proto == Proto::Rtmp ? tr("App / stream key is required") : tr("Stream path is required"), true};
    if (f.proto == Proto::Hls && f.path.trimmed().isEmpty()) v.path = {tr("Playlist path is required"), true};
    if (usesLatency(f.proto)) {
        const QString l = f.latencyMs.trimmed();
        if (l.isEmpty()) v.latency = {tr("Latency is required"), true};
        else if (!allDigits(l) || l.toInt() > 60000) v.latency = {tr("Latency must be a number from 0 to 60000 ms"), false};
    }
    if (usesPass(f.proto) && !f.pass.isEmpty() && (f.pass.size() < 10 || f.pass.size() > 79))
        v.pass = {tr("Passphrase must be 10 to 79 characters (now %1)").arg(f.pass.size()), false};
    return v;
}

} // namespace streamurl
