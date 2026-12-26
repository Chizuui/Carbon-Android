// DXT1 blocks rewritten as ASTC 4x4 ones, for the phones that have ASTC and no BC (Mali, PowerVR): 8 bits a texel in
// place of the 32 a decoded texture takes, so a quarter of the texture reads and memory. Nothing is searched for: the
// two endpoints fit whole, and ASTC's steps between them are 21/64 and 43/64 for DXT1's thirds, a level off at most
// two. The transparent black of the 3 colour mode has no such block: HasCutout, and the texture is decoded instead
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace astc {

inline bool HasCutout(const uint8_t* p, size_t bytes) {
    for (size_t i = 0; i + 8 <= bytes; i += 8) {
        uint16_t c[2];
        uint32_t bits;
        std::memcpy(c, p + i, 4);
        std::memcpy(&bits, p + i + 4, 4);
        if (c[0] <= c[1] && (bits & bits >> 1 & 0x55555555)) return true;
    }
    return false;
}

// five trits to the byte ASTC packs them in, from its decoding (C.2.12 of the Khronos data format specification)
inline const std::array<uint8_t, 243>& TritBytes() {
    static const std::array<uint8_t, 243> table = [] {
        std::array<uint8_t, 243> out{};
        for (int v = 255; v >= 0; v--) {
            auto bit = [&](int n) { return v >> n & 1; };
            int c, t0, t1, t2, t3, t4;
            if ((v >> 2 & 7) == 7) {
                c = (v >> 5 & 7) << 2 | (v & 3);
                t3 = t4 = 2;
            } else {
                c = v & 31;
                if ((v >> 5 & 3) == 3) t4 = 2, t3 = bit(7);
                else t4 = bit(7), t3 = v >> 5 & 3;
            }
            if ((c & 3) == 3) t2 = 2, t1 = c >> 4 & 1, t0 = (c >> 3 & 1) << 1 | ((c >> 2 & 1) & ~(c >> 3 & 1));
            else if ((c >> 2 & 3) == 3) t2 = t1 = 2, t0 = c & 3;
            else t2 = c >> 4 & 1, t1 = c >> 2 & 3, t0 = (c >> 1 & 1) << 1 | ((c & 1) & ~(c >> 1 & 1));
            out[size_t(t0 + 3 * (t1 + 3 * (t2 + 3 * (t3 + 3 * t4))))] = uint8_t(v);
        }
        return out;
    }();
    return table;
}

inline uint32_t Reverse(uint32_t v) {
    v = (v >> 1 & 0x55555555) | (v & 0x55555555) << 1;
    v = (v >> 2 & 0x33333333) | (v & 0x33333333) << 2;
    v = (v >> 4 & 0x0F0F0F0F) | (v & 0x0F0F0F0F) << 4;
    return __builtin_bswap32(v);
}

// 8 bytes of DXT1 to 16 of ASTC; a cutout's texels come out as the second colour
inline void FromDxt1(const uint8_t* in, uint8_t* out) {
    uint16_t c[2];
    uint32_t bits;
    std::memcpy(c, in, 4);
    std::memcpy(&bits, in + 4, 4);
    uint32_t e[2][3], sum[2];
    for (int i = 0; i < 2; i++) {
        e[i][0] = (c[i] >> 11) * 255u / 31;
        e[i][1] = (c[i] >> 5 & 63) * 255u / 63;
        e[i][2] = (c[i] & 31) * 255u / 31;
        sum[i] = e[i][0] + e[i][1] + e[i][2];
    }
    // the endpoint with the larger sum goes second: the other way round means something else (blue contraction)
    bool swap = sum[1] < sum[0];
    const uint32_t *a = e[swap], *b = e[!swap];
    constexpr uint32_t kLow = 0x55555555;
    constexpr uint64_t kMode4 = 0x42, kMode3 = 0x51, kRgbDirect = 8;  // 4x4 weights of 4 levels, of 3
    uint32_t weights;  // the weights' bits, which ASTC keeps from the block's last bit down
    if (c[0] > c[1]) {
        // indices 0 1 2 3 are the weights 0 3 1 2
        weights = (bits & kLow) << 1 | ((bits ^ bits >> 1) & kLow);
        if (swap) weights = ~weights;
    } else {
        weights = 0;
        const auto& bytes = TritBytes();
        for (int group = 0; group < 4; group++) {
            uint32_t packed = 0;
            for (int i = 4; i >= 0; i--) {
                int texel = group * 5 + i;
                uint32_t w = 0;
                if (texel < 16) {
                    uint32_t index = bits >> (texel * 2) & 3;
                    w = index == 0 ? 0 : index == 2 ? 1 : 2;
                    if (swap) w = 2 - w;
                }
                packed = packed * 3 + w;
            }
            weights |= uint32_t(bytes[packed]) << (group * 8);
        }
    }
    uint64_t ends = uint64_t(a[0]) | uint64_t(b[0]) << 8 | uint64_t(a[1]) << 16 | uint64_t(b[1]) << 24 |
                    uint64_t(a[2]) << 32 | uint64_t(b[2]) << 40;
    constexpr int kEndsAt = 17;
    uint64_t lo = (c[0] > c[1] ? kMode4 : kMode3) | kRgbDirect << 13 | ends << kEndsAt;
    uint64_t hi = ends >> (64 - kEndsAt) | uint64_t(Reverse(weights)) << 32;
    std::memcpy(out, &lo, 8);
    std::memcpy(out + 8, &hi, 8);
}

}  // namespace astc
