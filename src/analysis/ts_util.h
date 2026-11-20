#pragma once
// Private helpers shared by Scte35.cpp and TsAnalyzer.cpp (not part of the public API).
// Pure standard C++20: explicit byte parsing, no endian or bitfield assumptions.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace lp::tsutil {

// MPEG-2 CRC-32 (poly 0x04C11DB7, init 0xFFFFFFFF, MSB first, no reflection, no final xor).
struct Crc32Table {
    std::array<uint32_t, 256> t{};
    constexpr Crc32Table() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
            t[i] = c;
        }
    }
};
inline constexpr Crc32Table kCrc32Table{};

inline uint32_t crc32Mpeg(const uint8_t* p, size_t n, uint32_t crc = 0xFFFFFFFFu) {
    for (size_t i = 0; i < n; ++i) crc = (crc << 8) ^ kCrc32Table.t[((crc >> 24) ^ p[i]) & 0xFFu];
    return crc;
}

inline uint32_t rd32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline uint16_t rd16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }

// Bounds-checked MSB-first bit reader. Reading past the end sets `err` and yields zeros.
class BitReader {
public:
    BitReader(const uint8_t* d, size_t nbytes) : d_(d), n_(nbytes) {}
    uint64_t u(int nbits) {
        if (nbits <= 0) return 0;
        if (bit_ + size_t(nbits) > n_ * 8) {
            err = true;
            bit_ = n_ * 8;
            return 0;
        }
        uint64_t v = 0;
        for (int i = 0; i < nbits; ++i) {
            v = (v << 1) | ((d_[bit_ >> 3] >> (7 - (bit_ & 7))) & 1u);
            ++bit_;
        }
        return v;
    }
    bool flag() { return u(1) != 0; }
    size_t bytePos() const { return bit_ >> 3; }
    size_t bitPos() const { return bit_; }
    size_t bytesLeft() const { return bit_ >= n_ * 8 ? 0 : n_ - ((bit_ + 7) >> 3); }
    const uint8_t* ptr() const { return d_ + (bit_ >> 3); }
    // Skip whole bytes (bit position must be byte aligned for meaningful use).
    bool skipBytes(size_t nb) {
        if (bytePos() + nb > n_) {
            err = true;
            bit_ = n_ * 8;
            return false;
        }
        bit_ += nb * 8;
        return true;
    }
    void seekByte(size_t pos) {
        if (pos > n_) {
            err = true;
            pos = n_;
        }
        bit_ = pos * 8;
    }
    size_t size() const { return n_; }
    const uint8_t* data() const { return d_; }
    bool err = false;

private:
    const uint8_t* d_;
    size_t n_;
    size_t bit_ = 0;
};

inline std::string hexBytes(const uint8_t* p, size_t n, bool upper = true) {
    static const char* lo = "0123456789abcdef";
    static const char* up = "0123456789ABCDEF";
    const char* h = upper ? up : lo;
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s.push_back(h[p[i] >> 4]);
        s.push_back(h[p[i] & 15]);
    }
    return s;
}

inline std::string hex(uint64_t v, int digits) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%0*llX", digits, static_cast<unsigned long long>(v));
    return buf;
}

// Bytes -> printable ASCII string that is always valid UTF-8 (non-printables -> '.').
inline std::string printableAscii(const uint8_t* p, size_t n) {
    std::string s;
    s.reserve(n);
    for (size_t i = 0; i < n; ++i) s.push_back((p[i] >= 0x20 && p[i] < 0x7F) ? char(p[i]) : '.');
    return s;
}

// Returns true when [p, p+n) is well-formed UTF-8.
inline bool isValidUtf8(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        size_t len;
        if (c < 0x80) len = 1;
        else if ((c & 0xE0) == 0xC0 && c >= 0xC2) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0 && c <= 0xF4) len = 4;
        else return false;
        if (i + len > n) return false;
        for (size_t k = 1; k < len; ++k)
            if ((p[i + k] & 0xC0) != 0x80) return false;
        // reject overlongs, UTF-16 surrogates and code points above U+10FFFF (RFC 3629)
        if (len >= 3) {
            const uint8_t c1 = p[i + 1];
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 > 0x9F) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 > 0x8F) return false;
        }
        i += len;
    }
    return true;
}

// Latin-1 bytes -> UTF-8 (control characters dropped).
inline std::string latin1ToUtf8(const uint8_t* p, size_t n) {
    std::string s;
    s.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = p[i];
        if (c < 0x20 || (c >= 0x7F && c < 0xA0)) continue;
        if (c < 0x80) s.push_back(char(c));
        else {
            s.push_back(char(0xC0 | (c >> 6)));
            s.push_back(char(0x80 | (c & 0x3F)));
        }
    }
    return s;
}

// DVB (EN 300 468 Annex A) text -> UTF-8. Handles the UTF-8 selector (0x15); other
// character tables are approximated as Latin-1 so the result is always valid UTF-8.
inline std::string dvbText(const uint8_t* p, size_t n) {
    if (n == 0) return {};
    uint8_t first = p[0];
    if (first >= 0x20) return latin1ToUtf8(p, n);
    size_t skip = 1;
    if (first == 0x10) skip = 3;
    else if (first == 0x1F) skip = 2;
    if (skip >= n) return {};
    p += skip;
    n -= skip;
    if (first == 0x15 && isValidUtf8(p, n)) {
        std::string s;
        for (size_t i = 0; i < n; ++i)
            if (p[i] >= 0x20 || p[i] >= 0x80) s.push_back(char(p[i]));
        return s;
    }
    return latin1ToUtf8(p, n);
}

} // namespace lp::tsutil
