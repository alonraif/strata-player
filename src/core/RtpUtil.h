#pragma once
// RTP header parsing helper (RFC 3550). Private to lpcore, exposed for unit tests.
#include <cstddef>
#include <cstdint>

namespace lp::detail {

struct RtpPayload {
    bool ok = false;
    size_t offset = 0;        // payload start within the datagram
    size_t length = 0;        // payload length (padding removed)
    int payloadType = -1;     // 33 = MP2T
    uint16_t sequence = 0;
    uint32_t timestamp = 0;
    uint32_t ssrc = 0;
};

// Parses a full RTP packet: 12-byte fixed header + 4*CC CSRC + optional extension
// (4 + 4*length bytes) + payload + optional padding (last byte = pad count).
RtpPayload parseRtp(const uint8_t* data, size_t len);

} // namespace lp::detail
