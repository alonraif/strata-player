#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "Scte35.h"

using lp::parseScte35;
using lp::Scte35Result;

namespace {

std::vector<uint8_t> b64(const std::string& s) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        int v = val(c);
        if (v < 0) continue;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t((acc >> bits) & 0xFF));
        }
    }
    return out;
}

Scte35Result parse(const std::vector<uint8_t>& v) { return parseScte35(v.data(), v.size()); }

uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint32_t(p[i]) << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
    }
    return c;
}

struct BitWriter {
    std::vector<uint8_t> b;
    int bit = 0;
    void put(uint64_t v, int n) {
        for (int i = n - 1; i >= 0; --i) {
            if (bit == 0) b.push_back(0);
            if ((v >> i) & 1) b.back() |= uint8_t(0x80 >> bit);
            bit = (bit + 1) & 7;
        }
    }
    void bytes(const std::vector<uint8_t>& v) {
        for (auto x : v) put(x, 8);
    }
    void str(const std::string& s) {
        for (char c : s) put(uint8_t(c), 8);
    }
};

// Wraps command + descriptor loop into a splice_info_section with a correct CRC.
std::vector<uint8_t> section(uint8_t cmdType, const std::vector<uint8_t>& cmd, const std::vector<uint8_t>& descs,
                             uint64_t ptsAdj = 0, bool legacyLen = false) {
    BitWriter w;
    w.put(0xFC, 8);
    w.put(0, 1);
    w.put(0, 1);
    w.put(3, 2);
    // body after section_length
    BitWriter body;
    body.put(0, 8);        // protocol_version
    body.put(0, 1);        // encrypted
    body.put(0, 6);        // alg
    body.put(ptsAdj, 33);  // pts_adjustment
    body.put(0xFF, 8);     // cw_index
    body.put(0xFFF, 12);   // tier
    body.put(legacyLen ? 0xFFF : cmd.size(), 12);
    body.put(cmdType, 8);
    body.bytes(cmd);
    body.put(descs.size(), 16);
    body.bytes(descs);
    w.put(body.b.size() + 4, 12);
    w.bytes(body.b);
    uint32_t c = crc32(w.b.data(), w.b.size());
    w.put(c, 32);
    return w.b;
}

std::vector<uint8_t> cuei(uint8_t tag, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> d{tag, uint8_t(payload.size() + 4), 'C', 'U', 'E', 'I'};
    d.insert(d.end(), payload.begin(), payload.end());
    return d;
}

std::vector<uint8_t> segDesc(uint32_t id, uint8_t upidType, const std::vector<uint8_t>& upid, uint8_t typeId,
                             std::optional<uint64_t> dur, bool subSeg, uint8_t segNum = 1, uint8_t segExp = 1) {
    BitWriter w;
    w.put(id, 32);
    w.put(0, 1);
    w.put(1, 1);
    w.put(0x3F, 6);
    w.put(1, 1);                // program_segmentation_flag
    w.put(dur ? 1 : 0, 1);      // duration flag
    w.put(0, 1);                // delivery_not_restricted = 0
    w.put(1, 1);                // web
    w.put(0, 1);                // no_regional_blackout
    w.put(1, 1);                // archive
    w.put(2, 2);                // device_restrictions
    if (dur) w.put(*dur, 40);
    w.put(upidType, 8);
    w.put(upid.size(), 8);
    w.bytes(upid);
    w.put(typeId, 8);
    w.put(segNum, 8);
    w.put(segExp, 8);
    if (subSeg) {
        w.put(3, 8);
        w.put(4, 8);
    }
    return cuei(0x02, w.b);
}

std::vector<uint8_t> timeSignalCmd(uint64_t pts) {
    BitWriter w;
    w.put(1, 1);
    w.put(0x3F, 6);
    w.put(pts, 33);
    return w.b;
}

std::vector<uint8_t> strBytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

} // namespace

// ---------------- official samples (ANSI/SCTE 35 section 14) ----------------

TEST(Scte35, Sample14_1_TimeSignalPlacementOpportunityStart) {
    auto r = parse(b64("/DA0AAAAAAAA///wBQb+cr0AUAAeAhxDVUVJSAAAjn/PAAGlmbAICAAAAAAsoKGKNAIAmsnRfg=="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(r.commandType, 0x06);
    EXPECT_EQ(r.commandName, "time_signal");
    ASSERT_TRUE(r.spliceTime90k);
    EXPECT_EQ(*r.spliceTime90k, 0x072BD0050ull);
    ASSERT_EQ(r.segmentations.size(), 1u);
    const auto& s = r.segmentations[0];
    EXPECT_EQ(s.eventId, 0x4800008Eu);
    EXPECT_FALSE(s.cancel);
    EXPECT_EQ(s.typeId, 0x34);
    EXPECT_EQ(s.typeName, "Provider Placement Opportunity Start");
    ASSERT_TRUE(s.durationSec);
    EXPECT_NEAR(*s.durationSec, 0x0001A599B0 / 90000.0, 1e-9);
    EXPECT_EQ(s.upidType, 0x08);
    EXPECT_EQ(s.upid, "0x000000002CA0A18A");
    EXPECT_EQ(s.segmentNum, 2);
    EXPECT_EQ(s.segmentsExpected, 0);
    const auto& d = r.tree["descriptors"][0];
    EXPECT_EQ(d["segmentation_type_id"], 0x34);
    EXPECT_EQ(d["web_delivery_allowed_flag"], 0);
    EXPECT_EQ(d["no_regional_blackout_flag"], 1);
    EXPECT_EQ(d["archive_allowed_flag"], 1);
    EXPECT_EQ(d["device_restrictions"], 3);
    EXPECT_FALSE(d.contains("sub_segment_num")); // not present in this (older) sample
    EXPECT_NE(r.summary.find("seg=Provider Placement Opportunity Start"), std::string::npos) << r.summary;
}

TEST(Scte35, Sample14_2_SpliceInsert) {
    auto r = parse(b64("/DAvAAAAAAAA///wFAVIAACPf+/+c2nALv4AUsz1AAAAAAAKAAhDVUVJAAABNWLbowo="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(r.commandType, 0x05);
    EXPECT_EQ(r.commandName, "splice_insert");
    ASSERT_TRUE(r.eventId);
    EXPECT_EQ(*r.eventId, 0x4800008Fu);
    EXPECT_TRUE(r.outOfNetwork);
    EXPECT_FALSE(r.cancel);
    EXPECT_FALSE(r.immediate);
    ASSERT_TRUE(r.spliceTime90k);
    EXPECT_EQ(*r.spliceTime90k, 0x07369C02Eull);
    ASSERT_TRUE(r.breakDurationSec);
    EXPECT_NEAR(*r.breakDurationSec, 0x0052CCF5 / 90000.0, 1e-9);
    const auto& c = r.tree["splice_insert"];
    EXPECT_EQ(c["break_duration"]["auto_return"], 1);
    EXPECT_EQ(c["program_splice_flag"], 1);
    EXPECT_EQ(c["unique_program_id"], 0);
    EXPECT_EQ(c["splice_time"]["pts_time"], 0x07369C02Eull);
    EXPECT_EQ(r.tree["tier"], 0xFFF);
    EXPECT_EQ(r.tree["cw_index"], 0xFF);
    ASSERT_EQ(r.tree["descriptors"].size(), 1u);
    EXPECT_EQ(r.tree["descriptors"][0]["descriptor_name"], "avail_descriptor");
    EXPECT_EQ(r.tree["descriptors"][0]["provider_avail_id"], 0x135);
    EXPECT_EQ(r.summary, "splice_insert OUT event=0x4800008F dur=60.29s auto_return pts=21514.559");
}

TEST(Scte35, Sample14_3_TimeSignalPlacementOpportunityEnd) {
    auto r = parse(b64("/DAvAAAAAAAA///wBQb+dGKQoAAZAhdDVUVJSAAAjn+fCAgAAAAALKChijUCAKnMZ1g="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(*r.spliceTime90k, 0x0746290A0ull);
    ASSERT_EQ(r.segmentations.size(), 1u);
    EXPECT_EQ(r.segmentations[0].typeId, 0x35);
    EXPECT_EQ(r.segmentations[0].typeName, "Provider Placement Opportunity End");
    EXPECT_FALSE(r.segmentations[0].durationSec);
    EXPECT_EQ(r.segmentations[0].upid, "0x000000002CA0A18A");
    EXPECT_EQ(r.segmentations[0].segmentNum, 2);
}

TEST(Scte35, Sample14_4_ProgramStartEnd) {
    auto r = parse(b64("/DBIAAAAAAAA///wBQb+ek2ItgAyAhdDVUVJSAAAGH+fCAgAAAAALMvDRBEAAAIXQ1VFSUgAABl/"
                       "nwgIAAAAACyk26AQAACZcuND"));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(*r.spliceTime90k, 0x07A4D88B6ull);
    ASSERT_EQ(r.segmentations.size(), 2u);
    EXPECT_EQ(r.segmentations[0].eventId, 0x48000018u);
    EXPECT_EQ(r.segmentations[0].typeName, "Program End");
    EXPECT_EQ(r.segmentations[0].upid, "0x000000002CCBC344");
    EXPECT_EQ(r.segmentations[1].eventId, 0x48000019u);
    EXPECT_EQ(r.segmentations[1].typeName, "Program Start");
    EXPECT_EQ(r.segmentations[1].upid, "0x000000002CA4DBA0");
    EXPECT_EQ(r.tree["descriptors"].size(), 2u);
}

TEST(Scte35, Sample14_5_to_14_8) {
    struct V {
        const char* b64;
        std::vector<uint8_t> types;
    } vs[] = {
        {"/DAvAAAAAAAA///wBQb+rr//ZAAZAhdDVUVJSAAACH+fCAgAAAAALKVs9RcAAJUdsKg=", {0x17}},
        {"/DBIAAAAAAAA///wBQb+ky44CwAyAhdDVUVJSAAACn+fCAgAAAAALKCh4xgAAAIXQ1VFSUgAAAl/nwgIAAAAACygoYoRAAC0IX6w",
         {0x18, 0x11}},
        {"/DAvAAAAAAAA///wBQb+rvF8TAAZAhdDVUVJSAAAB3+fCAgAAAAALKVslxEAAMSHai4=", {0x11}},
        {"/DBhAAAAAAAA///wBQb+qM1E7QBLAhdDVUVJSAAArX+fCAgAAAAALLLXnTUCAAIXQ1VFSUgAACZ/nwgIAAAAACyy150RAAACF0NVRUlI"
         "AAAnf58ICAAAAAAsstezEAAAihiGnw==",
         {0x35, 0x11, 0x10}},
    };
    for (const auto& v : vs) {
        auto r = parse(b64(v.b64));
        ASSERT_TRUE(r.ok) << r.error;
        EXPECT_TRUE(r.crcValid);
        EXPECT_EQ(r.commandName, "time_signal");
        ASSERT_EQ(r.segmentations.size(), v.types.size());
        for (size_t i = 0; i < v.types.size(); ++i) EXPECT_EQ(r.segmentations[i].typeId, v.types[i]);
    }
    auto r = parse(b64(vs[0].b64));
    EXPECT_EQ(r.segmentations[0].typeName, "Program Overlap Start");
    r = parse(b64(vs[1].b64));
    EXPECT_EQ(r.segmentations[0].typeName, "Program Blackout Override");
}

TEST(Scte35, SpliceInsertWithUniqueProgramAndAvails) {
    auto r = parse(b64("/DAlAAAAAAAAAP/wFAUAAAABf+/+LRQrAP4BI9MIAAEBAQAAfxV6SQ=="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(*r.eventId, 1u);
    EXPECT_TRUE(r.outOfNetwork);
    EXPECT_EQ(*r.spliceTime90k, 0x02D142B00ull);
    EXPECT_NEAR(*r.breakDurationSec, 0x0123D308 / 90000.0, 1e-9);
    EXPECT_EQ(r.tree["splice_insert"]["unique_program_id"], 1);
    EXPECT_EQ(r.tree["splice_insert"]["avail_num"], 1);
    EXPECT_EQ(r.tree["splice_insert"]["avails_expected"], 1);
    EXPECT_EQ(r.tree["cw_index"], 0);
}

TEST(Scte35, SpliceInsertImmediate) {
    auto r = parse(b64("/DAgAAAAAAAAAP/wDwUAAAABf//+AFJlwAABAAAAAMOOklg="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_TRUE(r.immediate);
    EXPECT_FALSE(r.spliceTime90k);
    EXPECT_NEAR(*r.breakDurationSec, 60.0, 1e-9);
    EXPECT_NE(r.summary.find("immediate"), std::string::npos);
}

TEST(Scte35, TimeSignalAdIdUpid) {
    auto r = parse(b64("/DA4AAAAAAAA///wBQb+AAAAAAAiAiBDVUVJAAAAA3//AAApPWwDDEFCQ0QwMTIzNDU2SBAAAGgCL9A="));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    ASSERT_EQ(r.segmentations.size(), 1u);
    EXPECT_EQ(r.segmentations[0].upidType, 0x03);
    EXPECT_EQ(r.segmentations[0].upid, "ABCD0123456H");
    EXPECT_EQ(r.segmentations[0].typeName, "Program Start");
    EXPECT_NEAR(*r.segmentations[0].durationSec, 30.03, 1e-9);
    EXPECT_EQ(r.tree["descriptors"][0]["delivery_not_restricted_flag"], 1);
}

// ---------------- synthetic messages covering the rest of the syntax ----------------

TEST(Scte35, PtsAdjustmentWraps) {
    uint64_t pts = (uint64_t(1) << 33) - 90000; // 1 s before wrap
    auto sec = section(0x06, timeSignalCmd(pts), {}, 180000);
    auto r = parse(sec);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(r.ptsAdjustment, 180000u);
    EXPECT_EQ(*r.spliceTime90k, 90000u);
}

TEST(Scte35, CrcErrorDetected) {
    auto v = b64("/DAvAAAAAAAA///wFAVIAACPf+/+c2nALv4AUsz1AAAAAAAKAAhDVUVJAAABNWLbowo=");
    v[20] ^= 0x01;
    auto r = parse(v);
    EXPECT_TRUE(r.ok);
    EXPECT_FALSE(r.crcValid);
    EXPECT_NE(r.summary.find("CRC ERROR"), std::string::npos);
}

TEST(Scte35, SegmentationWithSubSegmentsAndUpids) {
    struct U {
        uint8_t type;
        std::vector<uint8_t> bytes;
        std::string expect;
    } us[] = {
        {0x09, strBytes("SIGNAL:abc123"), "SIGNAL:abc123"},
        {0x02, strBytes("ABCD1234"), "ABCD1234"},
        {0x07, strBytes("EP0123456789"), "EP0123456789"},
        {0x0F, strBytes("urn:uuid:1"), "urn:uuid:1"},
        {0x10, {0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef},
         "12345678-9abc-def0-0123-456789abcdef"},
        {0x0A, {0x14, 0x78, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, "10.5240/0102-0304-0506-0708-090A"},
        {0x05, {0, 0, 0, 1, 0, 2, 0, 3}, "0000-0001-0002-0003"},
        {0x0C, {'A', 'B', 'C', 'D', 0xDE, 0xAD}, "ABCD:DEAD"},
        {0x0B, {0x00, 0x10, 0x3F, 0xFF, 'X', 'Y'}, "TSID=16,end_of_day=31,unique_for=511,content_id=XY"},
    };
    for (const auto& u : us) {
        auto sec = section(0x06, timeSignalCmd(900000), segDesc(0x1234, u.type, u.bytes, 0x34, 2700000, true));
        auto r = parse(sec);
        ASSERT_TRUE(r.ok) << r.error;
        EXPECT_TRUE(r.crcValid);
        ASSERT_EQ(r.segmentations.size(), 1u);
        EXPECT_EQ(r.segmentations[0].upidType, u.type);
        EXPECT_EQ(r.segmentations[0].upid, u.expect);
        const auto& d = r.tree["descriptors"][0];
        EXPECT_EQ(d["sub_segment_num"], 3);
        EXPECT_EQ(d["sub_segments_expected"], 4);
        EXPECT_EQ(d["segmentation_event_id_compliance_indicator"], 1);
        EXPECT_EQ(d["device_restrictions"], 2);
        EXPECT_NEAR(*r.segmentations[0].durationSec, 30.0, 1e-9);
    }
    // UMID 32 bytes
    std::vector<uint8_t> umid(32);
    for (int i = 0; i < 32; ++i) umid[size_t(i)] = uint8_t(i);
    auto r = parse(section(0x06, timeSignalCmd(1), segDesc(1, 0x04, umid, 0x10, std::nullopt, false)));
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.segmentations[0].upid,
              "00010203.04050607.08090A0B.0C0D0E0F.10111213.14151617.18191A1B.1C1D1E1F");
    // MID with ADI + TI
    std::vector<uint8_t> mid{0x09, 3, 'a', 'b', 'c', 0x08, 8, 0, 0, 0, 0, 0, 0, 0, 0x2A};
    r = parse(section(0x06, timeSignalCmd(1), segDesc(1, 0x0D, mid, 0x36, std::nullopt, true)));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.segmentations[0].upid, "[ADI:abc,TI:0x000000000000002A]");
    EXPECT_EQ(r.tree["descriptors"][0]["segmentation_upid"].size(), 2u);
    EXPECT_EQ(r.tree["descriptors"][0]["segmentation_upid"][0]["segmentation_upid_type_name"], "ADI");
    EXPECT_NE(r.summary.find("seg=Distributor Placement Opportunity Start upid=MID:[ADI:abc"), std::string::npos)
        << r.summary;
}

TEST(Scte35, SegmentationCancelAndComponents) {
    BitWriter w;
    w.put(0xABCD, 32);
    w.put(1, 1); // cancel
    w.put(0, 1);
    w.put(0x3F, 6);
    auto r = parse(section(0x06, timeSignalCmd(5), cuei(0x02, w.b)));
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(r.segmentations.size(), 1u);
    EXPECT_TRUE(r.segmentations[0].cancel);
    EXPECT_NE(r.summary.find("seg_cancel=0x0000ABCD"), std::string::npos);

    BitWriter s;
    s.put(7, 32);
    s.put(0, 1);
    s.put(0, 1);
    s.put(0x3F, 6);
    s.put(0, 1); // component mode
    s.put(0, 1);
    s.put(1, 1); // dnr
    s.put(0x1F, 5);
    s.put(2, 8); // component count
    for (int i = 0; i < 2; ++i) {
        s.put(0x10 + i, 8);
        s.put(0x7F, 7);
        s.put(1000 * (i + 1), 33);
    }
    s.put(0, 8); // upid none
    s.put(0, 8);
    s.put(0x22, 8);
    s.put(0, 8);
    s.put(0, 8);
    r = parse(section(0x06, timeSignalCmd(5), cuei(0x02, s.b)));
    ASSERT_TRUE(r.ok) << r.error;
    const auto& d = r.tree["descriptors"][0];
    ASSERT_EQ(d["components"].size(), 2u);
    EXPECT_EQ(d["components"][1]["pts_offset"], 2000);
    EXPECT_EQ(r.segmentations[0].typeName, "Break Start");
}

TEST(Scte35, SpliceInsertComponentModeAndCancel) {
    BitWriter w;
    w.put(42, 32);
    w.put(0, 1);
    w.put(0x7F, 7);
    w.put(0, 1); // in
    w.put(0, 1); // component mode
    w.put(0, 1); // no duration
    w.put(0, 1); // not immediate
    w.put(0, 1);
    w.put(7, 3);
    w.put(2, 8);
    for (int i = 0; i < 2; ++i) {
        w.put(i + 1, 8);
        w.put(1, 1);
        w.put(0x3F, 6);
        w.put(90000 * (i + 10), 33);
    }
    w.put(0x55, 16);
    w.put(2, 8);
    w.put(3, 8);
    auto r = parse(section(0x05, w.b, {}));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(r.outOfNetwork);
    EXPECT_EQ(*r.spliceTime90k, 900000u);
    EXPECT_EQ(r.tree["splice_insert"]["components"].size(), 2u);
    EXPECT_EQ(r.tree["splice_insert"]["unique_program_id"], 0x55);
    EXPECT_EQ(r.summary, "splice_insert IN event=0x0000002A pts=10.000");

    BitWriter c;
    c.put(43, 32);
    c.put(1, 1);
    c.put(0x7F, 7);
    r = parse(section(0x05, c.b, {}));
    ASSERT_TRUE(r.ok);
    EXPECT_TRUE(r.cancel);
    EXPECT_EQ(r.summary, "splice_insert CANCEL event=0x0000002B");
}

TEST(Scte35, OtherCommandsAndDescriptors) {
    // splice_null, bandwidth_reservation
    auto r = parse(section(0x00, {}, {}));
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.commandName, "splice_null");
    r = parse(section(0x07, {}, {}));
    EXPECT_EQ(r.commandName, "bandwidth_reservation");

    // private_command
    r = parse(section(0xFF, {'A', 'B', 'C', 'D', 1, 2, 3}, {}));
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.tree["private_command"]["identifier_text"], "ABCD");
    EXPECT_EQ(r.tree["private_command"]["private_byte"], "010203");

    // splice_schedule with one program event + one component event
    BitWriter s;
    s.put(2, 8);
    s.put(100, 32);
    s.put(0, 1);
    s.put(0, 1);
    s.put(0x3F, 6);
    s.put(1, 1); // out
    s.put(1, 1); // program
    s.put(1, 1); // duration
    s.put(0x1F, 5);
    s.put(1700000000u, 32);
    s.put(1, 1);
    s.put(0x3F, 6);
    s.put(90000 * 30, 33);
    s.put(9, 16);
    s.put(1, 8);
    s.put(2, 8);
    s.put(101, 32);
    s.put(0, 1);
    s.put(0, 1);
    s.put(0x3F, 6);
    s.put(0, 1);
    s.put(0, 1);
    s.put(0, 1);
    s.put(0x1F, 5);
    s.put(1, 8);
    s.put(5, 8);
    s.put(1700000100u, 32);
    s.put(0, 16);
    s.put(0, 8);
    s.put(0, 8);
    // descriptors: DTMF, time, audio, avail, unknown private
    std::vector<uint8_t> descs;
    auto add = [&](const std::vector<uint8_t>& d) { descs.insert(descs.end(), d.begin(), d.end()); };
    add(cuei(0x01, {50, 0x60, '1', '2', '*'}));
    add(cuei(0x03, {0, 0, 0x65, 0x5B, 0x80, 0, 0, 0, 0, 5, 0, 37}));
    add(cuei(0x04, {0x10, 0x07, 'e', 'n', 'g', 0x4C}));
    add(cuei(0x00, {0, 0, 0, 7}));
    add({0x02, 6, 'X', 'Y', 'Z', 'W', 1, 2});
    r = parse(section(0x04, s.b, descs));
    ASSERT_TRUE(r.ok) << r.error;
    const auto& sch = r.tree["splice_schedule"];
    EXPECT_EQ(sch["splice_count"], 2);
    EXPECT_EQ(sch["events"][0]["utc_splice_time"], 1700000000u);
    EXPECT_EQ(sch["events"][0]["break_duration"]["duration"], 90000 * 30);
    EXPECT_EQ(sch["events"][1]["components"][0]["component_tag"], 5);
    EXPECT_NEAR(*r.breakDurationSec, 30.0, 1e-9);
    const auto& d = r.tree["descriptors"];
    ASSERT_EQ(d.size(), 5u);
    EXPECT_EQ(d[0]["DTMF_char"], "12*");
    EXPECT_EQ(d[0]["preroll"], 50);
    EXPECT_EQ(d[1]["TAI_seconds"], 0x655B8000ull);
    EXPECT_EQ(d[1]["TAI_ns"], 5);
    EXPECT_EQ(d[1]["UTC_offset"], 37);
    EXPECT_EQ(d[2]["audio_count"], 1);
    EXPECT_EQ(d[2]["audios"][0]["ISO_code"], "eng");
    EXPECT_EQ(d[2]["audios"][0]["Bit_Stream_Mode"], 2);
    EXPECT_EQ(d[2]["audios"][0]["Num_Channels"], 6);
    EXPECT_EQ(d[2]["audios"][0]["Full_Srvc_Audio"], 0);
    EXPECT_EQ(d[3]["provider_avail_id"], 7);
    EXPECT_EQ(d[4]["identifier_text"], "XYZW");
    EXPECT_EQ(d[4]["private_byte"], "0102");
}

TEST(Scte35, LegacyCommandLength0xFFF) {
    auto sec = section(0x06, timeSignalCmd(12345), segDesc(9, 0x09, strBytes("x"), 0x10, std::nullopt, false), 0, true);
    auto r = parse(sec);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(*r.spliceTime90k, 12345u);
    EXPECT_EQ(r.tree["splice_command_length"], 0xFFF);
    EXPECT_EQ(r.tree["splice_command_length_parsed"], 5);
    ASSERT_EQ(r.segmentations.size(), 1u);
}

TEST(Scte35, EncryptedSectionReported) {
    BitWriter body;
    body.put(0, 8);
    body.put(1, 1);
    body.put(2, 6); // DES CBC
    body.put(0, 33);
    body.put(7, 8);
    body.put(0xFFF, 12);
    body.put(5, 12);
    for (int i = 0; i < 12; ++i) body.put(0xA5, 8);
    BitWriter w;
    w.put(0xFC, 8);
    w.put(0, 4);
    w.put(body.b.size() + 4, 12);
    w.bytes(body.b);
    w.put(crc32(w.b.data(), w.b.size()), 32);
    auto r = parse(w.b);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.crcValid);
    EXPECT_EQ(r.tree["encrypted_packet"], 1);
    EXPECT_EQ(r.tree["encryption_algorithm"], 2);
    EXPECT_EQ(r.commandName, "encrypted");
    EXPECT_NE(r.summary.find("encrypted"), std::string::npos);
}

TEST(Scte35, MalformedInputNeverCrashes) {
    std::vector<std::vector<uint8_t>> seeds = {
        b64("/DAvAAAAAAAA///wFAVIAACPf+/+c2nALv4AUsz1AAAAAAAKAAhDVUVJAAABNWLbowo="),
        b64("/DBhAAAAAAAA///wBQb+qM1E7QBLAhdDVUVJSAAArX+fCAgAAAAALLLXnTUCAAIXQ1VFSUgAACZ/nwgIAAAAACyy150RAAACF0NVRUlI"
            "AAAnf58ICAAAAAAsstezEAAAihiGnw=="),
        b64("/DA0AAAAAAAA///wBQb+cr0AUAAeAhxDVUVJSAAAjn/PAAGlmbAICAAAAAAsoKGKNAIAmsnRfg=="),
    };
    // truncations
    for (const auto& s : seeds) {
        for (size_t n = 0; n < s.size(); ++n) {
            auto r = parseScte35(s.data(), n);
            EXPECT_FALSE(r.ok && r.crcValid); // a truncated section can't validate
            (void)r.tree.dump();
        }
    }
    EXPECT_FALSE(parseScte35(nullptr, 0).ok);
    // random mutations + random bytes; every result must serialize (valid UTF-8 in tree)
    std::mt19937 rng(1234);
    for (int iter = 0; iter < 20000; ++iter) {
        std::vector<uint8_t> v;
        if (iter % 2 == 0) {
            v = seeds[size_t(iter) % seeds.size()];
            int flips = 1 + int(rng() % 6);
            for (int f = 0; f < flips; ++f) v[rng() % v.size()] = uint8_t(rng());
        } else {
            v.resize(rng() % 300);
            for (auto& b : v) b = uint8_t(rng());
            if (!v.empty()) v[0] = 0xFC;
            if (v.size() > 2) {
                v[1] = uint8_t((v[1] & 0xF0) | ((v.size() - 3) >> 8));
                v[2] = uint8_t(v.size() - 3);
            }
        }
        auto r = parseScte35(v.data(), v.size());
        EXPECT_NO_THROW((void)r.tree.dump());
        EXPECT_FALSE(r.summary.empty());
    }
}
