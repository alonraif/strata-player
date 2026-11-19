// SCTE-35 splice_info_section decoder (ANSI/SCTE 35 2023).
// Every syntax element is read through a bounds-checked bit reader; malformed or truncated
// input never reads out of bounds, it yields ok=false with an error message.
#include "Scte35.h"

#include <cstdio>
#include <string>

#include "ts_util.h"

namespace lp {

using nlohmann::json;
using tsutil::BitReader;

namespace {

constexpr uint64_t kPtsMask = (uint64_t(1) << 33) - 1;
constexpr uint32_t kCUEI = 0x43554549u; // "CUEI"

std::string fmt3(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}
std::string fmt2(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

const char* commandName(uint8_t t) {
    switch (t) {
    case 0x00: return "splice_null";
    case 0x04: return "splice_schedule";
    case 0x05: return "splice_insert";
    case 0x06: return "time_signal";
    case 0x07: return "bandwidth_reservation";
    case 0xFF: return "private_command";
    default: return "reserved";
    }
}

const char* descriptorName(uint8_t tag) {
    switch (tag) {
    case 0x00: return "avail_descriptor";
    case 0x01: return "DTMF_descriptor";
    case 0x02: return "segmentation_descriptor";
    case 0x03: return "time_descriptor";
    case 0x04: return "audio_descriptor";
    default: return "reserved";
    }
}

// Table 23 (segmentation_type_id), ANSI/SCTE 35 2023.
const char* scte35SegmentationTypeName(uint8_t id) {
    switch (id) {
    case 0x00: return "Not Indicated";
    case 0x01: return "Content Identification";
    case 0x02: return "Call Ad Server";
    case 0x10: return "Program Start";
    case 0x11: return "Program End";
    case 0x12: return "Program Early Termination";
    case 0x13: return "Program Breakaway";
    case 0x14: return "Program Resumption";
    case 0x15: return "Program Runover Planned";
    case 0x16: return "Program Runover Unplanned";
    case 0x17: return "Program Overlap Start";
    case 0x18: return "Program Blackout Override";
    case 0x19: return "Program Join";
    case 0x20: return "Chapter Start";
    case 0x21: return "Chapter End";
    case 0x22: return "Break Start";
    case 0x23: return "Break End";
    case 0x24: return "Opening Credit Start";
    case 0x25: return "Opening Credit End";
    case 0x26: return "Closing Credit Start";
    case 0x27: return "Closing Credit End";
    case 0x30: return "Provider Advertisement Start";
    case 0x31: return "Provider Advertisement End";
    case 0x32: return "Distributor Advertisement Start";
    case 0x33: return "Distributor Advertisement End";
    case 0x34: return "Provider Placement Opportunity Start";
    case 0x35: return "Provider Placement Opportunity End";
    case 0x36: return "Distributor Placement Opportunity Start";
    case 0x37: return "Distributor Placement Opportunity End";
    case 0x38: return "Provider Overlay Placement Opportunity Start";
    case 0x39: return "Provider Overlay Placement Opportunity End";
    case 0x3A: return "Distributor Overlay Placement Opportunity Start";
    case 0x3B: return "Distributor Overlay Placement Opportunity End";
    case 0x3C: return "Provider Promo Start";
    case 0x3D: return "Provider Promo End";
    case 0x3E: return "Distributor Promo Start";
    case 0x3F: return "Distributor Promo End";
    case 0x40: return "Unscheduled Event Start";
    case 0x41: return "Unscheduled Event End";
    case 0x42: return "Alternate Content Opportunity Start";
    case 0x43: return "Alternate Content Opportunity End";
    case 0x44: return "Provider Ad Block Start";
    case 0x45: return "Provider Ad Block End";
    case 0x46: return "Distributor Ad Block Start";
    case 0x47: return "Distributor Ad Block End";
    case 0x50: return "Network Start";
    case 0x51: return "Network End";
    default: return "Reserved";
    }
}

// Table 22 (segmentation_upid_type) short names.
const char* scte35UpidTypeName(uint8_t t) {
    switch (t) {
    case 0x00: return "Not Used";
    case 0x01: return "User Defined";
    case 0x02: return "ISCI";
    case 0x03: return "Ad-ID";
    case 0x04: return "UMID";
    case 0x05: return "ISAN";
    case 0x06: return "V-ISAN";
    case 0x07: return "TID";
    case 0x08: return "TI";
    case 0x09: return "ADI";
    case 0x0A: return "EIDR";
    case 0x0B: return "ATSC";
    case 0x0C: return "MPU";
    case 0x0D: return "MID";
    case 0x0E: return "ADS";
    case 0x0F: return "URI";
    case 0x10: return "UUID";
    case 0x11: return "SCR";
    default: return "Reserved";
    }
}

json spliceTime(BitReader& r, std::optional<uint64_t>* ptsOut) {
    json j;
    bool spec = r.flag();
    j["time_specified_flag"] = spec ? 1 : 0;
    if (spec) {
        r.u(6);
        uint64_t pts = r.u(33);
        j["pts_time"] = pts;
        j["pts_time_s"] = double(pts) / 90000.0;
        if (ptsOut) *ptsOut = pts;
    } else {
        r.u(7);
    }
    return j;
}

json breakDuration(BitReader& r, double* secOut) {
    json j;
    j["auto_return"] = r.u(1);
    r.u(6);
    uint64_t d = r.u(33);
    j["duration"] = d;
    j["duration_s"] = double(d) / 90000.0;
    if (secOut) *secOut = double(d) / 90000.0;
    return j;
}

// --- segmentation_upid ------------------------------------------------------------------

std::string upidText(uint8_t type, const uint8_t* p, size_t n, json& out);

std::string groupsHex(const uint8_t* p, size_t n, size_t group, char sep) {
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        if (i && group && (i % group) == 0) s.push_back(sep);
        s += tsutil::hexBytes(p + i, 1);
    }
    return s;
}

std::string upidText(uint8_t type, const uint8_t* p, size_t n, json& out) {
    std::string txt;
    switch (type) {
    case 0x00:
        out = nullptr;
        return {};
    case 0x02: // ISCI (8 chars)
    case 0x03: // Ad-ID (12 chars)
    case 0x07: // TID (12 chars)
    case 0x09: // ADI
    case 0x0E: // ADS information
    case 0x0F: // URI
    case 0x11: // SCR
        txt = tsutil::printableAscii(p, n);
        out = txt;
        return txt;
    case 0x01: // user defined (deprecated): show as text when printable else hex
    {
        bool printable = n > 0;
        for (size_t i = 0; i < n; ++i)
            if (p[i] < 0x20 || p[i] >= 0x7F) printable = false;
        txt = printable ? tsutil::printableAscii(p, n) : tsutil::hexBytes(p, n);
        out = txt;
        return txt;
    }
    case 0x04: // UMID (SMPTE 330M, 32 bytes) -> 8 groups of 4 bytes
        txt = groupsHex(p, n, 4, '.');
        out = txt;
        return txt;
    case 0x05: // ISAN (8 bytes)
    case 0x06: // V-ISAN (12 bytes)
        txt = groupsHex(p, n, 2, '-');
        out = txt;
        return txt;
    case 0x08: // TI (8 bytes, AiringID)
    {
        if (n == 8) {
            uint64_t v = 0;
            for (size_t i = 0; i < 8; ++i) v = (v << 8) | p[i];
            txt = tsutil::hex(v, 16);
        } else {
            txt = "0x" + tsutil::hexBytes(p, n);
        }
        out = txt;
        return txt;
    }
    case 0x0A: // EIDR (12 bytes: 16-bit registrant sub-prefix + 80-bit suffix)
    {
        if (n == 12) {
            unsigned prefix = (unsigned(p[0]) << 8) | p[1];
            txt = "10." + std::to_string(prefix) + "/" + groupsHex(p + 2, 10, 2, '-');
        } else {
            txt = "0x" + tsutil::hexBytes(p, n);
        }
        out = txt;
        return txt;
    }
    case 0x0B: // ATSC content identifier (A/57B)
    {
        json j;
        BitReader r(p, n);
        uint64_t tsid = r.u(16);
        r.u(2);
        uint64_t eod = r.u(5);
        uint64_t uf = r.u(9);
        if (r.err) {
            txt = "0x" + tsutil::hexBytes(p, n);
            out = txt;
            return txt;
        }
        std::string cid = tsutil::printableAscii(p + 4, n - 4);
        j["TSID"] = tsid;
        j["end_of_day"] = eod;
        j["unique_for"] = uf;
        j["content_id"] = cid;
        out = j;
        txt = "TSID=" + std::to_string(tsid) + ",end_of_day=" + std::to_string(eod) +
              ",unique_for=" + std::to_string(uf) + ",content_id=" + cid;
        return txt;
    }
    case 0x0C: // MPU()
    {
        if (n < 4) {
            txt = "0x" + tsutil::hexBytes(p, n);
            out = txt;
            return txt;
        }
        json j;
        uint32_t fid = tsutil::rd32(p);
        j["format_identifier"] = fid;
        j["format_identifier_text"] = tsutil::printableAscii(p, 4);
        j["private_data"] = tsutil::hexBytes(p + 4, n - 4);
        out = j;
        txt = tsutil::printableAscii(p, 4) + ":" + tsutil::hexBytes(p + 4, n - 4);
        return txt;
    }
    case 0x0D: // MID(): list of nested upids
    {
        json arr = json::array();
        size_t i = 0;
        txt = "[";
        bool first = true;
        while (i + 2 <= n) {
            uint8_t t = p[i];
            size_t len = p[i + 1];
            if (i + 2 + len > n) break;
            json nested;
            json e;
            e["segmentation_upid_type"] = t;
            e["segmentation_upid_type_name"] = scte35UpidTypeName(t);
            e["segmentation_upid_length"] = len;
            std::string nt = (t == 0x0D) ? tsutil::hexBytes(p + i + 2, len) // no recursion bombs
                                         : upidText(t, p + i + 2, len, nested);
            e["segmentation_upid"] = (t == 0x0D) ? json(nt) : nested;
            e["segmentation_upid_text"] = nt;
            arr.push_back(std::move(e));
            if (!first) txt += ",";
            first = false;
            txt += std::string(scte35UpidTypeName(t)) + ":" + nt;
            i += 2 + len;
        }
        txt += "]";
        out = arr;
        return txt;
    }
    case 0x10: // UUID (16 bytes, RFC 4122)
    {
        if (n == 16) {
            std::string h = tsutil::hexBytes(p, 16, false);
            txt = h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" +
                  h.substr(16, 4) + "-" + h.substr(20, 12);
        } else {
            txt = tsutil::hexBytes(p, n);
        }
        out = txt;
        return txt;
    }
    default:
        txt = "0x" + tsutil::hexBytes(p, n);
        out = txt;
        return txt;
    }
}

bool hasSubSegments(uint8_t typeId) {
    return typeId == 0x34 || typeId == 0x36 || typeId == 0x38 || typeId == 0x3A;
}

// Parses descriptor body (after tag/length) for the known CUEI descriptors.
void parseDescriptorBody(uint8_t tag, BitReader& r, json& d, Scte35Result& res) {
    switch (tag) {
    case 0x00: // avail_descriptor
        d["provider_avail_id"] = r.u(32);
        break;
    case 0x01: { // DTMF_descriptor
        d["preroll"] = r.u(8);
        uint64_t cnt = r.u(3);
        r.u(5);
        d["dtmf_count"] = cnt;
        std::string chars;
        for (uint64_t i = 0; i < cnt && !r.err; ++i) {
            uint8_t c = uint8_t(r.u(8));
            chars.push_back((c >= 0x20 && c < 0x7F) ? char(c) : '.');
        }
        d["DTMF_char"] = chars;
        break;
    }
    case 0x02: { // segmentation_descriptor
        Scte35Result::Segmentation seg;
        seg.eventId = uint32_t(r.u(32));
        d["segmentation_event_id"] = seg.eventId;
        seg.cancel = r.flag();
        d["segmentation_event_cancel_indicator"] = seg.cancel ? 1 : 0;
        d["segmentation_event_id_compliance_indicator"] = r.u(1);
        r.u(6);
        if (!seg.cancel) {
            bool progSeg = r.flag();
            bool durFlag = r.flag();
            bool dnr = r.flag();
            d["program_segmentation_flag"] = progSeg ? 1 : 0;
            d["segmentation_duration_flag"] = durFlag ? 1 : 0;
            d["delivery_not_restricted_flag"] = dnr ? 1 : 0;
            if (!dnr) {
                d["web_delivery_allowed_flag"] = r.u(1);
                d["no_regional_blackout_flag"] = r.u(1);
                d["archive_allowed_flag"] = r.u(1);
                d["device_restrictions"] = r.u(2);
            } else {
                r.u(5);
            }
            if (!progSeg) {
                uint64_t cc = r.u(8);
                d["component_count"] = cc;
                json comps = json::array();
                for (uint64_t i = 0; i < cc && !r.err; ++i) {
                    json c;
                    c["component_tag"] = r.u(8);
                    r.u(7);
                    c["pts_offset"] = r.u(33);
                    comps.push_back(std::move(c));
                }
                d["components"] = std::move(comps);
            }
            if (durFlag) {
                uint64_t dur = r.u(40);
                d["segmentation_duration"] = dur;
                d["segmentation_duration_s"] = double(dur) / 90000.0;
                seg.durationSec = double(dur) / 90000.0;
            }
            seg.upidType = uint8_t(r.u(8));
            size_t upidLen = size_t(r.u(8));
            d["segmentation_upid_type"] = seg.upidType;
            d["segmentation_upid_type_name"] = scte35UpidTypeName(seg.upidType);
            d["segmentation_upid_length"] = upidLen;
            if (!r.err && r.bitPos() % 8 == 0 && r.bytePos() + upidLen <= r.size()) {
                json u;
                seg.upid = upidText(seg.upidType, r.ptr(), upidLen, u);
                d["segmentation_upid"] = u;
                d["segmentation_upid_text"] = seg.upid;
                d["segmentation_upid_hex"] = tsutil::hexBytes(r.ptr(), upidLen);
                r.skipBytes(upidLen);
            } else {
                r.err = true;
                break;
            }
            seg.typeId = uint8_t(r.u(8));
            seg.typeName = scte35SegmentationTypeName(seg.typeId);
            d["segmentation_type_id"] = seg.typeId;
            d["segmentation_type_name"] = seg.typeName;
            seg.segmentNum = uint8_t(r.u(8));
            seg.segmentsExpected = uint8_t(r.u(8));
            d["segment_num"] = seg.segmentNum;
            d["segments_expected"] = seg.segmentsExpected;
            // sub_segment fields exist for 0x34/0x36/0x38/0x3A; pre-2016 encoders omit them,
            // so only read them when the descriptor actually carries the two bytes.
            if (hasSubSegments(seg.typeId) && !r.err && r.bytesLeft() >= 2) {
                d["sub_segment_num"] = r.u(8);
                d["sub_segments_expected"] = r.u(8);
            }
        }
        if (!r.err) res.segmentations.push_back(std::move(seg));
        break;
    }
    case 0x03: { // time_descriptor
        uint64_t tai = r.u(48);
        uint64_t ns = r.u(32);
        uint64_t off = r.u(16);
        d["TAI_seconds"] = tai;
        d["TAI_ns"] = ns;
        d["UTC_offset"] = off;
        break;
    }
    case 0x04: { // audio_descriptor
        uint64_t cnt = r.u(4);
        r.u(4);
        d["audio_count"] = cnt;
        json arr = json::array();
        for (uint64_t i = 0; i < cnt && !r.err; ++i) {
            json a;
            a["component_tag"] = r.u(8);
            uint8_t iso[3];
            for (auto& c : iso) c = uint8_t(r.u(8));
            a["ISO_code"] = tsutil::printableAscii(iso, 3);
            a["Bit_Stream_Mode"] = r.u(3);
            a["Num_Channels"] = r.u(4);
            a["Full_Srvc_Audio"] = r.u(1);
            arr.push_back(std::move(a));
        }
        d["audios"] = std::move(arr);
        break;
    }
    default:
        break;
    }
}

} // namespace

Scte35Result parseScte35(const uint8_t* data, size_t len) {
    Scte35Result res;
    json& t = res.tree;
    t = json::object();
    auto fail = [&](const std::string& e) -> Scte35Result& {
        res.ok = false;
        res.error = e;
        if (res.summary.empty()) res.summary = "SCTE-35 parse error: " + e;
        t["error"] = e;
        return res;
    };

    if (!data || len < 3) return fail("section too short");
    BitReader hdr(data, len);
    uint8_t tableId = uint8_t(hdr.u(8));
    t["table_id"] = tableId;
    t["section_syntax_indicator"] = hdr.u(1);
    t["private_indicator"] = hdr.u(1);
    t["sap_type"] = hdr.u(2);
    size_t sectionLength = size_t(hdr.u(12));
    t["section_length"] = sectionLength;
    if (tableId != 0xFC) return fail("table_id is not 0xFC");
    size_t total = 3 + sectionLength;
    if (sectionLength < 17) return fail("section_length too small");
    if (total > len) return fail("section truncated (section_length exceeds data)");
    if (sectionLength > 4093) return fail("section_length exceeds 4093");

    // CRC over the complete section (CRC_32 is the last 4 bytes).
    uint32_t crcStored = tsutil::rd32(data + total - 4);
    uint32_t crcCalc = tsutil::crc32Mpeg(data, total - 4);
    res.crcValid = crcStored == crcCalc;
    t["CRC_32"] = crcStored;
    t["crc_valid"] = res.crcValid;

    // Everything between the header and CRC_32.
    BitReader r(data, total - 4);
    r.seekByte(3);
    t["protocol_version"] = r.u(8);
    bool encrypted = r.flag();
    uint64_t encAlg = r.u(6);
    t["encrypted_packet"] = encrypted ? 1 : 0;
    t["encryption_algorithm"] = encAlg;
    res.ptsAdjustment = r.u(33);
    t["pts_adjustment"] = res.ptsAdjustment;
    t["cw_index"] = r.u(8);
    t["tier"] = r.u(12);
    size_t cmdLen = size_t(r.u(12));
    t["splice_command_length"] = cmdLen;
    if (r.err) return fail("truncated header");

    if (encrypted) {
        // Fields from splice_command_type through E_CRC_32 are encrypted; do not decrypt.
        static const char* algs[] = {"No encryption", "DES - ECB mode", "DES - CBC mode",
                                     "Triple DES EDE3 - ECB mode"};
        t["encryption_algorithm_name"] = encAlg < 4 ? algs[encAlg] : "User private";
        t["encrypted_payload_hex"] = tsutil::hexBytes(r.ptr(), r.bytesLeft());
        res.commandName = "encrypted";
        res.ok = true;
        res.summary = "encrypted splice_info_section (algorithm " + std::to_string(encAlg) +
                      ", cw_index " + std::to_string(t["cw_index"].get<int>()) + ")";
        if (!res.crcValid) res.summary += " [CRC ERROR]";
        return res;
    }

    res.commandType = uint8_t(r.u(8));
    res.commandName = commandName(res.commandType);
    t["splice_command_type"] = res.commandType;
    t["splice_command_name"] = res.commandName;
    size_t cmdStart = r.bytePos();
    if (cmdLen != 0xFFF && cmdStart + cmdLen > r.size()) return fail("splice_command_length exceeds section");
    // Parse the command within its declared length (or the rest of the section in legacy 0xFFF mode).
    size_t cmdAvail = (cmdLen == 0xFFF) ? r.size() - cmdStart : cmdLen;
    BitReader c(data + cmdStart, cmdAvail);
    json cmd = json::object();
    std::optional<uint64_t> pts;
    double brk = 0;
    bool haveBrk = false;
    bool autoReturn = false;
    std::string utcText;

    switch (res.commandType) {
    case 0x00: // splice_null
    case 0x07: // bandwidth_reservation
        break;
    case 0x04: { // splice_schedule
        uint64_t count = c.u(8);
        cmd["splice_count"] = count;
        json evs = json::array();
        for (uint64_t i = 0; i < count && !c.err; ++i) {
            json e;
            uint32_t id = uint32_t(c.u(32));
            e["splice_event_id"] = id;
            bool cancel = c.flag();
            e["splice_event_cancel_indicator"] = cancel ? 1 : 0;
            e["event_id_compliance_flag"] = c.u(1);
            c.u(6);
            if (i == 0) {
                res.eventId = id;
                res.cancel = cancel;
            }
            if (!cancel) {
                bool oon = c.flag();
                bool prog = c.flag();
                bool durf = c.flag();
                c.u(5);
                e["out_of_network_indicator"] = oon ? 1 : 0;
                e["program_splice_flag"] = prog ? 1 : 0;
                e["duration_flag"] = durf ? 1 : 0;
                if (i == 0) res.outOfNetwork = oon;
                if (prog) {
                    uint64_t utc = c.u(32);
                    e["utc_splice_time"] = utc;
                    if (i == 0) utcText = std::to_string(utc);
                } else {
                    uint64_t cc = c.u(8);
                    e["component_count"] = cc;
                    json comps = json::array();
                    for (uint64_t k = 0; k < cc && !c.err; ++k) {
                        json cj;
                        cj["component_tag"] = c.u(8);
                        cj["utc_splice_time"] = c.u(32);
                        comps.push_back(std::move(cj));
                    }
                    e["components"] = std::move(comps);
                }
                if (durf) {
                    double d = 0;
                    e["break_duration"] = breakDuration(c, &d);
                    if (i == 0) {
                        brk = d;
                        haveBrk = true;
                        autoReturn = e["break_duration"]["auto_return"].get<int>() != 0;
                    }
                }
                e["unique_program_id"] = c.u(16);
                e["avail_num"] = c.u(8);
                e["avails_expected"] = c.u(8);
            }
            evs.push_back(std::move(e));
        }
        cmd["events"] = std::move(evs);
        break;
    }
    case 0x05: { // splice_insert
        uint32_t id = uint32_t(c.u(32));
        res.eventId = id;
        cmd["splice_event_id"] = id;
        res.cancel = c.flag();
        cmd["splice_event_cancel_indicator"] = res.cancel ? 1 : 0;
        c.u(7);
        if (!res.cancel) {
            res.outOfNetwork = c.flag();
            bool prog = c.flag();
            bool durf = c.flag();
            res.immediate = c.flag();
            cmd["out_of_network_indicator"] = res.outOfNetwork ? 1 : 0;
            cmd["program_splice_flag"] = prog ? 1 : 0;
            cmd["duration_flag"] = durf ? 1 : 0;
            cmd["splice_immediate_flag"] = res.immediate ? 1 : 0;
            cmd["event_id_compliance_flag"] = c.u(1);
            c.u(3);
            if (prog && !res.immediate) cmd["splice_time"] = spliceTime(c, &pts);
            if (!prog) {
                uint64_t cc = c.u(8);
                cmd["component_count"] = cc;
                json comps = json::array();
                for (uint64_t k = 0; k < cc && !c.err; ++k) {
                    json cj;
                    cj["component_tag"] = c.u(8);
                    if (!res.immediate) {
                        std::optional<uint64_t> cpts;
                        cj["splice_time"] = spliceTime(c, &cpts);
                        if (!pts && cpts) pts = cpts;
                    }
                    comps.push_back(std::move(cj));
                }
                cmd["components"] = std::move(comps);
            }
            if (durf) {
                cmd["break_duration"] = breakDuration(c, &brk);
                haveBrk = true;
                autoReturn = cmd["break_duration"]["auto_return"].get<int>() != 0;
            }
            cmd["unique_program_id"] = c.u(16);
            cmd["avail_num"] = c.u(8);
            cmd["avails_expected"] = c.u(8);
        }
        break;
    }
    case 0x06: // time_signal
        cmd["splice_time"] = spliceTime(c, &pts);
        break;
    case 0xFF: { // private_command
        uint64_t ident = c.u(32);
        cmd["identifier"] = ident;
        if (!c.err) {
            cmd["identifier_text"] = tsutil::printableAscii(data + cmdStart, 4);
            size_t rest = (cmdLen == 0xFFF) ? 0 : (cmdAvail > 4 ? cmdAvail - 4 : 0);
            cmd["private_byte"] = tsutil::hexBytes(c.ptr(), rest);
            c.skipBytes(rest);
        }
        break;
    }
    default:
        // reserved command: skip using its declared length.
        if (cmdLen == 0xFFF) return fail("reserved splice_command_type with legacy length 0xFFF");
        cmd["bytes"] = tsutil::hexBytes(data + cmdStart, cmdLen);
        c.skipBytes(cmdLen);
        break;
    }
    if (c.err) return fail(std::string("truncated ") + res.commandName);
    size_t parsedLen = c.bytePos();
    if (cmdLen != 0xFFF && parsedLen != cmdLen) {
        t["splice_command_length_mismatch"] = parsedLen;
    }
    if (cmdLen == 0xFFF) t["splice_command_length_parsed"] = parsedLen;
    t[res.commandName] = std::move(cmd);
    if (pts) {
        res.spliceTime90k = (*pts + res.ptsAdjustment) & kPtsMask;
        t["splice_time_adjusted"] = *res.spliceTime90k;
        t["splice_time_adjusted_s"] = double(*res.spliceTime90k) / 90000.0;
    }
    if (haveBrk) res.breakDurationSec = brk;

    // descriptor loop
    r.seekByte(cmdStart + (cmdLen == 0xFFF ? parsedLen : cmdLen));
    size_t dllen = size_t(r.u(16));
    t["descriptor_loop_length"] = dllen;
    if (r.err) return fail("truncated before descriptor_loop_length");
    if (r.bytePos() + dllen > r.size()) return fail("descriptor_loop_length exceeds section");
    json descs = json::array();
    size_t dpos = r.bytePos();
    size_t dend = dpos + dllen;
    while (dpos + 2 <= dend) {
        uint8_t tag = data[dpos];
        size_t dlen = data[dpos + 1];
        json d;
        d["splice_descriptor_tag"] = tag;
        d["descriptor_name"] = descriptorName(tag);
        d["descriptor_length"] = dlen;
        if (dpos + 2 + dlen > dend) {
            d["error"] = "descriptor_length exceeds descriptor loop";
            descs.push_back(std::move(d));
            t["descriptors"] = std::move(descs);
            return fail("descriptor_length exceeds descriptor loop");
        }
        const uint8_t* body = data + dpos + 2;
        if (dlen >= 4) {
            uint32_t ident = tsutil::rd32(body);
            d["identifier"] = ident;
            d["identifier_text"] = tsutil::printableAscii(body, 4);
            BitReader dr(body + 4, dlen - 4);
            if (ident == kCUEI && tag <= 0x04) {
                parseDescriptorBody(tag, dr, d, res);
                if (dr.err) d["error"] = "descriptor truncated";
            } else {
                d["private_byte"] = tsutil::hexBytes(body + 4, dlen - 4);
            }
        } else {
            d["error"] = "descriptor shorter than identifier";
        }
        descs.push_back(std::move(d));
        dpos += 2 + dlen;
    }
    t["descriptors"] = std::move(descs);
    // Remaining bytes before CRC are alignment_stuffing (only legal when encrypted, but tolerated).
    if (dend < r.size()) t["alignment_stuffing_bytes"] = r.size() - dend;

    res.ok = true;

    // ---- summary ----
    std::string s = res.commandName;
    auto evHex = [](uint32_t v) { return tsutil::hex(v, 8); };
    if (res.commandType == 0x05 || res.commandType == 0x04) {
        if (res.cancel) {
            s += " CANCEL";
            if (res.eventId) s += " event=" + evHex(*res.eventId);
        } else {
            s += res.outOfNetwork ? " OUT" : " IN";
            if (res.eventId) s += " event=" + evHex(*res.eventId);
            if (res.breakDurationSec) s += " dur=" + fmt2(*res.breakDurationSec) + "s";
            if (autoReturn) s += " auto_return";
            if (res.immediate) s += " immediate";
            if (!utcText.empty()) s += " utc=" + utcText;
        }
    }
    if (res.spliceTime90k) s += " pts=" + fmt3(double(*res.spliceTime90k) / 90000.0);
    else if (res.commandType == 0x06) s += " immediate";
    for (const auto& seg : res.segmentations) {
        if (seg.cancel) {
            s += " seg_cancel=" + evHex(seg.eventId);
            continue;
        }
        s += " seg=" + seg.typeName;
        if (seg.upidType != 0) s += " upid=" + std::string(scte35UpidTypeName(seg.upidType)) + ":" + seg.upid;
        if (seg.durationSec) s += " segdur=" + fmt2(*seg.durationSec) + "s";
        if (seg.segmentsExpected) s += " seg#" + std::to_string(seg.segmentNum) + "/" + std::to_string(seg.segmentsExpected);
    }
    if (!res.crcValid) s += " [CRC ERROR]";
    res.summary = s;
    return res;
}

} // namespace lp
