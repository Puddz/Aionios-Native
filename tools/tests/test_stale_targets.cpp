// SPDX-License-Identifier: GPL-3.0-or-later
// nvn_stale_targets.h: a render target loses its image only when another one was drawn over its memory and nothing used it for a while.
#include "nvn_stale_targets.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace nxrt::nvn;

namespace {
std::vector<size_t> pick(const std::vector<StaleTarget>& all, uint32_t until) {
    return pick_stale_targets(all, [=](uint32_t) { return until; });
}

StaleTarget target(uint64_t start, uint32_t w, uint32_t h, uint32_t used, uint32_t drawn) {
    StaleTarget t;
    t.start = start;
    t.width = w;
    t.height = h;
    t.texel = 8;
    t.bytes = uint64_t(w) * h * 8;
    t.used = used;
    t.drawn = drawn;
    t.may = true;
    return t;
}
}  // namespace

int main() {
    using V = std::vector<size_t>;
    const StaleTarget old = target(0x1000, 1280, 720, 100, 100), now = target(0x1000, 960, 540, 5000, 5000);

    // The set of another scene size over the same memory: the old one goes, never the one in use.
    assert((pick({old, now}, 4000) == V{0}));
    assert(pick({old, now}, 99).empty());          // used too recently
    assert((pick({old, now}, 100) == V{0}));
    assert(pick({old, now}, 0).empty());           // nothing is long ago yet
    assert(pick({old}, 4000).empty());             // nobody drew over it

    // Kept: a picture that lies idle and whose memory nobody drew into since (the backdrop of a menu, a stored shadow map).
    assert(pick({old, target(0x1000, 960, 540, 5000, 99)}, 4000).empty());      // the other one is only read since
    assert(pick({old, target(0x1000, 960, 540, 5000, 100)}, 4000).empty());     // drawn in the same submission as its last use
    assert(pick({old, target(0x9000, 960, 540, 5000, 5000)}, 4000).empty());    // elsewhere

    // Kept: drawn long ago but still read (history, a held picture).
    assert(pick({target(0x1000, 1280, 720, 4990, 100), now}, 4000).empty());

    // Kept: memory that overlaps without the same start, either way.
    StaleTarget big = target(0x1000, 3840, 2160, 100, 100);
    assert(pick({big, target(0x1000 + 64 * 1024, 960, 540, 5000, 5000)}, 4000).empty());
    assert(pick({target(0x20000, 1280, 720, 100, 100), target(0x1000, 3840, 2160, 5000, 5000)}, 4000).empty());

    // Kept: the same picture under another format; but not when a third one of another size was drawn over both.
    StaleTarget twin = target(0x1000, 1280, 720, 5000, 5000);
    assert(pick({old, twin}, 4000).empty());
    assert((pick({old, target(0x1000, 1280, 720, 200, 200), now}, 4000) == V{0, 1}));
    twin.texel = 4;
    assert((pick({old, twin}, 4000) == V{0}));

    // Kept: no storage, an image that cannot be made again, a small one.
    StaleTarget x = old;
    x.start = 0;
    StaleTarget y = now;
    y.start = 0;
    assert(pick({x, y}, 4000).empty());
    x = old;
    x.may = false;
    assert(pick({x, now}, 4000).empty());
    x = old;
    x.bytes = kStaleMinBytes - 1;
    assert(pick({x, now}, 4000).empty());

    // Five sizes and the one the game starts with: only the one drawn last stays.
    std::vector<StaleTarget> sets;
    for (uint32_t i = 0; i < 6; ++i) sets.push_back(target(0x1000, 1920 - i * 160, 1080 - i * 90, 100 + i, 100 + i));
    assert((pick(sets, 4000) == V{0, 1, 2, 3, 4}));

    // A scene that goes back and forth: 10, 20, then 40 seconds; after a minute without it a target is as good as new.
    assert(patience_after(0, 5) == 1 && patience_after(1, 5) == 2 && patience_after(2, 59) == 2 && patience_after(2, 60) == 0);
    StaleTarget again = old;
    again.patience = 1;
    const auto by_patience = [](uint32_t p) { return p ? 50u : 4000u; };
    assert(pick_stale_targets({again, now}, by_patience).empty());
    assert((pick_stale_targets({old, now}, by_patience) == V{0}));

    // The clock: so many seconds and 120 submissions.
    SubmitClock c;
    assert(c.long_ago(0) == 0);
    for (int s = 0; s < 10; ++s) {
        c.note(s, 1000 + s * 60);
        assert(c.long_ago(0) == 0);
    }
    c.note(10, 1600);
    assert(c.long_ago(0) == 1000 && c.long_ago(1) == 0);
    c.note(12.5, 1750);
    assert(c.long_ago(0) == 1120);                     // the reading at 2 s, not the one at 3 s
    for (int s = 13; s <= 100; ++s) c.note(s, 1000 + s * 60);
    assert(c.long_ago(0) == 6400 && c.long_ago(1) == 5800 && c.long_ago(2) == 4600);
    SubmitClock slow;                                  // a long load: time passes, hardly anything is submitted
    slow.note(0, 500);
    slow.note(60, 510);
    assert(slow.long_ago(0) == 390);
    SubmitClock first;
    first.note(0, 1);
    first.note(20, 50);
    assert(first.long_ago(0) == 0);
    std::puts("stale render targets: passed");
}
