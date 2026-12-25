// SPDX-License-Identifier: GPL-3.0-or-later
// Combat buttons by position with the Xbox (by label) button layout: see xc3_combat_buttons.cpp. The first half is what needs no
// running game (tools/tests/test_combat_buttons.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xc3::combat_buttons {

// The face buttons in the words the game keeps for a pad.
constexpr uint32_t kY = 1, kB = 2, kA = 4, kX = 8, kFace = kY | kB | kA | kX;

// A for B and X for Y, and the other way round; everything else stays.
constexpr uint32_t traded(uint32_t word) {
    return (word & ~kFace) | (word & kY) << 3 | (word & kB) << 1 | (word & kA) >> 1 | (word & kX) >> 3;
}

// The start of a pad's entry: what went down and what was let go since the last step (30 a second), what is down, and its opposite.
struct Pad {
    uint32_t pressed = 0, released = 0, held = 0, up = 0;
    bool operator==(const Pad&) const = default;
};

// The words with the buttons traded that are to be. A button keeps the meaning it had when it was pressed until it is let go, whatever
// starts or ends meanwhile: holding A to put the weapon away does not go on as another button once it is away.
class Trade {
public:
    // `raw`: this step's words, the same for everyone who reads them in it. `now`: whether a button that is pressed now is traded.
    Pad words(const Pad& raw, bool now) {
        if (!(raw == last_)) {
            last_ = raw;
            const uint32_t down = raw.pressed & kFace;
            which_ = ((which_ & ~down) | (now ? down : 0)) & (raw.pressed | raw.released | raw.held);
        }
        if (!which_) return raw;
        const auto map = [this](uint32_t w) { return (w & ~which_) | traded(w & which_); };
        Pad out{map(raw.pressed), map(raw.released), map(raw.held), raw.up};
        out.released &= ~(out.held & kFace);            // the other button of the pair still holds it
        if (((raw.up | raw.held) & kFace) == kFace) out.up = (raw.up & ~kFace) | (~out.held & kFace);
        return out;
    }
    uint32_t which() const { return which_; }

private:
    Pad last_;
    uint32_t which_ = 0;
};

// The face buttons a text names, in order. They stand in it as [ML:icon icon=btn_a ].
template <class F>
void each_button(char* text, size_t size, F&& f) {
    constexpr char kTag[] = "icon=btn_";
    constexpr size_t kLen = sizeof kTag - 1;
    for (size_t i = 0; i + kLen + 1 < size && text[i]; ++i) {
        if (std::strncmp(text + i, kTag, kLen) != 0) continue;
        i += kLen;
        const char next = text[i + 1];
        const bool alone = next == ' ' || next == ']';  // btn_b is one, btn_right and btn_l3 are not
        if (alone && (text[i] == 'a' || text[i] == 'b' || text[i] == 'x' || text[i] == 'y')) f(text[i]);
        if (!text[i]) break;
    }
}

// Names the buttons of `to` in a text that names those of `from`. False, and nothing written: it names others.
inline bool rename_buttons(char* text, size_t size, const char* from, const char* to) {
    size_t n = 0;
    bool same = true;
    each_button(text, size, [&](char& c) { same = same && n < std::strlen(from) && c == from[n]; ++n; });
    if (!same || n != std::strlen(from)) return false;
    n = 0;
    each_button(text, size, [&](char& c) { c = to[n++]; });
    return true;
}

// The texts about a fight or the shortcuts (msg_mnu_tutorial_tips): the row's key, the buttons it names, and what they are by position.
// In 0x1fa6a41d the first A is one on the field.
struct Tip {
    uint32_t key;
    const char *game, *traded;
};
constexpr Tip kTips[] = {
    {0xa3c22769, "xyb", "yxa"}, {0x50608e62, "a", "b"},     {0x1fa6a41d, "aa", "ab"},   {0x63359976, "xyb", "yxa"}, {0xb51f21ed, "a", "b"},
    {0x46f27b23, "y", "x"},     {0xb5df1c0d, "xyb", "yxa"}, {0xfc5eef35, "a", "b"},     {0x39a4ae01, "a", "b"},     {0x70e8047f, "a", "b"},
    {0x27089957, "xyb", "yxa"}, {0x22d6569a, "a", "b"},     {0xb3b6e3db, "xyb", "yxa"}, {0x28f71f1d, "xyb", "yxa"}, {0xe74b81ae, "x", "y"},
    {0xdb2eade3, "y", "x"},     {0x24ac8436, "b", "a"},     {0x397200bd, "x", "y"},     {0x6e9ffd1b, "a", "b"},     {0x1d29270f, "xyb", "yxa"},
    {0x84f20047, "a", "b"},
};

// ---- the running game -----------------------------------------------------------------------------------------------------------

// By label in menus, by position in a fight: the setting is on, the layout is the Xbox one and the face buttons are a pad's. What names a
// fight's button on the screen asks this too, so it always names the one that works.
bool in_force();
void face_buttons_from(bool pad);       // the input poll: where a face button was pressed last, a pad or the keyboard
uint32_t held();                        // what is down on the player's pad, in the game's own words; the game's main thread only
void install(uint64_t main_base);
void tick();                            // the game's frame gate

}  // namespace xc3::combat_buttons
