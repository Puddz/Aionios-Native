// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nxrecomp/cxx.h>
#include <array>

// For a positive normal float the Arm reciprocal square root estimate
// depends only on exponent parity and the top seven fraction bits.
// For even exponents the helper drops the eighth bit before estimating.
// Generate the fractions with the same helper used by the scalar path.
static const auto xc3_fractions = [] {
    std::array<uint32_t, 256> table{};
    for (unsigned i = 0; i < table.size(); ++i) {
        const unsigned sample = (126u << 23) | (i << 16);
        table[i] = fp_rsqrte_bits(sample, 0) & 0x7fffffu;
    }
    return table;
}();

static NX_INLINE uint32_t xc3_rsqrte_bits(uint32_t bits) {
    const unsigned exponent = bits >> 23;
    if (exponent - 1u >= 254u) return static_cast<uint32_t>(fp_rsqrte_bits(bits, 0));
    return (((380u - exponent) / 2) << 23) | xc3_fractions[(bits >> 16) & 255u];
}

static NX_INLINE void xc3_unary(V128* dst, const V128* src, int op, int dbl, int lanes) {
    if (op != F1_RSQRTE || dbl) {
        v_f1v(dst, src, op, dbl, lanes);
        return;
    }
    V128 result{};
    for (int i = 0; i < lanes; ++i) result.w[i] = xc3_rsqrte_bits(src->w[i]);
    *dst = result;
}

#define v_f1v xc3_unary

// The two visibility tests rebuild six planes on the guest stack for
// every node. The fourth lane of each normal is read before it is written.
// Match those six words as well as the five input triples, bit for bit.
static NX_INLINE void xc3_planes(Ctx* c, void (*build)(Ctx *__restrict)) {
    struct Entry {
        uint32_t key[21];
        uint32_t planes[6][5];
        V128 low[8], high[10];
        uint64_t x8, fn;
        bool valid;
    };
    // The full key resolves collisions. Stack lanes vary with recursion depth.
    static thread_local Entry cache[16]{};
    const auto src = c->x[0], dst = c->x[1];
    if (dst != c->x[31] || (src <= dst ? dst - src < 76 : src - dst < 180)) {
        build(c);
        return;
    }
    uint32_t key[21];
    for (unsigned i = 0; i < 5; ++i)
        std::memcpy(key + 3 * i, reinterpret_cast<const void*>(src + 16 * i), 12);
    uint32_t hash = 0;
    for (unsigned i = 0; i < 6; ++i) {
        std::memcpy(key + 15 + i, reinterpret_cast<const void*>(dst + 32 * i + 12), 4);
        hash = hash * 31 + key[15 + i];
    }
    auto& e = cache[(hash * 2654435761u) >> 28];
    if (e.valid && std::memcmp(e.key, key, sizeof key) == 0) {
        for (unsigned i = 0; i < 6; ++i)
            std::memcpy(reinterpret_cast<void*>(dst + 32 * i), e.planes[i], 20);
        std::memcpy(c->v, e.low, sizeof e.low);
        std::memcpy(c->v + 16, e.high, sizeof e.high);
        c->x[8] = e.x8;
        c->fn = e.fn;
        return;
    }
    build(c);
    std::memcpy(e.key, key, sizeof key);
    for (unsigned i = 0; i < 6; ++i)
        std::memcpy(e.planes[i], reinterpret_cast<const void*>(dst + 32 * i), 20);
    std::memcpy(e.low, c->v, sizeof e.low);
    std::memcpy(e.high, c->v + 16, sizeof e.high);
    e.x8 = c->x[8];
    e.fn = c->fn;
    e.valid = true;
}
