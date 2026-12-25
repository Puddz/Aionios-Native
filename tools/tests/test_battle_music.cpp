// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_battle_music.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <set>
#include <string>

using namespace xc3::battle_music;

int main() {
    // A word that is no choice is the game's own, which names no piece.
    assert(kMusic[0].state == nullptr && std::string_view(kMusic[0].choice) == "game");
    assert(&music("game") == &kMusic[0] && &music("") == &kMusic[0] && &music("Boss") == &kMusic[0] && &music("bos") == &kMusic[0]);
    assert(std::string_view(music("boss").state) == "boss" && music("boss").field == std::string_view(kShop) && music("boss").ending);
    assert(std::string_view(music("redeemed").field) == "b2100" && music("redeemed").add_on == 4 && !music("regular").add_on);

    // Every choice and every piece once. The controller has room for 31 letters of a name.
    std::set<std::string> choices, states;
    for (const Music& m : kMusic) {
        assert(choices.insert(m.choice).second);
        assert(&music(m.choice) == &m);
        assert(m.add_on == 0 || m.add_on == 2 || m.add_on == 4);
        if (!m.state) continue;
        assert(states.insert(m.state).second);
        assert(std::string(m.state).size() < 0x20);
        assert(!m.field || std::string(m.field).size() < 0x20);
    }
    assert(choices.size() == kMusicCount && states.size() == kMusicCount - 1);
    // The piece a change is led over must not be one of those the engine waits for.
    for (const Music& m : kMusic) assert(!m.waits || std::string_view(m.state) != "n00");

    // The game's numbers: 0 is no battle, 8 and up are the story's and the add-ons' own.
    std::set<int> numbers;
    for (std::size_t k = 0; k < kKindCount; ++k)
        for (uint8_t n : kKinds[k].numbers)
            if (n) { assert(numbers.insert(n).second); assert(kind_of(n) == k); }
    assert((numbers == std::set<int>{1, 2, 3, 4, 5, 6, 7}));
    assert(kind_of(0) == kKindCount && kind_of(8) == kKindCount && kind_of(32) == kKindCount && kind_of(255) == kKindCount);
    assert(kind_of(6) == kind_of(7));
    std::puts("battle music tests passed");
}
