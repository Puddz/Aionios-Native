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

static NX_INLINE void xc3_query_call(Ctx* c, uint64_t address) {
    const uint64_t slot = __builtin_rotateright64(address - 0x7100000000ULL, 2);
    if (slot < __atomic_load_n(&nx_fn_flat_n, __ATOMIC_ACQUIRE)) {
        const uint32_t offset = __atomic_load_n(nx_fn_flat + slot, __ATOMIC_ACQUIRE);
        if (offset) {
            auto fn = reinterpret_cast<void (*)(Ctx*)>(nx_fn_flat_host + offset);
            // The guest link register identifies the specific call in the walker.
            // Check the resolved target too, so replacements and other query types
            // still run through the registered function.
            if (c->x[30] == 0x7101118708ULL && fn == f_7101117de0) {
                uint64_t query;
                std::memcpy(&query, reinterpret_cast<const void*>(c->x[0] + 24), sizeof query);
                c->fn = address;
                c->x[8] = query;
                c->x[0] = xc3_separated(query, c->x[1], c->x[2]);
                return;
            }
            fn(c);
            return;
        }
    }
    (call_indirect)(c, address);
}

#define call_indirect(c, address) xc3_query_call(c, address)
