// SPDX-License-Identifier: GPL-3.0-or-later
// Which music each kind of battle plays: [xc3] battle_music_regular, _sea, _elite, _unique, _boss, _moebius. Used by xc3_music.cpp,
// tested by tools/tests/test_battle_music.cpp; the choices are also in launcher/settings.json and the F1 menu (test_battle_music.py).
//
// The game rates every enemy that joins a battle with a number, keeps the highest in the music controller, and looks the number up in a
// table of 33 names. The name is a state of the sound engine, whose own table turns it into a piece of music. A choice puts another name
// into the first table. Three things need care:
//   - Regular, boss and Moebius music is only laid out for the maps the story uses it on, and stays silent on the others. All of it is laid
//     out for one name of the "field" state on every map, which only the music looks at: that name is set while such music plays (`shop`).
//   - Music of bosses and unique monsters has an ending of its own, played when the last enemy falls; the battle's music stops once it is
//     through. For an enemy that asks for an ending, music without one would go on for half a minute after the battle (`ending`).
//   - From the regular music to seven other pieces the engine waits for a mark in the recording, which can take most of it. The story never
//     goes that way inside a battle; an elite monster that joins one can now. A piece it changes to at once in between avoids that (`waits`).
//   - A few pieces are in the Expansion Pass's own sound files (`add_on`, the number of the add-on).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xc3::battle_music {

struct Music {
    const char* choice;   // as in the settings
    const char* state;    // the sound engine's name, nullptr: the game's own
    bool shop = false;
    bool ending = false;
    int add_on = 0;
    bool waits = false;
};
inline constexpr Music kMusic[] = {
    {"game", nullptr},
    {"regular", "normal", true},
    {"keves", "k", false, false, 0, true},
    {"agnus", "a", false, false, 0, true},
    {"sea", "ocean", false, false, 0, true},
    {"elite", "roll"},
    {"unique", "named", false, true},
    {"boss", "boss", true, true},
    {"moebius1", "meb01", true},
    {"moebius2", "meb02", true, true},
    {"story1", "queen", false, true},
    {"story2", "n00"},
    {"story3", "n02"},
    {"story4", "z01"},
    {"superboss", "ultimate", false, true},
    {"challenge1", "normal_n", false, false, 0, true},
    {"challenge2", "normal_m", false, false, 0, true},
    {"challenge3", "normal_h", false, false, 4, true},
    {"challenge4", "normal_l", false, false, 2, true},
    {"redeemed_fog", "fog", false, false, 4},
    {"redeemed_boss1", "a01", false, false, 4},
    {"redeemed_boss2", "a02", false, false, 4},
};
inline constexpr std::size_t kMusicCount = sizeof kMusic / sizeof *kMusic;

// The kinds of battle a player can choose for, and the game's numbers for each.
struct Kind {
    const char* key;
    uint8_t numbers[2];   // 0: none
};
inline constexpr Kind kKinds[] = {
    {"battle_music_regular", {1, 0}}, {"battle_music_sea", {2, 0}},  {"battle_music_elite", {3, 0}},
    {"battle_music_unique", {4, 0}},  {"battle_music_boss", {5, 0}}, {"battle_music_moebius", {6, 7}},
};
inline constexpr std::size_t kKindCount = sizeof kKinds / sizeof *kKinds;

// The music a setting names; the game's own for a word that is none of them.
constexpr const Music& music(std::string_view choice) {
    for (const Music& m : kMusic)
        if (choice == m.choice) return m;
    return kMusic[0];
}

// The kind a number of the game's belongs to, or kKindCount.
constexpr std::size_t kind_of(uint8_t number) {
    for (std::size_t k = 0; k < kKindCount; ++k)
        for (uint8_t n : kKinds[k].numbers)
            if (n != 0 && n == number) return k;
    return kKindCount;
}

}  // namespace xc3::battle_music
