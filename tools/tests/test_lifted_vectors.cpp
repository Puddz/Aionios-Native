// SPDX-License-Identifier: GPL-3.0-or-later
// The packed forms of the lifted code's vector helpers (neon.h) and the one-store scalar results (ctx.h, fpexact.h) against the
// element-by-element code: every operation, lane count and aliasing of the registers, over special values and random bits.
// Compile as C++20 with third_party/fefw-recomp/recomp/include on the include path and the flags the setup uses (ZIG_FLAGS), once for
// each processor variant (ZIG_CPU); also with -DNX_INLINE_INDIRECT left out.
#include "nxrecomp/ctx.h"
#include "nxrecomp/fpexact.h"
#include "nxrecomp/neon.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

static uint64_t g_state = 0x9e3779b97f4a7c15ull;
static uint64_t next() { g_state ^= g_state << 13; g_state ^= g_state >> 7; g_state ^= g_state << 17; return g_state; }

static const uint32_t kSpecial32[] = {
    0x00000000, 0x80000000, 0x00000001, 0x80000001, 0x007fffff, 0x807fffff, 0x00800000, 0x80800000, 0x00ffffff, 0x01000000, 0x81000000,
    0x3f800000, 0xbf800000, 0x3fffffff, 0x40000000, 0xc0000000, 0x40400000, 0x4b000000, 0xcf000000, 0x4f000000, 0x4f800000, 0x7f7fffff,
    0xff7fffff, 0x7f800000, 0xff800000, 0x7fc00000, 0xffc00000, 0x7fc12345, 0xffc54321, 0x7f800001, 0xff800001, 0x7fa00000, 0x7fffffff,
};
static const uint64_t kSpecial64[] = {
    0, 0x8000000000000000, 1, 0x8000000000000001, 0x000fffffffffffff, 0x0010000000000000, 0x0020000000000000, 0x3ff0000000000000,
    0xbff0000000000000, 0x4000000000000000, 0x4330000000000000, 0xc3e0000000000000, 0x7fefffffffffffff, 0x7ff0000000000000,
    0xfff0000000000000, 0x7ff8000000000000, 0xfff8000000000000, 0x7ff8000012345678, 0x7ff0000000000001, 0xfff0000000000001, 0x7fffffffffffffff,
};
static uint32_t bits32() { return next() % 3 ? kSpecial32[next() % (sizeof kSpecial32 / 4)] : (uint32_t)next(); }
static uint64_t bits64() { return next() % 3 ? kSpecial64[next() % (sizeof kSpecial64 / 8)] : next(); }

static V128 any(int dbl) {
    V128 v;
    if (dbl) { v.d[0] = bits64(); v.d[1] = bits64(); }
    else for (auto& w : v.w) w = bits32();
    if (next() % 4 == 0)                                    // ordinary numbers: the packed path without a detour
        for (int i = 0; i < 4 >> dbl; ++i)
            if (dbl) v.df[i] = (double)(int)next() / 1024; else v.f[i] = (float)(int)next() / 4096;
    return v;
}
static unsigned long long g_calls;
static void same(const char* what, int op, int dbl, int n, const V128& want, const V128& got) {
    ++g_calls;
    if (!std::memcmp(&want, &got, sizeof want)) return;
    std::fprintf(stderr, "%s op %d dbl %d n %d: %016llx %016llx, not %016llx %016llx\n", what, op, dbl, n, (unsigned long long)got.d[0],
                 (unsigned long long)got.d[1], (unsigned long long)want.d[0], (unsigned long long)want.d[1]);
    std::exit(1);
}

// Op and lanes are constants in lifted code, and the helpers are always inlined: one instance for each.
template <int Op, int Dbl, int N> static void three(int rounds) {
    for (int k = 0; k < rounds; ++k) {
        const V128 a = any(Dbl), b = any(Dbl), old = any(Dbl);
        V128 want = old, got = old;
        v_f3v_ref(&want, &a, &b, Op, Dbl, N); v_f3v(&got, &a, &b, Op, Dbl, N); same("v_f3v", Op, Dbl, N, want, got);
        want = got = a; { V128 n = a; v_f3v_ref(&want, &n, &b, Op, Dbl, N); } v_f3v(&got, &got, &b, Op, Dbl, N); same("v_f3v d=n", Op, Dbl, N, want, got);
        want = got = b; { V128 m = b; v_f3v_ref(&want, &a, &m, Op, Dbl, N); } v_f3v(&got, &a, &got, Op, Dbl, N); same("v_f3v d=m", Op, Dbl, N, want, got);
        want = got = a; { V128 n = a; v_f3v_ref(&want, &n, &n, Op, Dbl, N); } v_f3v(&got, &got, &got, Op, Dbl, N); same("v_f3v d=n=m", Op, Dbl, N, want, got);
        const int idx = (int)(next() % (Dbl ? 2 : 4));
        want = got = old; v_f3e_ref(&want, &a, &b, idx, Op, Dbl, N); v_f3e(&got, &a, &b, idx, Op, Dbl, N); same("v_f3e", Op, Dbl, N, want, got);
        want = got = b; { V128 m = b; v_f3e_ref(&want, &a, &m, idx, Op, Dbl, N); } v_f3e(&got, &a, &got, idx, Op, Dbl, N); same("v_f3e d=m", Op, Dbl, N, want, got);
    }
}
template <int Op, int Dbl, int N> static void one(int rounds) {
    for (int k = 0; k < rounds; ++k) {
        const V128 a = any(Dbl);
        V128 want = any(Dbl), got = want;
        v_f1v_ref(&want, &a, Op, Dbl, N); v_f1v(&got, &a, Op, Dbl, N); same("v_f1v", Op, Dbl, N, want, got);
        got = a; v_f1v(&got, &got, Op, Dbl, N); same("v_f1v d=n", Op, Dbl, N, want, got);
    }
}
template <int Op> static void three_all(int r) {
    if (Op != F_ADDP) three<Op, 0, 1>(r);
    three<Op, 0, 2>(r); three<Op, 0, 4>(r); three<Op, 1, 1>(r / 8); three<Op, 1, 2>(r / 8);
    if constexpr (Op < F_ADDP) three_all<Op + 1>(r);
}
template <int Op> static void one_all(int r) {
    one<Op, 0, 1>(r); one<Op, 0, 2>(r); one<Op, 0, 4>(r); one<Op, 1, 1>(r / 8); one<Op, 1, 2>(r / 8);
    if constexpr (Op < F1_CMLE0) one_all<Op + 1>(r);
}

// The Arm rule for a NaN result, written out once more: the first signalling operand made quiet, else the first quiet one, else the default.
static uint32_t arm_nan32(const uint32_t* o, int n) {
    for (int i = 0; i < n; ++i) if ((o[i] & 0x7fffffff) > 0x7f800000 && !(o[i] & 0x400000)) return o[i] | 0x400000;
    for (int i = 0; i < n; ++i) if ((o[i] & 0x7fffffff) > 0x7f800000) return o[i];
    return 0x7fc00000;
}
static uint64_t arm_nan64(const uint64_t* o, int n) {
    for (int i = 0; i < n; ++i) if ((o[i] & ~(1ull << 63)) > 0x7ff0000000000000 && !(o[i] & 0x8000000000000)) return o[i] | 0x8000000000000;
    for (int i = 0; i < n; ++i) if ((o[i] & ~(1ull << 63)) > 0x7ff0000000000000) return o[i];
    return 0x7ff8000000000000;
}
static void scalar32(const char* what, uint32_t want, float got) {
    ++g_calls;
    if (want == fp_bits32(got)) return;
    std::fprintf(stderr, "%s: %08x, not %08x\n", what, fp_bits32(got), want); std::exit(1);
}
static void scalar64(const char* what, uint64_t want, double got) {
    ++g_calls;
    if (want == fp_bits64(got)) return;
    std::fprintf(stderr, "%s: %016llx, not %016llx\n", what, (unsigned long long)fp_bits64(got), (unsigned long long)want); std::exit(1);
}
static void scalars(uint32_t a, uint32_t b, uint32_t c, uint64_t p, uint64_t q, uint64_t s) {
    const float x = fp_from_bits32(a), y = fp_from_bits32(b), z = fp_from_bits32(c);
    const double u = fp_from_bits64(p), v = fp_from_bits64(q), w = fp_from_bits64(s);
    const uint32_t o[3] = {a, b, 0}, f[3] = {c, a, b};
    const uint64_t O[3] = {p, q, 0}, F[3] = {s, p, q};
    volatile float r; volatile double R;                    // the plain operation on its own, not folded with the helper's
#define NUM32(e, ops, n) (r = (e), fp_nan32b(fp_bits32(r)) ? arm_nan32(ops, n) : fp_bits32(r))
#define NUM64(e, ops, n) (R = (e), fp_nan64b(fp_bits64(R)) ? arm_nan64(ops, n) : fp_bits64(R))
    scalar32("fp_add32", NUM32(x + y, o, 2), fp_add32(x, y)); scalar32("fp_sub32", NUM32(x - y, o, 2), fp_sub32(x, y));
    scalar32("fp_mul32", NUM32(x * y, o, 2), fp_mul32(x, y)); scalar32("fp_div32", NUM32(x / y, o, 2), fp_div32(x, y));
    scalar32("fp_sqrt32", NUM32(sqrtf(x), o, 1), fp_sqrt32(x));
    scalar64("fp_add64", NUM64(u + v, O, 2), fp_add64(u, v)); scalar64("fp_sub64", NUM64(u - v, O, 2), fp_sub64(u, v));
    scalar64("fp_mul64", NUM64(u * v, O, 2), fp_mul64(u, v)); scalar64("fp_div64", NUM64(u / v, O, 2), fp_div64(u, v));
    scalar64("fp_sqrt64", NUM64(sqrt(u), O, 1), fp_sqrt64(u));
    // Fused: an invalid product (infinity times zero) beside a quiet NaN addend gives the default NaN.
    const bool bad32 = (fp_inf32b(a) && fp_zero32b(b)) || (fp_zero32b(a) && fp_inf32b(b));
    const bool bad64 = (fp_inf64b(p) && fp_zero64b(q)) || (fp_zero64b(p) && fp_inf64b(q));
    scalar32("fp_fma32", bad32 && fp_nan32b(c) && !fp_snan32b(c) ? 0x7fc00000 : NUM32(fmaf(x, y, z), f, 3), fp_fma32(x, y, z));
    scalar64("fp_fma64", bad64 && fp_nan64b(s) && !fp_snan64b(s) ? 0x7ff8000000000000 : NUM64(fma(u, v, w), F, 3), fp_fma64(u, v, w));
    V128 want{}, got;
    std::memset(&got, 0xaa, sizeof got); want.w[0] = a; vlow32(&got, a); same("vlow32", 0, 0, 1, want, got);
    std::memset(&got, 0xaa, sizeof got); vlow32f(&got, x); same("vlow32f", 0, 0, 1, want, got);
    std::memset(&got, 0xaa, sizeof got); want.d[0] = p; vlow64(&got, p); same("vlow64", 0, 1, 1, want, got);
    std::memset(&got, 0xaa, sizeof got); vlow64f(&got, u); same("vlow64f", 0, 1, 1, want, got);
}

static void loads() {
    unsigned char buf[48];
    for (int k = 0; k < 4000; ++k) {
        for (auto& b : buf) b = (unsigned char)next();
        const int at = (int)(next() % 16);
        for (int n : {1, 2, 4, 8, 16}) {
            V128 want{}, got = rdv((uint64_t)(uintptr_t)(buf + at), n);
            std::memcpy(&want, buf + at, n); same("rdv", 0, 0, n, want, got);
            unsigned char a[48], b[48];
            std::memcpy(a, buf, 48); std::memcpy(b, buf, 48);
            const V128 v = any(0);
            std::memcpy(a + at, &v, n); wrv((uint64_t)(uintptr_t)(b + at), &v, n);
            if (std::memcmp(a, b, 48)) { std::fprintf(stderr, "wrv of %d bytes\n", n); std::exit(1); }
        }
    }
}

int main() {
    three_all<0>(60000);
    one_all<0>(60000);
    for (uint32_t a : kSpecial32) for (uint32_t b : kSpecial32) for (uint32_t c : kSpecial32) scalars(a, b, c, bits64(), bits64(), bits64());
    for (uint64_t a : kSpecial64) for (uint64_t b : kSpecial64) for (uint64_t c : kSpecial64) scalars(bits32(), bits32(), bits32(), a, b, c);
    for (int k = 0; k < 400000; ++k) scalars(bits32(), bits32(), bits32(), bits64(), bits64(), bits64());
    loads();
    std::printf("vector helpers of the lifted code: %llu results equal\n", g_calls);
}
