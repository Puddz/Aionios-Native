// SPDX-License-Identifier: GPL-3.0-or-later
// Xenoblade Chronicles 3 - Switch 2 Edition: identity and file names (nxrt/game.h Info). Pure data, no runtime.
//
// Facts (retail 3.0.0 dump, NUP v1): Program 1 040074F013262001, display version 3.0.0, title version v786432; ExeFS modules
// main/sdk/subsdk0..3/rtld, all NSO0. main 14.27 MB, .text 0x1494790, build id D93B70BCB9347C11C815F29B6F18BDA0. The other
// six modules are the XC2 Switch 2 Edition 3.0.1 ones byte for byte (SDK 21.4.4 "Ounce", NVN2 231.39).
//
// The program's own RomFS holds only dummy.bin: the game data (bf3.arh/bf3.ard, movie/, sound/) is in the upgrade add-on
// 010074F013263009, which the game mounts as aoc9:. The four expansion-pass add-ons 010074F013263001..4 mount at 1..4.
#include "xc3ns2_game.h"

namespace nxrt::games::xc3ns2 {

const game::Info& data_info() {
    static const game::Info info = [] {
        game::Info g;
        g.id = "xc3ns2";
        g.title = "Xenoblade Chronicles 3 (Switch 2 Edition)";
        g.product = "Xenoblade Chronicles 3 NS2 PC";
        g.short_title = "Xenoblade 3";
        // The application id, not Program 1's 040074F013262001: the add-on content ids (010074F013263001..4, ..3009) are
        // application id + 0x1000 + index, and the first boot found none of them with the Program 1 id (xc2ns2 does the same).
        g.program_id = 0x010074F013262000ull;
        g.version = "3.0.0";
        g.main_base = 0x7100000000ull;
        // control.nacp SupportedLanguageFlag 0x70DE, measured from the dump. In NACP title-entry order that is British English,
        // Japanese, French, German, Spanish, Italian, Korean, Traditional and Simplified Chinese.
        // TODO: check against services::Language numbering (xc2ns2 sets bits up to 16, so the two orders may differ).
        g.languages = 0x70DEu;
        g.platform = game::Platform::Switch2;
        // Same sdk module as xc2ns2 (NVN2 231.39), so the same placeholder until the boot census logs what XC3 asks for.
        g.nvn_api_minor = 30;
        g.present_interval_hz = 0;             // set once the boot log shows XC3's vsync handling
        g.scene_960x540 = true;
        g.frame_gen_hudless_default = true;    // like XC2: the HUD is drawn onto the window texture after DLSS (checked 2026-12-08: DLSS-G in
                                               // the field took the HUD-less colour before the UI on 1800 of 1800 frames, 60 -> 120 fps shown)
        g.exe_name = "xc3ns2.exe";
        g.setup_exe_name = "xc3ns2_setup.exe";
        g.launcher_ini = "xc3ns2_launcher.ini";
        g.game_ini = "xc3ns2.ini";
        g.shader_pack = "shader_cache.xc3ns2shc";
        g.save_folder = "Xenoblade3NS2RecompPC";
        g.jc2_mouse_default = "";              // auto: XC3 has no pointer UI
        return g;
    }();
    return info;
}

}  // namespace nxrt::games::xc3ns2

void nxrt_register_game_xc3ns2_data() { nxrt::game::set_current(&nxrt::games::xc3ns2::data_info()); }
