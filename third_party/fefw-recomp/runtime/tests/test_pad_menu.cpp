// SPDX-License-Identifier: GPL-3.0-or-later
// The runtime F1 menu's controller mapping: physical button -> Switch button -> displayed glyph, including [pad] confirm_a,
// label_abxy and [padmap] remaps.
#include "test_framework.h"

#include "../src/gfx/play/pad_map.h"
#include "../src/gfx/play/prompt_resolve.h"
#include "nxrt/input.h"
#include "nxrt/platform.h"

NXTEST_GROUP(pad_menu)

using namespace nxrt::play;

namespace {

uint64_t button(Btn b) {
    switch (b) {
        case Btn::A: return nxrt::hid::btn(nxrt::hid::kBtnA);
        case Btn::B: return nxrt::hid::btn(nxrt::hid::kBtnB);
        case Btn::X: return nxrt::hid::btn(nxrt::hid::kBtnX);
        case Btn::Y: return nxrt::hid::btn(nxrt::hid::kBtnY);
        case Btn::L: return nxrt::hid::btn(nxrt::hid::kBtnL);
        case Btn::R: return nxrt::hid::btn(nxrt::hid::kBtnR);
        case Btn::Plus: return nxrt::hid::btn(nxrt::hid::kBtnPlus);
        default: return 0;
    }
}

// One physical source pressed on a stock SDL layout (A/B/X/Y labels on SOUTH/EAST/WEST/NORTH).
nxrt::platform::GamepadRaw raw_for(PadSrc src) {
    nxrt::platform::GamepadRaw raw;
    raw.face_label[0] = 0;
    raw.face_label[1] = 1;
    raw.face_label[2] = 2;
    raw.face_label[3] = 3;
    switch (src) {
        case PadSrc::South: raw.buttons = 1u << 0; break;
        case PadSrc::East: raw.buttons = 1u << 1; break;
        case PadSrc::West: raw.buttons = 1u << 2; break;
        case PadSrc::North: raw.buttons = 1u << 3; break;
        case PadSrc::LeftShoulder: raw.buttons = 1u << 9; break;
        case PadSrc::RightShoulder: raw.buttons = 1u << 10; break;
        case PadSrc::Start: raw.buttons = 1u << 6; break;
        case PadSrc::Back: raw.buttons = 1u << 4; break;
        case PadSrc::LeftTrigger: raw.axes[4] = 32767; break;
        case PadSrc::RightTrigger: raw.axes[5] = 32767; break;
        default: break;
    }
    return raw;
}

uint64_t menu_press(PadSrc src, const PadSettings& pad, bool non_switch_pad) {
    nxrt::hid::NpadInput in;
    map_pad(raw_for(src), pad, &in);
    return menu_buttons(in.buttons, pad, non_switch_pad);
}

struct Case {
    const char* name;
    PromptStyle style;
    PadSettings pad;
    bool non_switch_pad;
};

PadSettings tuned(bool label_abxy, bool confirm_a) {
    PadSettings p;
    p.label_abxy = label_abxy;
    p.confirm_a = confirm_a;
    return p;
}

}  // namespace

NXTEST(menu_buttons_confirm_a_only_swaps_non_switch_positional) {
    PadSettings off = tuned(false, false);
    PadSettings on = tuned(false, true);
    const uint64_t south = nxrt::hid::btn(nxrt::hid::kBtnB), east = nxrt::hid::btn(nxrt::hid::kBtnA);
    CHECK_EQ(menu_buttons(south, off, true), south);
    CHECK_EQ(menu_buttons(east, off, true), east);
    CHECK_EQ(menu_buttons(south, on, true), east);   // bottom now sends A
    CHECK_EQ(menu_buttons(east, on, true), south);   // right now sends B
    CHECK_EQ(menu_buttons(south, on, false), south); // a Switch pad keeps its layout
    CHECK_EQ(menu_buttons(menu_buttons(south, on, true), on, true), south);
    PadSettings labelled = tuned(true, true);
    CHECK_EQ(menu_buttons(south, labelled, true), south);   // label_abxy already puts A on the bottom
    CHECK_EQ(menu_buttons(east, labelled, true), east);
}

NXTEST(menu_glyphs_follow_physical_button_family) {
    const PadSettings xbox_default = tuned(false, false);
    const MenuGlyphs xb = menu_glyphs(PromptStyle::Xbox, xbox_default, true);
    CHECK(xb.confirm == PadGlyph::B);   // Xbox B (east) confirms in the positional layout
    CHECK(xb.back == PadGlyph::A);      // Xbox A (south) goes back
    CHECK(xb.reset == PadGlyph::X);
    CHECK(xb.restart == PadGlyph::Y);
    CHECK(xb.prev_tab == PadGlyph::LB);
    CHECK(xb.next_tab == PadGlyph::RB);
    CHECK(xb.quit == PadGlyph::Menu);

    const PadSettings xbox_a = tuned(false, true);
    const MenuGlyphs xa = menu_glyphs(PromptStyle::Xbox, xbox_a, true);
    CHECK(xa.confirm == PadGlyph::A);
    CHECK(xa.back == PadGlyph::B);
    CHECK(xa.reset == PadGlyph::X);
    CHECK(xa.restart == PadGlyph::Y);

    const PadSettings xbox_label = tuned(true, false);
    const MenuGlyphs xl = menu_glyphs(PromptStyle::Xbox, xbox_label, true);
    CHECK(xl.confirm == PadGlyph::A);
    CHECK(xl.back == PadGlyph::B);
    CHECK(xl.reset == PadGlyph::Y);
    CHECK(xl.restart == PadGlyph::X);

    const MenuGlyphs ps = menu_glyphs(PromptStyle::PlayStation, xbox_default, true);
    CHECK(ps.confirm == PadGlyph::Circle);
    CHECK(ps.back == PadGlyph::Cross);
    CHECK(ps.reset == PadGlyph::Square);
    CHECK(ps.restart == PadGlyph::Triangle);
    CHECK(ps.prev_tab == PadGlyph::L1);
    CHECK(ps.next_tab == PadGlyph::R1);

    const MenuGlyphs psa = menu_glyphs(PromptStyle::PlayStation, xbox_a, true);
    CHECK(psa.confirm == PadGlyph::Cross);
    CHECK(psa.back == PadGlyph::Circle);

    const MenuGlyphs sw = menu_glyphs(PromptStyle::Switch, xbox_a, false);
    CHECK(sw.confirm == PadGlyph::A);
    CHECK(sw.back == PadGlyph::B);
    CHECK(sw.reset == PadGlyph::Y);
    CHECK(sw.restart == PadGlyph::X);
    CHECK(sw.prev_tab == PadGlyph::L);
    CHECK(sw.next_tab == PadGlyph::R);
    CHECK(sw.quit == PadGlyph::Plus);
}

NXTEST(padmap_remap_drives_both_action_and_glyph) {
    PadSettings pad;
    pad.remap[static_cast<int>(PadSrc::South)] = nxrt::hid::btn(nxrt::hid::kBtnA);
    pad.remap[static_cast<int>(PadSrc::North)] = 0;   // no button presses Switch X
    CHECK_EQ(menu_press(PadSrc::South, pad, true), nxrt::hid::btn(nxrt::hid::kBtnA));
    const MenuGlyphs g = menu_glyphs(PromptStyle::Xbox, pad, true);
    CHECK(g.confirm == PadGlyph::A);
    CHECK(g.restart == PadGlyph::None);               // Switch X has no source now
    PadSrc src = PadSrc::South;
    CHECK(menu_source_for_button(pad, true, Btn::A, &src));
    CHECK(src == PadSrc::South);
    CHECK(!menu_source_for_button(pad, true, Btn::X, &src));
}

NXTEST(every_glyph_action_matches_its_physical_press) {
    const Case cases[] = {
        {"xbox positional", PromptStyle::Xbox, tuned(false, false), true},
        {"xbox confirm_a", PromptStyle::Xbox, tuned(false, true), true},
        {"xbox by label", PromptStyle::Xbox, tuned(true, false), true},
        {"switch pad", PromptStyle::Switch, tuned(false, true), false},
        {"playstation positional", PromptStyle::PlayStation, tuned(false, false), true},
        {"playstation confirm_a", PromptStyle::PlayStation, tuned(false, true), true},
    };
    const std::pair<Btn, PadGlyph MenuGlyphs::*> rows[] = {
        {Btn::A, &MenuGlyphs::confirm}, {Btn::B, &MenuGlyphs::back}, {Btn::Y, &MenuGlyphs::reset},
        {Btn::X, &MenuGlyphs::restart}, {Btn::L, &MenuGlyphs::prev_tab}, {Btn::R, &MenuGlyphs::next_tab},
        {Btn::Plus, &MenuGlyphs::quit},
    };
    for (const Case& c : cases) {
        const MenuGlyphs glyphs = menu_glyphs(c.style, c.pad, c.non_switch_pad);
        for (const auto& [act, field] : rows) {
            PadSrc src = PadSrc::South;
            REQUIRE(menu_source_for_button(c.pad, c.non_switch_pad, act, &src));
            CHECK_EQ(menu_press(src, c.pad, c.non_switch_pad) & button(act), button(act));
            CHECK(glyphs.*field != PadGlyph::None);
        }
    }
}

NXTEST(confirm_a_swaps_the_physical_press_for_confirm_and_back) {
    PadSettings a = tuned(false, true);
    // With confirm_a, the Xbox bottom (A / South) confirms and the right (B / East) goes back.
    CHECK_EQ(menu_press(PadSrc::South, a, true), nxrt::hid::btn(nxrt::hid::kBtnA));
    CHECK_EQ(menu_press(PadSrc::East, a, true), nxrt::hid::btn(nxrt::hid::kBtnB));
    // Without it the positional mapping keeps the right button as confirm.
    PadSettings off = tuned(false, false);
    CHECK_EQ(menu_press(PadSrc::South, off, true), nxrt::hid::btn(nxrt::hid::kBtnB));
    CHECK_EQ(menu_press(PadSrc::East, off, true), nxrt::hid::btn(nxrt::hid::kBtnA));
}

NXTEST(switch_letters_on_another_pad_mean_the_switch_button) {
    for (const PadSettings& pad : {tuned(false, false), tuned(false, true), tuned(true, false)})
        for (PromptStyle style : {PromptStyle::Switch, PromptStyle::Keyboard}) {
            const MenuGlyphs g = menu_glyphs(style, pad, true);
            CHECK(g.confirm == PadGlyph::A);
            CHECK(g.back == PadGlyph::B);
            CHECK(g.restart == PadGlyph::X);
            CHECK(g.reset == PadGlyph::Y);
            CHECK(g.quit == PadGlyph::Plus);
        }
}

NXTEST(a_button_is_called_what_the_pad_in_use_has_printed_on_it) {
    const int none = -1, other = 0, xbox = 1, playstation = 2, switch_pad = 3;
    const auto word = [](PromptStyle style, bool by_label, int kind, Btn b) { return std::string(external_button_word(style, by_label, kind, b)); };
    CHECK_EQ(word(PromptStyle::Auto, false, xbox, Btn::X), std::string("Y"));             // by position: the top button
    CHECK_EQ(word(PromptStyle::Auto, false, xbox, Btn::A), std::string("B"));
    CHECK_EQ(word(PromptStyle::Auto, false, other, Btn::A), std::string("B"));
    CHECK_EQ(word(PromptStyle::Auto, true, xbox, Btn::X), std::string("X"));              // by label: the one marked so
    CHECK_EQ(word(PromptStyle::Auto, true, xbox, Btn::A), std::string("A"));
    CHECK_EQ(word(PromptStyle::Auto, false, playstation, Btn::X), std::string("Triangle"));
    CHECK_EQ(word(PromptStyle::Auto, true, playstation, Btn::A), std::string("Cross"));
    CHECK_EQ(word(PromptStyle::Auto, false, xbox, Btn::ZL), std::string("LT"));
    CHECK_EQ(word(PromptStyle::Auto, false, playstation, Btn::R), std::string("R1"));
    for (const int kind : {none, switch_pad})
        for (const bool by_label : {false, true}) {
            CHECK_EQ(word(PromptStyle::Auto, by_label, kind, Btn::X), std::string("X"));
            CHECK_EQ(word(PromptStyle::Auto, by_label, kind, Btn::ZR), std::string("ZR"));
        }
    CHECK_EQ(word(PromptStyle::Xbox, false, playstation, Btn::B), std::string("A"));      // the chosen icons
    CHECK_EQ(word(PromptStyle::Switch, false, xbox, Btn::B), std::string("B"));
}

NXTEST(a_game_that_reads_the_pad_itself_gets_the_glyphs_of_that_pad) {
    const int other = 0, xbox = 1, playstation = 2, switch_pad = 3;
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, false), xbox).confirm == PadGlyph::B);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, false), other).confirm == PadGlyph::B);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, true), xbox).confirm == PadGlyph::A);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(true, false), xbox).confirm == PadGlyph::A);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, false), playstation).confirm == PadGlyph::Circle);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, true), playstation).back == PadGlyph::Circle);
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, true), switch_pad).confirm == PadGlyph::A);   // confirm_a leaves it alone
    CHECK(external_menu_glyphs(PromptStyle::Auto, tuned(false, false), -1).confirm == PadGlyph::A);
    CHECK(external_menu_glyphs(PromptStyle::Xbox, tuned(false, false), playstation).confirm == PadGlyph::B);  // the chosen icons
    PadSettings mapped = tuned(false, false);
    mapped.remap[static_cast<int>(PadSrc::North)] = nxrt::hid::btn(nxrt::hid::kBtnA);                         // such a game does not read [padmap]
    CHECK(external_menu_glyphs(PromptStyle::Auto, mapped, xbox).confirm == PadGlyph::B);
}
