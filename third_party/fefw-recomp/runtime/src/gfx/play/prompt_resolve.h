// SPDX-License-Identifier: GPL-3.0-or-later
// Button prompts (S17): which icon of the prompt pack stands in for each of the game's own button icons. Pure functions, no
// game memory and no graphics; prompts.cpp does the texture side.
//
// A game draws its prompts ("PRESS (A) TO START", the footer of the menus, tutorial texts) with small textures, one per Switch button glyph
// (Icon below). Which textures those are, and how to find them in the game's files, is the game's (PromptGame, nxrt/game.h Info::prompts).
// Metroid Prime Remastered: 19 small BC7 textures TXTR_ButtonA ... TXTR_DPadIdle and the two stick icons in GuiSysMP1.pak and
// PreloadFrontEndMPT.pak (games/mpr/mpr_prompts.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "play_types.h"

namespace nxrt::play {

// The physical button an icon shows. None: the icon is not a button of the Switch pad (the stick icons).
enum class Btn : uint8_t { A, B, X, Y, L, R, ZL, ZR, Plus, Minus, DPad, None, kCount };

// The game's icon textures. The "Pressed" ones are the gold highlighted twins the game draws while the button is held.
enum class Icon : uint8_t {
    A, APressed, B, BPressed, X, Y, L, R, RPressed, ZL, ZLPressed, ZR, ZRPressed, Plus, PlusPressed, Minus, DPad, LStick, RStick,
    kCount
};
constexpr int kIconCount = static_cast<int>(Icon::kCount);

// ---- the game's side -----------------------------------------------------------------------------------------------------------------
struct PromptIcon {
    Btn btn;
    bool pressed;
    const char* asset;          // the texture's name in the game's files (logs): "TXTR_ButtonA"
    const char* uuid;           // its asset id there, canonical lower-case text
    const char* pak;            // the archive under the RomFS folder: "Preload/MPR1/GuiSysMP1.pak"
    const char* front_uuid;     // a second copy of the icon (Metroid: the front end's own, in front_pak), or nullptr
};
struct PromptGame {
    const PromptIcon* icons = nullptr;   // kIconCount entries in Icon order
    const char* front_pak = "";          // the archive of the second copies
    uint32_t icon_size = 0;              // width = height of the icon textures in pixels (single level)
    bool upside_down = false;            // the game stores its UI textures bottom row first (the pack's upright icon goes in with its rows reversed)
    // Reads every icon texture (both copies) from the game files under `romfs` and calls found() with each one's tiled bytes, as the game uploads
    // them. Returns how many were found.
    int (*scan)(const std::string& romfs, void (*found)(void* user, Icon icon, const uint8_t* tiled, size_t size), void* user) = nullptr;
};
const PromptGame* prompt_game();        // the registered game's, or nullptr (then the game's own icons stay)

Btn icon_button(Icon i);                // Btn::None without a game
bool icon_pressed(Icon i);
const char* icon_asset_name(Icon i);    // "" without a game
const char* icon_asset_uuid(Icon i);
const char* icon_pak_file(Icon i);
const char* icon_front_uuid(Icon i);    // nullptr when the icon has no second copy

struct ResolveIn {
    PromptStyle style = PromptStyle::Switch;   // never Auto: the caller resolves Auto first
    bool label_abxy = false;                   // [pad] label_abxy: by position (false, the default since issue 14) or by the printed label (true)
    Ctx ctx = Ctx::Menu;                       // where the player is
    const Settings* settings = nullptr;        // bindings (keyboard style) and the pad remap (pad styles); null: the built-in mapping
};

// The name of the prompt pack entry that replaces the game's icon: "xbox/a", "ps/cross", "kbm/space", with "_pressed" appended for a
// pressed icon. Pad styles show the physical button that presses the Switch button, following settings->pad.remap. Empty: keep the
// game's own icon (Switch style, a keyboard style button no input is bound to, or a pad style where nothing presses the button or the
// pad source is a stick click or the d-pad).
// The stick icons (LStick, RStick) are the map's controls: keyboard style on the map shows the mouse buttons that drive it (left button
// rotates, middle button moves; kbm/mouse1 and kbm/mouse2). Every other style and context keeps the game's own stick icon.
std::string resolve_icon(const ResolveIn& in, Icon icon);

// Keyboard and mouse: the input that presses this Switch button in the given context, following the bindings of the settings.
// Looks at actions whose [switch] output is exactly that button (confirm and back before the raw btn_ actions), in the bindings that
// apply in ctx (a binding of the context beats the `all` layer for the same input), then in the other contexts. False: nothing is bound.
// Which binding a prompt should name when a button has several. The file order is whatever the player happened to bind first (the
// settings page appends), so a label asks for the most readable binding instead:
//   kLabelFileOrder - the first binding that applies (the icon pack path: unchanged behaviour);
//   kLabelKeyFirst  - a digit key ("1".."9"), then any other key, then the mouse. The number row is where a four-button diamond
//                     naturally lands on a keyboard, and a short glyph reads better than "LMB";
//   kLabelMouseFirst- a mouse button, then the same order as kLabelKeyFirst. For the confirm/cancel pair, where a PC player looks for
//                     a left and a right mouse button rather than a letter.
enum LabelPrefer : int { kLabelFileOrder = 0, kLabelKeyFirst = 1, kLabelMouseFirst = 2 };
bool input_for_button(const Settings& s, Ctx ctx, Btn b, InputId* out, LabelPrefer prefer = kLabelFileOrder);

// The input bound to an action in the given context: the first key that applies, then any other input (mouse, wheel). This is the
// axis side of input_for_button: a stick or a d-pad is not a button, so a prompt for one has to name the key that drives it.
bool input_for_act(const Settings& s, Ctx ctx, Act act, InputId* out);

// True when a wheel notch drives this action in the given context. A wheel moves an axis as one control, so a prompt for that axis should
// name the wheel rather than the two keys that also happen to be bound to its two sides - and input_for_act() cannot answer this, because
// it prefers a key and would never reach the wheel.
bool act_has_wheel_binding(const Settings& s, Ctx ctx, Act act);

// Pack entry name of an input: "kbm/w", "kbm/left ctrl", "kbm/mouse1", "kbm/wheelup".
std::string kbm_pack_name(const InputId& id);

// A short label for an input, for games that draw their own prompt glyphs instead of the pack (XC2): "E", "SPC", "ENT", "CTL",
// "LMB", "RMB", "WUP", "WDN", "F1". Uppercase letters and digits only, at most three of them, so it fits a small badge; "" for
// an input that has no name.
std::string kbm_short_label(const InputId& id);

// Pad styles (Xbox, PlayStation): the pack entry of the physical button that presses Switch button b ("ps/cross", "xbox/lb"), following the
// pad remap and the label question, as resolve_icon does for an icon. "" when nothing presses it or the source has no icon (a stick click).
// For games that draw their own prompt glyphs instead of PromptGame's textures (Fortune's Weave: font glyphs, games/fefw/fefw_prompts.cpp).
std::string pad_button_name(PromptStyle style, const PadSettings& pad, bool label_abxy, Btn b);

// ---- the runtime F1 menu's controller legend ---------------------------------------------------------------
enum class PadGlyph : uint8_t { None, A, B, X, Y, Cross, Circle, Square, Triangle, LB, RB, L1, R1, L, R, Plus, Menu };
struct MenuGlyphs {
    PadGlyph confirm = PadGlyph::A, back = PadGlyph::B, reset = PadGlyph::Y, restart = PadGlyph::X;
    PadGlyph prev_tab = PadGlyph::L, next_tab = PadGlyph::R, quit = PadGlyph::Plus;
};

// Applies the menu-context A/B swap of [pad] confirm_a to Switch button bits after map_pad(). It is only for a non-Nintendo pad
// whose layout is positional (label_abxy off); the on-screen keyboard, the old F1 window and the side panel all read the same bits.
uint64_t menu_buttons(uint64_t buttons, const PadSettings& pad, bool non_switch_pad);

// The physical source that presses Switch button b in a runtime menu after the pad remap, label_abxy and confirm_a, with the same
// priority as pad_button_name(). False when no source presses it (for example a button remapped to none).
bool menu_source_for_button(const PadSettings& pad, bool non_switch_pad, Btn b, PadSrc* out);

// The symbols the runtime F1 menus draw for their own actions, matching the physical button that menu_buttons() lets through:
// Confirm, Back, Reset/Default, Restart, previous/next tab and Quit. style is the effective (never Auto) prompt style; Keyboard and
// Switch use the Switch letters: on a Switch pad those printed on it, on any other pad A for confirm and B for back wherever they are, as
// the game's own pictures have them. A missing source gives PadGlyph::None.
MenuGlyphs menu_glyphs(PromptStyle style, const PadSettings& pad, bool non_switch_pad);

// The same for a game module that reads the pads itself (LivePadConfig::external_pad): no frame hook works out the effective style there,
// so it comes from the chosen one and the kind of the pad in use (input::PadKind, -1 none), and [padmap] does not reach that module.
MenuGlyphs external_menu_glyphs(PromptStyle chosen, PadSettings pad, int pad_kind);

// What is printed on the button that presses Switch button b in a fight, in words, for such a module: by position or by label, without
// the swap of confirm_a, which fights do not have. "X" can be "Y" on an Xbox pad and "Triangle" on a PlayStation one. "" without a name.
const char* external_button_word(PromptStyle chosen, bool label_abxy, int pad_kind, Btn b);

// Which style "auto" shows: keyboard and mouse once the last input came from them, else the kind of the pad used last.
// Pad kinds are input::PadKind values: 0 other, 1 Xbox, 2 PlayStation, 3 Switch. connected_pad_kind is -1 without a pad. Before any
// input: the first pad if one is connected, else the keyboard.
enum class LastDevice : uint8_t { None, KeyboardMouse, Pad };
PromptStyle auto_style(LastDevice last, int last_pad_kind, int connected_pad_kind);

}  // namespace nxrt::play
