// NDI timecode presence detection (no NDI SDK needed).
#include <gtest/gtest.h>
#include "NdiConvert.h"

using lp::detail::ndiTimecodeStamped;
using lp::detail::ndiTimecodeText;

namespace {
constexpr int64_t kUndef = INT64_MAX;
constexpr int64_t kNow = 17955182197284580LL;   // a UTC send time, 100 ns since 1970
}

TEST(CoreNdiTimecode, TimeOfDayIsStamped) {
    EXPECT_TRUE(ndiTimecodeStamped(360025200000LL, kNow));         // 10:00:02:13
    EXPECT_TRUE(ndiTimecodeStamped(0, kNow));                      // 00:00:00:00 is a valid stamp
}

TEST(CoreNdiTimecode, SynthesizedFromSenderClockIsMissing) {
    // what the receiver sees when the sender asks NDI to synthesize: the sender's UTC clock, ~30 ms off the timestamp
    EXPECT_FALSE(ndiTimecodeStamped(17955182197600000LL, kNow));
    EXPECT_FALSE(ndiTimecodeStamped(kUndef, kNow));
    EXPECT_FALSE(ndiTimecodeStamped(-1, kNow));
}

TEST(CoreNdiTimecode, EpochTimecodeFarFromTimestampIsStamped) {
    EXPECT_TRUE(ndiTimecodeStamped(kNow - 36000000000LL, kNow));   // an hour off: a real stamp, not the runtime's
    EXPECT_TRUE(ndiTimecodeStamped(17955182197600000LL, kUndef));  // no timestamp to compare with
}

TEST(CoreNdiTimecode, Text) {
    EXPECT_EQ(ndiTimecodeText(360025200000LL, 25, 1), "10:00:02:13");
    EXPECT_EQ(ndiTimecodeText(0, 30000, 1001), "00:00:00:00");
    EXPECT_EQ(ndiTimecodeText(kUndef, 25, 1), "");
    EXPECT_EQ(ndiTimecodeText(360025200000LL, 0, 1), "");
}
