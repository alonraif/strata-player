#pragma once
// StreamUrl: build / parse / validate the protocol-preset form of the Open stream dialog (QtCore only, unit
// tested in tests/unit/ui_streamurl_test.cpp).
#include <QString>

namespace streamurl {

enum class Proto { SrtCaller, SrtListener, Udp, UdpMulticast, Rtp, Rtmp, Hls, Rtsp, Ndi, Custom };

struct Fields {
    Proto proto = Proto::Custom;
    QString host, port, path;
    QString latencyMs = QStringLiteral("120");
    QString pass;
    QString iface;      // local IPv4 address for localaddr= (multicast / RTP), empty = default
    QString custom;     // the raw URL / path for Proto::Custom
    // Query items the form has no field for (srt streamid, pkt_size, buffer_size, timeout, ...), percent-encoded
    // "k=v&k2=v2". Kept by parse() and appended by build() so editing a field never drops them.
    QString extraQuery;
};

struct Issue {
    QString msg;            // empty = valid
    bool required = false;  // "missing value" (UI shows it only once the field was touched)
    bool ok() const { return msg.isEmpty(); }
};
struct Validation {
    Issue host, port, path, latency, pass, custom;
    bool valid() const { return host.ok() && port.ok() && path.ok() && latency.ok() && pass.ok() && custom.ok(); }
};

// Which fields a protocol uses.
bool usesHost(Proto p);
bool usesPort(Proto p);
bool usesPath(Proto p);
bool usesLatency(Proto p);
bool usesPass(Proto p);
bool usesIface(Proto p);

QString defaultHost(Proto p);
QString defaultPort(Proto p);

bool isMulticastAddress(const QString& host);   // IPv4 224.0.0.0 - 239.255.255.255

// Hosts containing ':' (IPv6 literals) are bracketed: srt://[::1]:9000.
QString build(const Fields& f);
// Recognises srt:// udp:// rtp:// rtmp:// http(s)://...m3u8 rtsp:// ndi://; anything else (files, rtmps,
// rendezvous SRT, ...) yields Proto::Custom with `custom` = the input. SRT latency is microseconds on the wire
// (FFmpeg); a value below 1000 is taken as already being milliseconds (latency=120).
Fields parse(const QString& url);
Validation validate(const Fields& f);

} // namespace streamurl
