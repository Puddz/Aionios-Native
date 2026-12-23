// SPDX-License-Identifier: GPL-3.0-or-later
// The remembered answers of nvn_range_memo.h against reading every page each time, over random changes and bindings.
#include "nvn_range_memo.h"
#include <cstdio>
#include <random>
#include <set>
#include <tuple>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace nxrt::nvn;
static std::mt19937_64 rng(20261223);
static uint64_t pick(uint64_t n) { return rng() % n; }

static void known_pages() {
    constexpr uint64_t kPages = 6000;
    std::vector<char> valid(kPages, 1), marked(kPages, 0), want(kPages, 0);
    uint64_t losses = 0, yes = 0, read = 0;
    KnownPages known;
    for (int step = 0; step < 200000; ++step) {
        const uint64_t what = pick(100);
        if (what < 3) {                                  // pages stop being valid: the count goes up after them
            const uint64_t a = pick(kPages), b = std::min(kPages, a + 1 + pick(40));
            for (uint64_t p = a; p < b; ++p) valid[p] = 0;
            ++losses;
        } else if (what < 12) {                          // pages become valid again: no count, as in arm()
            const uint64_t a = pick(kPages), b = std::min(kPages, a + 1 + pick(3000));
            for (uint64_t p = a; p < b; ++p) valid[p] = 1;
        } else if (what < 13) {                          // the sweep clears marks
            const uint64_t a = pick(kPages), b = std::min(kPages, a + 1 + pick(500));
            for (uint64_t p = a; p < b; ++p) marked[p] = want[p] = 0;
            known.forget();
        } else {                                         // a binding: mostly "from here to the end" of one of three buffers
            const uint64_t end = pick(4) ? (1 + pick(3)) * 2000 : 1 + pick(kPages);
            const uint64_t first = pick(end), last = end - 1;
            bool all = true;
            for (uint64_t p = first; p <= last; ++p) all = all && valid[p];
            const bool got = known.all(losses, first, last,
                [&](uint64_t p, uint64_t n) { read += n; for (uint64_t i = p; i < p + n; ++i) if (!valid[i]) return false; return true; },
                [&](uint64_t a, uint64_t b) { for (uint64_t p = a; p <= b; ++p) marked[p] = 1; });
            assert(got == all);
            if (all) { ++yes; for (uint64_t p = first; p <= last; ++p) want[p] = 1; }
        }
        assert(marked == want);
    }
    assert(yes > 10000 && read > 0);
    std::printf("known pages: %llu long ranges valid, answers and marks equal\n", static_cast<unsigned long long>(yes));
}

static void late_writes() {
    constexpr uint64_t kPages = 6000;
    constexpr uint32_t kWindow = 8;
    std::vector<uint32_t> at(kPages, 0), block((kPages + 63) / 64, 0);
    uint64_t version = 0, hits = 0, misses = 0, reads = 0;
    uint32_t now = 1;
    LateWrites late;
    for (int step = 0; step < 200000; ++step) {
        const uint64_t what = pick(200);
        if (what < 2) {
            const uint64_t a = pick(kPages), b = std::min(kPages, a + 1 + pick(3));
            for (uint64_t p = a; p < b; ++p) { at[p] = now; block[p / 64] = std::max(block[p / 64], now); ++version; }
        } else if (what < 6) {
            now += 1 + static_cast<uint32_t>(pick(3));
        } else {
            const uint64_t end = pick(4) ? (1 + pick(3)) * 2000 - 1 : 1 + pick(kPages);
            const uint64_t first = pick(end);
            bool any = false;
            for (uint64_t p = first; p < end; ++p) any = any || (at[p] && now >= at[p] && now - at[p] <= kWindow);
            const bool got = late.any(version, now, first, end,
                [&](uint64_t p) { const uint32_t b = block[p / 64]; return b == 0 || (now >= b && now - b > kWindow); },
                [&](uint64_t p) { ++reads; return at[p] && now >= at[p] && now - at[p] <= kWindow; });
            assert(got == any);
            ++(any ? hits : misses);
        }
    }
    assert(hits > 1000 && misses > 1000);
    std::printf("late writes: %llu ranges with one, %llu without, answers equal\n", static_cast<unsigned long long>(hits), static_cast<unsigned long long>(misses));
}

static void seen_ranges() {
    SeenRanges seen;
    std::set<std::tuple<uint64_t, uint64_t, uint64_t>> plain;
    uint64_t again = 0;
    for (uint64_t serial = 0; serial < 60; ++serial) {
        plain.clear();
        const uint64_t n = serial % 7 == 0 ? 20000 : pick(1500);   // the table grows
        for (uint64_t i = 0; i < n; ++i) {
            const uint64_t id = pick(3), lo = pick(serial % 7 == 0 ? 9000 : 500), hi = 5000 + pick(2);
            const bool fresh = plain.emplace(id, lo, hi).second;
            assert(seen.first(serial, id, lo, hi) == fresh);
            again += !fresh;
        }
    }
    assert(seen.first(60, 0, 0, 0) && !seen.first(60, 0, 0, 0));   // a range of zeros is not an empty slot
    std::printf("seen ranges: %llu repeats found, answers equal\n", static_cast<unsigned long long>(again));
}

int main() {
    known_pages();
    late_writes();
    seen_ranges();
}
