// SPDX-License-Identifier: GPL-3.0-or-later
// Items the game counts exactly. A few of its conditions on what the player holds have the same lower and upper end: the tutorial at the
// first container waits for exactly one Attack Stone, two of the party's remarks for exactly one each of several collectables. A pick-up multiplied by
// [xc3] item_amount jumped over that number, and the tutorial never went on.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace xc3::exact_items {

inline constexpr uint16_t kAttackStone = 471;

struct Exact { uint32_t row; uint16_t item; uint8_t count; };   // a row of the condition table

// How many a multiplied pick-up gives: up to the next number the game waits for and not past it, but never fewer than the game's own.
inline uint32_t pick_up(const std::vector<Exact>& all, uint16_t item, uint32_t held, uint32_t own, uint32_t multiplied) {
    uint32_t most = multiplied;
    for (const Exact& e : all)
        if (e.item == item && held < e.count) most = (std::min)(most, e.count - held);
    return (std::max)(most, own);
}

// The first container's condition, for a save that holds several already: more than one is as good. None still is not.
inline bool first_container(const std::vector<Exact>& all, uint32_t row, uint32_t held) {
    for (const Exact& e : all)
        if (e.row == row) return e.item == kAttackStone && e.count == 1 && held > 1;
    return false;
}

}  // namespace xc3::exact_items
