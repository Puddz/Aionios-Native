// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_grass: the grass instance build in native code ([xc3] grass_native).
//
// Every frame the game's main thread rewrites one 28-byte instance record per planted grass plant in 0x7101029620
// (called from 0x71010ea460, one or two calls a frame in Millick Meadows): a rotation from a sine and cosine of an angle
// taken from the plant's address, a bend away from up to six nearby characters, the position relative to the camera, all
// packed to half floats. At the game's own dense grass range that is roughly 1.6 ms a frame in Millick Meadows (sampled);
// at grass_dense_distance 2 it was the largest part of the main thread's frame (about 90 fps unlocked, the render thread
// waiting; 144 with this). This is the same function in C++, with the same operations in the same order, so the records
// are the same bytes:
//   - the angle takes 256 values, so the game's own sinf and cosf (import stubs at main +0x1492ae0 and +0x1492af0) are called
//     once for each and kept in a table;
//   - the game's fused multiply-adds (fmadd) are std::fma, every other operation is a single float operation;
//   - fcvtzs saturates and gives 0 for a NaN, as on Arm.
// The lists, the record layout and the buckets are described beside the code. `[xc3] grass_native = check` runs this
// and then the game's own code on the same input and compares every byte the two wrote (log `grass check:`).
#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"

#if defined(_MSC_VER) && !defined(__clang__)
#pragma fp_contract(off)
#pragma float_control(precise, on)
#else
#pragma STDC FP_CONTRACT OFF
#endif

namespace {
constexpr const char* kTag = "xc3";
uint64_t g_base = 0;

template <typename T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v); return v; }
template <typename T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }
float fbits(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

const float kPiOver128 = fbits(0x3cc90fdbu), kNear = fbits(0x3e23d70bu), kM04 = fbits(0xbecccccdu), kM06 = fbits(0xbf19999au),
            kM08 = fbits(0xbf4ccccdu), kTenth = fbits(0x3dcccccdu), k32nd = fbits(0x3d000000u), k255 = fbits(0x437f0000u);

// 0x7100fbf6e0: two floats to two half floats, truncated, exponent clamped to the normal range (0 becomes 2^-14).
uint32_t half(uint32_t f) {
    uint32_t e = (f >> 23) & 0xff;
    e = e < 0x8e ? e : 0x8e;
    e = e > 0x71 ? e : 0x71;
    return ((f >> 16) & 0x8000) | ((f >> 13) & 0x3ff) | (((e << 10) + 0x4000) & 0xfc00);
}
uint32_t pack(float lo, float hi) {
    uint32_t a, b;
    std::memcpy(&a, &lo, 4); std::memcpy(&b, &hi, 4);
    return half(a) | (half(b) << 16);
}
int32_t fcvtzs(float f) {
    if (f != f) return 0;
    if (f >= 2147483648.0f) return INT32_MAX;
    if (f <= -2147483648.0f) return INT32_MIN;
    return static_cast<int32_t>(f);
}

// The game's sinf and cosf for the 256 angles.
float g_sin[256], g_cos[256];
bool g_trig = false;
bool make_trig(Ctx* c) {
    const uint64_t fs = g_base + 0x1492ae0, fc = g_base + 0x1492af0;   // the import stubs the function itself calls
    const uint64_t lr = c->x[30], sp = c->x[31];
    for (int a = 0; a < 256; ++a) {
        const float x = static_cast<float>(a) * kPiOver128;
        c->v[0].f[0] = x;
        nxrt::dispatch_call(c, fs);
        c->x[30] = lr; c->x[31] = sp;
        g_sin[a] = c->v[0].f[0];
        c->v[0].f[0] = x;
        nxrt::dispatch_call(c, fc);
        c->x[30] = lr; c->x[31] = sp;
        g_cos[a] = c->v[0].f[0];
    }
    g_trig = true;
    NXLOG_I(kTag, "grass: native instance build on (sin/cos table from the game's own functions)");
    return true;
}

struct Bender { float x, y, z; };

// Everything the per-plant record needs that is fixed for one call.
struct Frame {
    float p, q;                 // s0 at entry; (p + p) / 32
    float fx, fy, fz;           // floor of the camera position (C +0x520..+0x528)
    Bender bend[8]; int nbend;  // C-side list at self+0x48 +0xb1a0, count at +0xb200 (at most 6)
};

// The bend of a plant: up 0, down to -0.8 within 0.4 m of a character, fading out to 1 m.
float bend_of(const Frame& f, float x, float y, float z) {
    for (int i = 0; i < f.nbend; ++i) {
        const float dx = f.bend[i].x - x, dy = f.bend[i].y - y, dz = f.bend[i].z - z;
        const float d = (dx * dx + dy * dy) + dz * dz;
        if (d <= 1.0f) {
            if (d <= kNear) return kM08;
            const float s = std::sqrt(d);
            return (((s + kM04) / kM06) + 1.0f) * kM08;
        }
    }
    return 0.0f;
}

// One record: six packed pairs and the plant's colour word.
void record(const Frame& f, uint64_t out, uint64_t plant, uint32_t h, float bend) {
    const uint32_t w = static_cast<uint32_t>(plant);
    const uint32_t a = (w + (w >> 1) + (w >> 2)) & 0xff;
    const float sn = g_sin[a], cs = g_cos[a];
    const float x = rd<float>(plant), y = rd<float>(plant + 4), z = rd<float>(plant + 8);
    const float s1 = std::fma(static_cast<float>(h & 0xf), f.q, 1.0f);
    const float sc = s1 - f.p;
    const float m11 = sc * cs;
    const float yb = y + bend;
    const float m9 = sc * sn;
    const float px = x - f.fx, py = yb - f.fy, pz = z - f.fz;
    wr<uint32_t>(out + 0x00, pack(m11, 0.0f));
    wr<uint32_t>(out + 0x04, pack(m9, px));
    wr<uint32_t>(out + 0x08, pack(0.0f, sc));
    wr<uint32_t>(out + 0x0c, pack(0.0f, py));
    wr<uint32_t>(out + 0x10, pack(-m9, 0.0f));
    wr<uint32_t>(out + 0x14, pack(m11, pz));
}

uint64_t hash_of(uint64_t plant) { return (plant >> 8) + (plant >> 16) + (plant >> 24); }

std::atomic<uint64_t> g_bad_bucket{0};

// 0x7101029620(self x0, table T x1, camera C x2, buffer B x3, list L1 x4, list L2 x5, s0 p).
// T: u16 A[] at [T], u32 D[] at [T+8], u16 Cc[] at [T+0x10], u32 E[] at [T+0x18], u16 flags +0x22, u16 layer +0x24,
//    u16 bucket count +0x26, u32 +0x28/+0x2c. B: u32 used +8, u32 +0x10, u64 base +0x18.
// L1 and L2: nodes {i32 n, u64* cells at +8, next at +0x10 (L1) / +0x18 (L2)}; a cell: u16 plants at +0, f32 radius +0x10,
// f32 alpha +0x20, plants of 0x20 bytes from +0x58 (x, y, z, colour word, ..., fade at +0x1c).
void build(Ctx* c) {
    const uint64_t self = c->x[0], T = c->x[1], C = c->x[2], B = c->x[3], L1 = c->x[4], L2 = c->x[5];
    Frame f;
    f.p = c->v[0].f[0];
    if (rd<uint16_t>(T + 0x20) == 0) return;

    uint32_t w19 = rd<uint32_t>(B + 8);
    if (w19 & 0x1f) { w19 = ((0u - w19) & 0x1f) + w19; wr<uint32_t>(B + 8, w19); }
    uint64_t x0 = rd<uint64_t>(B + 0x18) + static_cast<uint32_t>(rd<uint32_t>(B + 0x10) + rd<uint32_t>(B + 8));
    const uint32_t w3 = w19 + 0x80;
    const uint64_t x4 = x0 + 0x80;
    uint32_t w12 = 0;
    wr<uint16_t>(T + 0x26, 0);
    const float p2 = f.p + f.p;
    wr<uint32_t>(T + 0x28, w19);
    wr<uint32_t>(T + 0x2c, 0x40080u);
    if (static_cast<uint64_t>(w19) + 0x80 > rd<uint32_t>(B + 4)) return;       // no room for the table of buckets either: see below

    uint16_t cnt[32];
    int16_t idx[32];
    uint64_t ptrA[32] = {}, ptrB[32] = {};
    for (uint32_t i = 0; i < 32; ++i) {
        cnt[i] = 0;
        idx[i] = -1;
        const uint64_t A = rd<uint64_t>(T), Cc = rd<uint64_t>(T + 0x10);
        if (rd<uint16_t>(A + 2 * i) == 0 && rd<uint16_t>(Cc + 2 * i) == 0) continue;
        const uint16_t n = rd<uint16_t>(T + 0x26);
        ptrB[i] = 0;
        ptrA[i] = x4 + w12;
        wr<uint32_t>(rd<uint64_t>(T + 8) + 4ull * n, w12 + w3);
        wr<uint16_t>(A + 2ull * n, rd<uint16_t>(A + 2 * i));
        const uint16_t ci = rd<uint16_t>(Cc + 2 * i);
        const uint32_t sum = static_cast<uint32_t>(ci) + rd<uint16_t>(A + 2 * i);
        w12 = sum * 0x1c + w12;
        wr<uint16_t>(Cc + 2ull * n, ci);
        wr<uint32_t>(rd<uint64_t>(T + 0x18) + 4ull * n, w12 + w3);
        idx[i] = static_cast<int16_t>(n);
        wr<uint16_t>(T + 0x26, static_cast<uint16_t>(n + 1));
        wr<uint32_t>(x0, 2 * i);
        x0 += 4;
        w12 = w12 + ((0u - w12) & 0x1f) + 0x40;
    }
    // The game never checks that the frame's half of the buffer (u32 at B +4) is large enough. Past its end this layer is left out.
    if (static_cast<uint64_t>(w19) + w12 + 0x80 > rd<uint32_t>(B + 4)) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true))
            NXLOG_W(kTag, "grass: layer %u wants %.1f MiB more in an instance buffer of %.1f MiB a frame: not drawn", rd<uint16_t>(T + 0x24), w12 / 1048576.0, rd<uint32_t>(B + 4) / 1048576.0);
        wr<uint16_t>(T + 0x26, 0);
        return;
    }
    wr<uint32_t>(B + 8, w12 + rd<uint32_t>(B + 8) + 0x80);

    const uint64_t tab = rd<uint64_t>(self + 0x50) + static_cast<uint64_t>(rd<uint16_t>(T + 0x24)) * 0x18;
    const float s11 = rd<float>(tab + 8);
    const uint64_t G = rd<uint64_t>(g_base + 0x1b408c0);
    float inner = 0.0f;
    if (rd<uint8_t>(G + 0x1cd44) & 1) inner = std::fma(s11, 2.5f, rd<float>(G + 0x1cd48));
    f.q = p2 * k32nd;
    const float rate = rd<float>(G + 0x4ab4);

    f.fx = std::floor(rd<float>(C + 0x520));
    f.fy = std::floor(rd<float>(C + 0x524));
    f.fz = std::floor(rd<float>(C + 0x528));
    const uint64_t bl = rd<uint64_t>(self + 0x48);
    uint64_t nb = rd<uint64_t>(bl + 0xb200);
    f.nbend = nb > 6 ? 6 : static_cast<int>(nb);
    for (int i = 0; i < f.nbend; ++i) {
        const uint64_t e = bl + 0xb1a0 + 16ull * i;
        f.bend[i] = {rd<float>(e), rd<float>(e + 4), rd<float>(e + 8)};
    }
    if (nb > 6) { static std::atomic<bool> said{false}; if (!said.exchange(true)) NXLOG_W(kTag, "grass: %llu benders (6 expected)", static_cast<unsigned long long>(nb)); }

    // L1: cells drawn whole; every plant gets a record in the first part of its bucket.
    for (uint64_t node = L1; node; node = rd<uint64_t>(node + 0x10)) {
        const int32_t n = rd<int32_t>(node);
        for (int32_t j = 0; j < n; ++j) {
            const uint64_t cell = rd<uint64_t>(rd<uint64_t>(node + 8) + 8ull * j);
            const uint16_t np = rd<uint16_t>(cell);
            for (uint32_t k = 0; k < np; ++k) {
                const uint64_t plant = cell + 0x58 + 0x20ull * k;
                const uint64_t h = hash_of(plant);
                const uint32_t b = static_cast<uint32_t>(h) & 0xf;
                const uint16_t at = cnt[b];
                cnt[b] = static_cast<uint16_t>(at + 1);
                if (idx[b] < 0) { g_bad_bucket.fetch_add(1, std::memory_order_relaxed); continue; }
                const uint64_t out = ptrA[b] + static_cast<uint64_t>(at) * 0x1c;
                record(f, out, plant, static_cast<uint32_t>(h), bend_of(f, rd<float>(plant), rd<float>(plant + 4), rd<float>(plant + 8)));
                wr<uint32_t>(out + 0x18, rd<uint32_t>(plant + 0xc));
            }
        }
    }

    // L2 pass 1: cells that fade with distance. Each plant's fade (+0x1c) moves by rate / 10 towards 1 inside the ring
    // (inner, radius) and towards 0 outside it; C +0xbd0 set snaps it. Plants at 1 in a cell at full alpha get a full record.
    const float inner2 = inner * inner, step = rate * kTenth;
    const float cx = rd<float>(C + 0x520), cy = rd<float>(C + 0x524), cz = rd<float>(C + 0x528);
    for (uint64_t node = L2; node; node = rd<uint64_t>(node + 0x18)) {
        const int32_t n = rd<int32_t>(node);
        for (int32_t j = 0; j < n; ++j) {
            const uint64_t cell = rd<uint64_t>(rd<uint64_t>(node + 8) + 8ull * j);
            const uint16_t np = rd<uint16_t>(cell);
            if (!np) continue;
            const float rr = rd<float>(cell + 0x10);
            const float r2 = rr * rr;
            for (uint32_t k = 0; k < np; ++k) {
                const uint64_t plant = cell + 0x58 + 0x20ull * k;
                const float dx = rd<float>(plant) - cx, dy = rd<float>(plant + 4) - cy, dz = rd<float>(plant + 8) - cz;
                const float d = (dx * dx + dy * dy) + dz * dz;
                const uint32_t snap = rd<uint32_t>(C + 0xbd0);
                const float fade = rd<float>(plant + 0x1c);
                float nf;
                if (inner2 < d && d < r2) {
                    nf = 1.0f;
                    if (!snap) { const float s = step + fade; nf = s > 1.0f ? 1.0f : s; }
                    wr<float>(plant + 0x1c, nf);
                    if (nf == 0.0f) continue;
                } else {
                    if (snap) { wr<float>(plant + 0x1c, 0.0f); continue; }
                    const float s = fade - step;
                    nf = s < 0.0f ? 0.0f : s;
                    wr<float>(plant + 0x1c, nf);
                    if (nf == 0.0f) continue;
                }
                if (!(nf >= 1.0f)) continue;
                if (!(rd<float>(cell + 0x20) >= 1.0f)) continue;
                const uint64_t h = hash_of(plant);
                const uint32_t b = static_cast<uint32_t>(h) & 0xf;
                const int64_t slot = idx[b];
                const uint16_t at = cnt[b];
                cnt[b] = static_cast<uint16_t>(at + 1);
                if (slot < 0) { g_bad_bucket.fetch_add(1, std::memory_order_relaxed); continue; }
                const uint64_t out = ptrA[b] + static_cast<uint64_t>(at) * 0x1c;
                record(f, out, plant, static_cast<uint32_t>(h), bend_of(f, rd<float>(plant), rd<float>(plant + 4), rd<float>(plant + 8)));
                wr<uint32_t>(out + 0x18, rd<uint32_t>(plant + 0xc));
                const uint64_t A = rd<uint64_t>(T), Cc = rd<uint64_t>(T + 0x10);
                wr<uint16_t>(A + 2 * slot, static_cast<uint16_t>(rd<uint16_t>(A + 2 * slot) + 1));
                wr<uint16_t>(Cc + 2 * slot, static_cast<uint16_t>(rd<uint16_t>(Cc + 2 * slot) - 1));
            }
        }
    }

    // The fading part of each bucket starts after its full records.
    for (int e = 0; e < 32; ++e) {
        const int64_t n = idx[e];
        if (n < 0) continue;
        const uint64_t A = rd<uint64_t>(T), D = rd<uint64_t>(T + 8);
        uint32_t off = rd<uint32_t>(D + 4 * n) - w3;
        off = static_cast<uint32_t>(rd<uint16_t>(A + 2 * n)) * 0x1c + off;
        off = ((0u - off) & 0x1f) + off;
        ptrB[e] = x4 + off;
        wr<uint32_t>(rd<uint64_t>(T + 0x18) + 4 * n, off + w3);
        wr<uint16_t>(rd<uint64_t>(T + 0x10) + 2 * n, 0);
    }
    if (!L2) return;

    // L2 pass 2: plants part way through their fade, or in a cell below full alpha: alpha in the top byte of the colour.
    bool any = false;
    for (uint64_t node = L2; node; node = rd<uint64_t>(node + 0x18)) {
        const int32_t n = rd<int32_t>(node);
        for (int32_t j = 0; j < n; ++j) {
            const uint64_t cell = rd<uint64_t>(rd<uint64_t>(node + 8) + 8ull * j);
            const uint16_t np = rd<uint16_t>(cell);
            for (uint32_t k = 0; k < np; ++k) {
                const uint64_t plant = cell + 0x58 + 0x20ull * k;
                const float fade = rd<float>(plant + 0x1c);
                if (fade == 0.0f) continue;
                if (fade >= 1.0f && rd<float>(cell + 0x20) >= 1.0f) continue;
                const uint64_t h = hash_of(plant);
                const uint32_t b = static_cast<uint32_t>(h) & 0xf;
                const int64_t slot = idx[b];
                if (slot < 0) { g_bad_bucket.fetch_add(1, std::memory_order_relaxed); continue; }
                const uint64_t out = ptrB[b];
                record(f, out, plant, static_cast<uint32_t>(h), bend_of(f, rd<float>(plant), rd<float>(plant + 4), rd<float>(plant + 8)));
                const int32_t alpha = fcvtzs((fade * k255) * rd<float>(cell + 0x20));
                wr<uint32_t>(out + 0x18, (rd<uint32_t>(plant + 0xc) & 0x00ffffffu) | (static_cast<uint32_t>(alpha) << 24));
                const uint64_t Cc = rd<uint64_t>(T + 0x10);
                wr<uint16_t>(Cc + 2 * slot, static_cast<uint16_t>(rd<uint16_t>(Cc + 2 * slot) + 1));
                ptrB[b] = out + 0x1c;
                any = true;
            }
        }
    }
    if (any) wr<uint16_t>(T + 0x22, static_cast<uint16_t>(rd<uint16_t>(T + 0x22) | 8));
}

// ---- check mode: run both, compare ----------------------------------------------------------------------------------
struct Region { uint64_t addr; std::string before, native; };
struct Check { bool armed = false; Region r[8]; int n = 0; std::string fades_addr; };
thread_local Check t_check;
std::atomic<uint64_t> g_calls{0}, g_same{0}, g_diff{0};

void region(Check& k, uint64_t addr, size_t size) {
    Region& r = k.r[k.n++];
    r.addr = addr;
    r.before.assign(reinterpret_cast<const char*>(static_cast<uintptr_t>(addr)), size);
}

// The bytes the call may write: the table's header and four arrays, the buffer's header, the record area (its size follows
// from the table before the call) and the fade of every plant in L2 (kept as a list of addresses in `fades`).
std::string t_fade_before, t_fade_native;
std::string t_fade_list;
void snapshot(Check& k, Ctx* c) {
    k.n = 0;
    const uint64_t T = c->x[1], B = c->x[3], L2 = c->x[5];
    region(k, T, 0x30);
    region(k, rd<uint64_t>(T), 64);
    region(k, rd<uint64_t>(T + 8), 128);
    region(k, rd<uint64_t>(T + 0x10), 64);
    region(k, rd<uint64_t>(T + 0x18), 128);
    region(k, B, 0x20);
    uint32_t w19 = rd<uint32_t>(B + 8);
    if (w19 & 0x1f) w19 += (0u - w19) & 0x1f;
    const uint64_t base = rd<uint64_t>(B + 0x18) + static_cast<uint32_t>(rd<uint32_t>(B + 0x10) + w19);
    uint32_t w12 = 0;
    const uint64_t A = rd<uint64_t>(T), Cc = rd<uint64_t>(T + 0x10);
    for (uint32_t i = 0; i < 32; ++i) {
        const uint32_t s = static_cast<uint32_t>(rd<uint16_t>(A + 2 * i)) + rd<uint16_t>(Cc + 2 * i);
        if (!s) continue;
        w12 = s * 0x1c + w12;
        w12 = w12 + ((0u - w12) & 0x1f) + 0x40;
    }
    region(k, base, 0x80 + w12);
    t_fade_list.clear(); t_fade_before.clear();
    for (uint64_t node = L2; node; node = rd<uint64_t>(node + 0x18)) {
        const int32_t n = rd<int32_t>(node);
        for (int32_t j = 0; j < n; ++j) {
            const uint64_t cell = rd<uint64_t>(rd<uint64_t>(node + 8) + 8ull * j);
            const uint16_t np = rd<uint16_t>(cell);
            for (uint32_t q = 0; q < np; ++q) {
                const uint64_t a = cell + 0x58 + 0x20ull * q + 0x1c;
                t_fade_list.append(reinterpret_cast<const char*>(&a), 8);
                t_fade_before.append(reinterpret_cast<const char*>(static_cast<uintptr_t>(a)), 4);
            }
        }
    }
}
void keep_native(Check& k) {
    for (int i = 0; i < k.n; ++i) k.r[i].native.assign(reinterpret_cast<const char*>(static_cast<uintptr_t>(k.r[i].addr)), k.r[i].before.size());
    t_fade_native.clear();
    for (size_t i = 0; i < t_fade_list.size(); i += 8) {
        uint64_t a; std::memcpy(&a, t_fade_list.data() + i, 8);
        t_fade_native.append(reinterpret_cast<const char*>(static_cast<uintptr_t>(a)), 4);
    }
}
void restore(Check& k) {
    for (int i = 0; i < k.n; ++i) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(k.r[i].addr)), k.r[i].before.data(), k.r[i].before.size());
    for (size_t i = 0, j = 0; i < t_fade_list.size(); i += 8, j += 4) {
        uint64_t a; std::memcpy(&a, t_fade_list.data() + i, 8);
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), t_fade_before.data() + j, 4);
    }
}
void compare(Check& k) {
    static const char* kName[] = {"table", "A", "D", "C", "E", "buffer", "records"};
    int bad = -1; size_t at = 0;
    for (int i = 0; i < k.n && bad < 0; ++i) {
        const std::string& nat = k.r[i].native;
        const char* now = reinterpret_cast<const char*>(static_cast<uintptr_t>(k.r[i].addr));
        for (size_t j = 0; j < nat.size(); ++j) if (nat[j] != now[j]) { bad = i; at = j; break; }
    }
    size_t fade_bad = SIZE_MAX;
    for (size_t i = 0, j = 0; i < t_fade_list.size() && fade_bad == SIZE_MAX; i += 8, j += 4) {
        uint64_t a; std::memcpy(&a, t_fade_list.data() + i, 8);
        if (std::memcmp(reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), t_fade_native.data() + j, 4) != 0) fade_bad = j / 4;
    }
    const uint64_t calls = g_calls.fetch_add(1) + 1;
    if (bad < 0 && fade_bad == SIZE_MAX) {
        g_same.fetch_add(1);
    } else {
        const uint64_t d = g_diff.fetch_add(1) + 1;
        if (d <= 20) {
            if (bad >= 0) {
                uint32_t nat = 0, now = 0;
                const size_t w = at & ~size_t(3);
                std::memcpy(&nat, k.r[bad].native.data() + w, std::min<size_t>(4, k.r[bad].native.size() - w));
                std::memcpy(&now, reinterpret_cast<const void*>(static_cast<uintptr_t>(k.r[bad].addr + w)), std::min<size_t>(4, k.r[bad].native.size() - w));
                NXLOG_W(kTag, "grass check: call %llu differs in %s at +0x%zx of 0x%zx: native %08x, game %08x", static_cast<unsigned long long>(calls),
                        bad < 7 ? kName[bad] : "?", w, k.r[bad].native.size(), nat, now);
            } else {
                NXLOG_W(kTag, "grass check: call %llu differs in the fade of plant %zu of %zu", static_cast<unsigned long long>(calls), fade_bad, t_fade_list.size() / 8);
            }
        }
    }
    if ((calls & (calls - 1)) == 0 || calls % 4096 == 0) {
        size_t bytes = 0;
        for (int i = 0; i < k.n; ++i) bytes += k.r[i].native.size();
        NXLOG_I(kTag, "grass check: %llu calls, %llu identical, %llu different (last: %zu bytes, %zu plants in L2)", static_cast<unsigned long long>(calls),
                static_cast<unsigned long long>(g_same.load()), static_cast<unsigned long long>(g_diff.load()), bytes, t_fade_list.size() / 8);
    }
}

int g_mode = 0;   // 0 off, 1 on, 2 check
}  // namespace

void xc3_grass_install(uint64_t main_base) {
    g_base = main_base;
    const std::string m = nxrt::config_get_str("xc3", "grass_native", "true");
    g_mode = (m == "false" || m == "0" || m == "off") ? 0 : m == "check" ? 2 : 1;
    if (!g_mode) { NXLOG_I(kTag, "grass: native instance build off ([xc3] grass_native = false)"); return; }
    nxrt::hook_add_entry(main_base + 0x1029620, [](Ctx* c, uint64_t, void*) -> int {
        if (!g_trig && !make_trig(c)) return 0;
        if (g_mode == 1) { build(c); return 1; }
        Check& k = t_check;
        snapshot(k, c);
        Ctx saved;
        std::memcpy(&saved, c, sizeof saved);
        build(c);
        keep_native(k);
        restore(k);
        std::memcpy(c, &saved, sizeof saved);
        k.armed = true;
        return 0;   // the game's own code runs next on the same input; the hook at its return compares
    });
    nxrt::hook_add_mid(main_base + 0x102a228, [](Ctx*, uint64_t, void*) -> int {
        Check& k = t_check;
        if (k.armed) { k.armed = false; compare(k); }
        return 0;
    });
}
