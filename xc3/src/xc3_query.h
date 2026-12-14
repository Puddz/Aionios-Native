// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nxrecomp/cxx.h>

// Match the main-module lookup in runtime/src/core/dispatch.cpp. Keep the
// indirect branch at each call site so recursive visits and leaf callbacks
// no longer compete for one branch predictor entry in the runtime DLL.
extern "C" {
__declspec(dllimport) extern uint32_t* nx_fn_flat;
__declspec(dllimport) extern uint64_t nx_fn_flat_n;
__declspec(dllimport) extern uintptr_t nx_fn_flat_host;
}

extern "C" void f_7101117de0(Ctx*);

// The recursive walker tests a segment against each node's bounding box.
// Its predicate is a leaf with no stores. Only the boolean return is live
// at this call site. Keep the same rounding points, including the fused
// second term of each cross product, and use ordered rejection tests.
static NX_INLINE bool xc3_separated(uint64_t query, uint64_t upper, uint64_t lower) {
    auto read = [](uint64_t p) {
        float value;
        std::memcpy(&value, reinterpret_cast<const void*>(p), sizeof value);
        return value;
    };
    // Query fields are float3 values in padded 16-byte slots.
    constexpr unsigned maxPos = 0, minPos = 16, centre = 64, direction = 80, absDirection = 96;
    float half[3], delta[3];
    for (unsigned i = 0; i < 3; ++i) {
        const float low = read(lower + 4 * i), high = read(upper + 4 * i);
        if (read(query + maxPos + 4 * i) < low || read(query + minPos + 4 * i) > high) return true;
        half[i] = (high - low) * 0.5f;
        delta[i] = read(query + centre + 4 * i) - (low + half[i]);
    }
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned j = (i + 1) % 3, k = (i + 2) % 3;
        const float cross = std::fma(read(query + direction + 4 * k), delta[j], -(delta[k] * read(query + direction + 4 * j)));
        // Preserve which product is rounded before the fused addition on each axis.
        const unsigned a = i == 1 ? k : j, b = i == 1 ? j : k;
        const float radius = std::fma(read(query + absDirection + 4 * b), half[a], half[b] * read(query + absDirection + 4 * a));
        if (std::fabs(cross) > radius) return true;
    }
    return false;
}

template<class T>
static NX_INLINE T xc3_field(uint64_t address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

struct Xc3Point {
    float x, y, z;
    Xc3Point operator-(Xc3Point b) const { return {x-b.x, y-b.y, z-b.z}; }
    Xc3Point operator+(Xc3Point b) const { return {x+b.x, y+b.y, z+b.z}; }
    Xc3Point operator*(float t) const { return {x*t, y*t, z*t}; }
    float dot(Xc3Point b) const { return (x*b.x + y*b.y) + z*b.z; }
    Xc3Point cross(Xc3Point b) const {
        return {std::fma(-b.y, z, y*b.z), std::fma(-b.z, x, z*b.x), std::fma(-b.x, y, x*b.y)};
    }
};

// A point outside the triangle can still count as a hit near any edge.
// Retain the guest's single-precision rounding and inclusive edge tolerance.
// An unordered comparison or a degenerate edge leaves the decision to the guest.
static NX_INLINE bool xc3_far_edge(Xc3Point a, Xc3Point b, Xc3Point p) {
    const auto edge = b-a, offset = p-a;
    float t = edge.dot(offset) / edge.dot(edge);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    const auto d = edge * t - offset;
    return d.dot(d) > 0.0001f;
}

static NX_INLINE bool xc3_outside(Xc3Point a, Xc3Point b, Xc3Point c, Xc3Point p) {
    const auto u = a-p, v = b-p, w = c-p;
    const auto normal = v.cross(w);
    if (!(normal.dot(w.cross(u)) < 0 || normal.dot(u.cross(v)) < 0)) return false;
    return xc3_far_edge(a, b, p) && xc3_far_edge(b, c, p) && xc3_far_edge(c, a, p);
}

extern "C" void f_7101114dc0(Ctx*);
extern "C" void f_7101116a90(Ctx*);

using Xc3Target = void (*)(Ctx*);
static NX_INLINE Xc3Target xc3_target(uint64_t address) {
    const uint64_t slot = __builtin_rotateright64(address - 0x7100000000ULL, 2);
    if (slot >= __atomic_load_n(&nx_fn_flat_n, __ATOMIC_ACQUIRE)) return nullptr;
    const uint32_t offset = __atomic_load_n(nx_fn_flat + slot, __ATOMIC_ACQUIRE);
    return offset ? reinterpret_cast<Xc3Target>(nx_fn_flat_host + offset) : nullptr;
}

// The segment walker visits triangle fans. Only skip a fan when its
// range test is the unmodified, side-effect-free [0,1] predicate and
// every triangle misses. All hit callbacks stay in the original walker.
static bool xc3_fan_miss(uint64_t self, uint32_t index) {
    if (xc3_field<uint64_t>(self + 104) || xc3_target(xc3_field<uint64_t>(self + 96)) != f_7101116a90)
        return false;

    const auto tree = xc3_field<uint64_t>(self);
    const auto fan = xc3_field<uint64_t>(tree + 16) + 12ull * index;
    const auto filter = xc3_field<uint64_t>(self + 8);
    const auto material = xc3_field<uint64_t>(tree + 64) + 40ull * xc3_field<uint16_t>(fan + 10);
    const auto flags = xc3_field<uint32_t>(material + 4);
    if ((flags & xc3_field<uint32_t>(filter + 272)) || !(flags & xc3_field<uint32_t>(filter + 276)))
        return true;
    const unsigned count = xc3_field<uint8_t>(fan + 4);
    if (!count) return true;

    const auto vertices = xc3_field<uint64_t>(xc3_field<uint64_t>(tree + 24) + 8 * xc3_field<uint8_t>(fan + 5));
    const auto normals = xc3_field<uint64_t>(xc3_field<uint64_t>(tree + 32) + 8 * xc3_field<uint8_t>(fan + 6));
    const auto indices = xc3_field<uint64_t>(tree) + xc3_field<uint32_t>(fan);
    const auto vertex = [&](unsigned i) {
        return xc3_field<Xc3Point>(vertices + 16 * xc3_field<uint16_t>(indices + 2 * (count + i)));
    };
    const auto query = xc3_field<uint64_t>(self + 24);
    const auto origin = xc3_field<Xc3Point>(query + 32);
    const auto direction = xc3_field<Xc3Point>(query + 48);
    // The normal indices precede the shared anchor and the remaining vertices.
    const auto anchor = vertex(0);
    for (unsigned i = 0; i < count; ++i) {
        const auto address = normals + 6 * xc3_field<uint16_t>(indices + 2 * i);
        const auto component = [&](unsigned k) { return xc3_field<int16_t>(address + 2 * k) * 0x1p-14f; };
        const Xc3Point n{component(0), component(1), component(2)};
        const float denominator = n.dot(direction);
        if (denominator == 0) continue;
        const float t = (n.dot(anchor) - n.dot(origin)) / denominator;
        if (!std::isfinite(t)) return false;
        if (t < 0 || t > 1) continue;
        if (!xc3_outside(anchor, vertex(i + 1), vertex(i + 2), origin + direction * t)) return false;
    }
    return true;
}

static NX_INLINE void xc3_query_call(Ctx* c, uint64_t address) {
    if (auto fn = xc3_target(address)) {
        // The guest link register identifies the specific call in the walker.
        // Check the resolved target too, so replacements and other query types
        // still run through the registered function.
        if (c->x[30] == 0x7101118708ULL && fn == f_7101117de0) {
            const auto query = xc3_field<uint64_t>(c->x[0] + 24);
            c->fn = address;
            c->x[8] = query;
            c->x[0] = xc3_separated(query, c->x[1], c->x[2]);
            return;
        }
        if (c->x[30] == 0x7101118768ULL && fn == f_7101114dc0 &&
            xc3_fan_miss(c->x[0], static_cast<uint32_t>(c->x[1]))) {
            c->x[0] = 0;
            return;
        }
        fn(c);
        return;
    }
    (call_indirect)(c, address);
}

#define call_indirect(c, address) xc3_query_call(c, address)
