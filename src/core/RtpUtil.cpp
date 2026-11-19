#include "RtpUtil.h"

namespace lp::detail {

RtpPayload parseRtp(const uint8_t* p, size_t len) {
    RtpPayload r;
    if (!p || len < 12) return r;
    const int version = p[0] >> 6;
    if (version != 2) return r;
    const bool padding = (p[0] & 0x20) != 0;
    const bool extension = (p[0] & 0x10) != 0;
    const int cc = p[0] & 0x0F;
    r.payloadType = p[1] & 0x7F;
    r.sequence = static_cast<uint16_t>((p[2] << 8) | p[3]);
    r.timestamp = (uint32_t(p[4]) << 24) | (uint32_t(p[5]) << 16) | (uint32_t(p[6]) << 8) | p[7];
    r.ssrc = (uint32_t(p[8]) << 24) | (uint32_t(p[9]) << 16) | (uint32_t(p[10]) << 8) | p[11];
    size_t off = 12 + 4 * static_cast<size_t>(cc);
    if (off > len) return r;
    if (extension) {
        if (off + 4 > len) return r;
        const size_t extWords = (size_t(p[off + 2]) << 8) | p[off + 3];
        off += 4 + extWords * 4;
        if (off > len) return r;
    }
    size_t end = len;
    if (padding) {
        const size_t pad = p[len - 1];
        if (pad == 0 || off + pad > len) return r;
        end -= pad;
    }
    r.offset = off;
    r.length = end - off;
    r.ok = true;
    return r;
}

} // namespace lp::detail
