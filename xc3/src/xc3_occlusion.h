// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nxrecomp/cxx.h>

// sinf in the SDK, through the import table.
extern "C" void f_7101492ae0(Ctx*);

// f_7100fc77a0: does one of a set's occluder rectangles hide a sphere from the camera? It tests every rectangle of the set in
// turn for each object the renderer considers, and most fail one of the first three tests: the sphere's centre on the wrong
// side of the plane, a sight line parallel to it, or one that does not cross it. Those need the rectangle's plane alone, so
// take four at a time. The rest follows the guest instruction for instruction: the same operations in the same order round
// the same way, and each comparison treats NaN as the guest's does. Only x0 and the callee-saved registers are live after the call.
using Xc3Lanes = float __attribute__((vector_size(16), aligned(1)));
using Xc3Mask = int32_t __attribute__((vector_size(16)));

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

static NX_INLINE void xc3_sightline(Ctx* c, void (*original)(Ctx*)) {
    const uint64_t set = c->x[0];
    const int count = xc3_at<int32_t>(set + 56);
    if (count <= 0) {
        c->x[0] = 1;
        return;
    }
    const auto point = xc3_at<Xc3Lanes>(c->x[1]), eye = xc3_at<Xc3Lanes>(set + 32);
    const float radius = c->v[0].f[0];
    const Xc3Lanes line = point - eye;
    const float length = std::sqrt(xc3_dot(line, line));
    const float tiny = fp_from_bits32(0x358637bdu);   // 0.000001
    if (!(length >= tiny)) {                          // the camera sits on the point, or NaN
        original(c);
        return;
    }
    const Xc3Lanes direction = line * (1.0f / length);
    const uint64_t planes = xc3_at<uint64_t>(set + 16), quads = xc3_at<uint64_t>(set + 48);
    const auto plane = [&](int i) { return planes + 64ull * xc3_at<uint16_t>(quads + 32ull * i + 20); };
    const Xc3Lanes px = {point[0], point[0], point[0], point[0]}, py = {point[1], point[1], point[1], point[1]},
                   pz = {point[2], point[2], point[2], point[2]}, lx = {line[0], line[0], line[0], line[0]},
                   ly = {line[1], line[1], line[1], line[1]}, lz = {line[2], line[2], line[2], line[2]};

    for (int first = 0; first < count; first += 4) {
        Xc3Lanes n[4]{}, distance{};
        Xc3Mask side{};   // 0: never hides, 1: hides what is behind the plane, others: both sides
        const int lanes = count - first < 4 ? count - first : 4;
        for (int i = 0; i < lanes; ++i) {
            const uint64_t quad = quads + 32ull * (first + i);
            __builtin_prefetch(reinterpret_cast<const void*>(planes + 64ull * (first + i + 8 < count ? xc3_at<uint16_t>(quad + 8 * 32 + 20) : 0)));
            n[i] = xc3_at<Xc3Lanes>(plane(first + i) + 16);
            distance[i] = xc3_at<float>(quad + 16);
            side[i] = xc3_at<uint16_t>(quad + 22);
        }
        const auto a = __builtin_shufflevector(n[0], n[1], 0, 4, 1, 5), b = __builtin_shufflevector(n[2], n[3], 0, 4, 1, 5),
                   d = __builtin_shufflevector(n[0], n[1], 2, 6, 3, 7), e = __builtin_shufflevector(n[2], n[3], 2, 6, 3, 7);
        const auto nx = __builtin_shufflevector(a, b, 0, 1, 4, 5), ny = __builtin_shufflevector(a, b, 2, 3, 6, 7),
                   nz = __builtin_shufflevector(d, e, 0, 1, 4, 5), nw = __builtin_shufflevector(d, e, 2, 3, 6, 7);
        const Xc3Lanes height = nw + ((px * nx + py * ny) + pz * nz);
        const Xc3Lanes slope = lz * nz + (lx * nx + ly * ny);
        const Xc3Lanes at = distance / slope;
        const Xc3Mask below = height < 0.0f;
        Xc3Mask miss = (below & (side == 0)) | (~below & (side == 1));
        miss |= (slope < tiny) & (slope > -tiny);
        miss |= (at < 0.0f) | (at > 1.0f);
        for (int i = 0; i < lanes; ++i) {
            if (miss[i]) continue;
            const uint64_t quad = quads + 32ull * (first + i), rect = plane(first + i);
            const Xc3Lanes hit = line * at[i] + xc3_at<Xc3Lanes>(quad);
            const float halfU = xc3_at<float>(rect + 44), u = xc3_dot(hit, xc3_at<Xc3Lanes>(rect + 32));
            if (!(halfU >= u && u >= -halfU)) continue;
            if (std::fabs(height[i]) <= radius) continue;
            const float halfV = xc3_at<float>(rect + 60), v = xc3_dot(hit, xc3_at<Xc3Lanes>(rect + 48));
            if (!(halfV >= v && v >= -halfV)) continue;
            const Xc3Lanes toHit = (hit + xc3_at<Xc3Lanes>(rect)) - eye;
            const float reach = std::sqrt(xc3_dot(toHit, toHit));
            const float cosine = xc3_dot(direction, n[i]);
            vzero(&c->v[0]);
            c->v[0].f[0] = cosine;
            c->x[30] = 0x7100fc79fcULL;
            f_7101492ae0(c);
            const float slant = std::fabs(c->v[0].f[0]);
            if (!(slant >= fp_from_bits32(0x38d1b717u))) continue;   // 0.0001
            float share = reach / length;
            if (share > 1.0f) share = 1.0f;
            if (share < fp_from_bits32(0x3a83126fu)) share = fp_from_bits32(0x3a83126fu);   // 0.001
            const float margin = share * (1.0f / slant) * radius;
            const float roomU = halfU - margin, roomV = halfV - margin;
            if (margin <= halfU && margin <= halfV && v >= -roomV && roomV >= v && roomU >= u && u >= -roomU) {
                c->x[0] = 0;
                return;
            }
        }
    }
    c->x[0] = 1;
}
