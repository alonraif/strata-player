#include <gtest/gtest.h>
#include <QUrl>
#include "ui/StreamUrl.h"
using namespace streamurl;

TEST(StreamUrl, ParseSrt) {
    Fields f = parse("srt://enc.example.com:9100?mode=caller&latency=250000&passphrase=abc%20def1234");
    EXPECT_EQ(f.proto, Proto::SrtCaller);
    EXPECT_EQ(f.host, "enc.example.com");
    EXPECT_EQ(f.port, "9100");
    EXPECT_EQ(f.latencyMs, "250");
    EXPECT_EQ(f.pass, "abc def1234");
    f = parse("srt://0.0.0.0:9000?mode=listener&latency=120000");
    EXPECT_EQ(f.proto, Proto::SrtListener);
    EXPECT_EQ(parse("srt://h:1?mode=rendezvous").proto, Proto::Custom);
}
TEST(StreamUrl, ParseUdpRtp) {
    Fields f = parse("udp://@239.10.1.2:5500");
    EXPECT_EQ(f.proto, Proto::UdpMulticast);
    EXPECT_EQ(f.host, "239.10.1.2");
    EXPECT_EQ(f.port, "5500");
    EXPECT_EQ(parse("udp://0.0.0.0:5000?fifo_size=5000000").proto, Proto::Udp);
    f = parse("rtp://239.1.1.1:5004?localaddr=10.0.0.5");
    EXPECT_EQ(f.proto, Proto::Rtp);
    EXPECT_EQ(f.iface, "10.0.0.5");
}
TEST(StreamUrl, ParseRtmpHlsRtspNdi) {
    Fields f = parse("rtmp://srv.example.com/live/key1");
    EXPECT_EQ(f.proto, Proto::Rtmp);
    EXPECT_EQ(f.port, "1935");
    EXPECT_EQ(f.path, "live/key1");
    f = parse("https://cdn.example.com/a/index.m3u8");
    EXPECT_EQ(f.proto, Proto::Hls);
    EXPECT_EQ(f.port, "443");
    EXPECT_EQ(f.path, "a/index.m3u8");
    EXPECT_EQ(parse("https://cdn.example.com/video.mp4").proto, Proto::Custom);
    EXPECT_EQ(parse("rtsp://cam.local:8554/s1").port, "8554");
    f = parse("ndi://STUDIO (CAM 1)");
    EXPECT_EQ(f.proto, Proto::Ndi);
    EXPECT_EQ(f.host, "STUDIO (CAM 1)");
    EXPECT_EQ(parse("/tmp/file.ts").proto, Proto::Custom);
}
TEST(StreamUrl, BuildRoundTrip) {
    for (const char* u : {"srt://enc.example.com:9000?mode=caller&latency=120000",
                          "srt://0.0.0.0:9000?mode=listener&latency=500000&passphrase=0123456789",
                          "udp://0.0.0.0:5000?fifo_size=5000000&overrun_nonfatal=1",
                          "udp://239.1.1.1:5000?fifo_size=5000000&overrun_nonfatal=1&localaddr=10.0.0.5",
                          "rtp://239.1.1.1:5004", "rtmp://s.example.com:1935/live/key",
                          "https://cdn.example.com/p/index.m3u8", "rtsp://cam.local:554/stream1", "ndi://SRC (PC)"})
        EXPECT_EQ(build(parse(u)).toStdString(), std::string(u)) << u;
}
TEST(StreamUrl, Validate) {
    Fields f; f.proto = Proto::SrtCaller;
    EXPECT_FALSE(validate(f).valid());          // host + port empty
    f.host = "h"; f.port = "9000";
    EXPECT_TRUE(validate(f).valid());
    f.port = "70000";
    EXPECT_FALSE(validate(f).port.ok());
    f.port = "9000"; f.pass = "short";
    EXPECT_FALSE(validate(f).pass.ok());
    f.pass = "0123456789";
    EXPECT_TRUE(validate(f).valid());
    f.latencyMs = "x";
    EXPECT_FALSE(validate(f).latency.ok());
    Fields m; m.proto = Proto::UdpMulticast; m.host = "10.0.0.1"; m.port = "5000";
    EXPECT_FALSE(validate(m).host.ok());
    m.host = "239.255.255.255";
    EXPECT_TRUE(validate(m).valid());
    EXPECT_FALSE(isMulticastAddress("240.0.0.0"));
}
TEST(StreamUrl, KeepsUnknownQueryItems) {
    Fields f = parse("srt://enc.example.com:9000?mode=caller&latency=200000&streamid=%23!::r=live/cam1&pkt_size=1316");
    EXPECT_EQ(f.proto, Proto::SrtCaller);
    EXPECT_EQ(f.latencyMs, "200");
    f.port = "9001";   // editing a field must not drop the extra items
    const QString u = build(f);
    EXPECT_TRUE(QUrl::fromPercentEncoding(u.toUtf8()).contains("streamid=#!::r=live/cam1")) << u.toStdString();
    EXPECT_TRUE(u.contains("pkt_size=1316")) << u.toStdString();
    EXPECT_TRUE(u.startsWith("srt://enc.example.com:9001?mode=caller&latency=200000")) << u.toStdString();
    Fields d = parse("udp://0.0.0.0:5000?fifo_size=1000&buffer_size=65536&timeout=5000000");
    EXPECT_EQ(d.proto, Proto::Udp);
    const QString du = build(d);
    EXPECT_TRUE(du.contains("buffer_size=65536")) << du.toStdString();
    EXPECT_TRUE(du.contains("timeout=5000000")) << du.toStdString();
    EXPECT_TRUE(du.contains("fifo_size=1000")) << du.toStdString();
    EXPECT_FALSE(du.contains("fifo_size=5000000")) << du.toStdString();
    EXPECT_EQ(build(parse("rtp://239.1.1.1:5004?localaddr=10.0.0.5&ttl=4")).toStdString(),
              "rtp://239.1.1.1:5004?localaddr=10.0.0.5&ttl=4");
}
TEST(StreamUrl, SrtLatencyUnits) {
    EXPECT_EQ(parse("srt://h:9000?latency=120").latencyMs, "120");        // looks like ms: keep it
    EXPECT_EQ(parse("srt://h:9000?latency=120000").latencyMs, "120");     // microseconds (FFmpeg)
    EXPECT_EQ(parse("srt://h:9000").latencyMs, "120");                    // default
}
TEST(StreamUrl, Ipv6Hosts) {
    Fields f = parse("srt://[2001:db8::1]:9000?mode=caller&latency=120000");
    EXPECT_EQ(f.proto, Proto::SrtCaller);
    EXPECT_EQ(f.host, "2001:db8::1");
    EXPECT_EQ(build(f).toStdString(), "srt://[2001:db8::1]:9000?mode=caller&latency=120000");
    Fields u; u.proto = Proto::Udp; u.host = "::"; u.port = "5000";
    EXPECT_TRUE(build(u).startsWith("udp://[::]:5000?"));
    Fields r; r.proto = Proto::Rtsp; r.host = "fe80::2"; r.port = "554"; r.path = "s1";
    EXPECT_EQ(build(r).toStdString(), "rtsp://[fe80::2]:554/s1");
    Fields m; m.proto = Proto::Rtmp; m.host = "::1"; m.port = "1935"; m.path = "live/k";
    EXPECT_EQ(build(m).toStdString(), "rtmp://[::1]:1935/live/k");
    EXPECT_TRUE(validate(f).valid());
}
