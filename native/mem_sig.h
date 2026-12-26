// a texture's memory boiled down to 64 bits by the CPU's CRC32C instructions, 32 bytes a step in four lanes: the
// multiplies of gpu::Hash each wait for the one before. For signatures kept in memory only: the shader cache's keys are
// gpu::Hash's. Not every arm64 core has them, so HasCrc first
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "gpu/shaders.h"

#if defined(__aarch64__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#define SIG_TARGET __attribute__((target("crc")))
#define SIG_CRC64(c, v) __builtin_arm_crc32cd(c, v)
#else  // the PC's checks: the same polynomial
#define SIG_TARGET __attribute__((target("sse4.2")))
#define SIG_CRC64(c, v) uint32_t(__builtin_ia32_crc32di(c, v))
#endif

namespace sig {

inline bool HasCrc() {
#if defined(__aarch64__)
    static const bool has = getauxval(AT_HWCAP) & HWCAP_CRC32;
    return has;
#else
    return true;  // any PC since 2008
#endif
}

struct Lanes {
    uint32_t c[4] = {0x9E3779B9u, 0x7F4A7C15u, 0xE7037ED1u, 0xA0B428DBu};
};

SIG_TARGET inline void Add(Lanes& l, const uint8_t* p, size_t n) {
    uint32_t a = l.c[0], b = l.c[1], c = l.c[2], d = l.c[3];
    uint64_t v[4];
    for (; n >= 32; p += 32, n -= 32) {
        std::memcpy(v, p, 32);
        a = SIG_CRC64(a, v[0]);
        b = SIG_CRC64(b, v[1]);
        c = SIG_CRC64(c, v[2]);
        d = SIG_CRC64(d, v[3]);
    }
    if (n) {
        std::memset(v, 0, 32);
        std::memcpy(v, p, n);
        a = SIG_CRC64(a, v[0]);
        b = SIG_CRC64(b, v[1]);
        c = SIG_CRC64(c, v[2]);
        d = SIG_CRC64(d, v[3]);
    }
    l.c[0] = a, l.c[1] = b, l.c[2] = c, l.c[3] = d;
}

inline uint64_t Finish(const Lanes& l, uint32_t total) { return gpu::Hash(l.c, sizeof(l.c), total); }

}  // namespace sig
