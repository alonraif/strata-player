#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "MediaInfo.h"

namespace {

lp::MediaInfo sample() {
    lp::MediaInfo mi;
    auto& c = mi.container;
    c.url = "/media/test.ts";
    c.formatName = "mpegts";
    c.formatLongName = "MPEG-TS (MPEG-2 Transport Stream)";
    c.duration = 3723.456;
    c.startTime = 1.4;
    c.bitRate = 12400000;
    c.sizeBytes = 5771362304;
    c.metadata["encoder"] = "LiveU";
    lp::ProgramInfo p;
    p.id = 1;
    p.pmtPid = 4096;
    p.pcrPid = 256;
    p.streamIndices = {0, 1, 2};
    p.metadata["service_name"] = "Channel 1";
    p.metadata["service_provider"] = "LiveU";
    c.programs.push_back(p);

    lp::StreamInfo v;
    v.index = 0;
    v.id = 256;
    v.mediaType = "video";
    v.codecName = "hevc";
    v.codecLongName = "H.265 / HEVC (High Efficiency Video Coding)";
    v.profile = "Main 10";
    v.level = "4.1";
    v.codecTag = "[36][0][0][0]";
    v.bitRate = 10000000;
    v.timeBase = "1/90000";
    v.width = 1920;
    v.height = 1080;
    v.sar = "1:1";
    v.dar = "16:9";
    v.fieldOrder = "progressive";
    v.avgFrameRate = 30000.0 / 1001.0;
    v.realFrameRate = 30000.0 / 1001.0;
    v.frameRateText = "29.97 (30000/1001)";
    v.pixFmt = "yuv420p10le";
    v.chroma = "4:2:0";
    v.bitDepth = 10;
    v.colorRange = "tv";
    v.colorPrimaries = "bt2020";
    v.colorTransfer = "arib-std-b67";
    v.colorSpace = "bt2020nc";
    v.hdrFormat = "HLG";
    v.hasBFrames = 2;
    v.timecode = "01:00:00;00";
    v.sideData = {"Content light level metadata"};
    mi.streams.push_back(v);

    lp::StreamInfo a;
    a.index = 1;
    a.id = 257;
    a.mediaType = "audio";
    a.codecName = "aac";
    a.codecLongName = "AAC (Advanced Audio Coding)";
    a.profile = "LC";
    a.bitRate = 128000;
    a.sampleRate = 48000;
    a.channels = 2;
    a.channelLayout = "stereo";
    a.sampleFmt = "fltp";
    a.language = "eng";
    a.disposition = {"default"};
    a.frameSize = 1024;
    mi.streams.push_back(a);

    lp::StreamInfo d;
    d.index = 2;
    d.id = 500;
    d.mediaType = "data";
    d.codecName = "scte_35";
    d.codecLongName = "SCTE 35 Message Queue";
    mi.streams.push_back(d);
    return mi;
}

} // namespace

TEST(MediaInfo, JsonSnakeCaseAndNulls) {
    auto mi = sample();
    mi.streams[2].duration = NAN;
    auto j = mi.toJson();
    EXPECT_EQ(j["container"]["format_name"], "mpegts");
    EXPECT_EQ(j["container"]["format_long_name"], "MPEG-TS (MPEG-2 Transport Stream)");
    EXPECT_DOUBLE_EQ(j["container"]["duration"].get<double>(), 3723.456);
    EXPECT_EQ(j["container"]["bit_rate"], 12400000);
    EXPECT_EQ(j["container"]["size_bytes"], 5771362304LL);
    EXPECT_EQ(j["container"]["is_live"], false);
    EXPECT_EQ(j["container"]["metadata"]["encoder"], "LiveU");
    EXPECT_EQ(j["container"]["programs"][0]["pmt_pid"], 4096);
    EXPECT_EQ(j["container"]["programs"][0]["stream_indices"].size(), 3u);
    EXPECT_EQ(j["container"]["programs"][0]["metadata"]["service_name"], "Channel 1");
    const auto& v = j["streams"][0];
    EXPECT_EQ(v["media_type"], "video");
    EXPECT_EQ(v["codec_long_name"], "H.265 / HEVC (High Efficiency Video Coding)");
    EXPECT_EQ(v["pix_fmt"], "yuv420p10le");
    EXPECT_EQ(v["bit_depth"], 10);
    EXPECT_EQ(v["color_transfer"], "arib-std-b67");
    EXPECT_EQ(v["hdr_format"], "HLG");
    EXPECT_EQ(v["has_b_frames"], 2);
    EXPECT_EQ(v["field_order"], "progressive");
    EXPECT_EQ(v["side_data"][0], "Content light level metadata");
    EXPECT_NEAR(v["avg_frame_rate"].get<double>(), 29.97, 0.001);
    EXPECT_TRUE(v["start_time"].is_null()); // NaN -> null
    const auto& a = j["streams"][1];
    EXPECT_EQ(a["sample_rate"], 48000);
    EXPECT_EQ(a["channel_layout"], "stereo");
    EXPECT_EQ(a["disposition"][0], "default");
    EXPECT_TRUE(j["streams"][2]["duration"].is_null());
    EXPECT_FALSE(j["streams"][2].contains("profile")); // empty string omitted
    EXPECT_NO_THROW((void)j.dump());
}

TEST(MediaInfo, TextReport) {
    auto mi = sample();
    std::string t = mi.toText();
    auto has = [&](const std::string& s) { return t.find(s) != std::string::npos; };
    EXPECT_EQ(t.rfind("General\n", 0), 0u);
    EXPECT_TRUE(has("\nVideo #1\n"));
    EXPECT_TRUE(has("\nAudio #1\n"));
    EXPECT_TRUE(has("\nData #1\n"));
    EXPECT_LT(t.find("Video #1"), t.find("Audio #1"));
    // aligned "Key<pad>: value" lines (41-column labels)
    EXPECT_TRUE(has("Format                                   : mpegts (MPEG-TS (MPEG-2 Transport Stream))\n"));
    EXPECT_TRUE(has(": 1 h 2 min 3.456 s\n"));
    EXPECT_TRUE(has("Overall bit rate                         : 12.4 Mb/s\n"));
    EXPECT_TRUE(has(": 5.38 GiB\n"));
    EXPECT_TRUE(has("Frame rate                               : 29.970 (30000/1001) fps\n"));
    EXPECT_TRUE(has("Chroma subsampling                       : 4:2:0\n"));
    EXPECT_TRUE(has("Bit depth                                : 10 bits\n"));
    EXPECT_TRUE(has("Colorimetry                              : BT.2020 / HLG\n"));
    EXPECT_TRUE(has("Matrix coefficients                      : BT.2020 non-constant\n"));
    EXPECT_TRUE(has("Format profile                           : Main 10@L4.1\n"));
    EXPECT_TRUE(has("Width                                    : 1920 pixels\n"));
    EXPECT_TRUE(has("Scan type                                : Progressive\n"));
    EXPECT_TRUE(has("Color range                              : Limited\n"));
    EXPECT_TRUE(has("ID                                       : 256 (0x100)\n"));
    EXPECT_TRUE(has("Bit rate                                 : 128 kb/s\n"));
    EXPECT_TRUE(has("Channel(s)                               : 2 channels\n"));
    EXPECT_TRUE(has("Sampling rate                            : 48.0 kHz\n"));
    EXPECT_TRUE(has("Language                                 : eng\n"));
    EXPECT_TRUE(has("Program 1                                : PMT PID 4096 (0x1000), PCR PID 256 (0x100), Channel 1 (LiveU), streams 0,1,2\n"));
    EXPECT_TRUE(has("Format                                   : scte_35 (SCTE 35 Message Queue)\n"));
}

TEST(MediaInfo, TextEdgeCases) {
    lp::MediaInfo mi;
    mi.container.formatName = "srt";
    mi.container.isLive = true;
    lp::StreamInfo v;
    v.mediaType = "video";
    v.avgFrameRate = 25.0;
    v.duration = 59.9996;
    lp::StreamInfo s;
    s.mediaType = "subtitle";
    s.codecName = "dvb_subtitle";
    mi.streams = {v, s};
    std::string t = mi.toText();
    EXPECT_NE(t.find("Duration                                 : Live\n"), std::string::npos);
    EXPECT_NE(t.find("Frame rate                               : 25.000 fps\n"), std::string::npos);
    EXPECT_NE(t.find(": 1 min 0.000 s\n"), std::string::npos);
    EXPECT_NE(t.find("\nText #1\n"), std::string::npos);
    EXPECT_EQ(t.find("ID "), std::string::npos); // id -1 not printed
}
