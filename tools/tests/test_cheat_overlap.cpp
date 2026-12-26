// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_cheat_overlap.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace xc3::cheat_overlap;

namespace {
// The keys a title stands for, in the order of the list.
std::string keys(const char* title) {
    std::string out;
    for (const auto& o : list())
        if (same_title(o.key, title)) out += std::string(out.empty() ? "" : " ") + o.key;
    return out;
}
std::string at(uint64_t where, uint64_t size = 4) {
    std::string out;
    for (const auto& o : list())
        if (same_code(o.key, where, size)) out += std::string(out.empty() ? "" : " ") + o.key;
    return out;
}
}  // namespace

int main() {
    assert(keys("EXP = 2x") == "reward_exp");
    assert(keys("Class EXP = 3x") == "reward_class_exp");
    assert(keys("EXP and Class EXP x10") == "reward_exp reward_class_exp");
    assert(keys("Gold = 5x") == "reward_gold");
    assert(keys("Zero Damage to Players") == "damage_taken");
    assert(keys("12.5 percent damage to Players") == "damage_taken");
    assert(keys("Infinite HP") == "damage_taken");
    assert(keys("God Mode") == "damage_taken");
    assert(keys("Max damage to enemies") == "");
    assert(keys("Fall Damage -1 (No Fall Damage)") == "no_fall_damage");
    assert(keys("Zero falling damage to party") == "no_fall_damage");
    assert(keys("Damage x10") == "");
    assert(keys("Max Talent Arts Gauges") == "talent_arts_ready");
    assert(keys("No Arts cooldown") == "arts_ready");
    assert(keys("Max Chain Attack Gauge") == "chain_gauge_full");
    assert(keys("Items Pick up Distance 27x") == "pickup_reach");
    assert(keys("Pick-up range = 100x") == "pickup_reach");
    assert(keys("Items, Coins, Ether and Money multiplier 3X") == "reward_gold item_amount");
    assert(keys("Drop rate x2.5") == "item_amount");
    assert(keys("Affinity Points Multiplier 8X") == "affinity_points");
    assert(keys("Long meals (time x5)") == "meal_duration");
    assert(keys("Max Arts Gauge") == "arts_ready");
    assert(keys("Arts Gauge Filling Rate 3x") == "arts_fill");
    assert(keys("Class Arts and Talent Arts Gauge Filling Rate Multiplier") == "arts_fill talent_arts_fill");
    assert(keys("Talent Arts gauge x5") == "talent_arts_fill");
    assert(keys("Arts recharge faster") == "arts_fill");
    assert(keys("Arts cooldown speed 2x") == "arts_fill");
    assert(keys("Chain Attack gauge fills 2x") == "chain_gauge_fill");
    assert(keys("Instant Arts recharge x10") == "arts_ready");
    // other things
    for (const char* t : {"60 FPS", "Unlock all Arts", "Unlock Talent Arts", "Max Arts level", "Draw distance 2x", "Run speed x2", "Item list opens faster", "Max level", "Expert mode", "Arts damage 2x", "Chain Attack damage x3", "Fallen enemies stay", "", "x", "="})
        assert(keys(t).empty());

    // where the code cheats known so far change the game
    assert(at(0x1f9990) == "damage_taken");
    assert(at(0x262bd4) == "talent_arts_ready");
    assert(at(0x1b1afc) == "arts_ready");
    assert(at(0x1b9dfc) == "chain_gauge_full chain_gauge_fill");
    assert(at(0x1b1870) == "arts_fill talent_arts_fill");
    assert(at(0xbfda6c) == "pickup_reach");
    assert(at(0xc5a6a0) == "no_fall_damage");
    assert(at(0x32f87c) == "reward_gold item_amount");
    assert(at(0x364e34) == "affinity_points");
    // the distance at which an item shows its model is another thing; ends count as outside, a long change counts wherever it reaches
    assert(at(0xbfdb70).empty());
    assert(at(0x1b9e7c).empty() && at(0x1b9d1c).empty() && at(0x1b9d1c, 8) == "chain_gauge_full chain_gauge_fill");
    assert(at(0x1494790).empty() && !same_code("no such key", 0x1f9990, 4) && !same_title("no such key", "EXP"));
    std::puts("cheat overlap: ok");
}
