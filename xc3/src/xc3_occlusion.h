// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nxrecomp/cxx.h>
#include <cstdlib>

// sinf in the SDK, through the import table.
extern "C" void f_7101492ae0(Ctx *__restrict);

using Xc3Lanes = float __attribute__((vector_size(16), aligned(1)));
using Xc3Mask = int32_t __attribute__((vector_size(16)));
using Xc3Wide = float __attribute__((vector_size(32)));        // eight lanes: one AVX register, two on an older processor
using Xc3WideMask = int32_t __attribute__((vector_size(32)));

template<class T>
static NX_INLINE T xc3_at(uint64_t address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

static NX_INLINE float xc3_dot(Xc3Lanes a, Xc3Lanes b) {
    const Xc3Lanes m = a * b;
    return (m[0] + m[1]) + m[2];
}

static NX_INLINE Xc3Wide xc3_all(float v) { return Xc3Wide{v, v, v, v, v, v, v, v}; }
static NX_INLINE uint32_t xc3_bits(const Xc3WideMask& m) {     // bit i: lane i is set
#ifdef __AVX__
    return static_cast<uint32_t>(_mm256_movemask_ps(reinterpret_cast<__m256>(m)));
#else
    const auto lo = __builtin_shufflevector(m, m, 0, 1, 2, 3), hi = __builtin_shufflevector(m, m, 4, 5, 6, 7);
    return static_cast<uint32_t>(_mm_movemask_ps(reinterpret_cast<__m128>(lo)) | _mm_movemask_ps(reinterpret_cast<__m128>(hi)) << 4);
#endif
}

// With XC3_CHECK defined every replaced call also runs the lifted function and compares the answers; the counts go to the file named by
// the environment variable XC3_CHECK_FILE (docs/BUILD.md).
#ifdef XC3_CHECK
#include <cstdio>
struct Xc3Check {
    const char* name;
    uint64_t calls = 0, zero = 0, wrong = 0;
    void note(uint64_t mine, uint64_t theirs) {
        zero += !theirs;
        wrong += mine != theirs;
        if ((++calls & 0xfffff) == 0 || (mine != theirs && wrong < 10)) {
            const char* path = std::getenv("XC3_CHECK_FILE");
            if (FILE* f = std::fopen(path ? path : "xc3_check.txt", "a")) {
                std::fprintf(f, "%s: %llu calls, %llu answered 0, %llu differences\n", name, static_cast<unsigned long long>(calls),
                             static_cast<unsigned long long>(zero), static_cast<unsigned long long>(wrong));
                std::fclose(f);
            }
        }
    }
};
#endif

// ---- the occluder test ------------------------------------------------------------------------------------------------------------
// f_7100fc6c20 lists, once per view and frame, the rectangles of a set that can hide something from the camera; f_7100fc77a0 then asks for
// each object the renderer considers whether one of them hides a sphere. That was the most expensive function of the game's busiest thread
// where thousands of objects stand among many rocks (Ribbi Flats). The list lies in 96 bytes per rectangle over two tables; here it is
// copied once, right after the game wrote it, into groups of eight, and a sphere is tested against eight rectangles at a time.
struct Xc3Group {
    Xc3Wide nx, ny, nz, nw, distance;        // the plane; the camera's distance from it
    Xc3WideMask front, back;                 // a sphere on the front / back of the plane is not hidden (both: an empty lane)
    Xc3Wide ox, oy, oz, ux, uy, uz, halfU;   // the camera from the centre; the first axis and half its length
    Xc3Wide vx, vy, vz, halfV;
};
struct Xc3Set {
    uint64_t set, planes, quads;             // the game's set and its two tables
    uint32_t eye[3], room, builds;
    int32_t count;
    Xc3Group* groups;
};
constexpr uint32_t kXc3Sets = 512, kXc3Probe = 8;
static Xc3Set xc3_sets[kXc3Sets];
static uint32_t xc3_builds;
static char xc3_building;                    // one thread at a time puts copies into the table
struct Xc3Building {
    Xc3Building() { while (__atomic_test_and_set(&xc3_building, __ATOMIC_ACQUIRE)) _mm_pause(); }
    ~Xc3Building() { __atomic_clear(&xc3_building, __ATOMIC_RELEASE); }
};

static NX_INLINE Xc3Set* xc3_set_slot(uint64_t set, uint32_t i) {
    return &xc3_sets[(static_cast<uint32_t>((set >> 4) * 0x9e3779b1u >> 16) + i) % kXc3Sets];
}
// The copy of this set's list, or null when there is none for what the set holds now.
static NX_INLINE const Xc3Set* xc3_find_set(uint64_t set, int32_t count) {
    for (uint32_t i = 0; i < kXc3Probe; ++i) {
        const Xc3Set* s = xc3_set_slot(set, i);
        if (s->set != set) continue;
        return s->count == count && s->planes == xc3_at<uint64_t>(set + 16) && s->quads == xc3_at<uint64_t>(set + 48) &&
               std::memcmp(s->eye, reinterpret_cast<const void*>(set + 32), sizeof s->eye) == 0 ? s : nullptr;
    }
    return nullptr;
}

// f_7100fc6c20, then the copy. The renderer fills a view's sets on one thread before it tests against them.
static NX_INLINE void xc3_occluders(Ctx* c, void (*original)(Ctx *__restrict)) {
    const uint64_t set = c->x[0];
    original(c);
    const int32_t count = xc3_at<int32_t>(set + 56);
    if (count <= 0) return;
    const Xc3Building one;
    const uint32_t now = ++xc3_builds;
    Xc3Set* s = nullptr;
    for (uint32_t i = 0; i < kXc3Probe; ++i) {
        Xc3Set* k = xc3_set_slot(set, i);
        if (k->set == set) { s = k; break; }
        if (!s && (!k->set || now - k->builds > 1u << 20)) s = k;   // free, or its set is long gone
    }
    if (!s) return;
    const uint32_t need = (static_cast<uint32_t>(count) + 7) / 8;
    s->count = 0;                            // no answer from here until the copy is whole
    if (s->set != set || s->room < need) {
        const uint32_t room = need + need / 2;
        auto* memory = static_cast<unsigned char*>(std::malloc((room + 1) * sizeof(Xc3Group)));
        if (!memory) return;
        if (s->groups) std::free(reinterpret_cast<void**>(s->groups)[-1]);
        auto* groups = reinterpret_cast<Xc3Group*>((reinterpret_cast<uintptr_t>(memory) + 64) & ~uintptr_t{31});
        reinterpret_cast<void**>(groups)[-1] = memory;
        s->groups = groups;
        s->room = room;
    }
    s->set = set;
    s->builds = now;
    s->planes = xc3_at<uint64_t>(set + 16);
    s->quads = xc3_at<uint64_t>(set + 48);
    std::memcpy(s->eye, reinterpret_cast<const void*>(set + 32), sizeof s->eye);
    for (int32_t i = 0; i < static_cast<int32_t>(need) * 8; ++i) {
        Xc3Group& g = s->groups[i / 8];
        const int l = i % 8;
        if (i >= count) {
            float* f = reinterpret_cast<float*>(&g);
            for (size_t k = 0; k < sizeof g / sizeof(Xc3Wide); ++k) f[8 * k + l] = 0;
            g.front[l] = g.back[l] = -1;
            continue;
        }
        const uint64_t quad = s->quads + 32ull * i, rect = s->planes + 64ull * xc3_at<uint16_t>(quad + 20);
        const uint16_t side = xc3_at<uint16_t>(quad + 22);   // 0: never hides what is behind the plane, 1: only that, others: both
        const auto n = xc3_at<Xc3Lanes>(rect + 16), o = xc3_at<Xc3Lanes>(quad), u = xc3_at<Xc3Lanes>(rect + 32), v = xc3_at<Xc3Lanes>(rect + 48);
        g.nx[l] = n[0]; g.ny[l] = n[1]; g.nz[l] = n[2]; g.nw[l] = n[3];
        g.distance[l] = xc3_at<float>(quad + 16);
        g.front[l] = side == 1 ? -1 : 0;
        g.back[l] = side == 0 ? -1 : 0;
        g.ox[l] = o[0]; g.oy[l] = o[1]; g.oz[l] = o[2];
        g.ux[l] = u[0]; g.uy[l] = u[1]; g.uz[l] = u[2]; g.halfU[l] = u[3];
        g.vx[l] = v[0]; g.vy[l] = v[1]; g.vz[l] = v[2]; g.halfV[l] = v[3];
    }
    s->count = count;
}

// f_7100fc77a0 with the copy: the guest's operations in the guest's order, so every value is rounded the same way, and each comparison
// treats NaN as the guest's does. Which rectangle hides the sphere does not matter to the answer. Only x0 and the callee-saved registers
// are live after the call. False: no copy, or the camera sits on the point.
static NX_INLINE bool xc3_hidden(Ctx* c, int32_t count) {
    const uint64_t set = c->x[0];
    const Xc3Set* s = xc3_find_set(set, count);
    if (!s) return false;
    const auto point = xc3_at<Xc3Lanes>(c->x[1]), eye = xc3_at<Xc3Lanes>(set + 32);
    const float radius = c->v[0].f[0];
    const Xc3Lanes line = point - eye;
    const float length = std::sqrt(xc3_dot(line, line));
    const float tiny = fp_from_bits32(0x358637bdu);   // 0.000001
    if (!(length >= tiny)) return false;              // or NaN
    const Xc3Wide px = xc3_all(point[0]), py = xc3_all(point[1]), pz = xc3_all(point[2]);
    const Xc3Wide lx = xc3_all(line[0]), ly = xc3_all(line[1]), lz = xc3_all(line[2]);
    const Xc3Wide zero{}, one = xc3_all(1.0f), small = xc3_all(tiny), minus = xc3_all(-tiny), r = xc3_all(radius);
    const Xc3WideMask sign = reinterpret_cast<Xc3WideMask>(xc3_all(-0.0f));
    for (const Xc3Group *g = s->groups, *end = g + (count + 7) / 8; g != end; ++g) {
        const Xc3Wide height = g->nw + ((px * g->nx + py * g->ny) + pz * g->nz);
        const Xc3Wide slope = lz * g->nz + (lx * g->nx + ly * g->ny);
        const Xc3Wide at = g->distance / slope;
        const Xc3WideMask behind = height < zero;
        const Xc3WideMask miss = (behind & g->back) | (~behind & g->front) | ((slope < small) & (slope > minus)) | (at < zero) | (at > one);
        const Xc3Wide hx = lx * at + g->ox, hy = ly * at + g->oy, hz = lz * at + g->oz;
        const Xc3Wide u = (hx * g->ux + hy * g->uy) + hz * g->uz;
        const Xc3WideMask inU = (g->halfU >= u) & (u >= -g->halfU);
        const Xc3WideMask near = reinterpret_cast<Xc3Wide>(reinterpret_cast<Xc3WideMask>(height) & ~sign) <= r;
        const Xc3WideMask left = inU & ~miss & ~near;
        if (__builtin_expect(!xc3_bits(left), 1)) continue;
        const Xc3Wide v = (hx * g->vx + hy * g->vy) + hz * g->vz;
        for (uint32_t bits = xc3_bits(left & (g->halfV >= v) & (v >= -g->halfV)); bits; bits &= bits - 1) {
            const int i = __builtin_ctz(bits);
            const uint64_t quad = s->quads + 32ull * ((g - s->groups) * 8 + i), rect = s->planes + 64ull * xc3_at<uint16_t>(quad + 20);
            const Xc3Lanes hit = {hx[i], hy[i], hz[i], 0}, n = {g->nx[i], g->ny[i], g->nz[i], 0};
            const Xc3Lanes toHit = (hit + xc3_at<Xc3Lanes>(rect)) - eye;
            const float reach = std::sqrt(xc3_dot(toHit, toHit));
            const float halfU = g->halfU[i], halfV = g->halfV[i], uu = u[i], vv = v[i];
            vlow32f(&c->v[0], xc3_dot(line * (1.0f / length), n));
            c->x[30] = 0x7100fc79fcULL;
            f_7101492ae0(c);
            const float slant = std::fabs(c->v[0].f[0]);
            if (!(slant >= fp_from_bits32(0x38d1b717u))) continue;   // 0.0001
            float share = reach / length;
            if (share > 1.0f) share = 1.0f;
            if (share < fp_from_bits32(0x3a83126fu)) share = fp_from_bits32(0x3a83126fu);   // 0.001
            const float margin = share * (1.0f / slant) * radius;
            const float roomU = halfU - margin, roomV = halfV - margin;
            if (margin <= halfU && margin <= halfV && vv >= -roomV && roomV >= vv && roomU >= uu && uu >= -roomU) {
                c->x[0] = 0;
                return true;
            }
        }
    }
    c->x[0] = 1;
    return true;
}

static NX_INLINE void xc3_sightline(Ctx* c, void (*original)(Ctx *__restrict)) {
    const int32_t count = xc3_at<int32_t>(c->x[0] + 56);
    if (count <= 0) {
        c->x[0] = 1;
        return;
    }
#ifdef XC3_CHECK
    static Xc3Check check{"occluder test"}, copies{"occluder test without a copy"};
    const uint64_t x0 = c->x[0], x1 = c->x[1];
    const V128 v0 = c->v[0];
    const bool done = xc3_hidden(c, count);
    const uint64_t mine = c->x[0];
    c->x[0] = x0; c->x[1] = x1; c->v[0] = v0;
    original(c);
    if (done) check.note(mine & 1, c->x[0] & 1);
    else copies.note(0, 0);
#else
    if (!xc3_hidden(c, count)) original(c);
#endif
}

// ---- a sphere against the five planes of a view -----------------------------------------------------------------------------------------
// f_7100fca250: 0 when the sphere (x1: centre, s0: radius) lies outside one of the planes at x0 + 16 (32 bytes each: normal, distance).
// The lifted function stays as xc3_lifted_7100fca250. Only x0 and the callee-saved registers are live after the call.
extern "C" void xc3_lifted_7100fca250(Ctx *__restrict c);
static NX_INLINE bool xc3_in_planes(uint64_t view, uint64_t centre, float radius) {
    const auto p = xc3_at<Xc3Lanes>(centre);
    const auto n0 = xc3_at<Xc3Lanes>(view + 16), n1 = xc3_at<Xc3Lanes>(view + 48), n2 = xc3_at<Xc3Lanes>(view + 80), n3 = xc3_at<Xc3Lanes>(view + 112);
    const Xc3Lanes w = {xc3_at<float>(view + 32), xc3_at<float>(view + 64), xc3_at<float>(view + 96), xc3_at<float>(view + 128)};
    const Xc3Lanes m0 = p * n0, m1 = p * n1, m2 = p * n2, m3 = p * n3;
    const auto a = __builtin_shufflevector(m0, m1, 0, 4, 1, 5), b = __builtin_shufflevector(m2, m3, 0, 4, 1, 5),
               d = __builtin_shufflevector(m0, m1, 2, 6, 3, 7), e = __builtin_shufflevector(m2, m3, 2, 6, 3, 7);
    const Xc3Lanes sum = (__builtin_shufflevector(a, b, 0, 1, 4, 5) + __builtin_shufflevector(a, b, 2, 3, 6, 7)) + __builtin_shufflevector(d, e, 0, 1, 4, 5);
    const Xc3Mask out = (w + sum) > Xc3Lanes{radius, radius, radius, radius};
    const float last = xc3_at<float>(view + 160) + xc3_dot(p, xc3_at<Xc3Lanes>(view + 144));
    return !(_mm_movemask_ps(reinterpret_cast<__m128>(out)) | (last > radius));
}
extern "C" void f_7100fca250(Ctx *__restrict c) {
    const uint64_t in = xc3_in_planes(c->x[0], c->x[1], c->v[0].f[0]);
#ifdef XC3_CHECK
    static Xc3Check check{"plane test"};
    xc3_lifted_7100fca250(c);
    check.note(in, c->x[0]);
#endif
    c->x[0] = in;
}
#define f_7100fca250 xc3_lifted_7100fca250
