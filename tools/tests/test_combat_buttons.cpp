// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_chain_speed.h"
#include "../../xc3/src/xc3_combat_buttons.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

using namespace xc3::combat_buttons;

namespace {
constexpr uint32_t kZL = 0x40, kUp = 0x1000;     // two other buttons of the same words

// The pad as the game keeps it, one step after the other.
struct Game {
    uint32_t down = 0;
    Trade trade;
    Pad raw, seen;
    const Pad& step(uint32_t now, bool fight) {
        raw = {now & ~down, down & ~now, now, ~now};
        down = now;
        seen = trade.words(raw, fight);
        // Whoever reads later in the same step sees the same, even if the weapon came out or went away in between.
        assert(trade.words(raw, !fight) == seen && trade.words(raw, fight) == seen);
        return seen;
    }
};

void pairs() {
    assert(traded(kA) == kB && traded(kB) == kA && traded(kX) == kY && traded(kY) == kX);
    for (uint32_t w = 0; w < 0x10000; w += 7) assert(traded(traded(w)) == w && (traded(w) & ~kFace) == (w & ~kFace));
}

// Off, or in a menu: the words are the game's own, bit for bit.
void untouched() {
    Game g;
    for (uint32_t now : {0u, kA, kA | kZL, kA | kB, kB, 0u, kX, kX | kY, kFace, 0u, kUp}) assert(g.step(now, false) == g.raw);
    assert(g.trade.words(Pad{}, true) == Pad{});        // no pad: all four words are 0 and stay so
}

void in_a_fight() {
    for (uint32_t b : {kA, kB, kX, kY}) {
        Game g;
        g.step(0, true);
        assert((g.step(b | kZL, true) == Pad{traded(b) | kZL, 0, traded(b) | kZL, ~(traded(b) | kZL)}));
        assert((g.step(b | kZL, true) == Pad{0, 0, traded(b) | kZL, ~(traded(b) | kZL)}));
        assert((g.step(kZL, true) == Pad{0, traded(b), kZL, ~kZL}));
        assert(g.step(kZL, true) == g.raw && g.trade.which() == 0);
    }
    Game g;
    assert((g.step(kFace, true) == Pad{kFace, 0, kFace, ~kFace}));      // all four together
}

// A button held as the weapon comes out or goes away stays what it was; the next press is by the new state.
void held_across() {
    Game g;
    assert(g.step(kA, false).held == kA);
    assert(g.step(kA, true).held == kA);                // drawing the weapon with A held: not the bottom Art
    assert(g.step(0, true).released == kA);
    assert(g.step(kB, true).pressed == kA);             // holding the button on the right puts it away
    assert(g.step(kB, true).held == kA);
    assert(g.step(kB, false).held == kA);               // away: still the same press
    assert((g.step(0, false) == Pad{0, kA, 0, ~0u}));
    assert(g.step(kB, false).pressed == kB);            // the next one is a jump
}

// Both buttons of a pair, one pressed before the fight and one in it, stand for the same: it is let go when the last of them is.
void both_of_a_pair() {
    Game g;
    g.step(kB, false);
    assert(g.step(kA | kB, true).held == kB && g.seen.pressed == kB && (g.seen.up & kFace) == (kFace & ~kB));
    assert(g.step(kA, true).held == kB && g.seen.released == 0);
    assert((g.step(0, true) == Pad{0, kB, 0, ~0u}));
}

// Two pads are one to the game: their buttons are merged before. One lets go while the other holds the other button of the pair.
void two_pads() {
    Game g;
    uint32_t one = kA, two = 0;
    assert(g.step(one | two, true).held == kB);
    two = kB;
    assert(g.step(one | two, true).held == (kA | kB) && g.seen.pressed == kA);
    one = 0;
    assert(g.step(one | two, true).held == kA && g.seen.released == kB);
    two = 0;
    assert(g.step(one | two, true).released == kA && g.seen.held == 0);
}

// A menu that was open while the button went down: the fight never saw the press, so the button stays what the menu took it for.
void pressed_elsewhere() {
    Trade t;
    const Pad held{0, 0, kA, ~kA};
    assert(t.words(held, true) == held);
}

std::string renamed(std::string text, const char* from, const char* to, bool expect) {
    text.push_back('\0');
    assert(rename_buttons(text.data(), text.size(), from, to) == expect);
    text.pop_back();
    return text;
}

void texts() {
    const std::string arts = "Press [ML:icon icon=btn_x ], [ML:icon icon=btn_y ] or [ML:icon icon=btn_b ].";
    const std::string ours = "Press [ML:icon icon=btn_y ], [ML:icon icon=btn_x ] or [ML:icon icon=btn_a ].";
    assert(renamed(arts, "xyb", "yxa", true) == ours && renamed(ours, "yxa", "xyb", true) == arts);
    // Named already, by a mod or in another order: left alone.
    assert(renamed(ours, "xyb", "yxa", false) == ours);
    assert(renamed(arts, "xy", "yx", false) == arts && renamed(arts, "xybb", "yxaa", false) == arts);
    // Only the second A is a fight's.
    assert(renamed("[ML:icon icon=btn_a ] draws, [ML:icon icon=btn_a ] held sheathes", "aa", "ab", true) ==
           "[ML:icon icon=btn_a ] draws, [ML:icon icon=btn_b ] held sheathes");
    // Other buttons whose names begin alike, and text that ends in the middle of a tag.
    const std::string zl = "[ML:icon icon=btn_zl ]+[ML:icon icon=btn_right ][ML:icon icon=btn_a]";
    assert(renamed(zl, "a", "b", true) == "[ML:icon icon=btn_zl ]+[ML:icon icon=btn_right ][ML:icon icon=btn_b]");
    for (const char* cut : {"", "icon=btn_", "icon=btn_a", "x icon=btn", "[ML:icon icon=btn_b"}) assert(renamed(cut, "a", "b", false) == cut);
    char edge[] = {'i', 'c', 'o', 'n', '=', 'b', 't', 'n', '_', 'a'};       // no end within the size given
    assert(!rename_buttons(edge, sizeof edge, "a", "b"));

    std::set<uint32_t> keys;
    for (const Tip& t : kTips) {
        assert(keys.insert(t.key).second && std::strlen(t.game) == std::strlen(t.traded) && std::strcmp(t.game, t.traded) != 0);
        constexpr char kNames[] = "abxy", kOther[] = "bayx";
        for (size_t i = 0; t.game[i]; ++i) {
            const char* p = std::strchr(kNames, t.game[i]);
            assert(p && (t.traded[i] == t.game[i] || t.traded[i] == kOther[p - kNames]));
        }
    }
}

// [xc3] chain_attack_button: one button for each name, X for anything else.
void speed_button() {
    using xc3::chain_speed::button;
    assert(button("x") == kX && button("a") == kA && button("b") == kB && button("y") == kY && button("zl") == kZL && button("up") == kUp);
    for (const char* other : {"", "X", "plus", "minus", "left", "right", "start"}) assert(button(other) == kX);
    std::set<uint32_t> seen;
    for (const auto& b : xc3::chain_speed::kButtons) {
        assert(b.word && !(b.word & (b.word - 1)) && b.word < 0x10000 && button(b.name) == b.word);
        assert(seen.insert(b.word).second);
    }
}
}  // namespace

int main() {
    pairs();
    untouched();
    in_a_fight();
    held_across();
    both_of_a_pair();
    two_pads();
    pressed_elsewhere();
    texts();
    speed_button();
    std::puts("combat buttons: ok");
}
