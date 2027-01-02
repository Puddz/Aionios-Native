// SPDX-License-Identifier: GPL-3.0-or-later
#include "prompt_resolve.h"
#include "nxrt/host_device.h"

#include <SDL3/SDL_scancode.h>

#include <cctype>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "nxrt/game.h"
#include "nxrt/input_source.h"
#include "play/pad_map.h"

namespace nxrt::play {

namespace {

std::string lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The Switch button bit an icon stands for; the d-pad icon stands for "up" (any direction will do for the glyph of the whole cross).
uint64_t button_bit(Btn b) {
    using namespace hid;
    switch (b) {
        case Btn::A: return btn(kBtnA);
        case Btn::B: return btn(kBtnB);
        case Btn::X: return btn(kBtnX);
        case Btn::Y: return btn(kBtnY);
        case Btn::L: return btn(kBtnL);
        case Btn::R: return btn(kBtnR);
        case Btn::ZL: return btn(kBtnZL);
        case Btn::ZR: return btn(kBtnZR);
        case Btn::Plus: return btn(kBtnPlus);
        case Btn::Minus: return btn(kBtnMinus);
        case Btn::DPad: return btn(kBtnUp);
        default: return 0;
    }
}

// The pad source that presses Switch button `bit`, in this order: the lowest source whose remap is exactly that bit; the lowest source
// with a remap that contains it; the source whose built-in button it is, if that source is not remapped. False: nothing presses it.
bool source_for_button(const PadSettings& pad, bool label_abxy, uint64_t bit, PadSrc* out) {
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] == bit) {
            *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] != kPadDefault && (pad.remap[i] & bit)) {
            *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] == kPadDefault && pad_default_buttons(static_cast<PadSrc>(i), label_abxy) == bit) {
            *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    return false;
}

// Pad icons: the Xbox or PlayStation button that presses the Switch button. The icon names the physical button (South is the Xbox A,
// cross), so it is the same whatever the label question says; the label question only decides which source a Switch button comes from.
// Stick clicks and the d-pad have no icon of their own here: "" (the game keeps its icon). The d-pad icon is always the d-pad.
const char* pad_name(PromptStyle style, const PadSettings& pad, bool label_abxy, Btn b) {
    const bool xbox = style == PromptStyle::Xbox;
    if (b == Btn::DPad) return xbox ? "xbox/dpad" : "ps/dpad";
    PadSrc src = PadSrc::South;
    if (!source_for_button(pad, label_abxy, button_bit(b), &src)) return "";
    // Indexed by PadSrc: the four face buttons, the shoulders, the triggers, Start, Back; the sticks and the d-pad have no icon.
    static const char* const kXbox[kPadSrcCount] = {
        "xbox/a", "xbox/b", "xbox/x", "xbox/y", "xbox/lb", "xbox/rb", "xbox/lt", "xbox/rt", "xbox/menu", "xbox/view",
        "", "", "", "", "", "",
    };
    static const char* const kPs[kPadSrcCount] = {
        "ps/cross", "ps/circle", "ps/square", "ps/triangle", "ps/l1", "ps/r1", "ps/l2", "ps/r2", "ps/options", "ps/create",
        "", "", "", "", "", "",
    };
    return (xbox ? kXbox : kPs)[static_cast<int>(src)];
}

// Does binding b apply in context c? A binding of c applies; an `all` binding applies unless the same input has a binding of c itself.
bool binding_applies(const Settings& s, const Binding& b, Ctx c) {
    if (b.act == Act::None) return false;
    if (c == Ctx::All) return b.ctx == Ctx::All;
    if (b.ctx == c) return true;
    if (b.ctx != Ctx::All) return false;
    for (const Binding& o : s.bindings)
        if (o.ctx == c && o.in == b.in) return false;
    return true;
}

}  // namespace

const PromptGame* prompt_game() { return game::info().prompts; }

namespace {
const PromptIcon* icon_of(Icon i) {
    const PromptGame* g = prompt_game();
    return g && g->icons ? &g->icons[static_cast<int>(i)] : nullptr;
}
}  // namespace

Btn icon_button(Icon i) { const PromptIcon* p = icon_of(i); return p ? p->btn : Btn::None; }
bool icon_pressed(Icon i) { const PromptIcon* p = icon_of(i); return p && p->pressed; }
const char* icon_asset_name(Icon i) { const PromptIcon* p = icon_of(i); return p ? p->asset : ""; }
const char* icon_asset_uuid(Icon i) { const PromptIcon* p = icon_of(i); return p ? p->uuid : ""; }
const char* icon_pak_file(Icon i) { const PromptIcon* p = icon_of(i); return p ? p->pak : ""; }
const char* icon_front_uuid(Icon i) { const PromptIcon* p = icon_of(i); return p ? p->front_uuid : nullptr; }

bool input_for_act(const Settings& s, Ctx ctx, Act act, InputId* out) {
    if (act == Act::None) return false;
    const Ctx order[] = {ctx, Ctx::Play, Ctx::Menu, Ctx::Alt, Ctx::Map, Ctx::Inspect, Ctx::All};
    // Within one context a binding written for that context beats an `all` one that also applies. File order must not decide: a
    // [bindings.menu] entry would otherwise only win when it happens to be written before the [bindings.all] one, which is exactly
    // how A/D lost to Z/C.
    for (int pass = 0; pass < 2; ++pass)
        for (Ctx c : order)
            for (int layer = 0; layer < 2; ++layer)
                for (const Binding& bd : s.bindings) {
                    if (bd.act != act || !binding_applies(s, bd, c)) continue;
                    if (layer == 0 ? bd.ctx != c : bd.ctx == c) continue;
                    if (bd.in.kind == InKind::Pad || (pass == 0 && bd.in.kind != InKind::Key)) continue;   // a badge for a key or the mouse
                    *out = bd.in;
                    return true;
                }
    return false;
}

bool act_has_wheel_binding(const Settings& s, Ctx ctx, Act act) {
    if (act == Act::None) return false;
    const Ctx order[] = {ctx, Ctx::Play, Ctx::Menu, Ctx::Alt, Ctx::Map, Ctx::Inspect, Ctx::All};
    for (Ctx c : order)
        for (const Binding& bd : s.bindings)
            if (bd.act == act && bd.in.kind == InKind::Wheel && binding_applies(s, bd, c)) return true;
    return false;
}

std::string kbm_pack_name(const InputId& id) {
    const std::string n = lower_ascii(input_name(id));
    return n.empty() ? std::string() : "kbm/" + n;
}

std::string kbm_short_label(const InputId& id) {
    const std::string key = lower_ascii(input_name(id));
    if (key.empty()) return {};
    // The names SDL and input_name() produce, cut down to what a badge can show. Only capital letters and digits, so a game that
    // draws these with a stroke font needs no other shapes.
    static const std::pair<const char*, const char*> kNames[] = {
        {"return", "ENT"},     {"keypad enter", "ENT"}, {"space", "SPC"},      {"left shift", "SHF"},  {"right shift", "SHF"},
        {"tab", "TAB"},        {"backspace", "BSP"},    {"escape", "ESC"},     {"left ctrl", "CTL"},   {"right ctrl", "CTL"},
        {"left alt", "ALT"},   {"right alt", "ALT"},    {"delete", "DEL"},     {"insert", "INS"},      {"home", "HOM"},
        {"end", "END"},        {"page up", "PGU"},      {"page down", "PGD"},  {"caps lock", "CAP"},   {"print screen", "PRT"},
        {"mouse1", "LMB"},     {"mouse2", "MMB"},       {"mouse3", "RMB"},     {"mouse4", "M4"},       {"mouse5", "M5"},
        {"wheelup", "WUP"},    {"wheeldown", "WDN"},
    };
    for (const auto& n : kNames)
        if (key == n.first) return n.second;
    if (key.size() == 1 && std::isalnum(static_cast<unsigned char>(key[0]))) return std::string(1, static_cast<char>(std::toupper(key[0])));
    if (key.size() <= 3 && key[0] == 'f' && key.size() > 1) {   // f1 .. f24
        bool digits = true;
        for (size_t i = 1; i < key.size(); ++i) digits &= std::isdigit(static_cast<unsigned char>(key[i])) != 0;
        if (digits) return "F" + key.substr(1);
    }
    std::string out;
    for (char c : key)
        if (std::isalnum(static_cast<unsigned char>(c)) && out.size() < 3) out += static_cast<char>(std::toupper(c));
    return out;
}

std::string pad_button_name(PromptStyle style, const PadSettings& pad, bool label_abxy, Btn b) {
    if (style != PromptStyle::Xbox && style != PromptStyle::PlayStation) return {};
    return pad_name(style, pad, label_abxy, b);
}

namespace {

uint64_t swap_ab_bits(uint64_t bits, bool swap) {
    if (!swap) return bits;
    const uint64_t a = hid::btn(hid::kBtnA), b = hid::btn(hid::kBtnB);
    if (!!(bits & a) == !!(bits & b)) return bits;
    return bits ^ a ^ b;
}

bool menu_swap(const PadSettings& pad, bool non_switch_pad) {
    return !pad.label_abxy && pad.confirm_a && non_switch_pad;
}

PadGlyph glyph_of(PromptStyle style, PadSrc src) {
    const bool ps = style == PromptStyle::PlayStation;
    switch (src) {
        case PadSrc::South: return ps ? PadGlyph::Cross : style == PromptStyle::Xbox ? PadGlyph::A : PadGlyph::B;
        case PadSrc::East: return ps ? PadGlyph::Circle : style == PromptStyle::Xbox ? PadGlyph::B : PadGlyph::A;
        case PadSrc::West: return ps ? PadGlyph::Square : style == PromptStyle::Xbox ? PadGlyph::X : PadGlyph::Y;
        case PadSrc::North: return ps ? PadGlyph::Triangle : style == PromptStyle::Xbox ? PadGlyph::Y : PadGlyph::X;
        case PadSrc::LeftShoulder: return style == PromptStyle::Xbox ? PadGlyph::LB : ps ? PadGlyph::L1 : PadGlyph::L;
        case PadSrc::RightShoulder: return style == PromptStyle::Xbox ? PadGlyph::RB : ps ? PadGlyph::R1 : PadGlyph::R;
        case PadSrc::Start: return style == PromptStyle::Switch || style == PromptStyle::Keyboard ? PadGlyph::Plus : PadGlyph::Menu;
        default: return PadGlyph::None;
    }
}

PadGlyph glyph_for(PromptStyle style, const PadSettings& pad, bool non_switch_pad, Btn b) {
    PadSrc src = PadSrc::South;
    if (!menu_source_for_button(pad, non_switch_pad, b, &src)) return PadGlyph::None;
    if ((style == PromptStyle::Switch || style == PromptStyle::Keyboard) && non_switch_pad && pad.remap[static_cast<int>(src)] == kPadDefault) {
        switch (b) {        // these letters are not on the pad: they mean the Switch button, not a place
            case Btn::A: return PadGlyph::A;
            case Btn::B: return PadGlyph::B;
            case Btn::X: return PadGlyph::X;
            case Btn::Y: return PadGlyph::Y;
            default: break;
        }
    }
    return glyph_of(style, src);
}

}  // namespace

uint64_t menu_buttons(uint64_t buttons, const PadSettings& pad, bool non_switch_pad) {
    return swap_ab_bits(buttons, menu_swap(pad, non_switch_pad));
}

bool menu_source_for_button(const PadSettings& pad, bool non_switch_pad, Btn b, PadSrc* out) {
    const uint64_t bit = button_bit(b);
    if (!bit) return false;
    const bool swap = menu_swap(pad, non_switch_pad);
    // Keep pad_button_name()'s priority: an exact remap, a remap containing the bit, then the built-in mapping.
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] == kPadDefault) continue;
        if (swap_ab_bits(pad.remap[i], swap) == bit) {
            if (out) *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] == kPadDefault) continue;
        if (swap_ab_bits(pad.remap[i], swap) & bit) {
            if (out) *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    for (int i = 0; i < kPadSrcCount; ++i) {
        if (pad.remap[i] != kPadDefault) continue;
        if (swap_ab_bits(pad_default_buttons(static_cast<PadSrc>(i), pad.label_abxy), swap) == bit) {
            if (out) *out = static_cast<PadSrc>(i);
            return true;
        }
    }
    return false;
}

MenuGlyphs menu_glyphs(PromptStyle style, const PadSettings& pad, bool non_switch_pad) {
    MenuGlyphs g;
    if (style == PromptStyle::Auto) style = PromptStyle::Switch;   // callers resolve Auto; the panel has no pad kind of its own
    g.confirm = glyph_for(style, pad, non_switch_pad, Btn::A);
    g.back = glyph_for(style, pad, non_switch_pad, Btn::B);
    g.reset = glyph_for(style, pad, non_switch_pad, Btn::Y);
    g.restart = glyph_for(style, pad, non_switch_pad, Btn::X);
    g.prev_tab = glyph_for(style, pad, non_switch_pad, Btn::L);
    g.next_tab = glyph_for(style, pad, non_switch_pad, Btn::R);
    g.quit = glyph_for(style, pad, non_switch_pad, Btn::Plus);
    return g;
}

MenuGlyphs external_menu_glyphs(PromptStyle chosen, PadSettings pad, int pad_kind) {
    for (uint64_t& r : pad.remap) r = kPadDefault;
    if (chosen == PromptStyle::Auto) chosen = pad_kind < 0 ? PromptStyle::Switch : auto_style(LastDevice::Pad, pad_kind, pad_kind);
    return menu_glyphs(chosen, pad, pad_kind != 3);      // 3: input::PadKind::Switch
}

const char* external_button_word(PromptStyle chosen, bool label_abxy, int pad_kind, Btn b) {
    // In PadSrc's order: the face buttons from the bottom one on, the shoulders, the triggers, Start, Back.
    static constexpr const char* kXbox[] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Menu", "View"};
    static constexpr const char* kPs[] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2", "Options", "Create"};
    if (chosen == PromptStyle::Auto) chosen = pad_kind < 0 ? PromptStyle::Switch : auto_style(LastDevice::Pad, pad_kind, pad_kind);
    if (chosen != PromptStyle::Xbox && chosen != PromptStyle::PlayStation) {
        switch (b) {
            case Btn::A: return "A";
            case Btn::B: return "B";
            case Btn::X: return "X";
            case Btn::Y: return "Y";
            case Btn::L: return "L";
            case Btn::R: return "R";
            case Btn::ZL: return "ZL";
            case Btn::ZR: return "ZR";
            case Btn::Plus: return "+";
            case Btn::Minus: return "-";
            default: return "";
        }
    }
    const uint64_t bit = button_bit(b);
    for (int i = 0; bit && i < static_cast<int>(std::size(kXbox)); ++i)
        if (pad_default_buttons(static_cast<PadSrc>(i), label_abxy) == bit) return (chosen == PromptStyle::Xbox ? kXbox : kPs)[i];
    return "";
}

bool input_for_button(const Settings& s, Ctx ctx, Btn b, InputId* out, LabelPrefer prefer) {
    const uint64_t bit = button_bit(b);
    if (!bit) return false;
    // actions that do exactly this button: the named game actions first, the raw btn_ ones last
    std::vector<Act> cands;
    for (int pass = 0; pass < 2; ++pass)
        for (int a = 1; a < kActCount; ++a) {
            const bool raw = a >= static_cast<int>(Act::BtnA);
            if ((pass == 0) == raw) continue;
            const Output& o = s.out[a];
            if (o.buttons == bit && o.lx == 0 && o.ly == 0 && o.rx == 0 && o.ry == 0) cands.push_back(static_cast<Act>(a));
        }
    // the current context first, then the others (a menu button is still worth showing while playing)
    const Ctx order[] = {ctx, Ctx::Menu, Ctx::Play, Ctx::Alt, Ctx::Map, Ctx::Inspect, Ctx::All};
    // pass 0: a digit key (the number row, where a four-button diamond lands on a keyboard); 1: any other key; 2: anything, mouse
    // buttons and the wheel included.
    auto find = [&](int pass) {
        for (Ctx c : order)
            for (Act a : cands)
                for (int layer = 0; layer < 2; ++layer)   // a binding of this context beats an all one (see input_for_act)
                    for (const Binding& bd : s.bindings) {
                        if (bd.act != a || bd.in.kind == InKind::Pad || !binding_applies(s, bd, c)) continue;
                        if (layer == 0 ? bd.ctx != c : bd.ctx == c) continue;
                        const bool key = bd.in.kind == InKind::Key;
                        const bool digit = key && bd.in.code >= SDL_SCANCODE_1 && bd.in.code <= SDL_SCANCODE_9;
                        // pass 0 is the most wanted kind for this preference, pass 1 the fallback, pass 2 anything.
                        if (pass == 0) {
                            if (prefer == kLabelMouseFirst ? bd.in.kind != InKind::Mouse : !digit) continue;
                        } else if (pass == 1 && !key && !(prefer == kLabelMouseFirst && bd.in.kind == InKind::Mouse)) {
                            continue;
                        }
                        *out = bd.in;
                        return true;
                    }
        return false;
    };
    if (prefer != kLabelFileOrder && (find(0) || find(1))) return true;
    return find(2);
}

std::string resolve_icon(const ResolveIn& in, Icon icon) {
    // The map's stick icons: the mouse buttons that drive the map (left drag rotates, middle drag moves). Only keyboard style on the map.
    if (icon == Icon::LStick || icon == Icon::RStick) {
        if (in.style != PromptStyle::Keyboard || in.ctx != Ctx::Map) return {};
        return icon == Icon::LStick ? "kbm/mouse1" : "kbm/mouse2";
    }
    const Btn b = icon_button(icon);
    const PadSettings no_pad{};
    const PadSettings& pad = in.settings ? in.settings->pad : no_pad;
    std::string base;
    switch (in.style) {
        case PromptStyle::Xbox:
        case PromptStyle::PlayStation:
            base = pad_name(in.style, pad, in.label_abxy, b);
            break;
        case PromptStyle::Keyboard: {
            if (!in.settings) return {};
            InputId id;
            if (!input_for_button(*in.settings, in.ctx, b, &id)) return {};
            base = kbm_pack_name(id);
            break;
        }
        default:
            return {};
    }
    if (base.empty()) return {};
    return icon_pressed(icon) ? base + "_pressed" : base;
}

PromptStyle auto_style(LastDevice last, int last_pad_kind, int connected_pad_kind) {
    auto from_kind = [](int k) {
        switch (k) {
            case 2: return PromptStyle::PlayStation;
            case 3: return PromptStyle::Switch;
            default: return PromptStyle::Xbox;     // Xbox pads and every pad that is neither a PlayStation nor a Switch pad
        }
    };
    // A handheld is played with its own controls: its trackpad, touchscreen and on-screen keyboard reach the game as mouse and keyboard
    // input, which would switch the prompts to keyboard keys (the title screen showed Enter for A on a Legion Go S). There the built-in
    // pad (Xbox layout) decides; [prompts] style keyboard still shows keys.
    if (host_is_handheld()) return last == LastDevice::Pad ? from_kind(last_pad_kind) : connected_pad_kind >= 0 ? from_kind(connected_pad_kind) : PromptStyle::Xbox;
    switch (last) {
        case LastDevice::KeyboardMouse: return PromptStyle::Keyboard;
        case LastDevice::Pad: return from_kind(last_pad_kind);
        default: return connected_pad_kind >= 0 ? from_kind(connected_pad_kind) : PromptStyle::Keyboard;
    }
}

}  // namespace nxrt::play
