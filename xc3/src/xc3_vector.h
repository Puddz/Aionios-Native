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
