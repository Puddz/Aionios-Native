// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_exact_items.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace xc3::exact_items;

int main() {
    const std::vector<Exact> all = {{2, kAttackStone, 1}, {7, 3000, 5}, {8, 3000, 7}, {9, 3001, 1}};
    // The one the game waits for stays one, at every multiplier; the next ones are multiplied.
    assert(pick_up(all, kAttackStone, 0, 1, 2) == 1);
    assert(pick_up(all, kAttackStone, 0, 1, 10) == 1);
    assert(pick_up(all, kAttackStone, 1, 1, 10) == 10);
    assert(pick_up(all, kAttackStone, 12, 1, 10) == 10);
    // Up to an exact number, not past it, and never fewer than the game gives by itself.
    assert(pick_up(all, 3000, 0, 1, 3) == 3);
    assert(pick_up(all, 3000, 0, 1, 10) == 5);
    assert(pick_up(all, 3000, 4, 1, 10) == 1);
    assert(pick_up(all, 3000, 5, 1, 10) == 2);
    assert(pick_up(all, 3000, 4, 2, 20) == 2);
    assert(pick_up(all, 3000, 7, 1, 10) == 10);
    // Everything else, and a table that could not be read.
    assert(pick_up(all, 2050, 0, 1, 10) == 10);
    assert(pick_up({}, kAttackStone, 0, 1, 10) == 10);
    // A save that holds several goes on, one that holds none does not; other conditions stay the game's.
    assert(!first_container(all, 2, 0));
    assert(!first_container(all, 2, 1));   // the game says yes by itself
    assert(first_container(all, 2, 2));
    assert(first_container(all, 2, 10));
    assert(first_container(all, 2, 256));
    assert(!first_container(all, 9, 3));
    assert(!first_container(all, 7, 6));
    assert(!first_container(all, 4, 6));
    assert(!first_container({}, 2, 6));
    std::puts("exact items: ok");
}
