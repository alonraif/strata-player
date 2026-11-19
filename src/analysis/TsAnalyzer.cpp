// MPEG-TS analyzer: sync acquisition, PSI reassembly (PAT/PMT/CAT/SDT), per-PID statistics,
// ETSI TR 101 290 priority 1 + 2 checks, PCR analysis and SCTE-35 extraction.
//
// Clocks:
//  * stream time (now) drives every TR 101 290 timing check (PAT/PMT 0.5 s, PID 5 s, PTS 0.7 s;
//    PCR repetition/discontinuity use the PCR values themselves). It is derived from the master
//    PCR PID (the first program's PCR_PID) and interpolated by byte position between PCRs at the
//    measured transport rate, so bursty file reads or a constant wallclock never cause false
//    timeouts. Before the first PCR (or in a stream without PCR) stream time does not advance
//    and the timeout checks stay silent.
//  * the caller's wallclock is used only for the per-PID bitrate window (~1 s; live sources) and
//    for event rate limiting (one TsError event per check per wallclock second). If no wallclock
//    window has completed, bitrates are estimated from the PCR-derived transport rate.
#include "TsAnalyzer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <unordered_map>

#include "Scte35.h"
#include "ts_util.h"

namespace lp {

using nlohmann::json;

namespace {

constexpr double kPatTimeoutSec = 0.5;
constexpr double kPmtTimeoutSec = 0.5;
constexpr double kPidErrorTimeoutSec = 5.0;  // TR 101 290 suggests a user-specified period
constexpr double kPtsTimeoutSec = 0.7;
constexpr double kPcrRepetitionSec = 0.040;
constexpr double kPcrDiscontinuitySec = 0.100;
constexpr double kPcrAccuracyNs = 500.0;
constexpr double kCheckPeriodSec = 0.05;
constexpr double kEventRateLimitSec = 1.0;
constexpr double kBitrateWindowSec = 1.0;
constexpr uint64_t kPcrModulo = (uint64_t(1) << 33) * 300;
constexpr size_t kMaxSection = 4096 + 3;

enum Check : int {
    kSyncLoss,
    kSyncByte,
    kPat,
    kCc,
    kPmt,
    kPid,
    kTransport,
    kCrc,
    kPcrRep,
    kPcrDisc,
    kPcrAcc,
    kPts,
    kCat,
    kCheckCount
};

struct CheckInfo {
    const char* name;
    int priority;
    const char* title;
};
const CheckInfo kChecks[kCheckCount] = {
    {"ts_sync_loss", 1, "TS sync loss"},
    {"sync_byte_error", 1, "Sync byte error"},
    {"pat_error", 1, "PAT error"},
    {"continuity_count_error", 1, "Continuity count error"},
    {"pmt_error", 1, "PMT error"},
    {"pid_error", 1, "PID error"},
    {"transport_error", 2, "Transport error (TEI)"},
    {"crc_error", 2, "CRC error"},
    {"pcr_repetition_error", 2, "PCR repetition error"},
    {"pcr_discontinuity_indicator_error", 2, "PCR discontinuity error"},
    {"pcr_accuracy_error", 2, "PCR accuracy error"},
    {"pts_error", 2, "PTS error"},
    {"cat_error", 2, "CAT error"},
};

struct EsInfo {
    uint16_t pid = 0;
    int streamType = -1;
    int program = -1;
    std::string kind;
    std::string codec;
};

struct Program {
    int number = 0;
    int pmtPid = -1;
    int pcrPid = -1;
    bool havePmt = false;
    int version = -1;
    uint32_t crc = 0;
    double lastPmtTime = 0;
    std::vector<EsInfo> streams;
};

struct PidState {
    uint16_t pid = 0;
    uint64_t packets = 0;
    uint64_t windowStartPackets = 0;
    double bitrate = 0;
    int lastCc = -1;
    int dupCount = 0;
    uint64_t ccErrors = 0;
    uint64_t teiErrors = 0;
    bool scrambled = false;
    bool hasPcr = false;
    double lastSeen = 0;

    // classification
    std::string kind;
    std::string codec;
    int streamType = -1;
    int program = -1;
    bool isPsi = false;   // PAT/CAT/SDT/PMT: reassemble sections
    bool isPmt = false;
    bool isScte = false;  // SCTE-35 sections
    bool isPes = false;   // audio/video PES: PTS check
    bool referenced = false;

    // section reassembly
    std::vector<uint8_t> sec;
    bool secActive = false;
    size_t secNeed = 0;

    // PCR
    bool havePcrValue = false;
    uint64_t lastPcr = 0;        // raw 27 MHz value
    uint64_t lastPcrUnwrapped = 0;
    uint64_t lastPcrPos = 0;     // stream byte offset
    bool havePcrRef = false;
    uint64_t refPcrUnwrapped = 0;
    uint64_t refPcrPos = 0;

    // PTS
    bool ptsSeen = false;
    double lastPtsTime = 0;
};

std::string pidText(int pid) {
    char b[32];
    std::snprintf(b, sizeof b, "0x%04X (%d)", unsigned(pid), pid);
    return b;
}

constexpr uint32_t fcc(const char (&s)[5]) {
    return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) |
           uint32_t(uint8_t(s[3]));
}

// Classifies an elementary stream from stream_type + ES_info descriptors.
void classify(int st, const uint8_t* d, size_t n, bool programCuei, std::string& kind, std::string& codec) {
    uint32_t reg = 0;
    uint32_t metaFmt = 0;
    bool ac3 = false, eac3 = false, dts = false, aac = false, ac4 = false, dvbSub = false, ttx = false,
         cue = false, ttml = false;
    size_t i = 0;
    while (i + 2 <= n) {
        uint8_t tag = d[i];
        size_t len = d[i + 1];
        if (i + 2 + len > n) break;
        const uint8_t* b = d + i + 2;
        switch (tag) {
        case 0x05: if (len >= 4) reg = tsutil::rd32(b); break;
        case 0x26: { // metadata_descriptor
            size_t k = 2;
            if (len >= 2 && tsutil::rd16(b) == 0xFFFF) k += 4;
            if (k < len && b[k] == 0xFF && k + 5 <= len) metaFmt = tsutil::rd32(b + k + 1);
            break;
        }
        case 0x6A: case 0x81: ac3 = true; break;
        case 0x7A: case 0xCC: eac3 = true; break;
        case 0x7B: dts = true; break;
        case 0x7C: aac = true; break;
        case 0x59: dvbSub = true; break;
        case 0x56: case 0x46: ttx = true; break;
        case 0x8A: cue = true; break; // SCTE-35 cue_identifier_descriptor
        case 0x7F:
            if (len >= 1) {
                if (b[0] == 0x15) ac4 = true;
                if (b[0] == 0x20) ttml = true;
            }
            break;
        default: break;
        }
        i += 2 + len;
    }
    auto set = [&](const char* k, const char* c) {
        kind = k;
        codec = c;
    };
    // registration-driven overrides first (for private stream types)
    auto byReg = [&](uint32_t r) -> bool {
        if (r == fcc("AC-3")) set("audio", "AC-3");
        else if (r == fcc("EAC3")) set("audio", "E-AC-3");
        else if (r == fcc("AC-4")) set("audio", "AC-4");
        else if (r == fcc("DTS1") || r == fcc("DTS2") || r == fcc("DTS3")) set("audio", "DTS");
        else if (r == fcc("Opus")) set("audio", "Opus");
        else if (r == fcc("BSSD")) set("audio", "SMPTE 302M");
        else if (r == fcc("KLVA")) set("data", "KLV");
        else if (r == fcc("VANC")) set("data", "SMPTE 2038");
        else if (r == fcc("CUEI")) set("scte35", "SCTE-35");
        else if (r == fcc("ID3 ")) set("data", "ID3");
        else if (r == fcc("HEVC")) set("video", "HEVC");
        else if (r == fcc("AV01")) set("video", "AV1");
        else if (r == fcc("VC-1")) set("video", "VC-1");
        else if (r == fcc("drac")) set("video", "Dirac");
        else if (r == fcc("JXS ")) set("video", "JPEG XS");
        else return false;
        return true;
    };
    switch (st) {
    case 0x01: set("video", "MPEG-1 Video"); return;
    case 0x02: set("video", "MPEG-2 Video"); return;
    case 0x03: set("audio", "MPEG-1 Audio"); return;
    case 0x04: set("audio", "MPEG-2 Audio"); return;
    case 0x0F: set("audio", "AAC"); return;
    case 0x10: set("video", "MPEG-4 Visual"); return;
    case 0x11: set("audio", "AAC LATM"); return;
    case 0x1B: set("video", "H.264"); return;
    case 0x1C: set("audio", "MPEG-4 Audio"); return;
    case 0x1F: set("video", "H.264 SVC"); return;
    case 0x20: set("video", "H.264 MVC"); return;
    case 0x21: set("video", "JPEG 2000"); return;
    case 0x24: set("video", "HEVC"); return;
    case 0x25: set("video", "HEVC temporal"); return;
    case 0x2D: case 0x2E: set("audio", "MPEG-H 3D Audio"); return;
    case 0x32: set("video", "JPEG XS"); return;
    case 0x33: set("video", "VVC"); return;
    case 0x34: set("video", "VVC temporal"); return;
    case 0x42: case 0xD2: set("video", "AVS2"); return;
    case 0xD4: set("video", "AVS3"); return;
    case 0x80: set("video", "DigiCipher II / LPCM"); return;
    case 0x81: set("audio", "AC-3"); return;
    case 0x82: set("subtitle", "SCTE-27"); return;
    case 0x83: set("audio", "LPCM/TrueHD"); return;
    case 0x84: set("audio", "E-AC-3 (BD)"); return;
    case 0x85: case 0x8A: set("audio", "DTS"); return;
    case 0x86: set("scte35", "SCTE-35"); return;
    case 0x87: set("audio", "E-AC-3"); return;
    case 0x90: set("subtitle", "PGS"); return;
    case 0xD1: set("video", "Dirac"); return;
    case 0xEA: set("video", "VC-1"); return;
    case 0x05:
        if (cue || reg == fcc("CUEI")) set("scte35", "SCTE-35");
        else set("data", "Private sections");
        return;
    case 0x15:
        if (metaFmt == fcc("KLVA") || reg == fcc("KLVA")) set("data", "KLV");
        else if (metaFmt == fcc("ID3 ") || reg == fcc("ID3 ")) set("data", "ID3");
        else set("data", "Metadata");
        return;
    case 0x06:
        if (ac3) set("audio", "AC-3");
        else if (eac3) set("audio", "E-AC-3");
        else if (ac4) set("audio", "AC-4");
        else if (dts) set("audio", "DTS");
        else if (aac) set("audio", "AAC");
        else if (dvbSub) set("subtitle", "DVB subtitle");
        else if (ttx) set("subtitle", "Teletext");
        else if (ttml) set("subtitle", "TTML");
        else if (cue) set("scte35", "SCTE-35");
        else if (reg && byReg(reg)) {}
        else set("data", "Private PES");
        return;
    default:
        if (reg && byReg(reg)) return;
        if (st >= 0x80) set("data", "User private");
        else set("data", "Reserved");
        (void)programCuei;
        return;
    }
}

} // namespace


struct TsAnalyzer::Impl {
    mutable std::mutex mu;
    EventCallback cb;
    std::vector<AnalysisEvent> pending;

    // ---- input / sync ----
    std::vector<uint8_t> carry;
    bool synced = false;
    bool everSynced = false;
    size_t pktSize = 188;
    int badSyncRun = 0;

    // ---- clocks ----
    double wall = 0;
    double lastWallFeed = 0;
    bool haveWall = false;
    double now = 0;               // stream time (PCR-derived), drives all TR 101 290 timing
    bool haveClockPcr = false;
    double clockBase = 0;         // stream time at the last master PCR
    uint64_t clockPos = 0;        // byte offset of the last master PCR
    double clockBytesPerSec = 0;  // transport rate estimate between master PCRs (0 = unknown)
    int masterPcrPid = -1;
    double nextCheck = 0;
    bool started = false;

    // ---- bitrate window ----
    double winStart = 0;
    bool winInit = false;
    bool haveWallRate = false;
    uint64_t winStartTotal = 0;
    double totalBitrate = 0;

    // ---- stream state ----
    uint64_t totalPackets = 0;
    std::array<std::unique_ptr<PidState>, 8192> pids;
    std::vector<uint16_t> activePids;   // pids with a PidState (creation order)
    Tr101290Counters tr;
    double pcrJitterMaxNs = 0;
    double pcrIntervalMaxMs = 0;
    uint64_t scte35Sections = 0;
    bool nullSeen = false;

    // ---- PSI ----
    int tsid = -1;
    bool havePat = false;
    int patVersion = -1;
    double lastPatTime = 0;
    int nitPid = -1;
    std::map<int, Program> programs;               // by program_number
    std::unordered_map<uint16_t, int> pmtPids;     // pmt pid -> program
    std::unordered_map<uint16_t, EsInfo> esPids;   // es pid -> info
    bool catSeen = false;
    struct Service {
        std::string name, provider;
    };
    std::map<int, Service> services;

    std::array<double, kCheckCount> lastEvent{};
    std::array<bool, kCheckCount> everEvent{};

    Impl() { resetState(); }

    void resetState() {
        carry.clear();
        synced = everSynced = false;
        pktSize = 188;
        badSyncRun = 0;
        wall = lastWallFeed = 0;
        haveWall = false;
        now = 0;
        haveClockPcr = false;
        clockBase = 0;
        clockPos = 0;
        clockBytesPerSec = 0;
        masterPcrPid = -1;
        nextCheck = 0;
        started = false;
        winStart = 0;
        winInit = haveWallRate = false;
        winStartTotal = 0;
        totalBitrate = 0;
        totalPackets = 0;
        for (auto& p : pids) p.reset();
        activePids.clear();
        tr = Tr101290Counters{};
        pcrJitterMaxNs = pcrIntervalMaxMs = 0;
        scte35Sections = 0;
        nullSeen = false;
        tsid = -1;
        havePat = false;
        patVersion = -1;
        lastPatTime = 0;
        nitPid = -1;
        programs.clear();
        pmtPids.clear();
        esPids.clear();
        catSeen = false;
        services.clear();
        lastEvent.fill(0);
        everEvent.fill(false);
        pending.clear();
    }

    // ------------------------------------------------------------------ events
    void report(Check c, int pid, uint64_t& counter, const std::string& extra = {}) {
        ++counter;
        // rate limiting uses the caller's wallclock (one event per check per second)
        if (everEvent[c] && wall - lastEvent[c] < kEventRateLimitSec && wall >= lastEvent[c]) return;
        everEvent[c] = true;
        lastEvent[c] = wall;
        AnalysisEvent e;
        e.type = EventType::TsError;
        e.wallclock = wall;
        e.title = std::string(kChecks[c].title);
        if (pid >= 0) e.title += " on PID " + pidText(pid);
        if (!extra.empty()) e.detail = extra;
        e.data = json{{"check", kChecks[c].name}, {"priority", kChecks[c].priority}, {"pid", pid}};
        pending.push_back(std::move(e));
    }

    // ------------------------------------------------------------------ pid state
    PidState& pidState(uint16_t pid) {
        auto& p = pids[pid];
        if (!p) {
            p = std::make_unique<PidState>();
            p->pid = pid;
            p->lastSeen = now;
            activePids.push_back(pid);
            applyClassification(*p);
        }
        return *p;
    }

    void applyClassification(PidState& s) {
        bool wasSectioned = s.isPsi || s.isScte;
        s.kind.clear();
        s.codec.clear();
        s.streamType = -1;
        s.program = -1;
        s.isPsi = s.isPmt = s.isScte = s.isPes = s.referenced = false;
        uint16_t pid = s.pid;
        if (pid == 0x0000) { s.kind = "PAT"; s.isPsi = true; }
        else if (pid == 0x0001) { s.kind = "CAT"; s.isPsi = true; }
        else if (pid == 0x0002) s.kind = "TSDT";
        else if (pid == 0x0011) { s.kind = "SDT"; s.isPsi = true; }
        else if (pid == 0x0012) s.kind = "EIT";
        else if (pid == 0x0014) s.kind = "TDT";
        else if (pid == 0x1FFF) s.kind = "null";
        else if (pid == nitPid || (nitPid < 0 && pid == 0x0010)) s.kind = "NIT";
        if (auto it = pmtPids.find(pid); it != pmtPids.end()) {
            s.kind = "PMT";
            s.isPsi = s.isPmt = true;
            s.program = it->second;
        }
        if (auto it = esPids.find(pid); it != esPids.end()) {
            const EsInfo& e = it->second;
            s.kind = e.kind;
            s.codec = e.codec;
            s.streamType = e.streamType;
            s.program = e.program;
            s.referenced = true;
            s.isScte = e.kind == "scte35";
            s.isPes = e.kind == "video" || e.kind == "audio";
        }
        if (s.kind.empty()) s.kind = s.hasPcr ? "pcr" : "unknown";
        if (wasSectioned && !(s.isPsi || s.isScte)) {
            s.sec.clear();
            s.secActive = false;
        }
    }

    void reclassifyAll() {
        esPids.clear();
        pmtPids.clear();
        for (auto& [num, prog] : programs) {
            if (prog.pmtPid >= 0) pmtPids[uint16_t(prog.pmtPid)] = num;
            for (const auto& e : prog.streams) esPids[e.pid] = e;
        }
        for (uint16_t pid : activePids) applyClassification(*pids[pid]);
        // make sure referenced PIDs exist (so PID errors can be detected and shown)
        for (auto& [pid, e] : esPids) {
            if (!pids[pid]) pidState(pid);
        }
        for (auto& [pid, num] : pmtPids) {
            if (!pids[pid]) pidState(pid);
        }
    }

    // ------------------------------------------------------------------ input
    void feed(const uint8_t* p, size_t n, double wallclock) {
        updateWall(wallclock);
        if (!carry.empty()) {
            if (synced) {
                size_t need = pktSize - carry.size();
                size_t take = std::min(need, n);
                carry.insert(carry.end(), p, p + take);
                p += take;
                n -= take;
                if (carry.size() < pktSize) return;
                if (carry[0] == 0x47) {
                    badSyncRun = 0;
                    processPacket(carry.data());
                    carry.clear();
                } else if (badSyncByte()) {
                    carry.clear(); // still synced: drop the corrupt packet
                }
                // else: lost sync, carry keeps the bytes for re-acquisition
            }
            if (!synced) {
                carry.insert(carry.end(), p, p + n);
                size_t used = processBuffer(carry.data(), carry.size());
                carry.erase(carry.begin(), carry.begin() + std::ptrdiff_t(used));
                return;
            }
        }
        size_t used = processBuffer(p, n);
        carry.assign(p + used, p + n);
    }

    // Returns true if still considered synced (single corrupt sync byte), false on sync loss.
    bool badSyncByte() {
        report(kSyncByte, -1, tr.syncByteError);
        if (++badSyncRun >= 2) {
            report(kSyncLoss, -1, tr.tsSyncLoss);
            synced = false;
            badSyncRun = 0;
            return false;
        }
        return true;
    }

    bool tryAcquire(const uint8_t* b, size_t n, size_t j, size_t sz, bool& needMore) {
        if (j + 4 * sz >= n) {
            needMore = true;
            return false;
        }
        for (int k = 0; k < 5; ++k)
            if (b[j + size_t(k) * sz] != 0x47) return false;
        return true;
    }

    size_t processBuffer(const uint8_t* b, size_t n) {
        size_t i = 0;
        for (;;) {
            if (!synced) {
                bool found = false;
                for (; i < n; ++i) {
                    if (b[i] != 0x47) continue;
                    bool more188 = false, more204 = false;
                    if (tryAcquire(b, n, i, 188, more188)) {
                        pktSize = 188;
                        found = true;
                        break;
                    }
                    if (tryAcquire(b, n, i, 204, more204)) {
                        pktSize = 204;
                        found = true;
                        break;
                    }
                    if (more188 || more204) return i; // need more data to decide at offset i
                }
                if (!found) return n;
                synced = true;
                everSynced = true;
                badSyncRun = 0;
            }
            while (i + pktSize <= n) {
                if (b[i] == 0x47) {
                    badSyncRun = 0;
                    processPacket(b + i);
                    i += pktSize;
                } else if (badSyncByte()) {
                    i += pktSize;
                } else {
                    break;
                }
            }
            if (synced) return i;
        }
    }

    // ------------------------------------------------------------------ clocks
    void updateWall(double wallclock) {
        if (!haveWall) {
            haveWall = true;
            lastWallFeed = wallclock;
        }
        lastWallFeed = wallclock;
        wall = wallclock;
        // bitrate window
        if (!winInit || wallclock < winStart) {
            winInit = true;
            winStart = wallclock;
            winStartTotal = totalPackets;
            for (uint16_t pid : activePids) pids[pid]->windowStartPackets = pids[pid]->packets;
        } else if (wallclock - winStart >= kBitrateWindowSec) {
            double dt = wallclock - winStart;
            totalBitrate = double(totalPackets - winStartTotal) * 188.0 * 8.0 / dt;
            winStartTotal = totalPackets;
            for (uint16_t pid : activePids) {
                PidState& s = *pids[pid];
                s.bitrate = double(s.packets - s.windowStartPackets) * 188.0 * 8.0 / dt;
                s.windowStartPackets = s.packets;
            }
            winStart = wallclock;
            haveWallRate = true;
        }
    }

    // Stream clock. Advances only with the master PCR PID: at each PCR by the PCR delta (when it is
    // a plausible forward step), and between PCRs by byte position at the last measured transport
    // rate. A PCR discontinuity / jump continues from the byte-interpolated time. Monotonic.
    void clockAdvanceTo(uint64_t pos) {
        if (!haveClockPcr || clockBytesPerSec <= 0 || pos <= clockPos) return;
        double t = clockBase + double(pos - clockPos) / clockBytesPerSec;
        if (t > now) now = t;
    }

    void clockPcr(uint64_t deltaTicks, bool valid, uint64_t pos) {
        if (haveClockPcr) {
            double dsec = double(deltaTicks) / 27e6;
            double base;
            if (valid && dsec > 0 && dsec <= 2.0) {
                base = clockBase + dsec;
                if (pos > clockPos) {
                    double inst = double(pos - clockPos) / dsec;
                    clockBytesPerSec = clockBytesPerSec > 0 ? 0.8 * clockBytesPerSec + 0.2 * inst : inst;
                }
            } else {
                clockAdvanceTo(pos);
                base = now;
            }
            clockBase = base;
            if (base > now) now = base;
        } else {
            haveClockPcr = true;
            clockBase = now;
        }
        clockPos = pos;
    }

    // ------------------------------------------------------------------ packets
    void processPacket(const uint8_t* b) {
        uint64_t pos = totalPackets * pktSize;
        ++totalPackets;
        const uint16_t pid = uint16_t(((b[1] & 0x1F) << 8) | b[2]);
        PidState& s = pids[pid] ? *pids[pid] : pidState(pid);
        ++s.packets;
        clockAdvanceTo(pos);
        s.lastSeen = now;
        if (!started) {
            started = true;
            lastPatTime = now;
            nextCheck = now + kCheckPeriodSec;
        }
        if (now >= nextCheck) {
            periodicChecks();
            nextCheck = now + kCheckPeriodSec;
        }
        if (b[1] & 0x80) {
            ++s.teiErrors;
            report(kTransport, pid, tr.transportError);
            return;
        }
        if (pid == 0x1FFF) {
            nullSeen = true;
            return;
        }
        const bool pusi = (b[1] & 0x40) != 0;
        const unsigned scr = b[3] >> 6;
        const unsigned afc = (b[3] >> 4) & 3u;
        const int cc = b[3] & 0x0F;
        if (afc == 0) return; // reserved: discard

        if (scr) {
            s.scrambled = true;
            if (!catSeen) report(kCat, pid, tr.catError);
            if (pid == 0) report(kPat, pid, tr.patError, "scrambled PAT");
            if (s.isPmt) report(kPmt, pid, tr.pmtError, "scrambled PMT");
        }

        size_t off = 4;
        bool disc = false;
        if (afc & 2u) {
            unsigned afl = b[4];
            if (afl > 183 || (afc == 3 && afl > 182)) return; // corrupt adaptation field
            if (afl > 0) {
                uint8_t flags = b[5];
                disc = (flags & 0x80) != 0;
                if ((flags & 0x10) && afl >= 7) {
                    uint64_t base = (uint64_t(b[6]) << 25) | (uint64_t(b[7]) << 17) | (uint64_t(b[8]) << 9) |
                                    (uint64_t(b[9]) << 1) | (uint64_t(b[10]) >> 7);
                    uint64_t ext = (uint64_t(b[10] & 1) << 8) | b[11];
                    handlePcr(s, base * 300 + ext, disc, pos);
                }
            }
            off = 5 + afl;
        }

        // continuity counter
        if (afc & 1u) {
            if (s.lastCc >= 0 && !disc) {
                if (cc == s.lastCc) {
                    if (++s.dupCount > 1) {
                        ++s.ccErrors;
                        report(kCc, pid, tr.continuityCountError, "packet repeated more than twice");
                        dropSection(s);
                    } else {
                        return; // legal duplicate: ignore its payload
                    }
                } else if (cc != ((s.lastCc + 1) & 0x0F)) {
                    ++s.ccErrors;
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "expected %d, got %d", (s.lastCc + 1) & 0x0F, cc);
                    report(kCc, pid, tr.continuityCountError, buf);
                    dropSection(s);
                    s.dupCount = 0;
                } else {
                    s.dupCount = 0;
                }
            } else {
                s.dupCount = 0;
            }
            s.lastCc = cc;
        } else if (disc) {
            s.lastCc = -1; // adaptation-only packet with discontinuity: resync counter on next payload
        }

        if (!(afc & 1u) || off >= 188) return;
        const uint8_t* p = b + off;
        const size_t n = 188 - off;
        if (scr) return; // payload unreadable
        if (s.isPsi || s.isScte) {
            psiPayload(s, p, n, pusi);
        } else if (s.isPes && pusi && n >= 14 && p[0] == 0 && p[1] == 0 && p[2] == 1) {
            uint8_t sid = p[3];
            bool hasOptHeader = sid != 0xBC && sid != 0xBE && sid != 0xBF && sid != 0xF0 && sid != 0xF1 &&
                                sid != 0xFF && sid != 0xF2 && sid != 0xF8;
            if (hasOptHeader && (p[7] & 0x80)) {
                s.ptsSeen = true;
                s.lastPtsTime = now;
            }
        }
    }

    void handlePcr(PidState& s, uint64_t pcr, bool disc, uint64_t pos) {
        if (!s.hasPcr) {
            s.hasPcr = true;
            if (s.kind == "unknown") s.kind = "pcr";
        }
        if (masterPcrPid < 0) masterPcrPid = s.pid;
        bool isMaster = s.pid == masterPcrPid;
        if (!s.havePcrValue) {
            s.havePcrValue = true;
            s.lastPcr = pcr;
            s.lastPcrUnwrapped = pcr;
            s.lastPcrPos = pos;
            s.havePcrRef = true;
            s.refPcrUnwrapped = pcr;
            s.refPcrPos = pos;
            if (isMaster) clockPcr(0, false, pos);
            return;
        }
        uint64_t delta = (pcr + kPcrModulo - s.lastPcr) % kPcrModulo;
        bool backwards = delta > kPcrModulo / 2;
        double dsec = double(delta) / 27e6;
        if (isMaster) clockPcr(delta, !disc && !backwards, pos);
        if (disc) {
            s.havePcrRef = true;
            s.refPcrUnwrapped = s.lastPcrUnwrapped + (backwards ? 0 : delta);
            s.refPcrPos = pos;
        } else if (backwards || dsec > kPcrDiscontinuitySec) {
            char buf[80];
            if (backwards) std::snprintf(buf, sizeof buf, "PCR went backwards by %.3f ms", double(kPcrModulo - delta) / 27e3);
            else std::snprintf(buf, sizeof buf, "PCR jump of %.3f ms", dsec * 1000.0);
            report(kPcrDisc, s.pid, tr.pcrDiscontinuityError, buf);
            if (!backwards && dsec > kPcrRepetitionSec) {
                std::snprintf(buf, sizeof buf, "%.1f ms between PCRs", dsec * 1000.0);
                report(kPcrRep, s.pid, tr.pcrRepetitionError, buf);
            }
            if (!backwards && dsec <= 1.0) pcrIntervalMaxMs = std::max(pcrIntervalMaxMs, dsec * 1000.0);
            s.havePcrRef = true;
            s.refPcrUnwrapped = s.lastPcrUnwrapped + (backwards ? 0 : delta);
            s.refPcrPos = pos;
        } else {
            pcrIntervalMaxMs = std::max(pcrIntervalMaxMs, dsec * 1000.0);
            if (dsec > kPcrRepetitionSec) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.1f ms between PCRs", dsec * 1000.0);
                report(kPcrRep, s.pid, tr.pcrRepetitionError, buf);
            }
            // PCR accuracy: compare with the value predicted from byte position at the transport
            // rate measured between the reference PCR and the previous one. Only meaningful for
            // constant-rate (null-padded) multiplexes, so only evaluated once null packets were seen.
            uint64_t spanTicks = s.lastPcrUnwrapped - s.refPcrUnwrapped;
            uint64_t spanBytes = s.lastPcrPos - s.refPcrPos;
            if (s.havePcrRef && spanBytes > 0 && spanTicks >= uint64_t(27e6 * 0.1) && nullSeen) {
                double tpb = double(spanTicks) / double(spanBytes);
                double pred = double(s.lastPcrUnwrapped) + double(pos - s.lastPcrPos) * tpb;
                double jitterNs = (double(s.lastPcrUnwrapped + delta) - pred) * 1000.0 / 27.0;
                double aj = std::fabs(jitterNs);
                pcrJitterMaxNs = std::max(pcrJitterMaxNs, aj);
                if (aj > kPcrAccuracyNs) {
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "PCR jitter %.0f ns", jitterNs);
                    report(kPcrAcc, s.pid, tr.pcrAccuracyError, buf);
                    // re-anchor so a single step (inserted/dropped packets) is flagged once instead
                    // of biasing the rate estimate for every following PCR
                    s.refPcrUnwrapped = s.lastPcrUnwrapped + delta;
                    s.refPcrPos = pos;
                }
            }
        }
        s.lastPcr = pcr;
        s.lastPcrUnwrapped += backwards ? 0 : delta;
        s.lastPcrPos = pos;
    }

    // ------------------------------------------------------------------ periodic checks
    void periodicChecks() {
        if (now - lastPatTime > kPatTimeoutSec) {
            report(kPat, 0, tr.patError, havePat ? "PAT interval > 0.5 s" : "no PAT received");
            lastPatTime = now;
        }
        for (auto& [num, prog] : programs) {
            if (prog.pmtPid < 0) continue;
            if (now - prog.lastPmtTime > kPmtTimeoutSec) {
                report(kPmt, prog.pmtPid, tr.pmtError,
                       "no PMT for program " + std::to_string(num) + " within 0.5 s");
                prog.lastPmtTime = now;
            }
        }
        for (auto& [pid, e] : esPids) {
            PidState* s = pids[pid].get();
            if (!s) continue;
            // SCTE-35 PIDs are legitimately silent between cues: not subject to PID error.
            if (!s->isScte && now - s->lastSeen > kPidErrorTimeoutSec) {
                report(kPid, pid, tr.pidError, "referenced PID not present");
                s->lastSeen = now;
            }
            if (s->isPes && s->ptsSeen && !s->scrambled && now - s->lastPtsTime > kPtsTimeoutSec) {
                report(kPts, pid, tr.ptsError, "PTS interval > 0.7 s");
                s->lastPtsTime = now;
            }
        }
    }

    // ------------------------------------------------------------------ sections
    static void dropSection(PidState& s) {
        s.secActive = false;
        s.sec.clear();
        s.secNeed = 0;
    }

    void appendSection(PidState& s, const uint8_t* p, size_t n) {
        if (!s.secActive) return;
        if (s.secNeed) n = std::min(n, s.secNeed - s.sec.size());
        s.sec.insert(s.sec.end(), p, p + n);
        if (!s.secNeed && s.sec.size() >= 3) {
            s.secNeed = 3 + (size_t(s.sec[1] & 0x0F) << 8 | s.sec[2]);
            if (s.sec.size() > s.secNeed) s.sec.resize(s.secNeed);
        }
        if (s.secNeed && s.sec.size() >= s.secNeed) {
            std::vector<uint8_t> done;
            done.swap(s.sec);
            dropSection(s);
            onSection(s, done.data(), done.size());
        }
    }

    void psiPayload(PidState& s, const uint8_t* p, size_t n, bool pusi) {
        if (!pusi) {
            appendSection(s, p, n);
            return;
        }
        size_t ptr = p[0];
        ++p;
        --n;
        if (ptr > n) {
            dropSection(s);
            return;
        }
        if (s.secActive) appendSection(s, p, ptr);
        dropSection(s);
        p += ptr;
        n -= ptr;
        while (n > 0 && p[0] != 0xFF) {
            if (n < 3) {
                s.sec.assign(p, p + n);
                s.secActive = true;
                s.secNeed = 0;
                return;
            }
            size_t len = 3 + (size_t(p[1] & 0x0F) << 8 | p[2]);
            if (len > kMaxSection) return;
            if (len <= n) {
                onSection(s, p, len);
                p += len;
                n -= len;
            } else {
                s.sec.assign(p, p + n);
                s.secActive = true;
                s.secNeed = len;
                return;
            }
        }
    }

    void onSection(PidState& s, const uint8_t* sd, size_t len) {
        if (len < 3) return;
        uint8_t tableId = sd[0];
        bool ssi = (sd[1] & 0x80) != 0;
        if (s.isScte) {
            if (tableId == 0xFC) onScte35(s, sd, len);
            return;
        }
        if (ssi) {
            if (len < 12) return;
            if (tsutil::crc32Mpeg(sd, len) != 0) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "table_id 0x%02X", tableId);
                report(kCrc, s.pid, tr.crcError, buf);
                return;
            }
        }
        if (s.pid == 0) {
            if (tableId != 0x00) {
                report(kPat, 0, tr.patError, "wrong table_id on PID 0");
                return;
            }
            if (ssi) onPat(sd, len);
            return;
        }
        if (s.pid == 1) {
            if (tableId == 0x01) catSeen = true;
            else report(kCat, 1, tr.catError, "wrong table_id on PID 1");
            return;
        }
        if (s.pid == 0x11) {
            if (tableId == 0x42 && ssi) onSdt(sd, len);
            return;
        }
        if (s.isPmt && tableId == 0x02 && ssi) onPmt(s, sd, len);
    }

    void onPat(const uint8_t* sd, size_t len) {
        if (!(sd[5] & 1)) return; // next, not current
        lastPatTime = now;
        int newTsid = tsutil::rd16(sd + 3);
        int version = (sd[5] >> 1) & 0x1F;
        bool single = sd[6] == 0 && sd[7] == 0;
        std::map<int, int> listed; // program -> pmt pid
        int newNit = nitPid;
        for (size_t i = 8; i + 4 <= len - 4; i += 4) {
            int prog = tsutil::rd16(sd + i);
            int pid = tsutil::rd16(sd + i + 2) & 0x1FFF;
            if (prog == 0) newNit = pid;
            else listed[prog] = pid;
        }
        bool changed = !havePat || newTsid != tsid || version != patVersion || newNit != nitPid;
        // compare program list
        if (!changed) {
            for (auto& [prog, pid] : listed) {
                auto it = programs.find(prog);
                if (it == programs.end() || it->second.pmtPid != pid) changed = true;
            }
            if (single && listed.size() != programs.size()) changed = true;
        }
        if (!changed) return;
        bool wasPat = havePat;
        havePat = true;
        tsid = newTsid;
        patVersion = version;
        nitPid = newNit;
        if (single) {
            for (auto it = programs.begin(); it != programs.end();) {
                if (!listed.count(it->first)) it = programs.erase(it);
                else ++it;
            }
        }
        for (auto& [prog, pid] : listed) {
            Program& p = programs[prog];
            if (p.pmtPid != pid) {
                p = Program{};
                p.number = prog;
                p.pmtPid = pid;
                p.lastPmtTime = now;
            }
        }
        reclassifyAll();
        if (wasPat) {
            AnalysisEvent e;
            e.type = EventType::StreamChange;
            e.wallclock = wall;
            e.title = "PAT changed (version " + std::to_string(version) + ")";
            json progs = json::array();
            for (auto& [prog, p] : programs) progs.push_back({{"program_number", prog}, {"pmt_pid", p.pmtPid}});
            e.data = {{"table", "PAT"}, {"version", version}, {"transport_stream_id", tsid}, {"programs", progs}};
            pending.push_back(std::move(e));
        }
    }

    void onPmt(PidState& s, const uint8_t* sd, size_t len) {
        if (!(sd[5] & 1)) return;
        int progNum = tsutil::rd16(sd + 3);
        auto it = programs.find(progNum);
        if (it == programs.end() || it->second.pmtPid != s.pid) return; // not announced in PAT
        Program& prog = it->second;
        prog.lastPmtTime = now;
        int version = (sd[5] >> 1) & 0x1F;
        uint32_t crc = tsutil::rd32(sd + len - 4);
        if (prog.havePmt && prog.version == version && prog.crc == crc) return;

        size_t end = len - 4;
        int pcrPid = tsutil::rd16(sd + 8) & 0x1FFF;
        size_t pil = tsutil::rd16(sd + 10) & 0x0FFF;
        size_t i = 12;
        if (i + pil > end) return;
        bool progCuei = false;
        for (size_t k = i; k + 2 <= i + pil;) {
            size_t dl = sd[k + 1];
            if (k + 2 + dl > i + pil) break;
            if (sd[k] == 0x05 && dl >= 4 && tsutil::rd32(sd + k + 2) == fcc("CUEI")) progCuei = true;
            k += 2 + dl;
        }
        i += pil;
        std::vector<EsInfo> streams;
        while (i + 5 <= end) {
            EsInfo e;
            e.streamType = sd[i];
            e.pid = uint16_t(tsutil::rd16(sd + i + 1) & 0x1FFF);
            size_t esl = tsutil::rd16(sd + i + 3) & 0x0FFF;
            if (i + 5 + esl > end) break;
            e.program = progNum;
            classify(e.streamType, sd + i + 5, esl, progCuei, e.kind, e.codec);
            streams.push_back(std::move(e));
            i += 5 + esl;
        }
        bool hadPmt = prog.havePmt;
        int oldVersion = prog.version;
        prog.havePmt = true;
        prog.version = version;
        prog.crc = crc;
        prog.pcrPid = pcrPid;
        prog.streams = std::move(streams);
        if (masterPcrPid < 0 || (!hadPmt && programs.begin()->first == progNum)) masterPcrPid = pcrPid;
        reclassifyAll();
        for (const auto& e : prog.streams) {
            PidState& ps = *pids[e.pid];
            if (!ps.packets) ps.lastSeen = now;
        }
        if (hadPmt) {
            AnalysisEvent ev;
            ev.type = EventType::StreamChange;
            ev.wallclock = wall;
            ev.title = "PMT changed for program " + std::to_string(progNum) + " (version " +
                       std::to_string(oldVersion) + " -> " + std::to_string(version) + ")";
            json st = json::array();
            for (const auto& e : prog.streams)
                st.push_back({{"pid", e.pid}, {"stream_type", e.streamType}, {"kind", e.kind}, {"codec", e.codec}});
            ev.data = {{"table", "PMT"},       {"program", progNum}, {"pmt_pid", s.pid},
                       {"version", version},   {"previous_version", oldVersion},
                       {"pcr_pid", pcrPid},    {"streams", st}};
            pending.push_back(std::move(ev));
        }
    }

    void onSdt(const uint8_t* sd, size_t len) {
        if (!(sd[5] & 1)) return;
        size_t end = len - 4;
        size_t i = 11;
        while (i + 5 <= end) {
            int sid = tsutil::rd16(sd + i);
            size_t dll = tsutil::rd16(sd + i + 3) & 0x0FFF;
            size_t k = i + 5;
            size_t dend = std::min(end, k + dll);
            while (k + 2 <= dend) {
                uint8_t tag = sd[k];
                size_t dl = sd[k + 1];
                if (k + 2 + dl > dend) break;
                if (tag == 0x48 && dl >= 3) {
                    const uint8_t* b = sd + k + 2;
                    size_t pl = b[1];
                    if (2 + pl + 1 <= dl) {
                        size_t nl = b[2 + pl];
                        if (3 + pl + nl <= dl) {
                            Service& sv = services[sid];
                            sv.provider = tsutil::dvbText(b + 2, pl);
                            sv.name = tsutil::dvbText(b + 3 + pl, nl);
                        }
                    }
                }
                k += 2 + dl;
            }
            i += 5 + dll;
        }
    }

    void onScte35(PidState& s, const uint8_t* sd, size_t len) {
        ++scte35Sections;
        Scte35Result r = parseScte35(sd, len);
        AnalysisEvent e;
        e.type = EventType::Scte35;
        e.wallclock = wall;
        e.pts = r.spliceTime90k ? double(*r.spliceTime90k) / 90000.0 : NAN;
        e.title = r.summary;
        e.data = r.tree;
        e.data["pid"] = s.pid;
        if (!r.ok) e.detail = r.error;
        pending.push_back(std::move(e));
    }

    // ------------------------------------------------------------------ snapshot
    TsSnapshot snapshot() const {
        TsSnapshot snap;
        snap.totalPackets = totalPackets;
        snap.transportStreamId = tsid;
        snap.tr = tr;
        snap.pcrJitterMaxNs = pcrJitterMaxNs;
        snap.pcrIntervalMaxMs = pcrIntervalMaxMs;
        snap.scte35Sections = scte35Sections;

        // PCR-based rate estimate (used when no wallclock window has completed)
        double pcrRate = 0;
        if (masterPcrPid >= 0 && pids[uint16_t(masterPcrPid)]) {
            const PidState& m = *pids[uint16_t(masterPcrPid)];
            if (m.havePcrRef && m.lastPcrUnwrapped > m.refPcrUnwrapped && m.lastPcrPos > m.refPcrPos) {
                double dt = double(m.lastPcrUnwrapped - m.refPcrUnwrapped) / 27e6;
                double packets = double(m.lastPcrPos - m.refPcrPos) / double(pktSize);
                pcrRate = packets * 188.0 * 8.0 / dt;
            }
        }
        snap.totalBitrateBps = haveWallRate ? totalBitrate : pcrRate;

        std::vector<uint16_t> sorted = activePids;
        std::sort(sorted.begin(), sorted.end());
        for (uint16_t pid : sorted) {
            const PidState& s = *pids[pid];
            PidStats ps;
            ps.pid = pid;
            ps.kind = s.kind;
            ps.codec = s.codec;
            ps.streamType = s.streamType;
            ps.program = s.program;
            ps.packets = s.packets;
            if (haveWallRate) ps.bitrateBps = s.bitrate;
            else if (totalPackets) ps.bitrateBps = pcrRate * double(s.packets) / double(totalPackets);
            ps.ccErrors = s.ccErrors;
            ps.teiErrors = s.teiErrors;
            ps.scrambled = s.scrambled;
            ps.hasPcr = s.hasPcr;
            snap.pids.push_back(std::move(ps));
        }
        for (const auto& [num, p] : programs) {
            ProgramSummary sum;
            sum.number = num;
            sum.pmtPid = p.pmtPid;
            sum.pcrPid = p.havePmt ? p.pcrPid : -1;
            if (auto it = services.find(num); it != services.end()) {
                sum.serviceName = it->second.name;
                sum.provider = it->second.provider;
            }
            for (const auto& e : p.streams) sum.pids.push_back(e.pid);
            snap.programs.push_back(std::move(sum));
        }
        return snap;
    }
};

// ====================================================================== public API

TsAnalyzer::TsAnalyzer() : d(std::make_unique<Impl>()) {}
TsAnalyzer::~TsAnalyzer() = default;

void TsAnalyzer::setEventCallback(EventCallback cb) {
    std::lock_guard<std::mutex> lk(d->mu);
    d->cb = std::move(cb);
}

void TsAnalyzer::feed(const uint8_t* data, size_t len, double wallclock) {
    std::vector<AnalysisEvent> events;
    EventCallback cb;
    {
        std::lock_guard<std::mutex> lk(d->mu);
        if (data && len) d->feed(data, len, wallclock);
        else d->updateWall(wallclock);
        if (d->pending.empty()) return;
        events.swap(d->pending);
        cb = d->cb;
    }
    if (cb)
        for (const auto& e : events) cb(e);
}

TsSnapshot TsAnalyzer::snapshot() const {
    std::lock_guard<std::mutex> lk(d->mu);
    return d->snapshot();
}

void TsAnalyzer::reset() {
    std::lock_guard<std::mutex> lk(d->mu);
    d->resetState();
}

nlohmann::json TsSnapshot::toJson() const {
    json j;
    j["total_packets"] = totalPackets;
    j["total_bitrate_bps"] = totalBitrateBps;
    j["transport_stream_id"] = transportStreamId;
    j["pcr_jitter_max_ns"] = pcrJitterMaxNs;
    j["pcr_interval_max_ms"] = pcrIntervalMaxMs;
    j["scte35_sections"] = scte35Sections;
    json progs = json::array();
    for (const auto& p : programs) {
        json pj{{"number", p.number}, {"pmt_pid", p.pmtPid}, {"pcr_pid", p.pcrPid}, {"pids", p.pids}};
        if (!p.serviceName.empty()) pj["service_name"] = p.serviceName;
        if (!p.provider.empty()) pj["provider"] = p.provider;
        progs.push_back(std::move(pj));
    }
    j["programs"] = std::move(progs);
    json pa = json::array();
    for (const auto& p : pids) {
        pa.push_back({{"pid", p.pid},
                      {"kind", p.kind},
                      {"codec", p.codec},
                      {"stream_type", p.streamType},
                      {"program", p.program},
                      {"packets", p.packets},
                      {"bitrate_bps", p.bitrateBps},
                      {"cc_errors", p.ccErrors},
                      {"tei_errors", p.teiErrors},
                      {"scrambled", p.scrambled},
                      {"has_pcr", p.hasPcr}});
    }
    j["pids"] = std::move(pa);
    j["tr101290"] = {
        {"priority1",
         {{"ts_sync_loss", tr.tsSyncLoss},
          {"sync_byte_error", tr.syncByteError},
          {"pat_error", tr.patError},
          {"continuity_count_error", tr.continuityCountError},
          {"pmt_error", tr.pmtError},
          {"pid_error", tr.pidError}}},
        {"priority2",
         {{"transport_error", tr.transportError},
          {"crc_error", tr.crcError},
          {"pcr_repetition_error", tr.pcrRepetitionError},
          {"pcr_discontinuity_indicator_error", tr.pcrDiscontinuityError},
          {"pcr_accuracy_error", tr.pcrAccuracyError},
          {"pts_error", tr.ptsError},
          {"cat_error", tr.catError}}},
    };
    return j;
}

} // namespace lp
