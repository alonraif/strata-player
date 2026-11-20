// RTP header stripping + caption ASS cleanup + null audio output.
#include <gtest/gtest.h>
#include <chrono>
#include <vector>
#include "Ancillary.h"
#include "AudioOutput.h"
#include "RtpUtil.h"

using lp::detail::parseRtp;

static std::vector<uint8_t> rtpPacket(int cc, bool ext, int extWords, int pad, int pt, size_t payload) {
    std::vector<uint8_t> p;
    p.push_back((uint8_t)(0x80 | (pad ? 0x20 : 0) | (ext ? 0x10 : 0) | cc));
    p.push_back((uint8_t)pt);
    p.push_back(0x12);
    p.push_back(0x34); // seq
    for (int i = 0; i < 4; ++i) p.push_back((uint8_t)(0xA0 + i)); // timestamp
    for (int i = 0; i < 4; ++i) p.push_back((uint8_t)(0xB0 + i)); // ssrc
    for (int i = 0; i < cc * 4; ++i) p.push_back(0xCC);
    if (ext) {
        p.push_back(0xBE);
        p.push_back(0xDE);
        p.push_back((uint8_t)(extWords >> 8));
        p.push_back((uint8_t)extWords);
        for (int i = 0; i < extWords * 4; ++i) p.push_back(0xEE);
    }
    for (size_t i = 0; i < payload; ++i) p.push_back(i % 188 == 0 ? 0x47 : (uint8_t)i);
    for (int i = 0; i < pad; ++i) p.push_back(i == pad - 1 ? (uint8_t)pad : 0);
    return p;
}

TEST(CoreRtp, PlainHeader) {
    auto p = rtpPacket(0, false, 0, 0, 33, 1316);
    auto r = parseRtp(p.data(), p.size());
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.offset, 12u);
    EXPECT_EQ(r.length, 1316u);
    EXPECT_EQ(r.payloadType, 33);
    EXPECT_EQ(r.sequence, 0x1234);
    EXPECT_EQ(r.timestamp, 0xA0A1A2A3u);
    EXPECT_EQ(r.ssrc, 0xB0B1B2B3u);
    EXPECT_EQ(p[r.offset], 0x47);
}

TEST(CoreRtp, CsrcExtensionAndPadding) {
    auto p = rtpPacket(3, true, 2, 4, 33, 188 * 7);
    auto r = parseRtp(p.data(), p.size());
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.offset, 12u + 12u + 4u + 8u);
    EXPECT_EQ(r.length, 188u * 7u);
    EXPECT_EQ(p[r.offset], 0x47);
    EXPECT_EQ(p[r.offset + 188], 0x47);
}

TEST(CoreRtp, RejectsGarbage) {
    std::vector<uint8_t> shortPkt(8, 0x80);
    EXPECT_FALSE(parseRtp(shortPkt.data(), shortPkt.size()).ok);
    auto p = rtpPacket(0, false, 0, 0, 33, 188);
    p[0] = 0x40; // version 1
    EXPECT_FALSE(parseRtp(p.data(), p.size()).ok);
    auto q = rtpPacket(15, false, 0, 0, 33, 0); // CSRC list longer than packet? (60 bytes, fits)
    q.resize(20);
    EXPECT_FALSE(parseRtp(q.data(), q.size()).ok);
    auto e = rtpPacket(0, true, 100, 0, 33, 10); // extension length overruns the datagram
    e.resize(12 + 4 + 40);
    EXPECT_FALSE(parseRtp(e.data(), e.size()).ok);
    // raw TS (no RTP) must not parse as RTP: 0x47 has version 1
    std::vector<uint8_t> ts(188, 0);
    ts[0] = 0x47;
    EXPECT_FALSE(parseRtp(ts.data(), ts.size()).ok);
}

TEST(CoreCaptions, AssToPlainText) {
    EXPECT_EQ(lp::detail::assToPlainText("0,0,Default,,0,0,0,,{\\an7}{\\pos(38,43)}LIVEU TEST\\NCAPTION"), "LIVEU TEST\nCAPTION");
    EXPECT_EQ(lp::detail::assToPlainText("Dialogue: 0,0:00:00.00,0:00:01.00,Default,,0,0,0,,Hello\\hWorld"), "Hello World");
    EXPECT_EQ(lp::detail::assToPlainText("0,0,Default,,0,0,0,,"), "");
}

TEST(CoreAudioOutput, NullOutputPacesInRealtime) {
    auto out = lp::makeNullAudioOutput(true);
    ASSERT_TRUE(out->open(48000, 2));
    std::vector<float> buf(48000 * 2 / 10, 0.f); // 100 ms
    const auto t0 = std::chrono::steady_clock::now();
    size_t total = 0;
    while (total < 48000) total += out->write(buf.data(), 4800);
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_GT(el, 0.7); // 1 s of audio minus the 200 ms device buffer
    EXPECT_LT(el, 1.5);
    EXPECT_GT(out->buffered(), 0.0);
    out->setPaused(true);
    EXPECT_EQ(out->write(buf.data(), 4800), 0u);
    out->close();
    auto fast = lp::makeNullAudioOutput(false);
    ASSERT_TRUE(fast->open(48000, 2));
    EXPECT_EQ(fast->write(buf.data(), 4800), 4800u);
    EXPECT_EQ(fast->buffered(), 0.0);
}

#include "Player.h"

TEST(CoreRedact, MasksCredentials) {
    EXPECT_EQ(lp::redactUrl("srt://1.2.3.4:9000?mode=caller&passphrase=supersecret123&latency=200"),
              "srt://1.2.3.4:9000?mode=caller&passphrase=***&latency=200");
    EXPECT_EQ(lp::redactUrl("srt://h:1?streamid=#!::r=live/x,u=bob,s=abc"), "srt://h:1?streamid=***");
    EXPECT_EQ(lp::redactUrl("rtmp://a.rtmp.youtube.com/live2/abcd-efgh-ijkl"), "rtmp://a.rtmp.youtube.com/live2/***");
    EXPECT_EQ(lp::redactUrl("rtmps://host/app"), "rtmps://host/app");
    EXPECT_EQ(lp::redactUrl("rtsp://admin:hunter2@10.0.0.5/stream1"), "rtsp://admin:***@10.0.0.5/stream1");
    EXPECT_EQ(lp::redactUrl("https://cdn/x.m3u8?token=abc&foo=1"), "https://cdn/x.m3u8?token=***&foo=1");
    EXPECT_EQ(lp::redactUrl("udp://239.1.1.1:5000"), "udp://239.1.1.1:5000");
    EXPECT_EQ(lp::redactUrl("/Users/me/file.ts"), "/Users/me/file.ts");
}
