#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "Scte35.h"
#include "TsAnalyzer.h"

using lp::AnalysisEvent;
using lp::EventType;
using lp::TsAnalyzer;
using lp::TsSnapshot;

namespace {

uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint32_t(p[i]) << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
    }
    return c;
}

void put16(std::vector<uint8_t>& v, unsigned x) {
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
}

// Completes a long-form section: fills section_length and appends CRC_32.
std::vector<uint8_t> finishSection(std::vector<uint8_t> s) {
    size_t len = s.size() - 3 + 4;
    s[1] = uint8_t((s[1] & 0xF0) | ((len >> 8) & 0x0F));
    s[2] = uint8_t(len);
    uint32_t c = crc32(s.data(), s.size());
    for (int i = 3; i >= 0; --i) s.push_back(uint8_t(c >> (i * 8)));
    return s;
}

std::vector<uint8_t> longHeader(uint8_t tableId, unsigned ext, int version) {
    std::vector<uint8_t> s{tableId, 0xB0, 0x00};
    put16(s, ext);
    s.push_back(uint8_t(0xC1 | ((version & 0x1F) << 1)));
    s.push_back(0);
    s.push_back(0);
    return s;
}

std::vector<uint8_t> patSection(unsigned tsid, int version, const std::vector<std::pair<unsigned, unsigned>>& progs) {
    auto s = longHeader(0x00, tsid, version);
    for (auto [p, pid] : progs) {
        put16(s, p);
        put16(s, 0xE000 | pid);
    }
    return finishSection(s);
}

struct EsDef {
    uint8_t type;
    unsigned pid;
    std::vector<uint8_t> desc;
};

std::vector<uint8_t> pmtSection(unsigned prog, int version, unsigned pcrPid, const std::vector<EsDef>& es,
                                const std::vector<uint8_t>& progDesc = {}) {
    auto s = longHeader(0x02, prog, version);
    put16(s, 0xE000 | pcrPid);
    put16(s, 0xF000 | unsigned(progDesc.size()));
    s.insert(s.end(), progDesc.begin(), progDesc.end());
    for (const auto& e : es) {
        s.push_back(e.type);
        put16(s, 0xE000 | e.pid);
        put16(s, 0xF000 | unsigned(e.desc.size()));
        s.insert(s.end(), e.desc.begin(), e.desc.end());
    }
    return finishSection(s);
}

std::vector<uint8_t> sdtSection(unsigned tsid, unsigned sid, const std::string& prov, const std::string& name) {
    auto s = longHeader(0x42, tsid, 0);
    s[1] = 0xF0;
    put16(s, 1);  // original_network_id
    s.push_back(0xFF);
    put16(s, sid);
    s.push_back(0xFC);
    std::vector<uint8_t> d{0x48, uint8_t(3 + prov.size() + name.size()), 0x01, uint8_t(prov.size())};
    d.insert(d.end(), prov.begin(), prov.end());
    d.push_back(uint8_t(name.size()));
    d.insert(d.end(), name.begin(), name.end());
    put16(s, 0x8000 | unsigned(d.size()));
    s.insert(s.end(), d.begin(), d.end());
    return finishSection(s);
}

std::vector<uint8_t> catSection() { return finishSection(longHeader(0x01, 0xFFFF, 0)); }

// Official SCTE 35 sample 14.2 (splice_insert, event 0x4800008F).
const uint8_t kSpliceInsert[] = {0xfc, 0x30, 0x2f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xf0, 0x14,
                                 0x05, 0x48, 0x00, 0x00, 0x8f, 0x7f, 0xef, 0xfe, 0x73, 0x69, 0xc0, 0x2e, 0xfe,
                                 0x00, 0x52, 0xcc, 0xf5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x08, 0x43,
                                 0x55, 0x45, 0x49, 0x00, 0x00, 0x01, 0x35, 0x62, 0xdb, 0xa3, 0x0a};

class TsGen {
public:
    std::vector<uint8_t> out;
    std::array<uint8_t, 8192> cc{};

    size_t packets() const { return out.size() / 188; }

    // Emits one TS packet with up to 184 payload bytes; returns bytes consumed.
    size_t emit(unsigned pid, bool pusi, const uint8_t* data, size_t n, std::optional<uint64_t> pcr = {},
                bool disc = false, unsigned scr = 0, bool tei = false) {
        bool needAf = pcr || disc;
        size_t afMin = needAf ? 2 + (pcr ? 6 : 0) : 0;
        size_t take = std::min(n, 184 - afMin);
        size_t afTotal = 184 - take;
        uint8_t pkt[188];
        pkt[0] = 0x47;
        pkt[1] = uint8_t((tei ? 0x80 : 0) | (pusi ? 0x40 : 0) | ((pid >> 8) & 0x1F));
        pkt[2] = uint8_t(pid);
        unsigned afc = (afTotal ? 2u : 0u) | (take ? 1u : 0u);
        if (take) cc[pid] = uint8_t((cc[pid] + 1) & 15);
        pkt[3] = uint8_t((scr << 6) | (afc << 4) | cc[pid]);
        size_t o = 4;
        if (afTotal) {
            pkt[o++] = uint8_t(afTotal - 1);
            if (afTotal >= 2) {
                pkt[o++] = uint8_t((disc ? 0x80 : 0) | (pcr ? 0x10 : 0));
                if (pcr) {
                    uint64_t base = *pcr / 300, ext = *pcr % 300;
                    pkt[o++] = uint8_t(base >> 25);
                    pkt[o++] = uint8_t(base >> 17);
                    pkt[o++] = uint8_t(base >> 9);
                    pkt[o++] = uint8_t(base >> 1);
                    pkt[o++] = uint8_t(((base & 1) << 7) | 0x7E | (ext >> 8));
                    pkt[o++] = uint8_t(ext);
                }
                while (o < 4 + afTotal) pkt[o++] = 0xFF;
            }
        }
        for (size_t i = 0; i < take; ++i) pkt[o++] = data[i];
        out.insert(out.end(), pkt, pkt + 188);
        return take;
    }

    void section(unsigned pid, const std::vector<uint8_t>& sec) {
        std::vector<uint8_t> pl{0x00};
        pl.insert(pl.end(), sec.begin(), sec.end());
        while (pl.size() % 184) pl.push_back(0xFF);
        for (size_t i = 0; i < pl.size(); i += 184) emit(pid, i == 0, pl.data() + i, 184);
    }

    void pes(unsigned pid, uint8_t sid, uint64_t pts, size_t payload, std::optional<uint64_t> pcr, bool withHeader = true) {
        std::vector<uint8_t> p;
        if (withHeader) {
            p = {0, 0, 1, sid, 0, 0, 0x80, 0x80, 5};
            size_t pesLen = sid == 0xE0 ? 0 : 3 + 5 + payload;
            p[4] = uint8_t(pesLen >> 8);
            p[5] = uint8_t(pesLen);
            p.push_back(uint8_t(0x21 | ((pts >> 29) & 0x0E)));
            p.push_back(uint8_t(pts >> 22));
            p.push_back(uint8_t(((pts >> 14) & 0xFE) | 1));
            p.push_back(uint8_t(pts >> 7));
            p.push_back(uint8_t(((pts << 1) & 0xFE) | 1));
        }
        p.resize(p.size() + payload, 0xAB);
        size_t o = 0;
        bool first = true;
        while (o < p.size()) {
            o += emit(pid, first && withHeader, p.data() + o, p.size() - o, first ? pcr : std::nullopt);
            first = false;
        }
    }

    void null() {
        uint8_t z[184] = {};
        uint8_t save = cc[0x1FFF];
        emit(0x1FFF, false, z, 184);
        cc[0x1FFF] = save;
    }
};

struct GenOpts {
    double duration = 2.0;
    double patStopAt = 1e9;
    double pcrGapFrom = -1, pcrGapTo = -1;
    double audioStopAt = 1e9;
    double audioPtsStopAt = 1e9;
    double scteAt = -1;
    double pmtChangeAt = 1e9;
    bool corruptPmtOnce = false;
    bool scrambleVideo = false;
    bool cat = false;
    bool padNull = true;
    int pcrPeriodTicks = 0; // 0: PCR in every video PES (20 ms); N: PCR-only packets every N * 10 ms
};

// CBR multiplex at exactly 3000 packets/s (4.512 Mb/s): PCR advances 9000 ticks per packet.
constexpr int kPktPerTick = 30;      // per 10 ms
constexpr uint64_t kTicksPerPacket = 9000;

std::vector<uint8_t> makeStream(const GenOpts& o) {
    TsGen g;
    std::vector<EsDef> es1 = {{0x1B, 0x100, {}}, {0x0F, 0x101, {0x0A, 4, 'e', 'n', 'g', 0}}, {0x86, 0x1F4, {}}};
    std::vector<EsDef> es2 = es1;
    es2.push_back({0x06, 0x102, {0x6A, 1, 0x00}});
    std::vector<uint8_t> cuei{0x05, 4, 'C', 'U', 'E', 'I'};
    int ticks = int(o.duration * 100);
    bool corrupted = false;
    bool scteDone = false;
    for (int t = 0; t < ticks; ++t) {
        double now = t / 100.0;
        size_t start = g.packets();
        if (t % 10 == 0) {
            if (now < o.patStopAt) g.section(0x0000, patSection(1, 0, {{1, 0x1000}}));
            bool changed = now >= o.pmtChangeAt;
            auto pmt = pmtSection(1, changed ? 1 : 0, 0x100, changed ? es2 : es1, cuei);
            if (o.corruptPmtOnce && !corrupted && t >= 50) {
                pmt[14] ^= 0x40;
                corrupted = true;
            }
            g.section(0x1000, pmt);
            if (t % 50 == 0) g.section(0x0011, sdtSection(1, 1, "LiveU", "Test Service"));
            if (o.cat) g.section(0x0001, catSection());
        }
        if (o.scteAt >= 0 && !scteDone && now >= o.scteAt) {
            g.section(0x1F4, std::vector<uint8_t>(std::begin(kSpliceInsert), std::end(kSpliceInsert)));
            scteDone = true;
        }
        uint64_t pts = uint64_t(now * 90000) + 126000;
        // CBR (null padded): PCR exactly matches byte position. VBR: PCR = time of the tick.
        auto pcrNow = [&]() -> uint64_t {
            return o.padNull ? uint64_t(g.packets()) * kTicksPerPacket + 27000000 : uint64_t(t) * 270000 + 27000000;
        };
        if (o.pcrPeriodTicks > 0 && t % o.pcrPeriodTicks == 0) g.emit(0x100, false, nullptr, 0, pcrNow());
        if (t % 2 == 0) {
            bool gap = (now >= o.pcrGapFrom && now < o.pcrGapTo) || o.pcrPeriodTicks > 0;
            std::optional<uint64_t> pcr;
            if (!gap) pcr = pcrNow();
            size_t before = g.out.size();
            g.pes(0x100, 0xE0, pts, 2500, pcr);
            if (o.scrambleVideo)
                for (size_t i = before; i < g.out.size(); i += 188) g.out[i + 3] |= 0x80;
        }
        if (now < o.audioStopAt) g.pes(0x101, 0xC0, pts, 300, std::nullopt, now < o.audioPtsStopAt);
        if (o.padNull)
            while (g.packets() - start < size_t(kPktPerTick)) g.null();
    }
    return g.out;
}

struct Run {
    TsSnapshot snap;
    std::vector<AnalysisEvent> events;
    size_t count(EventType t, const std::string& check = {}) const {
        size_t n = 0;
        for (const auto& e : events)
            if (e.type == t && (check.empty() || e.data.value("check", "") == check)) ++n;
        return n;
    }
};

// Feeds with wallclock = stream time of the chunk end (3000 packets/s).
Run analyze(const std::vector<uint8_t>& ts, size_t chunk = 188 * 7, unsigned seed = 0, size_t pktSize = 188) {
    TsAnalyzer a;
    Run r;
    a.setEventCallback([&](const AnalysisEvent& e) { r.events.push_back(e); });
    std::mt19937 rng(seed);
    size_t o = 0;
    while (o < ts.size()) {
        size_t n = seed ? 1 + rng() % (chunk * 2) : chunk;
        n = std::min(n, ts.size() - o);
        a.feed(ts.data() + o, n, 0.0);
        o += n;
    }
    (void)pktSize;
    r.snap = a.snapshot();
    return r;
}

const lp::PidStats* findPid(const TsSnapshot& s, uint16_t pid) {
    for (const auto& p : s.pids)
        if (p.pid == pid) return &p;
    return nullptr;
}

} // namespace

TEST(TsAnalyzer, PidsKindsAndCleanStream) {
    auto ts = makeStream({});
    auto r = analyze(ts);
    const auto& s = r.snap;
    EXPECT_EQ(s.totalPackets, ts.size() / 188);
    EXPECT_EQ(s.transportStreamId, 1);
    ASSERT_EQ(s.programs.size(), 1u);
    EXPECT_EQ(s.programs[0].number, 1);
    EXPECT_EQ(s.programs[0].pmtPid, 0x1000);
    EXPECT_EQ(s.programs[0].pcrPid, 0x100);
    EXPECT_EQ(s.programs[0].serviceName, "Test Service");
    EXPECT_EQ(s.programs[0].provider, "LiveU");
    EXPECT_EQ(s.programs[0].pids, (std::vector<uint16_t>{0x100, 0x101, 0x1F4}));

    auto* pat = findPid(s, 0);
    ASSERT_TRUE(pat);
    EXPECT_EQ(pat->kind, "PAT");
    auto* pmt = findPid(s, 0x1000);
    ASSERT_TRUE(pmt);
    EXPECT_EQ(pmt->kind, "PMT");
    EXPECT_EQ(pmt->program, 1);
    auto* v = findPid(s, 0x100);
    ASSERT_TRUE(v);
    EXPECT_EQ(v->kind, "video");
    EXPECT_EQ(v->codec, "H.264");
    EXPECT_EQ(v->streamType, 0x1B);
    EXPECT_TRUE(v->hasPcr);
    auto* au = findPid(s, 0x101);
    ASSERT_TRUE(au);
    EXPECT_EQ(au->kind, "audio");
    EXPECT_EQ(au->codec, "AAC");
    auto* sc = findPid(s, 0x1F4);
    ASSERT_TRUE(sc);
    EXPECT_EQ(sc->kind, "scte35");
    EXPECT_EQ(sc->codec, "SCTE-35");
    EXPECT_EQ(sc->packets, 0u);
    auto* nul = findPid(s, 0x1FFF);
    ASSERT_TRUE(nul);
    EXPECT_EQ(nul->kind, "null");
    EXPECT_EQ(findPid(s, 0x11)->kind, "SDT");

    const auto& tr = s.tr;
    EXPECT_EQ(tr.tsSyncLoss, 0u);
    EXPECT_EQ(tr.syncByteError, 0u);
    EXPECT_EQ(tr.patError, 0u);
    EXPECT_EQ(tr.continuityCountError, 0u);
    EXPECT_EQ(tr.pmtError, 0u);
    EXPECT_EQ(tr.pidError, 0u);
    EXPECT_EQ(tr.crcError, 0u);
    EXPECT_EQ(tr.pcrRepetitionError, 0u);
    EXPECT_EQ(tr.pcrDiscontinuityError, 0u);
    EXPECT_EQ(tr.pcrAccuracyError, 0u);
    EXPECT_EQ(tr.ptsError, 0u);
    EXPECT_LT(s.pcrJitterMaxNs, 100.0);
    EXPECT_NEAR(s.pcrIntervalMaxMs, 20.0, 1.5); // PSI bursts shift the PCR packet slightly
    // PCR-derived bitrate (no wallclock window): 3000 pkt/s * 188 * 8
    EXPECT_NEAR(s.totalBitrateBps, 4512000.0, 4512000.0 * 0.01);
    EXPECT_TRUE(r.events.empty());

    auto j = s.toJson();
    EXPECT_EQ(j["programs"][0]["service_name"], "Test Service");
    EXPECT_EQ(j["tr101290"]["priority1"]["continuity_count_error"], 0);
    EXPECT_TRUE(j["pids"].is_array());
}

// File playback reads bytes in bursts; TR 101 290 timing must follow PCR, not the wallclock.
TEST(TsAnalyzer, CleanStreamNoErrorsRegardlessOfWallclock) {
    for (bool cbr : {true, false}) {
        GenOpts o;
        o.duration = 12.0;      // longer than the 5 s PID timeout
        o.pcrPeriodTicks = 3;   // adaptation-only PCR packets every 30 ms
        o.padNull = cbr;
        auto ts = makeStream(o);
        auto check = [&](const char* what, const std::function<double(size_t)>& wallOf) {
            TsAnalyzer a;
            std::vector<AnalysisEvent> ev;
            a.setEventCallback([&](const AnalysisEvent& e) { ev.push_back(e); });
            size_t i = 0, k = 0;
            while (i < ts.size()) {
                size_t n = std::min<size_t>(ts.size() - i, 188 * 50);
                a.feed(ts.data() + i, n, wallOf(k++));
                i += n;
            }
            auto s = a.snapshot();
            SCOPED_TRACE(std::string(what) + (cbr ? " cbr" : " vbr"));
            const auto& tr = s.tr;
            EXPECT_EQ(tr.patError + tr.pmtError + tr.pidError + tr.continuityCountError + tr.tsSyncLoss +
                          tr.syncByteError + tr.crcError + tr.pcrDiscontinuityError + tr.ptsError + tr.catError +
                          tr.transportError + tr.pcrAccuracyError,
                      0u);
            EXPECT_EQ(tr.pcrRepetitionError, 0u);
            for (const auto& e : ev) ADD_FAILURE() << "unexpected event: " << e.title;
        };
        check("constant wallclock", [](size_t) { return 0.0; });
        check("all at once", [](size_t) { return 3.0; });
        // read-ahead bursts then long blocks: wallclock jumps by seconds between chunks
        check("bursty", [](size_t k) { return double(k / 40) * 4.0 + double(k % 40) * 0.0001; });
        check("bursty-reverse-ish", [](size_t k) { return (k % 7 == 0) ? double(k) * 2.0 : double(k) * 0.001; });
    }
}

TEST(TsAnalyzer, WallclockBitrate) {
    auto ts = makeStream({});
    TsAnalyzer a;
    size_t pk = ts.size() / 188;
    for (size_t i = 0; i < pk; i += 7) {
        size_t n = std::min<size_t>(7, pk - i);
        a.feed(ts.data() + i * 188, n * 188, double(i + n) / 3000.0);
    }
    auto s = a.snapshot();
    EXPECT_NEAR(s.totalBitrateBps, 4512000.0, 4512000.0 * 0.02);
    auto* v = findPid(s, 0x100);
    // 50 PES/s of (14 + 2500) bytes => 14 packets each => 700 pkt/s
    EXPECT_NEAR(v->bitrateBps, 700 * 188 * 8, 700 * 188 * 8 * 0.05);
}

TEST(TsAnalyzer, ContinuityCounterErrors) {
    auto ts = makeStream({});
    // drop the 3rd packet of PID 0x100 after 1 s, duplicate one packet of 0x101 once
    std::vector<uint8_t> out;
    int seen100 = 0;
    bool dupDone = false;
    for (size_t i = 0; i < ts.size(); i += 188) {
        unsigned pid = ((ts[i + 1] & 0x1F) << 8) | ts[i + 2];
        bool late = i / 188 > 3000;
        if (pid == 0x100 && late && ++seen100 == 3) continue;
        out.insert(out.end(), ts.begin() + std::ptrdiff_t(i), ts.begin() + std::ptrdiff_t(i + 188));
        if (pid == 0x101 && late && !dupDone) {
            out.insert(out.end(), ts.begin() + std::ptrdiff_t(i), ts.begin() + std::ptrdiff_t(i + 188));
            dupDone = true;
        }
    }
    auto r = analyze(out);
    EXPECT_EQ(findPid(r.snap, 0x100)->ccErrors, 1u);
    EXPECT_EQ(findPid(r.snap, 0x101)->ccErrors, 0u); // single duplicate is legal
    EXPECT_EQ(r.snap.tr.continuityCountError, 1u);
    ASSERT_EQ(r.count(EventType::TsError, "continuity_count_error"), 1u);
    for (const auto& e : r.events) {
        if (e.data.value("check", "") == "continuity_count_error") {
            EXPECT_EQ(e.data["pid"], 0x100);
            EXPECT_EQ(e.data["priority"], 1);
        }
    }
}

TEST(TsAnalyzer, PcrRepetitionError) {
    GenOpts o;
    o.pcrGapFrom = 1.0;
    o.pcrGapTo = 1.05; // PCR-carrying PES at 1.00, 1.02, 1.04 lose their PCR -> 80 ms interval
    auto r = analyze(makeStream(o));
    EXPECT_EQ(r.snap.tr.pcrRepetitionError, 1u);
    EXPECT_EQ(r.snap.tr.pcrDiscontinuityError, 0u);
    EXPECT_NEAR(r.snap.pcrIntervalMaxMs, 80.0, 0.5);
    EXPECT_EQ(r.count(EventType::TsError, "pcr_repetition_error"), 1u);
}

TEST(TsAnalyzer, PcrDiscontinuityError) {
    GenOpts o;
    o.pcrGapFrom = 1.0;
    o.pcrGapTo = 1.15;
    auto r = analyze(makeStream(o));
    EXPECT_EQ(r.snap.tr.pcrDiscontinuityError, 1u);
}

TEST(TsAnalyzer, PcrAccuracyFlagsSingleInsertedPacketOnce) {
    auto ts = makeStream({});  // null-padded CBR, PCR exact to the byte
    std::vector<uint8_t> out(ts.begin(), ts.begin() + 188 * 3005);
    // one extra null packet: shifts every later PCR by 188 bytes (~333 us at 4.5 Mb/s)
    std::vector<uint8_t> nul(188, 0xFF);
    nul[0] = 0x47;
    nul[1] = 0x1F;
    nul[2] = 0xFF;
    nul[3] = 0x10;
    out.insert(out.end(), nul.begin(), nul.end());
    out.insert(out.end(), ts.begin() + 188 * 3005, ts.end());
    auto r = analyze(out);
    EXPECT_EQ(r.snap.tr.pcrAccuracyError, 1u);
    EXPECT_GT(r.snap.pcrJitterMaxNs, 300000.0);
    EXPECT_EQ(r.snap.tr.continuityCountError, 0u);
}

TEST(TsAnalyzer, PatMissing) {
    GenOpts o;
    o.patStopAt = 0.5;
    o.duration = 3.0;
    auto r = analyze(makeStream(o));
    // last PAT at 0.4 s, then absent for 2.6 s => an error per 0.5 s period (~5)
    EXPECT_GE(r.snap.tr.patError, 4u);
    EXPECT_LE(r.snap.tr.patError, 6u);
    // events rate-limited to one per check per wallclock second (constant wallclock here)
    EXPECT_EQ(r.count(EventType::TsError, "pat_error"), 1u);
}

TEST(TsAnalyzer, CrcErrorOnCorruptPmt) {
    GenOpts o;
    o.corruptPmtOnce = true;
    auto r = analyze(makeStream(o));
    EXPECT_EQ(r.snap.tr.crcError, 1u);
    EXPECT_EQ(r.count(EventType::TsError, "crc_error"), 1u);
    EXPECT_EQ(r.snap.tr.pmtError, 0u); // next PMT arrives within 0.5 s
}

TEST(TsAnalyzer, UnalignedFeedingGivesIdenticalResults) {
    GenOpts o;
    o.scteAt = 0.7;
    o.corruptPmtOnce = true;
    auto ts = makeStream(o);
    auto ref = analyze(ts, 188);
    for (unsigned seed : {1u, 2u, 3u, 77u}) {
        auto r = analyze(ts, 500, seed);
        EXPECT_EQ(r.snap.toJson(), ref.snap.toJson()) << "seed " << seed;
        ASSERT_EQ(r.events.size(), ref.events.size());
        for (size_t i = 0; i < r.events.size(); ++i) EXPECT_EQ(r.events[i].title, ref.events[i].title);
    }
    // byte-by-byte
    TsAnalyzer a;
    for (size_t i = 0; i < ts.size(); ++i) a.feed(&ts[i], 1, 0.0);
    EXPECT_EQ(a.snapshot().toJson(), ref.snap.toJson());
}

TEST(TsAnalyzer, Packets204AndGarbagePrefix) {
    GenOpts o;
    o.scteAt = 0.3;
    auto ts = makeStream(o);
    auto ref = analyze(ts);
    std::vector<uint8_t> t204;
    std::mt19937 rng(5);
    for (int i = 0; i < 77; ++i) t204.push_back(uint8_t(rng() & 0x46)); // never 0x47
    for (size_t i = 0; i < ts.size(); i += 188) {
        t204.insert(t204.end(), ts.begin() + std::ptrdiff_t(i), ts.begin() + std::ptrdiff_t(i + 188));
        for (int k = 0; k < 16; ++k) t204.push_back(uint8_t(rng() & 0x46));
    }
    auto r = analyze(t204, 1000, 9);
    EXPECT_EQ(r.snap.totalPackets, ref.snap.totalPackets);
    EXPECT_EQ(r.snap.tr.tsSyncLoss, 0u);
    EXPECT_EQ(r.snap.tr.continuityCountError, 0u);
    EXPECT_EQ(r.snap.tr.pcrAccuracyError, 0u);
    EXPECT_EQ(r.snap.pids.size(), ref.snap.pids.size());
    EXPECT_EQ(r.count(EventType::Scte35), 1u);
    EXPECT_NEAR(r.snap.totalBitrateBps, ref.snap.totalBitrateBps, 1.0);
}

TEST(TsAnalyzer, SyncLossAndReacquire) {
    auto ts = makeStream({});
    std::vector<uint8_t> bad(ts.begin(), ts.begin() + 188 * 1000);
    bad.insert(bad.end(), {0x00, 0x11, 0x22}); // 3 stray bytes shift alignment
    bad.insert(bad.end(), ts.begin() + 188 * 1000, ts.end());
    auto r = analyze(bad, 1316, 4);
    EXPECT_EQ(r.snap.tr.tsSyncLoss, 1u);
    EXPECT_GE(r.snap.tr.syncByteError, 2u);
    // everything except the dropped packet is still counted
    EXPECT_GE(r.snap.totalPackets, ts.size() / 188 - 2);
    EXPECT_EQ(r.count(EventType::TsError, "ts_sync_loss"), 1u);
    // single corrupted sync byte: counted, but sync is kept
    auto one = ts;
    one[188 * 500] = 0x48;
    auto r2 = analyze(one);
    EXPECT_EQ(r2.snap.tr.syncByteError, 1u);
    EXPECT_EQ(r2.snap.tr.tsSyncLoss, 0u);
    EXPECT_EQ(r2.snap.totalPackets, ts.size() / 188 - 1);
}

TEST(TsAnalyzer, Scte35SectionDecodedToEvent) {
    GenOpts o;
    o.scteAt = 0.5;
    auto r = analyze(makeStream(o));
    EXPECT_EQ(r.snap.scte35Sections, 1u);
    ASSERT_EQ(r.count(EventType::Scte35), 1u);
    for (const auto& e : r.events) {
        if (e.type != EventType::Scte35) continue;
        EXPECT_EQ(e.title, "splice_insert OUT event=0x4800008F dur=60.29s auto_return pts=21514.559");
        EXPECT_NEAR(e.pts, double(0x07369C02Eull) / 90000.0, 1e-9);
        EXPECT_EQ(e.data["pid"], 0x1F4);
        EXPECT_EQ(e.data["splice_insert"]["splice_event_id"], 0x4800008Fu);
        EXPECT_TRUE(e.data["crc_valid"].get<bool>());
        auto j = e.toJson();
        EXPECT_EQ(j["type"], "scte35");
    }
}

TEST(TsAnalyzer, PmtChangeEmitsStreamChange) {
    GenOpts o;
    o.pmtChangeAt = 1.0;
    auto r = analyze(makeStream(o));
    ASSERT_EQ(r.count(EventType::StreamChange), 1u);
    for (const auto& e : r.events)
        if (e.type == EventType::StreamChange) {
            EXPECT_EQ(e.data["version"], 1);
            EXPECT_EQ(e.data["previous_version"], 0);
            EXPECT_EQ(e.data["streams"].size(), 4u);
        }
    auto* ac3 = findPid(r.snap, 0x102);
    ASSERT_TRUE(ac3);
    EXPECT_EQ(ac3->kind, "audio");
    EXPECT_EQ(ac3->codec, "AC-3");
    // 0x102 is referenced but never sent; 1 s is below the PID-error timeout
    EXPECT_EQ(r.snap.tr.pidError, 0u);
}

TEST(TsAnalyzer, PidErrorAndPtsError) {
    GenOpts o;
    o.duration = 7.0;
    o.audioStopAt = 0.5;
    auto r = analyze(makeStream(o));
    EXPECT_GE(r.snap.tr.pidError, 1u);
    EXPECT_GE(r.snap.tr.ptsError, 1u); // audio PTS stopped too
    EXPECT_EQ(r.count(EventType::TsError, "pid_error"), 1u);

    GenOpts p;
    p.duration = 2.0;
    p.audioPtsStopAt = 0.5; // audio continues but without PES headers
    auto r2 = analyze(makeStream(p));
    EXPECT_EQ(r2.snap.tr.pidError, 0u);
    EXPECT_GE(r2.snap.tr.ptsError, 2u);
}

TEST(TsAnalyzer, TransportErrorAndScrambling) {
    auto ts = makeStream({});
    ts[188 * 100 + 1] |= 0x80;
    auto r = analyze(ts);
    EXPECT_EQ(r.snap.tr.transportError, 1u);
    uint64_t tei = 0;
    for (const auto& p : r.snap.pids) tei += p.teiErrors;
    EXPECT_EQ(tei, 1u);

    GenOpts o;
    o.scrambleVideo = true;
    auto r2 = analyze(makeStream(o));
    EXPECT_TRUE(findPid(r2.snap, 0x100)->scrambled);
    EXPECT_GE(r2.snap.tr.catError, 1u);
    o.cat = true;
    auto r3 = analyze(makeStream(o));
    EXPECT_EQ(findPid(r3.snap, 1)->kind, "CAT");
    // CAT arrives with the first PSI burst, before any scrambled packet
    EXPECT_EQ(r3.snap.tr.catError, 0u);
}

TEST(TsAnalyzer, ResetClearsState) {
    auto ts = makeStream({});
    TsAnalyzer a;
    a.feed(ts.data(), ts.size(), 0);
    EXPECT_GT(a.snapshot().totalPackets, 0u);
    a.reset();
    auto s = a.snapshot();
    EXPECT_EQ(s.totalPackets, 0u);
    EXPECT_TRUE(s.pids.empty());
    EXPECT_TRUE(s.programs.empty());
}

TEST(TsAnalyzer, ConcurrentSnapshot) {
    GenOpts o;
    o.duration = 4.0;
    auto ts = makeStream(o);
    TsAnalyzer a;
    std::atomic<bool> done{false};
    std::thread reader([&] {
        while (!done) {
            auto s = a.snapshot();
            (void)s.toJson().dump();
        }
    });
    for (size_t i = 0; i < ts.size(); i += 1316) a.feed(ts.data() + i, std::min<size_t>(1316, ts.size() - i), 0);
    done = true;
    reader.join();
    EXPECT_EQ(a.snapshot().totalPackets, ts.size() / 188);
}

TEST(TsAnalyzer, Benchmark) {
    GenOpts o;
    o.duration = 20.0;
    auto ts = makeStream(o); // ~11 MB
    TsAnalyzer a;
    const int loops = 40; // ~450 MB
    auto t0 = std::chrono::steady_clock::now();
    for (int l = 0; l < loops; ++l)
        for (size_t i = 0; i < ts.size(); i += 1316) a.feed(ts.data() + i, std::min<size_t>(1316, ts.size() - i), 0);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double mb = double(ts.size()) * loops / 1e6;
    double mbps = mb / sec;
    std::printf("[ BENCH    ] TsAnalyzer: %.1f MB in %.3f s = %.1f MB/s (%.0f Mb/s)\n", mb, sec, mbps, mbps * 8);
    RecordProperty("MBps", std::to_string(mbps));
    EXPECT_EQ(a.snapshot().totalPackets, ts.size() / 188 * loops);
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__)
    EXPECT_GT(mbps * 8, 500.0);
#endif
}

TEST(TsAnalyzer, GeneratedMediaFiles) {
    namespace fs = std::filesystem;
    // LP_EXTRA_TS_DIR (env) adds a scratch directory of .ts files to check, e.g. make_scte35_ts.py output.
    std::vector<fs::path> dirs{fs::path(LP_TEST_MEDIA_DIR) / "generated"};
    if (const char* extra = std::getenv("LP_EXTRA_TS_DIR")) dirs.emplace_back(extra);
    std::vector<fs::directory_entry> entries;
    for (const auto& dir : dirs)
        if (fs::exists(dir))
            for (const auto& ent : fs::directory_iterator(dir)) entries.push_back(ent);
    if (entries.empty()) GTEST_SKIP() << "no generated media";
    int files = 0;
    for (const auto& ent : entries) {
        if (ent.path().extension() != ".ts") continue;
        std::ifstream f(ent.path(), std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (data.size() < 188 * 10) continue;
        ++files;
        TsAnalyzer a;
        size_t scte = 0;
        a.setEventCallback([&](const AnalysisEvent& e) {
            if (e.type == EventType::Scte35) {
                ++scte;
                EXPECT_TRUE(e.data.value("crc_valid", false)) << ent.path() << " " << e.title;
            }
        });
        for (size_t i = 0; i < data.size(); i += 1316) a.feed(data.data() + i, std::min<size_t>(1316, data.size() - i), 0);
        auto s = a.snapshot();
        SCOPED_TRACE(ent.path().string());
        EXPECT_EQ(s.tr.tsSyncLoss, 0u);
        EXPECT_EQ(s.tr.continuityCountError, 0u);
        EXPECT_EQ(s.tr.crcError, 0u);
        EXPECT_FALSE(s.programs.empty());
        // clean ffmpeg output: no timing errors when fed at full speed with a constant wallclock
        EXPECT_EQ(s.tr.patError, 0u);
        EXPECT_EQ(s.tr.pmtError, 0u);
        EXPECT_EQ(s.tr.pidError, 0u);
        EXPECT_EQ(s.tr.pcrDiscontinuityError, 0u);
        bool hasScteName = ent.path().filename().string().find("scte") != std::string::npos;
        if (hasScteName) EXPECT_GT(scte, 0u);
        std::printf("[ MEDIA    ] %s: %llu packets, %zu pids, %zu scte35 events, %.1f Mb/s, tr=%s\n",
                    ent.path().filename().string().c_str(), (unsigned long long)s.totalPackets, s.pids.size(), scte,
                    s.totalBitrateBps / 1e6, s.toJson()["tr101290"].dump().c_str());
    }
    if (!files) GTEST_SKIP() << "no .ts files";
}
