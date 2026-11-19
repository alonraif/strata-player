#pragma once
// SCTE-35 splice_info_section decoder (ANSI/SCTE 35 2023). Pure C++.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace lp {

struct Scte35Result {
    bool ok = false;
    std::string error;            // set when ok == false
    bool crcValid = false;
    uint8_t commandType = 0;      // 0x00 null, 0x04 schedule, 0x05 insert, 0x06 time_signal, 0x07 bandwidth, 0xFF private
    std::string commandName;      // "splice_insert", "time_signal", ...
    uint64_t ptsAdjustment = 0;   // 33-bit
    std::optional<uint64_t> spliceTime90k;  // splice pts with pts_adjustment applied (mod 2^33)
    std::optional<double> breakDurationSec;
    bool outOfNetwork = false;    // splice_insert out_of_network_indicator
    bool cancel = false;          // splice_event_cancel_indicator
    bool immediate = false;       // splice_immediate_flag
    std::optional<uint32_t> eventId;
    // segmentation descriptors in order (type id, name, upid text)
    struct Segmentation {
        uint32_t eventId = 0;
        bool cancel = false;
        uint8_t typeId = 0;
        std::string typeName;     // "Provider Placement Opportunity Start"
        std::optional<double> durationSec;
        uint8_t upidType = 0;
        std::string upid;         // printable upid
        uint8_t segmentNum = 0, segmentsExpected = 0;
    };
    std::vector<Segmentation> segmentations;
    std::string summary;          // one line e.g. "splice_insert OUT id=0x4800008F dur=60.29s"
    nlohmann::json tree;          // full decoded field tree (every syntax element by name)
};

// Parse one complete splice_info_section starting at table_id (0xFC).
Scte35Result parseScte35(const uint8_t* data, size_t len);

} // namespace lp
