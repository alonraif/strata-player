// Format:: shared UI formatting (src/ui/theme/Format.h).
#include <gtest/gtest.h>
#include <cmath>
#include "theme/Format.h"

static std::string s(const QString& q) { return q.toStdString(); }

TEST(UiFormat, Time) {
    EXPECT_EQ(s(Format::time(0)), "0:00");
    EXPECT_EQ(s(Format::time(5.97)), "0:05");           // truncates
    EXPECT_EQ(s(Format::time(59.9999999)), "1:00");     // float noise epsilon
    EXPECT_EQ(s(Format::time(65)), "1:05");
    EXPECT_EQ(s(Format::time(3599)), "59:59");
    EXPECT_EQ(s(Format::time(3600)), "1:00:00");
    EXPECT_EQ(s(Format::time(3725.25, 1)), "1:02:05.2");
    EXPECT_EQ(s(Format::time(65.34, true)), "1:05.3");
    EXPECT_EQ(s(Format::time(1.5, 3)), "0:01.500");
    EXPECT_EQ(s(Format::time(-5)), "-0:05");
    EXPECT_EQ(s(Format::time(NAN)), "--:--");
    EXPECT_EQ(s(Format::time(INFINITY)), "--:--");
}

TEST(UiFormat, TimeMsAndHms) {
    EXPECT_EQ(s(Format::timeMs(0)), "00:00:00.000");
    EXPECT_EQ(s(Format::timeMs(3725.0465)), "01:02:05.047");
    EXPECT_EQ(s(Format::timeMs(NAN)), "-");
    EXPECT_EQ(s(Format::hms(3725.9)), "01:02:05");
    EXPECT_EQ(s(Format::hms(-1)), "--:--:--");
}

TEST(UiFormat, Timecode) {
    EXPECT_EQ(s(Format::timecode(3661.5, 25)), "01:01:01:12");
    EXPECT_EQ(s(Format::timecode(1.0, 30000.0 / 1001.0, true)), "00:00:00;29");
    EXPECT_EQ(s(Format::timecode(1, 0)), "--:--:--:--");
}

TEST(UiFormat, Duration) {
    EXPECT_EQ(s(Format::duration(0.25)), "250 ms");
    EXPECT_EQ(s(Format::duration(1.5)), "1.50 s");
    EXPECT_EQ(s(Format::duration(12.34)), "12.3 s");
    EXPECT_EQ(s(Format::duration(245)), "4 min 05 s");
    EXPECT_EQ(s(Format::duration(7385)), "2 h 03 min");
    EXPECT_EQ(s(Format::duration(NAN)), "-");
    EXPECT_EQ(s(Format::seconds(1.5)), "1.50 s");
    EXPECT_EQ(s(Format::seconds(NAN)), "-");
}

TEST(UiFormat, Bytes) {
    EXPECT_EQ(s(Format::bytes(0)), "0 B");
    EXPECT_EQ(s(Format::bytes(512)), "512 B");
    EXPECT_EQ(s(Format::bytes(1536)), "1.50 KiB");
    EXPECT_EQ(s(Format::bytes(6994000)), "6.67 MiB");
    EXPECT_EQ(s(Format::bytes(150LL * 1024 * 1024)), "150 MiB");
    EXPECT_EQ(s(Format::bytes(1048575)), "1.00 MiB");    // 1023.999 KiB rounds up into the next unit
    EXPECT_EQ(s(Format::bytes(1320702444LL)), "1.23 GiB");
    EXPECT_EQ(s(Format::bytes(-2048)), "-2.00 KiB");
}

TEST(UiFormat, Bitrate) {
    EXPECT_EQ(s(Format::bitrate(6.97e6)), "6.97 Mb/s");
    EXPECT_EQ(s(Format::bitrate(850e3)), "850 kb/s");
    EXPECT_EQ(s(Format::bitrate(999.7e3)), "1.00 Mb/s");
    EXPECT_EQ(s(Format::bitrate(120)), "120 b/s");
    EXPECT_EQ(s(Format::bitrate(0)), "-");
    EXPECT_EQ(s(Format::bitrate(NAN)), "-");
    EXPECT_EQ(s(Format::mbps(6.9712e6)), "6.97");
    EXPECT_EQ(s(Format::mbps(6.9712e6, 3)), "6.971");
}

TEST(UiFormat, Rate) {
    EXPECT_EQ(s(Format::rate(30000, 1001)), "29.97");
    EXPECT_EQ(s(Format::rate(60000, 1001)), "59.94");
    EXPECT_EQ(s(Format::rate(24000, 1001)), "23.976");
    EXPECT_EQ(s(Format::rate(25, 1)), "25");
    EXPECT_EQ(s(Format::rate(50, 1)), "50");
    EXPECT_EQ(s(Format::rate(0, 1)), "-");
    EXPECT_EQ(s(Format::rate(25, 0)), "-");
    EXPECT_EQ(s(Format::rate(29.97002997)), "29.97");
    EXPECT_EQ(s(Format::rate(25.0)), "25");
    EXPECT_EQ(s(Format::rateExact(30000, 1001)), "30000/1001");
}
