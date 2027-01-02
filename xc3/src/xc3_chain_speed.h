// SPDX-License-Identifier: GPL-3.0-or-later
// [xc3] chain_attack_button: which button of the Switch pad is held to speed things up (xc3_chain_speed.cpp). Needs no running game
// (tools/tests/test_combat_buttons.cpp).
#pragma once

#include <cstdint>
#include <string_view>

#include "xc3_combat_buttons.h"

namespace xc3::chain_speed {

struct Button {
    std::string_view name;
    uint32_t word;      // in the words the game keeps for a pad
};
// The menus offer the same ones (speed_button_card in the runtime's play_ui.cpp, launcher/settings.json). Not among them: where the
// next character is chosen + ends the Chain Attack, the d-pad's left and right (again and again while held) and - change the character.
constexpr Button kButtons[] = {
    {"x", combat_buttons::kX}, {"a", combat_buttons::kA}, {"b", combat_buttons::kB}, {"y", combat_buttons::kY},
    {"l", 1u << 4}, {"r", 1u << 5}, {"zl", 1u << 6}, {"zr", 1u << 7},
    {"lstick", 1u << 10}, {"rstick", 1u << 11}, {"up", 1u << 12}, {"down", 1u << 14},
};

// X for a name that is none of them.
constexpr uint32_t button(std::string_view name) {
    for (const Button& b : kButtons)
        if (b.name == name) return b.word;
    return combat_buttons::kX;
}

}  // namespace xc3::chain_speed
