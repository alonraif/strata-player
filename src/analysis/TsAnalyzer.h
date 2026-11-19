#pragma once
// Raw MPEG-TS analyzer fed with the exact bytes received from the network/file.
// PSI (PAT/PMT/CAT/SDT names), per-PID stats, TR 101 290 priority 1 and 2 checks, PCR analysis,
// SCTE-35 section extraction (decoded via parseScte35). Pure C++, thread-safe snapshot().
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "Events.h"

namespace lp {

struct PidStats {
    uint16_t pid = 0;
    std::string kind;          // "PAT","PMT","CAT","SDT","NIT","EIT","TDT","video","audio","scte35","data","null","pcr","unknown"
    std::string codec;         // from stream_type: "H.264","HEVC","AAC","AC-3","SCTE-35","KLV",...
    int streamType = -1;       // PMT stream_type
    int program = -1;          // program_number it belongs to
    uint64_t packets = 0;
    double bitrateBps = 0;     // over the last ~1 s window
    uint64_t ccErrors = 0;
    uint64_t teiErrors = 0;    // transport_error_indicator
    bool scrambled = false;
    bool hasPcr = false;
};

struct Tr101290Counters {
    // Priority 1
    uint64_t tsSyncLoss = 0;
    uint64_t syncByteError = 0;
    uint64_t patError = 0;
    uint64_t continuityCountError = 0;
    uint64_t pmtError = 0;
    uint64_t pidError = 0;
    // Priority 2
    uint64_t transportError = 0;
    uint64_t crcError = 0;
    uint64_t pcrRepetitionError = 0;   // > 40 ms between PCRs
    uint64_t pcrDiscontinuityError = 0;// > 100 ms jump without discontinuity_indicator
    uint64_t pcrAccuracyError = 0;     // |jitter| > 500 ns (estimated vs arrival is unreliable over IP; use PCR vs byte position)
    uint64_t ptsError = 0;             // > 700 ms between PTS on a PES PID
    uint64_t catError = 0;
};

struct ProgramSummary {
    int number = 0;
    int pmtPid = -1;
    int pcrPid = -1;
    std::string serviceName;   // from SDT if present
    std::string provider;
    std::vector<uint16_t> pids;
};

struct TsSnapshot {
    uint64_t totalPackets = 0;
    double totalBitrateBps = 0;
    int transportStreamId = -1;
    std::vector<ProgramSummary> programs;
    std::vector<PidStats> pids;        // sorted by pid
    Tr101290Counters tr;
    double pcrJitterMaxNs = 0;         // max |PCR jitter| observed (byte-position based)
    double pcrIntervalMaxMs = 0;
    uint64_t scte35Sections = 0;
    nlohmann::json toJson() const;
};

class TsAnalyzer {
public:
    using EventCallback = std::function<void(const AnalysisEvent&)>;
    TsAnalyzer();
    ~TsAnalyzer();
    TsAnalyzer(const TsAnalyzer&) = delete;
    TsAnalyzer& operator=(const TsAnalyzer&) = delete;

    // Called for TR 101 290 errors (rate limited: at most once per check per second), SCTE-35
    // sections (every one), PMT changes. Called on the feeding thread.
    void setEventCallback(EventCallback cb);

    // Feed arbitrary byte chunks (not necessarily 188-aligned). Handles resync, 204-byte packets.
    // wallclock = seconds since open (used for bitrate windows / rate limiting).
    void feed(const uint8_t* data, size_t len, double wallclock);

    TsSnapshot snapshot() const;   // thread-safe
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace lp
