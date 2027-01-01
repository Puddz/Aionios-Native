// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode: the HUD editor (GitHub issue #12). It takes the place of the settings window: a frame over every part of the game's HUD
// that can be moved (nxrt/hud_parts.h), dragged with the mouse or walked with the keyboard or a pad, and a small window with the
// numbers. What the player does shows in the game at once and is written to nxrt.ini when a drag or a key ends
// ([xc3] hud_layout, hud_custom).
#pragma once
#include <string>

#include "play/prompt_resolve.h"

namespace nxrt::gfx {
class Overlay;
}

namespace nxrt::play {

bool hud_edit_available();                          // the game has parts to move
void hud_edit_open(gfx::Overlay& ov);
bool hud_edit_active();
void hud_edit_close(gfx::Overlay& ov);              // also when the overlay was hidden meanwhile
void hud_edit_draw(gfx::Overlay& ov, bool zh, const MenuGlyphs& pad = {});   // one frame; closes itself when the player is done
std::string hud_edit_pad_help(const MenuGlyphs& pad, bool zh);   // its line about the controller, with the names on the one in use

}  // namespace nxrt::play
