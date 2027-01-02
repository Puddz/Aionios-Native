// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_boot: the boot code for Xenoblade Chronicles 3 - Nintendo Switch 2 Edition (3.0.0), built into xc3_rt.dll.
// Derived from xc2-ns2-recomp's xc2_boot.cpp; the XC2-only features (nav/party/voice/prompt overlays and every hook on
// XC2's `main`) are gone, and what is left works at the sdk/rtld level, which XC3 shares byte for byte with XC2 NS2 3.0.1.
//
// It does what the console's loader does:
//   1. map the seven NSOs at the bases the lifter baked into the generated code,
//   2. register the lifted module tables with the runtime (each library carries the ABI version it was built with),
//   3. link: the runtime's linker ([boot] link = host) or the game's own rtld (link = rtld),
//   4. adopt the host main thread as the guest main thread,
//   5. enter rtld at offset 0.
//
//   xc3_boot --exefs DIR [--link host|rtld] [--gfx window|headless] [--prepare-shaders] [--log FILE]
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <string>

#include "nxrt/cheats.h"
#include "nxrt/config.h"
#include "combat/runtime.hpp"
#include "nxrt/diag.h"
#include "nxrt/hud_parts.h"
#include "nxrt/render_quality.h"
#include "nxrt/dispatch.h"
#include "nxrt/fiber.h"
#include "nxrt/frame_limiter.h"
#include "xc3_tick.h"
#include "nxrt/gauge.h"
#include "nxrt/hooks.h"
#include "nxrt/input.h"
#include "nxrt/input_source.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#ifndef _WIN32
#include "nxrt/write_watch.h"
#endif
#include "nxrt/module.h"
#include "nxrt/movie_vdec.h"
#include "nxrt/nxmodule.h"
#include "nxrt/runtime.h"
#include "nxrt/services_api.h"
#include "nxrt/svc.h"
#include "nxrt/gfx.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/nvn.h"
#include "nxrt/nvn_backend.h"
#include "nxrt/platform.h"
#include "nxrt/play.h"
#include "xc3_combat_buttons.h"
#include "xc3_confirm_a.h"
#include "xc3_quit_menu.h"
#include "xc3_prompts.h"
#include "xc3_title.h"
#include "xc3_touch.h"

#include <memory>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

void xc3_vault_config();                       // xc3_vault.cpp: [xc3] vault, before the game starts
void xc3_vault_install(uint64_t main_base);   // xc3_vault.cpp
void xc3_grass_install(uint64_t main_base);   // xc3_grass.cpp
int xc3_grass_plant(Ctx* c, uint64_t routine);
bool xc3_grass_planting();
void xc3_rewards_init(uint64_t main_base);    // xc3_rewards.cpp
void xc3_rewards_tick();
void xc3_cheats_install(uint64_t main_base);  // xc3_cheats.cpp
void xc3_cheats_tick(Ctx* c);
void xc3_move_speed_install(uint64_t main_base);   // xc3_move_speed.cpp
void xc3_move_speed_tick();
void xc3_leader_install(uint64_t main_base);   // xc3_leader.cpp
void xc3_theater_install(uint64_t main_base);   // xc3_theater.cpp
void xc3_film_install(uint64_t main_base);      // xc3_film.cpp
void xc3_vault_walk_install(uint64_t main_base);   // xc3_vault_walk.cpp
void xc3_shapes_install(uint64_t main_base);       // xc3_shapes.cpp
void xc3_chain_speed_install(uint64_t main_base);   // xc3_chain_speed.cpp
void xc3_chain_speed_tick();
float xc3_chain_speed_gate();                       // seconds a frame while it needs more frames than the limit gives, else 0
bool xc3_chain_speed_stretch(float spent);          // the wait ends: true while the game is being sped up
void xc3_camera_install(uint64_t main_base);   // xc3_camera.cpp
void xc3_face_install(uint64_t main_base);     // xc3_face.cpp
void xc3_nav_line_install(uint64_t main_base); // xc3_nav_line.cpp
void xc3_far_animation_install(uint64_t main_base);  // xc3_far_animation.cpp
void xc3_far_animation_tick();
void xc3_hud_install(uint64_t main_base);   // xc3_hud.cpp
void xc3_hud_tick(Ctx* c, bool quarter);
void xc3_hud_title_logo(const nxrt::hud::Root& r);
bool xc3_hud_title_up();
void xc3_release_delay_install(uint64_t main_base);   // xc3_release_delay.cpp
void xc3_ether_install(uint64_t main_base);   // xc3_ether.cpp
void xc3_music_install(uint64_t main_base);   // xc3_music.cpp
void xc3_save_date_install();                 // xc3_save_date.cpp
#include <vector>

#include "xc3ns2/xc3ns2_game.h"
#include "xc3_modules.h"
#include "xc3_shortcuts.h"
#include "xc3_mark_checked.h"

#include "play_types.h"

// ---- the keyboard/mouse scheme the game starts with ---------------------------------------------------------------
// Play mode already feeds the binding engine (src/gfx/play/play_engine.h) from the SDL event pump and merges its
// Switch-pad output into every snapshot, for any game. XC2 had no factory bindings, so the engine had nothing to
// apply and the hardcoded keys in LiveInput below were the only way in. These are the defaults a fresh controls.ini
// is written with, and every one of them can be changed in the F1 page (controls.ini is the file that page edits).
static const char* const kXc2SettingsText = R"INI(
[meta]
defaults_rev = 14

[bindings.all]
# movement: WASD and the arrow keys
W = move_forward
S = move_back
A = move_left
D = move_right
Up = move_forward
Down = move_back
Left = move_left
Right = move_right
# camera by keyboard; the mouse drives the stick separately (see LiveInput)
I = look_up
K = look_down
J = look_left
L = look_right
# attack / confirm (A): E, and the left mouse button the way a PC port does it
E = btn_a
Mouse1 = btn_a
Return = btn_a
# jump / cancel (B)
Space = btn_b
Backspace = btn_b
Escape = btn_b
# lock-on (R): F. It used to be the right mouse button, but that button is the natural cancel in a menu (see [bindings.menu] in the
# settings file), and one button cannot be both without a menu/field context this game did not have.
# the face buttons on the number row; Q/R page the arts palette (ZL/ZR)
1 = btn_y
2 = btn_a
3 = btn_b
4 = btn_x
Q = btn_zl
R = btn_zr
# the shoulders; F is the lock-on above, so the left shoulder sits on G
G = btn_l
F = btn_r
# menu (Tab), map / minus (V); Esc stays cancel (B), which is what people expect. M carries the left-stick click.
Tab = btn_plus
V = btn_minus
M = btn_lstick
# the wheel scrolls up/down; Z/C drive d-pad left/right
WheelUp = dpad_up
WheelDown = dpad_down
Z = dpad_left
C = dpad_right
# stick clicks (the left one sits on M, see above)
Left Ctrl = btn_rstick

[bindings.menu]
# Keyboard/mouse only: play mode picks this context from the game's own menu state, and a pad never sees it. One physical key then
# means two things - A/D select in a menu and move in the field, the right button cancels in a menu and does nothing in the field
# (lock-on is F) - and the wheel sends both axes, because a vertical list ignores left/right and a horizontal row ignores up/down.
# Both wheel directions are listed here: a binding of this section replaces the [bindings.all] one for the same input.
WheelUp = dpad_up
WheelUp = dpad_left
WheelDown = dpad_down
WheelDown = dpad_right
A = dpad_left
D = dpad_right
Mouse3 = btn_b

[mouse]
# The mouse drives the camera and its buttons are bound above, so it must not also act as a menu pointer: with
# menu_cursor on, the game's touch path takes the left click before the binding sees it, and Mouse1 = btn_a does
# nothing (issue #69). Set it back to 1 to use the mouse as a pointer in menus.
menu_cursor = 0

[display]
# a borderless window the size of the monitor, what most players want (rev 16)
window_mode = borderless
# 16x anisotropic filtering keeps angled ground/distant textures sharp at negligible GPU cost (issue #79).
anisotropy = 16

[fps]
# the F1 menu in English; the shared settings page starts in Simplified Chinese (rev 17)
menu_lang = en
)INI";

// The `all` layer, not `play`: play mode takes the engine's context from the game table's frame callback, and XC2
// declares no frame-step site, so the context never leaves `menu` - a `play` binding would never apply.
//
// controls.ini files written before those bindings existed carry empty [bindings.*] sections, and an empty section
// means "this file is the whole truth", so the factory text above never reaches them. The additions are what play
// mode appends to such a file (defaults_rev 3 -> 4), keeping the old one as .bak.
static const nxrt::play::GameDefaultAddition kXc2Additions[] = {
    {7, nxrt::play::Ctx::All, "W", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "S", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "A", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "D", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "Up", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "Down", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "Left", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "Right", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "I", nxrt::play::Act::LookUp},
    {7, nxrt::play::Ctx::All, "K", nxrt::play::Act::LookDown},
    {7, nxrt::play::Ctx::All, "J", nxrt::play::Act::LookLeft},
    {7, nxrt::play::Ctx::All, "L", nxrt::play::Act::LookRight},
    {7, nxrt::play::Ctx::All, "E", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Mouse1", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Return", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Space", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Backspace", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Escape", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Mouse3", nxrt::play::Act::BtnR},
    {11, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnLStick},
    {10, nxrt::play::Ctx::All, "WheelUp", nxrt::play::Act::DpadUp},
    {10, nxrt::play::Ctx::All, "WheelDown", nxrt::play::Act::DpadDown},
    {13, nxrt::play::Ctx::All, "Z", nxrt::play::Act::DpadLeft},
    {13, nxrt::play::Ctx::All, "C", nxrt::play::Act::DpadRight},
    {13, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnMinus},
    {9, nxrt::play::Ctx::All, "1", nxrt::play::Act::BtnY},
    {9, nxrt::play::Ctx::All, "2", nxrt::play::Act::BtnA},
    {9, nxrt::play::Ctx::All, "3", nxrt::play::Act::BtnB},
    {9, nxrt::play::Ctx::All, "4", nxrt::play::Act::BtnX},
    {7, nxrt::play::Ctx::All, "Q", nxrt::play::Act::BtnZL},
    {7, nxrt::play::Ctx::All, "R", nxrt::play::Act::BtnZR},
    {7, nxrt::play::Ctx::All, "F", nxrt::play::Act::BtnL},
    {7, nxrt::play::Ctx::All, "G", nxrt::play::Act::BtnR},
    {7, nxrt::play::Ctx::All, "Tab", nxrt::play::Act::BtnPlus},
    {7, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnMinus},
    {8, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnLStick},
    {7, nxrt::play::Ctx::All, "Left Ctrl", nxrt::play::Act::BtnRStick},
};

// Readable names for the slots the F1 rebind page lists. The settings-file key stays act_info(a).name ("btn_a"); these
// are only what the page shows, so "1 = Y" reads as "Y" and "Mouse3 = R" as "锁定 (R)".
static const nxrt::play::GameActLabel kXc2Labels[] = {
    {nxrt::play::Act::MoveForward, "Move forward", "Movement"},
    {nxrt::play::Act::MoveBack, "Move back", "Movement"},
    {nxrt::play::Act::MoveLeft, "Move left", "Movement"},
    {nxrt::play::Act::MoveRight, "Move right", "Movement"},
    {nxrt::play::Act::LookUp, "Camera up", "Camera"},
    {nxrt::play::Act::LookDown, "Camera down", "Camera"},
    {nxrt::play::Act::LookLeft, "Camera left", "Camera"},
    {nxrt::play::Act::LookRight, "Camera right", "Camera"},
    {nxrt::play::Act::BtnA, "Confirm (A)", "Buttons"},
    {nxrt::play::Act::BtnB, "Cancel / Jump (B)", "Buttons"},
    {nxrt::play::Act::BtnX, "X", "Buttons"},
    {nxrt::play::Act::BtnY, "Y", "Buttons"},
    {nxrt::play::Act::BtnL, "L", "Buttons"},
    {nxrt::play::Act::BtnR, "R", "Buttons"},
    {nxrt::play::Act::BtnZL, "ZL", "Buttons"},
    {nxrt::play::Act::BtnZR, "ZR", "Buttons"},
    {nxrt::play::Act::BtnPlus, "Menu (+)", "Buttons"},
    {nxrt::play::Act::BtnMinus, "Map (-)", "Buttons"},
    {nxrt::play::Act::BtnLStick, "Left stick click", "Buttons"},
    {nxrt::play::Act::BtnRStick, "Right stick click", "Buttons"},
    {nxrt::play::Act::DpadUp, "D-pad up", "Buttons"},
    {nxrt::play::Act::DpadDown, "D-pad down", "Buttons"},
    {nxrt::play::Act::DpadLeft, "D-pad left", "Buttons"},
    {nxrt::play::Act::DpadRight, "D-pad right", "Buttons"},
    {nxrt::play::Act::SpeedUp, "Speed up Arts (hold)", "Buttons"},      // xc3_chain_speed.cpp
    {nxrt::play::Act::OpenCharacters, "Characters", "Shortcuts"},
    {nxrt::play::Act::OpenHeroes, "Heroes", "Shortcuts"},
    {nxrt::play::Act::OpenMap, "Map", "Shortcuts"},
    {nxrt::play::Act::OpenAreaMap, "Area Map", "Shortcuts"},
    {nxrt::play::Act::OpenAffinityChart, "Affinity Chart", "Shortcuts"},
    {nxrt::play::Act::OpenQuests, "Quests", "Shortcuts"},
    {nxrt::play::Act::ShowQuestRoute, "Show Quest Route", "Shortcuts"},
    {nxrt::play::Act::OpenItems, "Items", "Shortcuts"},
    {nxrt::play::Act::OpenPartySkills, "Party Skills", "Shortcuts"},
    {nxrt::play::Act::OpenPartyFormation, "Party Formation", "Shortcuts"},
    {nxrt::play::Act::OpenHeroRoster, "Hero Roster", "Shortcuts"},
    {nxrt::play::Act::OpenTrainingDrills, "Training Drills", "Shortcuts"},
    {nxrt::play::Act::OpenTips, "Tips", "Shortcuts"},
    {nxrt::play::Act::OpenControlGuide, "Control Guide", "Shortcuts"},
    {nxrt::play::Act::OpenSystem, "System", "Shortcuts"},
    {nxrt::play::Act::OpenSave, "Save", "Shortcuts"},
    {nxrt::play::Act::OpenChangeTime, "Change Time", "Shortcuts"},
    {nxrt::play::Act::OpenOptions, "Options", "Shortcuts"},
    {nxrt::play::Act::OpenAffinityGoals, "Affinity Goals (Future Redeemed)", "Shortcuts"},
    {nxrt::play::Act::OpenUnity, "Unity (Future Redeemed)", "Shortcuts"},
    {nxrt::play::Act::OpenCollectopaedia, "Collectopaedia (Future Redeemed)", "Shortcuts"},
    {nxrt::play::Act::OpenEnemypaedia, "Enemypaedia (Future Redeemed)", "Shortcuts"},
    {nxrt::play::Act::OpenCommunity, "Community (Future Redeemed)", "Shortcuts"},
};

static const nxrt::play::GameVocabulary& xc2_vocabulary() {
    static const nxrt::play::GameVocabulary v = [] {
        nxrt::play::GameVocabulary g;
        g.labels = kXc2Labels;
        g.label_count = static_cast<unsigned>(sizeof kXc2Labels / sizeof kXc2Labels[0]);
        return g;
    }();
    return v;
}
// Settings a later revision changed, for a controls.ini that still holds the old factory value: the mouse pointer
// (rev 12) was on by default until the keyboard/mouse scheme made it take the left click.
static const nxrt::play::GameDefaultChange kXc2Changes[] = {
    {12, "mouse", "menu_cursor", "1", "0"},
    {13, "display", "anisotropy", "0", "16"},
    {16, "display", "window_mode", "windowed", "borderless"},
    {17, "fps", "menu_lang", "zh", "en"},
    // 18: a controls.ini a launcher made before the first start has no menu_lang, and the menu then started (and saved) in Chinese
    {18, "fps", "menu_lang", "zh", "en"},
};

// controls.ini sections and keys that came with the shared settings format but mean nothing in XC3: the lock-on and
// gun camera, the start-up tweaks and suit/beam colours (the Metroid Prime Remastered module reads those), the
// alternate-body mouse/pad settings (morph ball) and display keys no XC3 code reads. Left out of the file from
// defaults_rev 15; the bump makes an existing file get rewritten without them (a .bak keeps the old one).
static const char* const kXc3Drop[] = {
    "aim", "camera", "tweaks",
    "mouse/alt_camera", "mouse/alt_sensitivity", "mouse/alt_pitch", "pad/alt_orbit",
    "display/bloom", "display/chromatic_aberration", "display/quality_preset", "display/view_distance",
    "display/fov_offset", "display/dynamic_resolution",
};

static const nxrt::play::GameDefaults& xc2_play_defaults() {
    static const nxrt::play::GameDefaults d = [] {
        nxrt::play::GameDefaults g;
        g.settings_text = kXc2SettingsText;
        g.defaults_rev = 18;
        g.additions = kXc2Additions;
        g.addition_count = static_cast<unsigned>(sizeof kXc2Additions / sizeof kXc2Additions[0]);
        g.vocabulary = &xc2_vocabulary();
        g.changes = kXc2Changes;
        g.change_count = static_cast<unsigned>(sizeof kXc2Changes / sizeof kXc2Changes[0]);
        g.drop = kXc3Drop;
        g.drop_count = static_cast<unsigned>(sizeof kXc3Drop / sizeof kXc3Drop[0]);
        return g;
    }();
    return d;
}

static const nxrt::game::Info& xc2_game_info() {
    static const nxrt::game::Info info = [] {
        nxrt::game::Info g = nxrt::games::xc3ns2::core_info();
        g.play_defaults = &xc2_play_defaults();
        return g;
    }();
    return info;
}

// The build the log reports. xc3\release\CMakeLists.txt fills this in: it runs
// `git describe --tags --always --dirty`, so a player's log says which build ran (tag, commit, and whether the
// tree was dirty) instead of a literal that goes stale the moment a release ships.
#ifndef XC2_BUILD_STAMP
#define XC2_BUILD_STAMP "dev"
#endif

extern "C" {
void xc2_opus301_install();    // x2_opus301.cpp: hardware Opus -> the sdk's software OpusDecoder (HANDOVER 90)
void xc2_audio301_install();   // x2_audio301.cpp: nn::audio OutputStream -> the runtime's audio sink (HANDOVER 90)
#ifndef XC2_RT_DLL
// The lifted modules live in the player's exe, not in this DLL: see xc3_modules.h.
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_rtld_abi;
#ifdef XC2_MODULES_7
// The retail 3.0.1 ExeFS carries three more modules (HANDOVER 89): subsdk1 (42 MB, mostly a 34 MB data segment), subsdk2
// (18 MB rodata) and subsdk3. They are linked only when the build passes -Defines XC2_MODULES_7, so the dev/playable exe
// (4 modules) keeps building from the same source.
extern const NxModule nxmod_subsdk1, nxmod_subsdk2, nxmod_subsdk3;
extern const uint32_t nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_subsdk3_abi;
#endif
#endif  // XC2_RT_DLL
}

namespace {

static uint32_t g_main_handle = 0;   // set after main_thread_adopt; the SDK boot-parameter hook needs it

constexpr uint64_t kMainBase = 0x7100000000ull;

// Module bases, filled from the table the exe hands over. File scope because the hook callbacks below are plain
// function pointers and cannot capture anything.
static uint64_t g_main_base = 0, g_sdk_base = 0, g_rtld_base = 0;

// The HUD's size and place (xc3_hud.cpp). The settings are read again four times a second, so the F1 menu's sliders show in the running game.
static void hud_tick(Ctx* c) {
    static int64_t next = 0;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool quarter = now >= next;
    if (quarter) {
        next = now + 250;
        nxrt::gfx::tuning().full_scene.store(!nxrt::config_get_bool("xc3", "scene_scaling", true), std::memory_order_relaxed);
    }
    xc3_hud_tick(c, quarter);
}

static bool g_fast_frames = false;   // [nvn] present_interval_hz above 60 or 0: the frame-gate hook lifts the game's 60 fps lock
static std::atomic<bool> g_gate_lifted{false};   // the last wait of the frame gate was shorter than the game's own

// The module table: the exe owns it (it links the lifted libraries) and the DLL is handed it, so a small range
// wrapper lets the loop below read the same in both builds.
struct ModuleTable {
    const ModEntry *first;
    int count;
    const ModEntry *begin() const { return first; }
    const ModEntry *end() const { return first + count; }
};

#ifdef XC2_RT_DLL
static const ModEntry *g_modules = nullptr;
static int g_module_count = 0;
extern "C" __declspec(dllexport) void xc3_rt_set_modules(const ModEntry *mods, int count) {
    g_modules = mods;
    g_module_count = count;
}
static ModuleTable module_table() { return ModuleTable{g_modules, g_module_count}; }
#else
// The console loader's order: rtld first (it is the entry), then main, the subsdks, sdk.
#ifdef XC2_MODULES_7
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"subsdk1", &nxmod_subsdk1, &nxmod_subsdk1_abi},
    {"subsdk2", &nxmod_subsdk2, &nxmod_subsdk2_abi},
    {"subsdk3", &nxmod_subsdk3, &nxmod_subsdk3_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#else
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#endif
static ModuleTable module_table() { return ModuleTable{kModules, int(sizeof(kModules) / sizeof(kModules[0]))}; }
#endif  // XC2_RT_DLL

[[noreturn]] void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    nxrt::log_flush();
    // A start-up failure must not run teardown. By the time die() is reachable the NVN back end is up and the shader
    // preload has six threads running, and their static destructors abort() inside std::exit - so the process died with
    // 0xC0000409 instead of 2 and the line above was the only clue (issue #122: setup reported "prefill crashed
    // (0xC0000409)" and the real reason, "module file not found: <exefs>\\rtld", sat on a stderr the setup discarded).
    std::_Exit(2);
}

bool file_exists(const std::string &p) {
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// SDL3: the pad state (and newly plugged pads) only move when its event queue is pumped, which nothing does for this
// game; the live source pumps it below. No SDL header here, only the two calls that are needed.
extern "C" void SDL_UpdateGamepads(void);

// Nothing pumps SDL's queue for this game, so window and pad events would pile up forever. Pump it from the input
// source on a 5 ms rhythm: it keeps the pad state fresh, opens pads that were plugged in, and makes the close button and
// Alt+F4 work. XC2_NO_SDL_PUMP=1 leaves it alone (then only the keyboard is live).
void pump_platform_events(bool any_pad) {
    static const bool off = std::getenv("XC2_NO_SDL_PUMP") != nullptr;
    if (off) return;
    static std::chrono::steady_clock::time_point next{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + (any_pad ? std::chrono::milliseconds(5) : std::chrono::milliseconds(500));   // discovery can be slow
    nxrt::platform::pump_events(false, 0);
    if (nxrt::platform::quit_requested()) {
        NXLOG_I("input", "window close requested: exiting");
        nxrt::log_flush();
        std::_Exit(nxrt::platform::quit_code());   // not 0 when the F1 menu's Restart asked for it
    }
}

nxrt::gfx::Renderer *g_renderer = nullptr;   // for the F12 screenshot hotkey

// ---- live input: keyboard and the first gamepad ---------------------------------------------------------------
// The base runtime puts its real input into the hid service from play mode, and play mode pumps the SDL queue on the
// game's main thread - a site XC2 never declares ("the game lists no frame-step sites", docs/FORK-PLAN). So the SDL
// queue is never pumped and its input source never updates: the window shows a game that ignores the keyboard.
// The hid service samples an InputSource every 5 ms from its own thread, so this source reads the state itself:
//   keyboard  Win32 GetAsyncKeyState (thread safe, needs no SDL; only while the window has the focus)
//   gamepad   platform::gamepad_poll (SDL's cached pad state, refreshed here with SDL_UpdateGamepads)
// XC2_PRESS presses stay on top of it, so a scripted run and a human can drive one process. XC2_NO_INPUT=1 turns the
// live part off (a scripted run that must not see the keyboard).
// F8 (or MARK@<seconds> in XC2_PRESS, for runs without a keyboard; any thread): the next presented frame and every thread's state go into
// reports/marks, and the log gets a line to find the moment by.
void bug_mark() {
    CreateDirectoryA("reports", nullptr);
    CreateDirectoryA("reports/marks", nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char base[96];
    std::snprintf(base, sizeof base, "reports/marks/mark-%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::string png = std::string(base) + ".png", txt = std::string(base) + ".txt";
    if (g_renderer) g_renderer->request_screenshot(png, 12ull << 20);   // 12 MiB: PICTURE in game_report.py
    if (FILE* f = std::fopen(txt.c_str(), "wb")) {
        const std::string dump = nxrt::diag_thread_dump();
        std::fwrite(dump.data(), 1, dump.size(), f);
        std::fclose(f);
    }
    NXLOG_I("input", "F8: BUG MARK %s (screenshot and thread states)", base);
}

void route_record(const nxrt::hid::InputSnapshot &s);   // XC2_ROUTE_OUT (see "replay routes" below)

class LiveInput final : public nxrt::hid::ManualInputSource {
public:
    void poll(nxrt::hid::InputSnapshot &out) override {
        nxrt::hid::ManualInputSource::poll(out);   // scripted presses / connected pads from the harness
        if (xc3::shortcuts::presses_b())        // a shortcut closes the open menu, also while another window has the focus
            for (uint32_t slot : {0u, 9u}) out.npad[slot].buttons |= nxrt::hid::btn(nxrt::hid::kBtnB);
        live(out);
        route_record(out);                         // what the game saw, for XC2_ROUTE_OUT
    }

private:
    static bool down(int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; }
    // A hotkey is polled once per presented frame, so a quick tap can fall between two polls (20-30 fps in the port). The low
    // bit is set when the key went down since the previous call and is cleared by it, which catches that tap.
    static bool tapped(int vk) { return (::GetAsyncKeyState(vk) & 0x0001) != 0; }
    void live(nxrt::hid::InputSnapshot &out);

    unsigned shots = 0;
    int f12_left = 0;              // frames still to write from one F12 press (NXRT_SHOT_BURST)
    std::vector<uint8_t> shot_raw_buf;     // NXRT_SHOT_RAW: the last captured frame, RGBA
    uint32_t shot_raw_w = 0, shot_raw_h = 0;
    bool shot_raw_have = false;
    unsigned shot_raw_idx = 0;
    void write_raw_frame();
    bool f12_was_down = false;
    bool f3_was_down = false;
    bool f11_was_down = false;
};

// Half resolution, raw RGBA, header of two uint32 (w, h): a burst that comes out in order and consecutive.
void LiveInput::write_raw_frame() {
    if (shot_raw_w < 2 || shot_raw_h < 2) return;
    // The capture fills the vector and the dimensions together; anything else means a frame was skipped and the two no
    // longer describe each other. Reading it without this check faulted at once (2026-11-21).
    const size_t want = static_cast<size_t>(shot_raw_w) * shot_raw_h * 4;
    if (shot_raw_buf.size() != want) {
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_E("input", "raw burst: buffer %zu bytes, but %ux%u needs %zu: skipped", shot_raw_buf.size(), shot_raw_w, shot_raw_h, want);
        }
        return;
    }
    const uint32_t w = shot_raw_w / 2, h = shot_raw_h / 2;
    std::vector<uint8_t> half(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* r0 = shot_raw_buf.data() + static_cast<size_t>(2 * y) * shot_raw_w * 4;
        const uint8_t* r1 = r0 + static_cast<size_t>(shot_raw_w) * 4;
        uint8_t* o = half.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x)
            for (int c = 0; c < 4; ++c)
                o[x * 4 + c] = static_cast<uint8_t>((r0[static_cast<size_t>(2 * x) * 4 + c] + r0[static_cast<size_t>(2 * x + 1) * 4 + c] +
                                                     r1[static_cast<size_t>(2 * x) * 4 + c] + r1[static_cast<size_t>(2 * x + 1) * 4 + c]) / 4);
    }
    CreateDirectoryA("shots_raw", nullptr);
    char path[64];
    std::snprintf(path, sizeof path, "shots_raw\\frame_%04u.bin", shot_raw_idx++);
    if (FILE* f = std::fopen(path, "wb")) {
        const uint32_t head[2] = {w, h};
        std::fwrite(head, sizeof head, 1, f);
        std::fwrite(half.data(), 1, half.size(), f);
        std::fclose(f);
    }
}

static bool g_pad_bindings_held = false;    // a pad button with a binding is down: a pad works without the focus, so its bindings do

void LiveInput::live(nxrt::hid::InputSnapshot &out) {
    using namespace nxrt::hid;
    static const bool off = std::getenv("XC2_NO_INPUT") != nullptr;
    if (off) return;
    int kx = 0, ky = 0, klx = 0, kly = 0;       // keyboard sticks (full deflection)
    uint64_t kb = 0;
    bool mouse_moved = false;                   // the mouse counts moved this poll (for [prompts] style = auto)
    // Keys belong to the window that has the focus. SDL's own focus flag never changes here (nothing pumps its event
    // queue), so ask Win32 for the foreground window: the same answer without needing an event pump.
    const HWND own = static_cast<HWND>(nxrt::platform::native_hwnd());
    const HWND fg = ::GetForegroundWindow();
    const bool focused = own && fg == own;
    const bool combat_menu = combat::xc3::Runtime::blocks_game();
    const bool menu_blocked = combat_menu || nxrt::play::overlay_blocks_game();
    // [xc2] frame_boundary = 1 gives play mode a frame clock (frame_boundary_tick), which is the only one XC2 has: the game
    // names no frame_update site, so play's own Update hook never runs and stats().frames stays 0. One line two seconds in,
    // so a scripted run shows the period the mouse camera normalises with - the camera itself needs the focus and does not
    // run in one (issue #69).
    {
        // Two lines: 2 s in (still the boot's shader compiles, so it is the pessimistic number) and 8 s later (steady state,
        // the one the normalisation converges on). Then silent.
        static int stage = 0;
        static uint64_t clock0_ns = 0, clock0_frames = 0;
        if (stage < 2) {
            const nxrt::play::FrameClock c = nxrt::play::frame_clock();
            if (c.ns != 0) {
                if (clock0_ns == 0) {
                    clock0_ns = c.ns;
                    clock0_frames = c.frames;
                } else {
                    const uint64_t want = stage == 0 ? 2000000000ull : 8000000000ull;
                    if (c.ns - clock0_ns > want && c.frames > clock0_frames) {
                        const double s = static_cast<double>(c.ns - clock0_ns) * 1e-9;
                        const double ms = s * 1000.0 / static_cast<double>(c.frames - clock0_frames);
                        NXLOG_I("input", "frame clock: %llu frames in %.2f s = %.2f ms per frame (%.1f fps)",
                                static_cast<unsigned long long>(c.frames - clock0_frames), s, ms, 1000.0 / ms);
                        ++stage;
                        clock0_ns = c.ns;
                        clock0_frames = c.frames;
                    }
                }
            }
        }
    }
    // Mouse camera: capture the pointer (relative mode, raw and unaccelerated counts) while the game has the focus and no
    // page is open, and turn the counts into right-stick deflection for this frame. The game's own camera curve runs on top,
    // which is why this drives the stick instead of a yaw angle. [xc2] mouse_capture = 0 leaves the pointer to the game.
    static const bool ini_mouse_cam = nxrt::config_get_bool("xc2", "mouse_capture", true);
    const bool mouse_cam = ini_mouse_cam && nxrt::play::live_pad_config().mouse_camera_capture;
    // The gain is the F1 page's [mouse] stick_scale (controls.ini), read live so its slider needs no restart.
    static const bool mouse_invert_y = nxrt::config_get_bool("xc2", "mouse_invert_y", false);
    static bool mouse_held = false;
    const bool want_mouse = mouse_cam && own != nullptr && focused && !menu_blocked;
    if (want_mouse != mouse_held) {
        mouse_held = want_mouse;
        nxrt::play::set_external_mouse_capture(mouse_held);
        nxrt::platform::set_relative_mouse(mouse_held);
        if (mouse_held) nxrt::input::mouse_delta_take();   // drop whatever piled up before the capture
        NXLOG_I("input", "mouse camera %s", mouse_held ? "on (pointer captured)" : "off");
    }
    // one line the first time a mapped key is down, so a hands-on session can be told from "the keyboard is not seen"
    static bool said_focus = false;
    if (!said_focus && own && (down('W') || down(VK_SPACE) || down(VK_RETURN) || down(VK_ESCAPE) || down('A'))) {
        said_focus = true;
        NXLOG_I("input", "keyboard seen: window %p, foreground %p (%s)", static_cast<void *>(own), static_cast<void *>(fg),
                focused ? "keys go to the game" : "the game does not have the focus: keys are ignored");
    }
    if ((focused || g_pad_bindings_held) && !menu_blocked) {
        // The keyboard and mouse buttons are not read here: play mode's binding engine owns them (kXc2SettingsText at the
        // top of this file, rebindable in the F1 page). PlaySource would merge the engine's output itself, but this source
        // replaces PlaySource on purpose (see the set_input_source call below), so ask the engine directly.
        uint64_t eb = 0;
        float blx = 0, bly = 0, brx = 0, bry = 0;
        if (nxrt::play::binding_output(nxrt::FrameLimiter::now_ns(), &eb, &blx, &bly, &brx, &bry)) {
            kb |= eb;
            if (blx != 0.0f || bly != 0.0f) {
                kx += static_cast<int>(std::lround(blx * 32767.0f));
                ky += static_cast<int>(std::lround(bly * 32767.0f));
            }
            if (brx != 0.0f || bry != 0.0f) {
                klx += static_cast<int>(std::lround(brx * 32767.0f));
                kly += static_cast<int>(std::lround(bry * 32767.0f));
            }
        }
        if (mouse_held) {
            // This source is polled every 5 ms but the game samples the pad once a frame (~16.7 ms), so the counts have to
            // outlive the tick that read them: summing them into a decaying accumulator keeps roughly a frame of motion
            // instead of handing the game only the last 5 ms of it (which is what made the camera crawl).
            static double acc_x = 0.0, acc_y = 0.0;
            const nxrt::input::MouseDelta d = nxrt::input::mouse_delta_take();
            if (d.dx != 0.0 || d.dy != 0.0) mouse_moved = true;
            acc_x += d.dx;
            acc_y += d.dy;
            const double full = (std::max)(1.0, static_cast<double>(nxrt::play::live_pad_config().mouse_stick_scale));

            // The game adds "stick * speed" to the camera every frame without a delta time, so a stick fed from a time-based
            // accumulator turns the view faster the higher the frame rate (issue #69: "above 30 fps the view turns faster").
            // Normalise the stick to a 60 Hz frame, the rate the default sensitivity was tuned at, so 30, 60 and 120 fps all turn
            // the same amount for the same mouse movement. The period comes from play mode's frame clock - frame_boundary_tick,
            // one tick per presented frame, the only frame counter XC2 has (stats().frames counts Update hook calls and never
            // moves here) - smoothed, and falls back to 1.0 while it is unknown.
            static uint64_t last_frame = ~0ull;
            static uint64_t last_frame_ns = 0;
            static double frame_s = 1.0 / 60.0;
            const nxrt::play::FrameClock clock = nxrt::play::frame_clock();
            const uint64_t frame = clock.frames;
            const uint64_t now = clock.ns != 0 ? clock.ns : nxrt::FrameLimiter::now_ns();
            if (frame != last_frame) {
                if (last_frame != ~0ull && last_frame_ns != 0 && now > last_frame_ns) {
                    const double measured = static_cast<double>(now - last_frame_ns) * 1e-9;
                    // Ignore stalls (loading, a shader compile) and impossible values: they are not the frame rate.
                    if (measured > 0.002 && measured < 0.2) frame_s = frame_s * 0.8 + measured * 0.2;
                }
                last_frame = frame;
                last_frame_ns = now;
            }
            // The bounds are a guard against a nonsense measurement, not a design choice, so they sit at the edges of what a
            // playable frame rate is: 0.25..3.0 covers 20..240 fps, and 20 is where a scene that slow has other problems. The
            // ceiling was 2.0 (= exactly 30 fps) until an in-game 30 fps run settled at 35.5 ms and saturated it.
            const double frame_scale = std::clamp(frame_s * 60.0, 0.25, 3.0);

            // Counts past full deflection used to be clamped away, which is what "a fast flick stops early" is: keep the excess and
            // hand it out over the next few frames instead (at most two, so a flick never feels like it keeps sliding).
            static double carry_x = 0.0, carry_y = 0.0;
            const double dy = mouse_invert_y ? -acc_y : acc_y;
            const double want_x = acc_x * frame_scale / full + carry_x;
            const double want_y = -dy * frame_scale / full + carry_y;
            const double out_x = std::clamp(want_x, -1.0, 1.0);
            const double out_y = std::clamp(want_y, -1.0, 1.0);
            carry_x = std::clamp(want_x - out_x, -2.0, 2.0);
            carry_y = std::clamp(want_y - out_y, -2.0, 2.0);
            if (out_x != 0.0 || out_y != 0.0) {
                klx += static_cast<int>(std::lround(out_x * 32767.0));
                kly += static_cast<int>(std::lround(out_y * 32767.0));
            }
            // XC2_MOUSE_DEBUG=1: twice a second, what the camera actually got. The instrument for the 30/60/120 fps A/B.
            static const bool mouse_dbg = std::getenv("XC2_MOUSE_DEBUG") != nullptr;
            if (mouse_dbg) {
                static uint64_t said_ns = 0;
                if (now - said_ns > 500000000ull) {
                    said_ns = now;
                    NXLOG_I("input", "mouse: frame %.2f ms scale %.2f counts %.1f,%.1f stick %.2f,%.2f carry %.2f,%.2f",
                            frame_s * 1000.0, frame_scale, acc_x, acc_y, out_x, out_y, carry_x, carry_y);
                }
            }
            acc_x *= 0.55;      // ~10 ms of memory: a frame's worth at 60 fps, and no leftover after a stop
            acc_y *= 0.55;
        }
    }
    if (focused) {
        // F12: write the next presented frame as shots_manual/shot_NNNN.png (RGBA8). Works any time, also mid-cutscene.
        // NXRT_SHOT_BURST=N makes one press take the next N frames: a flicker that lasts a few frames cannot be caught by
        // hand, and a run of consecutive PNGs shows whether a part vanishes, moves or tears.
        static const int shot_burst = [] {
            const char* s = std::getenv("NXRT_SHOT_BURST");
            const int n = s ? std::atoi(s) : 1;
            return n > 0 ? n : 1;
        }();
        // NXRT_SHOT_RAW=1: the burst writes half-resolution raw RGBA instead of PNG. A 1440p PNG takes 200-300 ms to encode
        // and the capture is one slot, so at 60 fps only every tenth frame of a burst survives; raw frames come out in order
        // and consecutive, which is what a flicker that alternates per frame needs.
        static const bool shot_raw = std::getenv("NXRT_SHOT_RAW") != nullptr;
        const bool f12 = down(VK_F12) || tapped(VK_F12);
        if (f12 && !f12_was_down) {
            f12_left = shot_burst;
            shot_raw_have = false;
            shot_raw_idx = 0;
            NXLOG_I("input", "F12: %d frame(s) into %s", shot_burst, shot_raw ? "shots_raw" : "shots_manual");
        }
        f12_was_down = f12;
        if (shot_raw) {
            if (f12_left > 0 && shot_raw_have) {
                write_raw_frame();     // the buffer filled at the end of the previous frame
                --f12_left;
            }
            if (f12_left > 0 && g_renderer) {
                g_renderer->capture_next_frame(&shot_raw_buf, &shot_raw_w, &shot_raw_h);
                shot_raw_have = true;
                if (f12_left == 1) NXLOG_I("input", "F12: %d raw frame(s) written", shot_raw_idx);
            }
        } else if (f12_left > 0 && g_renderer) {
            char path[64];
            std::snprintf(path, sizeof path, "shots_manual\\shot_%04u.png", ++shots);
            CreateDirectoryA("shots_manual", nullptr);
            g_renderer->request_screenshot(path);
            if (--f12_left == 0) NXLOG_I("input", "F12: %u screenshots written", shots);
        }
        // F8: mark a bug. The next presented frame and every thread's state go into reports/marks (the launcher's "Make a bug
        // report" packs them with the saves, the settings and the logs), and the log gets a line to find the moment by.
        {
            static bool f8_was_down = false;
            const bool f8 = down(VK_F8) || tapped(VK_F8);
            if (f8 && !f8_was_down) bug_mark();
            f8_was_down = f8;
        }
        // F9 or Ctrl+F11: trace the next presented frame (plain F11 is fullscreen toggle in play mode).
        const bool trace_key = (down(VK_F9) || tapped(VK_F9)) || (down(VK_CONTROL) && (down(VK_F11) || tapped(VK_F11)));
        if (trace_key && !f11_was_down) {
            static const int trace_span = [] {
                const char* s = std::getenv("NXRT_TRACE_SPAN");
                return s ? std::atoi(s) : 0;
            }();
            if (trace_span > 0) {
                nxrt::nvn::backend_trace_frames(trace_span);
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next %d frames", trace_span);
            } else {
                nxrt::nvn::backend_trace_next_frame();
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next frame (render targets -> trace_t<id>_<fmt>.png here)");
            }
        }
        f11_was_down = trace_key;
    } else if (down(VK_F12) || down(VK_F9)) {
        // a hotkey is held but the window does not have the focus: say so once, so a session log can tell it apart from
        // "the hotkey is broken"
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_I("input", "hotkey seen, but the game window is not the foreground window: click the window first");
        }
    }
    // mouse -> touch (HANDOVER 86.14): the 3.0.0 guest ignores the pad's button bits, so the menu can still be driven by clicking
    // it. Left button down = one finger at the pointer, scaled from the window's client area to the 1280x720 touch screen.
    // XC2_NO_TOUCH=1 turns it off.
    static const bool touch_off = std::getenv("XC2_NO_TOUCH") != nullptr;
    if (!touch_off && focused && own && !menu_blocked) {
        POINT pt{};
        RECT rc{};
        if (::GetCursorPos(&pt) && ::ScreenToClient(own, &pt) && ::GetClientRect(own, &rc)) {
            const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
            const bool lmb = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            int tx, ty;
            const float scale = nxrt::gfx::tuning().ui_squeeze.load(std::memory_order_relaxed);
            if (lmb && xc3::map_touch(pt.x, pt.y, cw, ch, scale, tx, ty)) {
                out.touch.count = 1;
                out.touch.fingers[0].id = 0;
                out.touch.fingers[0].x = static_cast<uint32_t>(tx);
                out.touch.fingers[0].y = static_cast<uint32_t>(ty);
                static bool said = false;
                if (!said) {
                    said = true;
                    NXLOG_I("input", "touch: mouse -> touch at %d,%d (client %dx%d)", tx, ty, cw, ch);
                }
            }
        }
    }
    // gamepad: play mode pumps SDL's event queue on the window-owning main thread (play.cpp keyboard_service),
    // which keeps pad discovery and state fresh without cross-thread SDL_PollEvent races.
    const nxrt::play::LivePadConfig pcfg = nxrt::play::live_pad_config();
    int px = 0, py = 0, prx = 0, pry = 0;
    uint64_t pb = 0;
    uint8_t phys_face = 0;   // physical face positions: bit0=south(Xbox A/Sw B), bit1=east(Xbox B/Sw A), bit2=west(Xbox X/Sw Y), bit3=north(Xbox Y/Sw X)
    uint32_t raw_buttons = 0;   // the SDL button mask as the pads report it (XC2_PAD_DEBUG)
    uint32_t raw_unmapped = 0;  // the device's own mask, before SDL's gamepad mapping
    uint32_t pads_down = 0;     // every pad's buttons, in SDL's order
    if (nxrt::input::gamepad_count()) {
        // SDL hands a pad that went away and came back a NEW instance id (a power-save drop, a Bluetooth hiccup, the
        // window losing the foreground and getting it again: the log shows "gamepad 3 added ... removed ... gamepad 4
        // added ..."). A cached id nothing answers to means no pad input for the rest of the run, which reads as "the
        // controller stopped working although it is fine", so keep the cached id only while the list still has it.
        nxrt::input::GamepadInfo list[8];
        const size_t n = nxrt::input::gamepad_list(list, 8);
        // Poll EVERY pad and merge the results; never let the first entry of the list veto the rest. Virtual Desktop
        // (and similar software) installs an "XBOX Synthetic Gamepad" that enumerates BEFORE the real pad and answers
        // every poll with zeros - taking list[0] then reads as "the controller is dead" while it is perfectly fine
        // (HANDOVER 40.43). Merging also survives SDL handing a re-attached pad a new instance id.
        static int last_active_kind = -1;
        static bool prev_south = false, prev_east = false;
        static bool south_swap_latch = false, east_swap_latch = false;
        bool any_south = false, any_east = false;
        int fallback_kind = -1;
        bool last_present = false;
        for (size_t i = 0; i < n; ++i) {
            nxrt::platform::GamepadRaw raw;
            if (!nxrt::platform::gamepad_poll(list[i].id, &raw)) continue;
            const int cur_kind = static_cast<int>(list[i].kind);
            if (cur_kind == last_active_kind) last_present = true;
            if (fallback_kind < 0 || (fallback_kind == 0 && cur_kind > 0)) fallback_kind = cur_kind;
            // SDL's gamepad mapping can report axes but no buttons at all (a synthetic pad, or a device it has no mapping for):
            // then the unmapped mask is the only thing left, so fall back to it (HANDOVER 86.11). The bit positions differ:
            // SDL's gamepad order has BACK 4 / START 6 / LB 9 / RB 10 / L3 7 / R3 8, a device's own order is the HID one
            // (LB 4 / RB 5 / BACK 6 / START 7 / L3 8 / R3 9), so the fallback maps by that.
            // Choose the device mapping before suppressing menu buttons.
            // Otherwise the raw fallback would reintroduce the close press.
            const bool raw_mode = (raw.buttons == 0 && raw.raw_buttons != 0);
            const uint32_t m = combat::xc3::Runtime::game_buttons(list[i].id, raw.buttons);
            pads_down |= m;
            raw_buttons |= raw_mode ? raw.raw_buttons : m;
            raw_unmapped |= raw.raw_buttons;
            const bool pad_active = (m != 0 || raw.raw_buttons != 0 ||
                                     std::abs(raw.axes[0]) > 6000 || std::abs(raw.axes[1]) > 6000 ||
                                     std::abs(raw.axes[2]) > 6000 || std::abs(raw.axes[3]) > 6000 ||
                                     raw.axes[4] > 8000 || raw.axes[5] > 8000);
            if (pad_active) { last_active_kind = cur_kind; last_present = true; }
            auto has = [&](int bit) { return (m >> bit) & 1u; };
            auto hasr = [&](int bit) { return (raw.raw_buttons >> bit) & 1u; };
            // Prompt style changes only the artwork. Both raw and mapped devices
            // use the configured position or label binding, latched until release.
            const bool legacy_label_fallback = pcfg.label_abxy;
            auto map_face = [&](bool south, bool east, bool west, bool north) {
                if (south) phys_face |= 0x1u;
                if (east)  phys_face |= 0x2u;
                if (west)  phys_face |= 0x4u;
                if (north) phys_face |= 0x8u;
                if (south) any_south = true;
                if (east)  any_east = true;
                if (west)  pb |= btn(legacy_label_fallback ? kBtnX : kBtnY);
                if (north) pb |= btn(legacy_label_fallback ? kBtnY : kBtnX);
            };
            if (raw_mode) {
                map_face(hasr(0), hasr(1), hasr(2), hasr(3));
                if (hasr(4)) pb |= btn(kBtnL);
                if (hasr(5)) pb |= btn(kBtnR);
                if (hasr(6)) pb |= btn(kBtnMinus);
                if (hasr(7)) pb |= btn(kBtnPlus);
                if (hasr(8)) pb |= btn(kBtnStickL);
                if (hasr(9)) pb |= btn(kBtnStickR);
                if (hasr(11)) pb |= btn(kBtnUp);
                if (hasr(12)) pb |= btn(kBtnDown);
                if (hasr(13)) pb |= btn(kBtnLeft);
                if (hasr(14)) pb |= btn(kBtnRight);
            } else {
                map_face(has(0), has(1), has(2), has(3));
                if (has(9)) pb |= btn(kBtnL);
                if (has(10)) pb |= btn(kBtnR);
                if (has(6)) pb |= btn(kBtnPlus);
                if (has(4)) pb |= btn(kBtnMinus);
                if (has(7)) pb |= btn(kBtnStickL);
                if (has(8)) pb |= btn(kBtnStickR);
                if (has(11)) pb |= btn(kBtnUp);
                if (has(12)) pb |= btn(kBtnDown);
                if (has(13)) pb |= btn(kBtnLeft);
                if (has(14)) pb |= btn(kBtnRight);
            }
            if (raw.axes[4] > 8000) pb |= btn(kBtnZL);
            if (raw.axes[5] > 8000) pb |= btn(kBtnZR);
            // sticks: keep the largest deflection any pad reports, so a second (silent) pad cannot zero a real one
            if (raw.axes[0] * raw.axes[0] > px * px) px = raw.axes[0];
            { const int v = -raw.axes[1]; if (v * v > py * py) py = v; }   // SDL y is down-positive, hid y is up-positive
            if (raw.axes[2] * raw.axes[2] > prx * prx) prx = raw.axes[2];
            { const int v = -raw.axes[3]; if (v * v > pry * pry) pry = v; }
        }
        const int kind_now = last_present ? last_active_kind : fallback_kind;
        // The confirm-A option is for non-Nintendo controllers; a Switch pad keeps its own layout.
        const bool non_switch_pad = kind_now != static_cast<int>(nxrt::input::PadKind::Switch);
        // The F1 menu opened in a fight is a menu as well.
        const bool want_swap_ab = xc3::confirm_a::swap_ab(pcfg.label_abxy, pcfg.confirm_a, xc3::confirm_a::active_context() || menu_blocked,
                                                             non_switch_pad);
        if (any_south) {
            if (!prev_south) south_swap_latch = want_swap_ab;
            pb |= btn(south_swap_latch ? kBtnA : kBtnB);
        }
        if (any_east) {
            if (!prev_east) east_swap_latch = want_swap_ab;
            pb |= btn(east_swap_latch ? kBtnB : kBtnA);
        }
        prev_south = any_south;
        prev_east = any_east;
        if (!last_present) last_active_kind = -1;
        xc3::prompts::detail::active_kind.store(kind_now, std::memory_order_relaxed);
        nxrt::play::note_external_pad_kind(kind_now);
        // What the pad reports, before anything is applied: the F1 calibration shows it and stores the rest position.
        nxrt::play::publish_raw_left_stick(static_cast<float>(px) / 32767.0f, static_cast<float>(py) / 32767.0f);
        // A worn stick rests off zero, and a radial dead zone cannot fix that: it removes the small signal but the axis
        // still leans one way, so "push back" becomes a slow walk (issue #76). Subtract the measured centre first.
        nxrt::play::publish_raw_right_stick(static_cast<float>(prx) / 32767.0f, static_cast<float>(pry) / 32767.0f);
        px = std::clamp(px - pcfg.ls_center_x, -32767, 32767);
        py = std::clamp(py - pcfg.ls_center_y, -32767, 32767);
        prx = std::clamp(prx - pcfg.rs_center_x, -32767, 32767);
        pry = std::clamp(pry - pcfg.rs_center_y, -32767, 32767);
        auto apply_deadzone = [](int &sx, int &sy, float dz, float max_travel) {
            const float fx = static_cast<float>(sx) / 32767.0f;
            const float fy = static_cast<float>(sy) / 32767.0f;
            const float mag = std::sqrt(fx * fx + fy * fy);
            if (mag <= dz || dz >= 0.99f) { sx = 0; sy = 0; return; }
            const float span = (std::max)(0.05f, max_travel - dz);
            const float sc = (std::min)(1.0f, (mag - dz) / span) / mag;
            sx = std::clamp(static_cast<int>(std::lround(fx * sc * 32767.0f)), -32767, 32767);
            sy = std::clamp(static_cast<int>(std::lround(fy * sc * 32767.0f)), -32767, 32767);
        };
        apply_deadzone(px, py, pcfg.stick_deadzone, pcfg.stick_max);
        apply_deadzone(prx, pry, pcfg.right_deadzone, 1.0f);
        if (prx || pry) {
            prx = std::clamp(static_cast<int>(std::lround(static_cast<float>(prx) * pcfg.look_sens)), -32767, 32767);
            pry = std::clamp(static_cast<int>(std::lround(static_cast<float>(pry) * pcfg.look_sens)), -32767, 32767);
            if (pcfg.invert_y) pry = -pry;
        }
    } else {
        nxrt::play::note_external_pad_kind(-1);
    }
    {   // pad buttons bound in the F1 page do that instead of what they are
        const uint32_t bound = nxrt::play::pad_bindings(pads_down, menu_blocked, nxrt::FrameLimiter::now_ns());
        g_pad_bindings_held = bound != 0;
        if (bound >> 4 & 1) pb &= ~btn(kBtnMinus);
        if (bound >> 7 & 1) pb &= ~btn(kBtnStickL);
        if (bound >> 8 & 1) pb &= ~btn(kBtnStickR);
    }
    // XC2_PAD_DEBUG: what the pads report BEFORE the mapping, logged when the raw button mask changes (and every 3 s while a
    // pad is deflected). A pad whose sticks move but whose mask stays 0 is an SDL-level problem (mapping/instance), not ours;
    // a non-zero mask that does not reach the game is our mapping. HANDOVER 86.11.
    static const bool pad_dbg = std::getenv("XC2_PAD_DEBUG") != nullptr;
    if (pad_dbg && nxrt::input::gamepad_count()) {
        static uint32_t last_mask = 0xffffffffu;
        static uint64_t last_ns = 0;
        static uint32_t shown = 0;
        const uint64_t now = nxrt::platform::ticks_ns();
        const bool moved = px || py || prx || pry;
        if (raw_buttons != last_mask || (moved && now - last_ns > 3000000000ull)) {
            last_mask = raw_buttons;
            last_ns = now;
            if (shown++ < 400)
                NXLOG_I("input", "pad raw: mask=0x%x (unmapped 0x%x) pads=%zu mapped=0x%llx sticks %d,%d %d,%d",
                        raw_buttons, raw_unmapped, nxrt::input::gamepad_count(), static_cast<unsigned long long>(pb), px, py, prx, pry);
        }
    }
    // XC2_PAD_SWAP=1: diagnostic. Map the four face buttons onto the four direction bits, so "pressing A moves the cursor up"
    // tells a pad that never arrives apart from a guest that ignores bits 0..3 (HANDOVER 86.12).
    // XC2_PAD_ALL=1: diagnostic. Any face button also sets EVERY button bit 0..15, so one press tells "the guest's confirm bit is
    // somewhere in 0..15" apart from "the guest never looks at this field" (HANDOVER 86.13).
    static const bool pad_all = std::getenv("XC2_PAD_ALL") != nullptr;
    if (pad_all && (pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY)))) pb |= 0xffffffull;   // 0..23: buttons and stick directions
    static const bool pad_swap = std::getenv("XC2_PAD_SWAP") != nullptr;
    if (pad_swap) {
        const uint64_t face = pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY));
        if (face & btn(kBtnA)) pb |= btn(kBtnUp);
        if (face & btn(kBtnB)) pb |= btn(kBtnDown);
        if (face & btn(kBtnX)) pb |= btn(kBtnLeft);
        if (face & btn(kBtnY)) pb |= btn(kBtnRight);
    }
    {   // [pad] combat_by_position is about a pad's buttons only: a key is bound to one Switch button (xc3_combat_buttons.cpp)
        constexpr uint64_t kFaces = btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY);
        static uint64_t kb_was = 0, pb_was = 0;
        if (((pb & ~pb_was) | (kb & ~kb_was)) & kFaces) xc3::combat_buttons::face_buttons_from((pb & ~pb_was & kFaces) != 0);
        kb_was = kb;
        pb_was = pb;
    }
    const uint64_t b_all = kb | pb;
    const int sx = kx ? kx : px, sy = ky ? ky : py, rx = klx ? klx : prx, ry = kly ? kly : pry;
    // The HID service polls independently of SDL event dispatch. Suppress menu
    // presses here as well, including a close button still down on the next poll.
    static thread_local uint64_t held_in_menu = 0;
    if (combat_menu || combat::xc3::Runtime::blocks_game()) {
        held_in_menu = b_all;
        nxrt::play::note_external_pad(0, 0, 0, 0, 0);
        return;
    }
    held_in_menu &= b_all;
    const uint64_t menu_mask = nxrt::play::note_external_pad(b_all & ~held_in_menu, sx, sy, rx, ry) | held_in_menu;
    if (menu_blocked) return;
    const uint64_t b = b_all & ~menu_mask;
    if (!b && !sx && !sy && !rx && !ry) return;
    // player 1 and the handheld entry the service also fills (XC2 asks for both)
    for (uint32_t slot : {0u, 9u}) {
        NpadInput &p = out.npad[slot];
        p.buttons |= b;
        if (sx || sy) { p.left.x = sx; p.left.y = sy; }
        if (rx || ry) { p.right.x = rx; p.right.y = ry; }
    }
}


// ---- replay routes (tools/run/route.ps1) ---------------------------------------------------------------
// A route is the input of one run written down: XC2_ROUTE_OUT=<file> records what the game saw (one line per change,
// milliseconds since the recorder started), XC2_ROUTE=<file> plays it back. Comparing two builds needs the same scene,
// and the same buttons at the same milliseconds is what gets there: two runs of the same XC2_PRESS script landed 4100
// and 736 draws/frame apart on 2026-11-20 (HANDOVER 228).
//
//   +1200 A            press A at 1.2 s
//   -1450 A            release A at 1.45 s
//   L3000 0 32767      left stick to (0, 32767) at 3.0 s, held until the next L/R line
namespace route {
struct Bit { const char *name; uint64_t bit; };
const Bit kBits[] = {{"A", nxrt::hid::btn(nxrt::hid::kBtnA)},     {"B", nxrt::hid::btn(nxrt::hid::kBtnB)},
                     {"X", nxrt::hid::btn(nxrt::hid::kBtnX)},     {"Y", nxrt::hid::btn(nxrt::hid::kBtnY)},
                     {"PLUS", nxrt::hid::btn(nxrt::hid::kBtnPlus)}, {"MINUS", nxrt::hid::btn(nxrt::hid::kBtnMinus)},
                     {"L", nxrt::hid::btn(nxrt::hid::kBtnL)},     {"R", nxrt::hid::btn(nxrt::hid::kBtnR)},
                     {"ZL", nxrt::hid::btn(nxrt::hid::kBtnZL)},   {"ZR", nxrt::hid::btn(nxrt::hid::kBtnZR)},
                     {"L3", nxrt::hid::btn(nxrt::hid::kBtnStickL)}, {"R3", nxrt::hid::btn(nxrt::hid::kBtnStickR)},
                     {"DPD", nxrt::hid::btn(nxrt::hid::kBtnDown)}, {"DPU", nxrt::hid::btn(nxrt::hid::kBtnUp)},
                     {"DPL", nxrt::hid::btn(nxrt::hid::kBtnLeft)}, {"DPR", nxrt::hid::btn(nxrt::hid::kBtnRight)}};
struct Rec {
    std::mutex mu;
    FILE *f = nullptr;
    bool init = false;
    std::chrono::steady_clock::time_point t0;
    uint64_t btn = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;
};
Rec &rec() {
    static Rec r;
    return r;
}
// One origin for recording and playback, set when the input source goes live in main: the hid service only samples
// the source once the game asks for input (about 6 s in), so a recorder that started its own clock at the first
// sample wrote +880 for a press scheduled at 7 s, and a playback that started at its thread's start fired 6 s early.
std::chrono::steady_clock::time_point g_route_t0;
long long ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
struct Ev { long long ms = 0; char kind = 'B'; bool down = false; uint64_t bit = 0; int32_t x = 0, y = 0; };
}  // namespace route

void route_record(const nxrt::hid::InputSnapshot &s) {
    static const char *path = [] {
        const char *p = std::getenv("XC2_ROUTE_OUT");
        return (p && *p) ? p : nullptr;
    }();
    if (!path) return;
    route::Rec &r = route::rec();
    std::lock_guard<std::mutex> lk(r.mu);
    const uint64_t buttons = s.npad[0].buttons;
    const int32_t lx = s.npad[0].left.x, ly = s.npad[0].left.y, rx = s.npad[0].right.x, ry = s.npad[0].right.y;
    if (!r.init) {
        r.init = true;
        r.t0 = std::chrono::steady_clock::now();
        r.f = std::fopen(path, "wb");
        if (r.f) std::fprintf(r.f, "# xc2 route v1, recorded by XC2_ROUTE_OUT; play it with XC2_ROUTE\n");
        r.btn = buttons;
        r.lx = lx; r.ly = ly; r.rx = rx; r.ry = ry;
        return;
    }
    if (!r.f) return;
    const long long ms = route::ms_since(route::g_route_t0);
    for (const route::Bit &b : route::kBits)
        if ((buttons ^ r.btn) & b.bit) std::fprintf(r.f, "%c%lld %s\n", (buttons & b.bit) ? '+' : '-', ms, b.name);
    r.btn = buttons;
    if (lx != r.lx || ly != r.ly) { std::fprintf(r.f, "L%lld %d %d\n", ms, lx, ly); r.lx = lx; r.ly = ly; }
    if (rx != r.rx || ry != r.ry) { std::fprintf(r.f, "R%lld %d %d\n", ms, rx, ry); r.rx = rx; r.ry = ry; }
    std::fflush(r.f);   // a route whose run ends with the window closed still has its tail on disk
}

// Reads the file and drives the source on its own thread. Unknown lines are skipped (a route is data, not a program).
static void route_start(const std::shared_ptr<nxrt::hid::ManualInputSource> &src, const char *path) {
    FILE *f = std::fopen(path, "rb");
    if (!f) {
        std::fprintf(stderr, "route: cannot open %s\n", path);
        return;
    }
    std::vector<route::Ev> evs;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == '\r' || *p == '\n') continue;
        route::Ev e;
        if (*p == '+' || *p == '-') {          // a button edge
            e.down = *p == '+';
            char name[32] = {};
            if (std::sscanf(p + 1, "%lld %31s", &e.ms, name) != 2) continue;
            for (const route::Bit &b : route::kBits)
                if (!std::strcmp(b.name, name)) e.bit = b.bit;
            if (!e.bit) continue;
        } else if (*p == 'L' || *p == 'R') {   // a stick position
            e.kind = *p;
            if (std::sscanf(p + 1, "%lld %d %d", &e.ms, &e.x, &e.y) != 3) continue;
        } else {
            continue;
        }
        evs.push_back(e);
    }
    std::fclose(f);
    long long delay = 0;
    if (const char *d = std::getenv("XC2_ROUTE_DELAY")) delay = std::atoll(d);
    std::fprintf(stderr, "route: %zu events from %s, starting at +%lld ms\n", evs.size(), path, delay);
    std::thread([src, evs, delay] {
        const auto start = route::g_route_t0;
        for (const route::Ev &e : evs) {
            std::this_thread::sleep_until(start + std::chrono::milliseconds(delay + e.ms));
            if (e.kind == 'B') {
                if (e.down) src->press(0, e.bit);
                else src->release(0, e.bit);
            } else {
                src->stick(0, e.kind == 'R', e.x, e.y);
            }
        }
    }).detach();
}

}  // namespace

// The release split (upstream's fefw_rt.dll / fefw_stub.cpp): the runtime and this boot code live in a DLL and
// the player's exe only hands it the process. Built with XC2_RT_DLL the entry is exported under a C name so the
// stub can find it; without the define this is still the exe entry it always was.
static bool run_shader_prepare(bool interactive, bool force, const std::string& programs_file, bool* cancelled = nullptr) {
    if (cancelled) *cancelled = false;
    nxrt::nvn::ShaderPrepareOptions o;
    o.programs_file = programs_file;
    o.only_if_needed = !force;
    o.force = force;
    o.build = XC2_BUILD_STAMP;

    std::atomic<uint64_t> done{0}, total{0};
    std::atomic<bool> stop{false}, finished{false};
    std::mutex mu;
    std::condition_variable cv;
    bool ok = false;
    nxrt::nvn::ShaderPrepareResult res;

    auto run_body = [&] {
        std::atomic<uint64_t> next_log{1000};
        o.progress = [&](uint64_t d, uint64_t t) -> bool {
            done.store(d, std::memory_order_relaxed);
            total.store(t, std::memory_order_relaxed);
            nxrt::diag_progress();
            uint64_t m = next_log.load(std::memory_order_relaxed);
            if ((d >= m || (t > 0 && d == t)) && next_log.compare_exchange_strong(m, d + 1000, std::memory_order_relaxed)) {
                NXLOG_I("xc2", "shader prepare: %llu / %llu programs", static_cast<unsigned long long>(d),
                        static_cast<unsigned long long>(t));
                if (!interactive) {
                    std::fprintf(stderr, "shader prepare: %llu / %llu\n", static_cast<unsigned long long>(d),
                                 static_cast<unsigned long long>(t));
                }
            }
            return !stop.load(std::memory_order_relaxed);
        };
        ok = nxrt::nvn::prepare_shaders(o, &res);
        {
            std::lock_guard<std::mutex> lk(mu);
            finished.store(true, std::memory_order_release);
        }
        cv.notify_all();
    };

    if (!interactive) {
        run_body();
    } else {
        std::thread worker(run_body);
        uint64_t shown_done = ~0ull;
        bool title_changed = false;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(5), [&] { return finished.load(std::memory_order_acquire); });
        }
        while (!finished.load(std::memory_order_acquire)) {
            nxrt::diag_progress();
            nxrt::platform::pump_events(false, 0);
            if (nxrt::platform::quit_requested()) stop.store(true, std::memory_order_relaxed);
            const uint64_t d = done.load(std::memory_order_relaxed);
            const uint64_t t = total.load(std::memory_order_relaxed);
            if (t > 0 && d != shown_done) {
                shown_done = d;
                title_changed = true;
                char buf[160];
                const int pct = static_cast<int>(d * 100 / t);
                std::snprintf(buf, sizeof buf, "%s - Preparing Shaders %d%% (%llu / %llu)", nxrt::game::info().title, pct,
                              static_cast<unsigned long long>(d), static_cast<unsigned long long>(t));
                nxrt::platform::set_window_title(buf);
            }
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(100), [&] { return finished.load(std::memory_order_acquire); });
        }
        worker.join();
        if (title_changed) nxrt::platform::set_window_title(nxrt::game::info().title);
    }

    if (cancelled) *cancelled = res.cancelled;
    if (!ok) {
        if (interactive && res.error.rfind("cannot open ", 0) == 0) {
            NXLOG_I("xc2", "shader prepare: skipped (%s)", res.error.c_str());
            return true;
        }
        NXLOG_W("xc2", "shader prepare failed: %s", res.error.c_str());
        if (!interactive) std::fprintf(stderr, "shader prepare failed: %s\n", res.error.c_str());
        return false;
    }
    if (res.skipped) {
        NXLOG_I("xc2", "shader prepare: skipped (%s)", res.reason.c_str());
        if (!interactive) std::fprintf(stderr, "shader prepare: skipped (%s)\n", res.reason.c_str());
        return true;
    }
    if (res.already_ready) {
        NXLOG_I("xc2", "shader prepare: cache already up to date (%llu programs)",
                static_cast<unsigned long long>(res.programs));
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: already ready (%llu programs)\n",
                         static_cast<unsigned long long>(res.programs));
        }
    } else {
        NXLOG_I("xc2", "shader prepare: %s (%llu/%llu prepared, %llu parts, %.2f s)",
                res.cancelled ? "cancelled" : "done", static_cast<unsigned long long>(res.prepared),
                static_cast<unsigned long long>(res.programs), static_cast<unsigned long long>(res.parts), res.seconds);
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: %llu/%llu prepared, %llu missing, %llu failed, %llu parts in %.2f s\n",
                         static_cast<unsigned long long>(res.prepared), static_cast<unsigned long long>(res.programs),
                         static_cast<unsigned long long>(res.missing_shaders), static_cast<unsigned long long>(res.failed),
                         static_cast<unsigned long long>(res.parts), res.seconds);
        }
    }
    return !res.cancelled && res.failed == 0;
}

#ifdef XC2_RT_DLL
// The exe half (xc3_stub.cpp) carries the lifted game code and this DLL carries the runtime, so a pair from two builds
// crashes inside the guest with a break and no explanation (issue #71: a v0.2.7-10-g8105737-dirty exe beside a newer
// xc3_rt.dll). Both are compiled with the same XC2_BUILD_STAMP, so the stub can compare them exactly and refuse.
bool xc3_gate_lifted() { return g_gate_lifted.load(std::memory_order_relaxed); }   // for xc3_release_delay.cpp

extern "C" __declspec(dllexport) const char* xc3_rt_build_stamp() { return XC2_BUILD_STAMP; }

#ifndef _WIN32
extern "C" void xc3_rt_buffer_write_hint(uint64_t addr, uint64_t bytes) {
    nxrt::mem::ww::hint_vamm_store(addr, bytes);
}
#endif

// [xc3] code_ahead: the whole program is read from disk in the background while it starts. Windows reads a page of code the first time
// something on it runs, and the thread waits for the disk: the game's code is 170 MB, so that went on for hours of play. A change of the
// weather (0x71004d3f40), run for the first time, held the whole game for 20 ms.
static void load_code_ahead() {
#ifdef _WIN32
    if (!nxrt::config_get_bool("xc3", "code_ahead", true)) return;
    std::thread([] {
        const auto t0 = std::chrono::steady_clock::now();
        auto* const image = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        const auto* const pe = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
        WIN32_MEMORY_RANGE_ENTRY all{image, pe->OptionalHeader.SizeOfImage};
        const bool ok = PrefetchVirtualMemory(GetCurrentProcess(), 1, &all, 0) != 0;
        NXLOG_I("boot", "game code: %.0f MB %s in %.0f ms ([xc3] code_ahead)", static_cast<double>(all.NumberOfBytes) / 1e6,
                ok ? "read ahead" : "not read ahead", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }).detach();
#else
    // Linux: the lifted image is read by the demand pager; no Win32 PrefetchVirtualMemory here.
#endif
}

#ifdef XC3_PGO_GENERATE
// The instrumented build (-DXC3_PGO=generate, xc3/release/CMakeLists.txt): a scripted run ends by being killed, so the
// profile is written every ten seconds instead of at exit. LLVM_PROFILE_FILE says where; the last complete write counts.
#include <chrono>
#include <thread>
extern "C" int __llvm_profile_write_file(void);
namespace {
struct PgoWriter {
    PgoWriter() {
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::seconds(10));
                __llvm_profile_write_file();
            }
        }).detach();
    }
} g_pgo_writer;
}   // namespace
#endif

extern "C" __declspec(dllexport) int xc3_rt_main(int argc, char **argv) {
#else
int main(int argc, char **argv) {
#endif
    std::string exefs;
    std::string link = "host";
    std::string programs_file;
    bool prepare_only = false;
    bool force_prepare = false;
    uint64_t addr_override = 0;
    const char *logp = "xc3_boot.log";
    for (int i = 1; i < argc; i++) {
        auto arg = [&](const char *n) { return !std::strcmp(argv[i], n) && i + 1 < argc; };
        if (arg("--exefs")) exefs = argv[++i];
        else if (arg("--link")) link = argv[++i];
        else if (arg("--log")) logp = argv[++i];
        else if (arg("--gfx")) ++i;   // parsed again below (window | headless)
        else if (arg("--addr")) addr_override = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--prepare-shaders")) prepare_only = true;
        else if (!std::strcmp(argv[i], "--force-prepare")) force_prepare = true;
        else if (arg("--programs")) programs_file = argv[++i];
        else die("usage: xc3_boot --exefs DIR [--link host|rtld] [--gfx window|headless] [--prepare-shaders] [--log FILE]");
    }
    if (!prepare_only && exefs.empty()) die("--exefs is required: point it at the ExeFS you dumped from your own copy");
    if (!exefs.empty() && (exefs.back() == '\\' || exefs.back() == '/')) exefs.pop_back();

    // The game boundary: the core facts plus the factory bindings above, so play mode's binding engine has something to
    // apply. Before nxrt::init reads the title facts.
    nxrt::game::set_current(&xc2_game_info());

    nxrt::InitOptions opt;
    opt.log_path = logp;
    if (!nxrt::init(opt)) die("runtime start-up failed (address-space layout)");
    // To the console as well, like the card and its driver (gfx/vk_device.cpp): what a player sends is often a copy of the console, which
    // otherwise gets warnings and errors only.
    NXLOG_I("boot", "Aionios Native %s", XC2_BUILD_STAMP);
    nxrt::log_report(nxrt::ReportField::Build, "Aionios Native %s", XC2_BUILD_STAMP);
    std::fprintf(stderr, "Aionios Native %s\n", XC2_BUILD_STAMP);

    // The watchdog can query VRAM as soon as the NVN backend exists, even during
    // play::start. Its first mirror_capture_on() call caches the policy for the process.
    // [nvn] mirror_capture (auto since v0.1.34: on when a quarter of the video memory is 1536 MiB or more, so from about 6 GB): every GPU
    // access to a memory pool goes through its device-local copy. XC3 skins on the GPU:
    // one pass of vertex shaders writes the skinned vertices into a 100 MiB storage buffer and the depth, shadow and G-buffer passes read
    // them back, about 345 bindings a frame, each "from this offset to the end of the buffer". Without the capture those bindings are the
    // pool in host memory, so the card writes and reads them over PCIe: on an RTX 5070 Ti in an external enclosure (PCIe 3.0 x4) that is
    // 1.4 GB/s on the link and half of the GPU time of a field frame (10 ms, 95 fps; with the capture 4.8 ms, 133 fps). The capture only
    // takes such a binding when its limit and the chunk size hold 100 MiB, and what the vertex shaders write must stay in the copy
    // (written back, it was 2.4 GB/s and 25 fps), so those three follow the capture unless the ini or the environment sets them.
    // Colony 9 at 2560x1440 native on the same card (2026-12-13): GPU time 14 ms a frame without it, 4.5 ms with it. With the capture on
    // an acquire no longer waits for the card ([nvn] acquire_wait = auto): each submission owns the bytes of its submit call.
    if (!nxrt::config_has("nvn", "mirror_capture")) nxrt::config_set("nvn", "mirror_capture", "auto");
    if (nxrt::config_get_bool("nvn", "mirror_capture", false) || nxrt::config_get_str("nvn", "mirror_capture", "0") == "auto") {
        if (!nxrt::config_has("nvn", "mirror_max_bind_mb")) nxrt::config_set("nvn", "mirror_max_bind_mb", "256");
        if (!nxrt::config_has("nvn", "pool_import_granule_mb")) nxrt::config_set("nvn", "pool_import_granule_mb", "128");
        if (!nxrt::config_has("nvn", "mirror_gfx_storage_writeback")) nxrt::config_set("nvn", "mirror_gfx_storage_writeback", "0");
    }

    // [gfx] driver_store: NVIDIA's driver keeps what it compiled in a folder of the game's own, where other programs cannot push it out (vk_device.cpp).
    if (!nxrt::config_has("gfx", "driver_store")) nxrt::config_set("gfx", "driver_store", "cache/driver");

    // The settings that change the code of shaders come before the shader preparation, which compiles that code (--prepare-shaders below, and
    // the check at each start). Up to v0.1.104 they were set after it: it prepared about 2,600 shaders in a form the game does not use.
    // [nvn] fragcoord_pixel_centre: the ambient occlusion shader (quarter size, c43c0661) and the pass that filters its result over time
    // (a115b587) gather depth texels and weigh them themselves in console pixels. At the 3x scale of a 4K resolution those weights cycled
    // every three pixels against the scaled texels and drew fine vertical lines on rock and creatures (GitHub issue #3); 2x (1440p)
    // happened to line up. Their pixel position is now the console's pixel centre. With the first alone a faint grid was left.
    if (!nxrt::config_has("nvn", "fragcoord_pixel_centre"))
        nxrt::config_set("nvn", "fragcoord_pixel_centre", "c43c06613749c77f,a115b587bd1cd043");
    // [nvn] gather_weights_real_size: the ambient occlusion shader blends four depth texels by hand with weights made from the console's
    // texture size. At a pixel centre they pick one texel; in a texture scaled by 1.74 (4K, render quality balanced) or 1.35 that texel
    // lies a varying part of a texel off the wanted point, and on distant ground seen at a flat angle the shader took the difference for
    // occlusion along whole rows: dark bands across the grass (GitHub issue #8). The weights now come from the texture's real size.
    if (!nxrt::config_has("nvn", "gather_weights_real_size")) nxrt::config_set("nvn", "gather_weights_real_size", "c43c06613749c77f");
    // [nvn] dither_per_pixel: scenery changes its detail model by discarding pixels through a 4 x 8 dot pattern laid out for the console's
    // 1280x720 picture. At a higher render scale each dot covered several pixels: clumps of holes in a rock or a bush while it changed, and
    // the ambient occlusion and the shadows after it turned dark for that time (GitHub issue #18). One dot is one pixel again.
    if (!nxrt::config_has("nvn", "dither_per_pixel")) nxrt::config_set("nvn", "dither_per_pixel", "true");
    // [nvn] blur_history: the background blur of story scenes works on a half-size picture that takes the darkest of four points of the scene for
    // each pixel. The game mixes it with the previous frames only where it changes a lot, so rock in shade, whose fine cracks are met in one frame
    // and missed in the next, flickered in blurred spots (GitHub issue #32; at the console's own resolution too). A new frame now counts for an
    // eighth at most; the game's own rules against trails stay.
    if (!nxrt::config_has("nvn", "blur_history")) nxrt::config_set("nvn", "blur_history", "8");
    // [nvn] smooth_menu_blur: the blurred picture behind some screens (Heroes' Vault: "Choose an upgrade", the results) showed fine stripes. Its
    // first pass shrinks the picture to 256 x 256 and looks at half of it only.
    if (!nxrt::config_has("nvn", "smooth_menu_blur")) nxrt::config_set("nvn", "smooth_menu_blur", "true");
    // [nvn] exact_depth: far rocks that lie within a metre or two of each other changed places from frame to frame (GitHub issue #32), as the
    // distance of every corner is rounded anew when the camera moves. The planes are those of the game's cameras: 10 cm to 40 or 80 km.
    if (!nxrt::config_has("nvn", "exact_depth")) nxrt::config_set("nvn", "exact_depth", "0.1:40000 0.1:80000");

    // Load play settings BEFORE creating the window, Vulkan device/renderer and NVN back end (nxrt/play.h start-up order),
    // so controls.ini's HDR, low latency, keep_aspect, ASTC quality and windowed size all take effect at boot.
    nxrt::play::load();
    const nxrt::play::DisplayConfig play_disp = nxrt::play::display();
    // [gfx] cmd_thread: a second thread hands the render thread's calls to the driver. Where the render thread is the limit the game gets
    // faster (Colony 9 unlocked at 1440p on a 7800X3D: 164 to 200 fps, held to six cores 166 to 203, Ribbi Flats 180 to 191; no change in
    // the City, where the game itself is the limit), and at 60 fps the render thread's frame is 5.1 instead of 7.0 ms. Off below six
    // hardware threads: on four, the mean rose 10 % but the slowest frames got slower.
    if (!nxrt::config_has("gfx", "cmd_thread")) nxrt::config_set("gfx", "cmd_thread", std::thread::hardware_concurrency() >= 6 ? "true" : "false");
    // [nvn] submit_batch = frame above 60 fps: the frame's command buffers go to the GPU in one vkQueueSubmit2, the present's, instead of
    // one each. At 144 fps the render thread has little slack (Colony 9: replay 6.2 ms of 6.9), and a submission that the driver held for
    // 1.6 ms every few seconds made a late frame. Alternated pairs on v0.1.64 (7800X3D): fewer slow frames in all six places, 1% low equal or
    // up (Colony 9 walking 129.2/121.5/125.9 -> 131.7/127.3/126.0, the City 128.6 -> 131.3). At 60 fps the runtime default stays.
    // Set here, before the GPU back end starts and reads it; "above 60" is the rule of g_fast_frames below (present_interval_hz, else fps_limit).
    if (!nxrt::config_has("nvn", "submit_batch")) {
        const double pi = nxrt::config_has("nvn", "present_interval_hz") ? nxrt::config_get_double("nvn", "present_interval_hz", 60.0)
                          : play_disp.fps_cap == 0 ? 0.0 : play_disp.fps_cap > 60 ? static_cast<double>(play_disp.fps_cap) : 60.0;
        if (pi <= 0 || pi > 60.5) nxrt::config_set("nvn", "submit_batch", "frame");
    }
    // ---- graphics: window (default) or headless; the NVN back end replays the game's command lists on Vulkan ----
    const char* gfxmode = "window";
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--gfx") && i + 1 < argc) gfxmode = argv[++i];
    const bool headless = prepare_only || !std::strcmp(gfxmode, "headless");
    std::unique_ptr<nxrt::gfx::Device> gfx_device;
    std::unique_ptr<nxrt::gfx::Renderer> gfx_renderer;
    nxrt::nvn::install();
    bool start_borderless = false;
    bool start_exclusive = false;
    if (!headless) {
        nxrt::platform::init();
        nxrt::platform::WindowDesc wd;
        wd.title = nxrt::game::info().title;
        start_borderless = (play_disp.window_mode == "borderless");
        start_exclusive = (play_disp.window_mode == "exclusive");
        const bool start_fullscreen = start_borderless || start_exclusive;
        int win_w = static_cast<int>(nxrt::config_get_int("gfx", "window_width", 0));
        int win_h = static_cast<int>(nxrt::config_get_int("gfx", "window_height", 0));
        const char* size_src = "[gfx] window_width/height";
        if (!start_fullscreen && (win_w <= 0 || win_h <= 0) && play_disp.width >= 320 && play_disp.height >= 240) {
            win_w = play_disp.width;
            win_h = play_disp.height;
            size_src = "controls.ini";
        }
        if (start_fullscreen || win_w <= 0 || win_h <= 0) {
            win_w = ::GetSystemMetrics(SM_CXSCREEN);
            win_h = ::GetSystemMetrics(SM_CYSCREEN);
            if (win_w < 320 || win_h < 240) { win_w = 1280; win_h = 720; }   // no desktop mode to ask (session 0)
            // Cap default windowed size at 1440p preserving aspect ratio so 4K desktops stay sharp without blowing VRAM at first boot.
            if (!start_fullscreen && win_h > 1440) {
                win_w = (std::max)(320, static_cast<int>(static_cast<long long>(win_w) * 1440 / win_h));
                win_h = 1440;
            }
            size_src = "auto display";
        }
        wd.width = win_w;
        wd.height = win_h;
        NXLOG_I("boot", "window %dx%d (%s, %s)", win_w, win_h, play_disp.window_mode.c_str(), size_src);
        if (!nxrt::platform::create_window(wd)) die("cannot create the window");
        // Paint the window background black immediately and apply a custom local .ico (if present) for the
        // taskbar, Alt+Tab switcher and title bar before entering fullscreen and creating the swapchain.
        if (HWND hwnd = static_cast<HWND>(nxrt::platform::native_hwnd())) {
            ::SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(::GetStockObject(BLACK_BRUSH)));
            const int big_cx = ::GetSystemMetrics(SM_CXICON);
            const int big_cy = ::GetSystemMetrics(SM_CYICON);
            const int sm_cx = ::GetSystemMetrics(SM_CXSMICON);
            const int sm_cy = ::GetSystemMetrics(SM_CYSMICON);
            HINSTANCE hInst = ::GetModuleHandleW(nullptr);
            HICON hBig = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, big_cx, big_cy, LR_DEFAULTCOLOR));
            HICON hSm = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, sm_cx, sm_cy, LR_DEFAULTCOLOR));
            std::string icon_src = (hBig || hSm) ? "embedded PE resource #1" : "";
            if (!hBig && !hSm) {
                static const char* kIconNames[] = {"xc2_icon.ico", "mythra_ns2_301.ico", "mythra_icon.ico"};
                char exe_path[MAX_PATH] = {};
                std::string exe_dir;
                if (::GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
                    exe_dir = exe_path;
                    const size_t sl = exe_dir.find_last_of("\\/");
                    if (sl != std::string::npos) exe_dir.resize(sl + 1);
                    else exe_dir.clear();
                }
                for (const char* nm : kIconNames) {
                    if (file_exists(nm)) { icon_src = nm; break; }
                    if (!exe_dir.empty() && file_exists(exe_dir + nm)) { icon_src = exe_dir + nm; break; }
                }
                if (!icon_src.empty()) {
                    hBig = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, big_cx, big_cy, LR_LOADFROMFILE));
                    hSm = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, sm_cx, sm_cy, LR_LOADFROMFILE));
                }
            }
            if (hBig) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
                ::SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hBig));
            }
            if (hSm) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
                ::SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSm));
            }
            if (!icon_src.empty()) {
                NXLOG_I("boot", "window icon loaded from %s", icon_src.c_str());
            }
            if (HDC hdc = ::GetDC(hwnd)) {
                RECT rc{};
                ::GetClientRect(hwnd, &rc);
                ::FillRect(hdc, &rc, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
                ::ReleaseDC(hwnd, hdc);
            }
        }
    }
    {
        std::string err;
        nxrt::gfx::DeviceDesc dd;
        dd.headless = headless ? 1 : 0;
        gfx_device = nxrt::gfx::Device::create(dd, &err);
        if (!gfx_device) die("graphics device: %s", err.c_str());
        nxrt::gfx::RendererDesc rd;
        rd.headless_width = 1280; rd.headless_height = 720;
        if (headless) {
            const auto width = nxrt::config_get_int("gfx", "window_width", 0);
            const auto height = nxrt::config_get_int("gfx", "window_height", 0);
            if (width >= 320 && width <= 8192 && height >= 240 && height <= 8192) {
                rd.headless_width = static_cast<uint32_t>(width);
                rd.headless_height = static_cast<uint32_t>(height);
            }
        }
        gfx_renderer = nxrt::gfx::Renderer::create(*gfx_device, rd, &err);
        if (!gfx_renderer) die("renderer: %s", err.c_str());
        // Enter borderless/exclusive fullscreen only after the Vulkan device and initial swapchain exist so Windows
        // display/driver hooks cannot deadlock on an un-pumped borderless HWND before Vulkan enumeration (issue #18).
        if (!headless) {
            if (start_borderless) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Borderless);
            else if (start_exclusive) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Exclusive);
        }
        g_renderer = gfx_renderer.get();   // the F12 hotkey writes the next presented frame through it
        // Use play mode's shared FrameLimiter so the F1 overlay, corner FPS counter, present-mode switches and
        // arm_frame_rate all observe the same presented frames.
        nxrt::FrameLimiter *frame_limiter = nxrt::play::limiter();
        nxrt::nvn::BackendDesc bd;
        bd.device = gfx_device.get();
        bd.renderer = gfx_renderer.get();
        bd.limiter = frame_limiter;
        bd.keep_aspect = play_disp.keep_aspect;
        if (!nxrt::nvn::install_backend(bd)) die("NVN back end failed to start (see the log)");
        if (prepare_only) {
            const bool ok = run_shader_prepare(false, force_prepare, programs_file);
            nxrt::nvn::shutdown_backend();
            gfx_renderer.reset();
            gfx_device.reset();
            nxrt::shutdown();
            return ok ? 0 : 1;
        }
        if (!headless && nxrt::config_get_bool("nvn", "auto_prepare", true)) {
            bool prep_cancelled = false;
            run_shader_prepare(true, force_prepare, programs_file, &prep_cancelled);
            if (prep_cancelled || nxrt::platform::quit_requested()) {
                nxrt::nvn::shutdown_backend();
                gfx_renderer.reset();
                gfx_device.reset();
                if (!headless) nxrt::platform::shutdown();
                nxrt::shutdown();
                return 0;
            }
        }
        nxrt::play::StartOptions po;
        po.device = gfx_device.get();
        po.renderer = gfx_renderer.get();
        po.window = !headless;
        po.overlay = !headless;
        po.external_frame_boundary = nxrt::config_get_bool("xc2", "frame_boundary", true);
        nxrt::play::start(po);
    }
    // Input: the hid service reads this source every 5 ms. It is live (keyboard + first gamepad, see LiveInput above)
    // and carries the scripted XC2_PRESS presses on top, so a run can be driven by a script, by a human, or both.
    // Must be set after play::start, which installs its own source.
    auto input_src = std::make_shared<LiveInput>();
    {
        nxrt::hid::InputSnapshot snap{};
        snap.npad[0].connected = true;
        snap.npad[0].style = nxrt::hid::NpadStyle::FullKey;
        snap.npad[9].connected = true;                     // handheld slot: keep it a valid pad too
        snap.npad[9].style = nxrt::hid::NpadStyle::Handheld;
        input_src->set(snap);
        route::g_route_t0 = std::chrono::steady_clock::now();   // the origin XC2_ROUTE_OUT and XC2_ROUTE share
        nxrt::hid::set_input_source(input_src);
        std::fprintf(stderr,
                     "input: live keyboard/gamepad on (WASD or arrows = move, IJKL = camera, Space/Enter = A, "
                     "Backspace/Esc = B, U = X, O = Y, Q = L, E = R, 1/2 = ZL/ZR, Tab or + = PLUS, - = MINUS, "
                     "Shift/Ctrl = stick clicks, F12 = screenshot into shots_manual\\\\); XC2_NO_INPUT=1 turns it off\n");
    }
    if (const char* press = std::getenv("XC2_PRESS")) {
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;   // presses land in the live source too
        std::thread([src, spec = std::string(press)] {
            // "<name>@<seconds>" or "<name>#<frames of 16 ms>", then "+<seconds held>". A button is held 120 ms unless a
            // hold is given (ZL@40+2). A stick direction (RSU/RSD/RSL/RSR/LSU/LSD/LSL/LSR) is held 120 ms or its hold and
            // may carry "*<0..1>" for a partial deflection (LSU*0.5@40+3). Each direction owns one axis and every item
            // runs on its own clock, so items overlap: LSU@40+10,RSR@42+3 runs forward and turns the camera on the way,
            // LSU@40+2,LSR@40+2 runs diagonally. Without a window focus nothing can be driven by the keyboard, so this is
            // how a run moves on its own (checked headless 2026-12-16 on Yzana Plains: camera, running, the main menu's
            // cursor by d-pad and by stick).
            struct Act { uint64_t at_ms; uint64_t btn; int stick, axis; int32_t value; bool down; };
            std::vector<Act> acts;
            size_t i = 0;
            while (i < spec.size()) {
                size_t j = spec.find_first_of(",; ", i);
                if (j == std::string::npos) j = spec.size();
                std::string item = spec.substr(i, j - i);
                i = j + 1;
                if (item.empty()) continue;
                if (item.rfind("MARK@", 0) == 0) {   // a bug mark at that second, as F8 makes
                    const double at_s = std::atof(item.c_str() + 5);
                    std::thread([at_s] { std::this_thread::sleep_for(std::chrono::duration<double>(at_s)); bug_mark(); }).detach();
                    continue;
                }
                const size_t at = item.find_first_of("@#");
                if (at == std::string::npos) continue;
                std::string name = item.substr(0, at);
                double scale = 1.0;
                if (const size_t star = name.find('*'); star != std::string::npos) {
                    scale = std::clamp(std::atof(name.c_str() + star + 1), 0.0, 1.0);
                    name.resize(star);
                }
                const double when = std::atof(item.c_str() + at + 1);
                double hold = 0.12;
                if (const size_t plus = item.find('+', at); plus != std::string::npos) hold = (std::max)(0.0, std::atof(item.c_str() + plus + 1));
                const uint64_t ms = static_cast<uint64_t>(when * (item[at] == '@' ? 1000.0 : 16.0));
                const uint64_t end = ms + static_cast<uint64_t>(hold * 1000.0);
                const int32_t full = static_cast<int32_t>(std::lround(32767.0 * scale));
                uint64_t bit = 0;
                int stick = -1, axis = 0;
                int32_t v = 0;
                if (name.size() == 3 && (name[0] == 'R' || name[0] == 'L') && name[1] == 'S' && std::strchr("UDLR", name[2])) {
                    stick = name[0] == 'R' ? 1 : 0;
                    axis = (name[2] == 'U' || name[2] == 'D') ? 1 : 0;
                    v = (name[2] == 'U' || name[2] == 'R') ? full : -full;
                } else {
                    for (const route::Bit& b : route::kBits)
                        if (name == b.name) bit = b.bit;
                }
                if (stick < 0 && !bit) {
                    std::fprintf(stderr, "scripted input: '%s' is not a button or a stick direction, ignored\n", item.c_str());
                    continue;
                }
                acts.push_back({ms, bit, stick, axis, v, true});
                acts.push_back({end, bit, stick, axis, v, false});
            }
            std::stable_sort(acts.begin(), acts.end(), [](const Act& a, const Act& b) { return a.at_ms < b.at_ms; });
            const auto start = std::chrono::steady_clock::now();
            int32_t pos[2][2] = {{0, 0}, {0, 0}};   // [stick][axis]
            for (const Act& e : acts) {
                std::this_thread::sleep_until(start + std::chrono::milliseconds(e.at_ms));
                if (e.stick < 0) {
                    if (e.down) src->press(0, e.btn);
                    else src->release(0, e.btn);
                    if (e.down) std::fprintf(stderr, "input: pressed button 0x%llx at %llu ms\n", (unsigned long long)e.btn, (unsigned long long)e.at_ms);
                } else {
                    // the release only centres the axis if no later item of the same axis has taken it over
                    if (e.down) pos[e.stick][e.axis] = e.value;
                    else if (pos[e.stick][e.axis] == e.value) pos[e.stick][e.axis] = 0;
                    src->stick(0, e.stick == 1, pos[e.stick][0], pos[e.stick][1]);
                    std::fprintf(stderr, "input: %s stick now (%d,%d) at %llu ms\n", e.stick == 1 ? "right" : "left",
                                 pos[e.stick][0], pos[e.stick][1], (unsigned long long)e.at_ms);
                }
            }
        }).detach();
        std::fprintf(stderr, "scripted input armed: %s\n", press);
    }
    if (const char *route = std::getenv("XC2_ROUTE")) {   // a recorded run replayed (tools/run/route.ps1)
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;
        route_start(src, route);
    }
    nxrt::config_set("boot", "link", link.c_str());
    // The guest rtld relocates the images itself; when we skip it (host link + direct entry) the host's relocation must stay.
    nxrt::config_set("boot", "guest_relinks", (link == "host" && !addr_override) ? "1" : "0");
    // The application id (add-on content ids are application id + 0x1000 + index), see xc3ns2_data.cpp.
    nxrt::config_set("process", "program_id", "0x010074F013262000");
    // The "Switch 2 Edition" runs the Switch 1 graphics stack (NVN 3.5.0, Maxwell shaders), so its GPU memory
    // keeps Tegra X1 GOB order: with the Switch 2 order every block-linear texture is scrambled (the 16^3 colour
    // LUT came out green and turned the whole scene cyan - HANDOVER section 15).
    nxrt::config_set("nvn", "gob_switch1", "1");
    // Pacing. XC3's Switch 2 Edition runs at 60 fps (its upgrade over the Switch 1 release's 30) and presents with interval 1,
    // so the frame limiter holds the console's 60 Hz display rate. XC3 steps its logic by the clock, not per frame: a 60 Hz run
    // and a 30 Hz run of the same scripted opening show every subtitle at the same wall-clock second (measured 2026-12-08).
    // [nvn] present_interval_hz in nxrt.ini (or NXRT_NVN_PRESENT_INTERVAL_HZ) overrides it; 0 turns pacing off.
    // Above 60 the console rate follows [display] fps_limit (120 to 240; higher is held to 240; 0 = unlocked turns this pacing off) and the frame-gate
    // hook below lets the game's own lock follow it. Read at start: a change in the F1 overlay applies from the next start.
    if (!nxrt::config_has("nvn", "present_interval_hz")) {
        const int cap = play_disp.fps_cap;   // -1 auto (60 here), 0 unlimited
        const std::string hz = cap > 60 ? std::to_string((std::min)(cap, 240)) : cap == 0 ? std::string("0") : std::string("60");
        nxrt::config_set("nvn", "present_interval_hz", hz.c_str());
        if (hz != "60") NXLOG_I("xc3", "fps_limit %d: console frame rate %s (0 = unpaced)", cap, hz.c_str());
    }
    {
        const double pi = nxrt::config_get_double("nvn", "present_interval_hz", 60.0);
        g_fast_frames = pi <= 0 || pi > 60.5;
    }
    // [sched] render_place = spare: the render thread is the busiest thread once the capture took the load off the card. Windows gave it
    // the ideal processor of console core 0 (the game's main thread) and at times ran it on a slower core: the same Colony 9 frame took it
    // 10.8 or 14 ms. On the fast cores that hold no console core it stays near 11 ms. Nothing changes on a CPU with fewer than two such cores.
    if (!nxrt::config_has("sched", "render_place")) nxrt::config_set("sched", "render_place", "spare");
    // [sched] solo_core = 2: console core 2 holds the game's own render thread (guest-83), which sets the frame time in Colony 9 and the
    // City. Other guest threads ran on its physical core's second hardware thread; with that core kept for it, Colony 9 walking at 144
    // fps had 0 to 1 slow frames from the game's side instead of 14 to 20 (7800X3D). Nothing changes on a CPU without SMT.
    if (!nxrt::config_has("sched", "solo_core")) nxrt::config_set("sched", "solo_core", "2");
    // [nvn] tex_prep_stage_kb = 64: a background texture result of 64 KiB or more comes in its own upload buffer, filled by the worker, so
    // the render thread only records the copy. Walking in Millick Meadows (v0.1.61, 144 fps) streams about 130 textures a second, most of
    // them 64 KiB to 1 MiB: with the runtime's 1024 they were copied into upload memory on the render thread (8 to 9 slow frames a minute
    // from it, 1% low 119-121); with 64, 0 or 1 such frames, 1% low 127-129 (two alternated pairs). The same bytes are uploaded.
    if (!nxrt::config_has("nvn", "tex_prep_stage_kb")) nxrt::config_set("nvn", "tex_prep_stage_kb", "64");
    // [nvn] console_size_targets: the motion blur marks which 20 by 20 pixel tiles of the screen move (tile maximum 48f3873e, tile mask
    // 941e7a50, 64x36), then two draws make one rectangle per tile whose size is the mask read at the tile's centre. In a scaled mask that
    // point lies between texels, the two draws covered different areas and the half-size picture showed through as pale bars and corners
    // while the boat boosts (GitHub issue #10). The two maps keep the console's size; the blur itself is still drawn at the render scale.
    if (!nxrt::config_has("nvn", "console_size_targets"))
        nxrt::config_set("nvn", "console_size_targets", "48f3873e0e9398c6,941e7a508fe241f4");
    // [nvn] smooth_rims: seven full-screen backgrounds of the Switch 2 Edition's menus have a ring in their outermost texels, left from when
    // they were enlarged: a dark frame just inside the screen's edges, most visible round "Who will you assist?" (GitHub issue #28). In the
    // order below: mnu003_bg, mnu110_cont07, mnu206_bg, mnu206_cont01, mnu324_bg, mnu623_cont02 (that screen), mnu703_cont01.
    if (!nxrt::config_has("nvn", "smooth_rims"))
        nxrt::config_set("nvn", "smooth_rims",
                         "1280x720:103b0955a26e40f9,1280x720:9bb9440f5bd3bbad,1280x720:a845884e802845ec,2560x1440:07ae354576d22411,"
                         "1280x720:52a0621d2fdf69e0,640x360:36d39c572e6026e0,1280x720:bcb024522157359a");
    xc3_vault_config();
    // XC3's control.nacp (SupportedLanguageFlag 0x70DE) has no American English. The player's [system] language is kept (it was overwritten
    // with British English here, so no other language could be chosen); with "auto" the runtime takes the Windows language, a US English
    // Windows becomes British English, and a language XC3 lacks falls back to British English as well.
    _putenv_s("NXRT_TITLE_SUPPORTED_LANGUAGES", "Japanese,BritishEnglish,French,German,Italian,Spanish,Korean,SimplifiedChinese,TraditionalChinese");
    nxrt::config_set("system", "region", "USA");
    // F11 (see LiveInput) traces the next frame; with this default the trace also writes every sampled texture's prepared
    // bytes next to the render target dumps (texdump_f11\t<id>.bin/.txt/.raw), so a hands-on bug report carries its own
    // textures. NXRT_NVN_TRACE_DUMP_TEX overrides the folder; "off" / "-" / an empty value turns the texture dump off (a multi-frame
    // trace would otherwise write tens of thousands of images).
    if (const char *dump_env = std::getenv("NXRT_NVN_TRACE_DUMP_TEX")) {
        const bool off = !*dump_env || !std::strcmp(dump_env, "off") || !std::strcmp(dump_env, "-");
        if (off) nxrt::config_set("nvn", "trace_dump_tex", "");
    } else {
        nxrt::config_set("nvn", "trace_dump_tex", "texdump_f11");
    }

    // 1+2. map and register
    for (const ModEntry &g : module_table()) {
#ifdef _WIN32
        const std::string path = exefs + "\\" + g.file;
#else
        const std::string path = exefs + "/" + g.file;
#endif
        if (!file_exists(path)) die("module file not found: %s", path.c_str());
        nxrt::LoadOptions lo;
        lo.name = g.file;
        lo.base = g.nx->base;
        std::string err;
        nxrt::Module *m = nxrt::module_load_nso_file(path.c_str(), lo, &err);
        if (!m) die("cannot load %s: %s", path.c_str(), err.c_str());
        if (m->base() != g.nx->base) die("module %s mapped at 0x%llx, lifted for 0x%llx", g.file,
                                         static_cast<unsigned long long>(m->base()), static_cast<unsigned long long>(g.nx->base));
        const nxrt::RegResult r = nxrt::nxmodule_register(m, g.nx, *g.abi);
        if (!r.ok()) die("lifted module %s refused: %s", g.file, r.message.c_str());
        NXLOG_I("boot", "module %s at 0x%llx", g.file, static_cast<unsigned long long>(m->base()));
    }
    nxrt::cheats::load_built_in(exefs);   // what mods changed in this program: the port's own cheat of the same kind stays out of it

    // In the DLL build the lifted modules come from the exe, so ask the table rather than naming nxmod_*.
    const auto module_base = [&](const char *name) -> uint64_t {
        for (const ModEntry &g : module_table())
            if (!std::strcmp(g.file, name)) return g.nx->base;
        die("the module table handed to the runtime has no %s", name);
    };
    const uint64_t main_base = module_base("main");
    g_main_base = main_base;
    g_sdk_base = module_base("sdk");
    g_rtld_base = module_base("rtld");

    // The setup engine supplies these paths only for an installed, compatible
    // manifest. Keep the game's default path free of plug-in loads and workers.
    std::unique_ptr<combat::xc3::Runtime> combat_host;
    if (!prepare_only && main_base == nxrt::mem::kMainBase && nxrt::config_get_bool("xc3", "iris", false)) {
        const auto* build = std::getenv("NXRT_COMBAT_BUILD");
        const auto* package = _wgetenv(L"NXRT_COMBAT_PACKAGE");
        const auto* data = _wgetenv(L"NXRT_COMBAT_DATA");
        if (build && package && data) {
            try {
                combat_host = std::make_unique<combat::xc3::Runtime>();
                auto& controls = combat_host->controls();
                auto pad = nxrt::config_get_int("xc3", "iris_pad", 0);
                if (pad == 1) controls.button = SDL_GAMEPAD_BUTTON_LEFT_STICK;
                if (pad == 2) controls.button = SDL_GAMEPAD_BUTTON_INVALID;
                combat::SettingsV1 settings;
                settings.read = [](const char* key, int fallback) noexcept {
                    if (!key || !std::string_view(key).starts_with("iris_")) return fallback;
                    try {
                        auto value = nxrt::config_get_int("xc3", key, fallback);
                        return value < 0 || value > 500 ? fallback : static_cast<int>(value);
                    } catch (...) { return fallback; }
                };
                settings.write = [](const char* key, int value) noexcept {
                    static constexpr std::string_view writable[] = {
                        "iris_metric", "iris_visibility", "iris_dps", "iris_pad", "iris_retention",
                        "iris_scale", "iris_opacity", "iris_x", "iris_y", "iris_hold",
                        "iris_colour", "iris_red", "iris_green", "iris_blue"};
                    if (!key || value < 0 || value > 500 ||
                        std::find(std::begin(writable), std::end(writable), key) == std::end(writable)) return false;
                    try {
                        if (nxrt::config_write("xc3", key, std::to_string(value))) return true;
                    } catch (...) {}
                    NXLOG_W("combat", "Could not save Iris meter selection");
                    return false;
                };
                std::filesystem::path portrait_root;
                if (!headless) {
                    try {
                        const auto root = nxrt::config_get_str("aoc", "dir", "game/dlc");
                        if (!root.empty()) {
                            const auto* ptr = reinterpret_cast<const char8_t*>(root.data());
                            portrait_root = std::filesystem::absolute(std::filesystem::path(
                                std::u8string_view(ptr, root.size()))) / "010074f013263009" / "romfs";
                        }
                    } catch (...) { portrait_root.clear(); }
                }
                auto reserved = [](int modifier, int button) {
                    return modifier == SDL_GAMEPAD_BUTTON_BACK && button == SDL_GAMEPAD_BUTTON_START;
                };
                if (!headless && controls.conflict(nxrt::play::hud_key_in_use, reserved)) {
                    NXLOG_W("combat", "Iris shortcut conflicts with an existing binding. Check F2 and F3.");
                    combat_host.reset();
                } else if (!combat_host->start(build, package, data, !headless, &settings, portrait_root)) {
                    NXLOG_W("combat", "Could not start Iris. Check the game version and plug-in package.");
                    combat_host.reset();
                } else {
                    if (!headless) nxrt::play::set_hud_shortcuts(controls.toggle_key, controls.visibility_key);
                    NXLOG_I("combat", "Iris enabled");
                }
            } catch (const std::exception&) {
                combat_host.reset();
                NXLOG_W("combat", "Iris startup failed. Continuing without combat analytics.");
            }
        } else {
            NXLOG_W("combat", "Iris is enabled but no compatible package was found at recompdata/mods/Iris.zip.");
        }
    }

    if (!prepare_only) load_code_ahead();
    xc3_vault_install(main_base);   // [xc3] vault: the standalone Heroes' Vault (xc3_vault.cpp)
    xc3_grass_install(main_base);   // [xc3] grass_native: the grass instance build in native code (xc3_grass.cpp)
    xc3_rewards_init(main_base);    // [xc3] cheats + reward_*: battle reward multipliers, run from the frame gate below (xc3_rewards.cpp)
    xc3_cheats_install(main_base);  // [xc3] cheats + damage_taken, arts_ready, pickup_reach...: fights, pick-ups, Affinity Points (xc3_cheats.cpp)
    xc3_hud_install(main_base);     // the HUD's parts at the player's size and place: [xc3] combat_ui_*, field_ui_*, hud_custom, hud_layout (xc3_hud.cpp)
    xc3_leader_install(main_base);  // [xc3] hero_leader: ZL with L or R also switches to the hero in the party (xc3_leader.cpp)
    xc3_theater_install(main_base); // [xc3] theater_outfits: an Event Theater outfit choice numbered as before the last outfit update (xc3_theater.cpp)
    xc3_film_install(main_base);    // [media] film_pace: when the game has taken a film's picture (xc3_film.cpp)
    xc3_chain_speed_install(main_base); // [xc3] chain_attack_speed: Chain Attack and Heroes' Vault Arts (xc3_chain_speed.cpp)
    xc3_vault_walk_install(main_base);  // [xc3] vault_steady_walk: no short slow-down at each attack in Heroes' Vault (xc3_vault_walk.cpp)
    xc3_move_speed_install(main_base);  // [xc3] cheats + move_speed: the party runs faster outside fights (xc3_move_speed.cpp); after the line above, it wraps the same states
    xc3_shapes_install(main_base);  // [xc3] finished_shapes_only: the physics leaves out a shape that is still being made (xc3_shapes.cpp)
    xc3_camera_install(main_base); // [xc3] blend_fast_turns: a fast camera turn is not taken for a cut (xc3_camera.cpp)
    xc3_face_install(main_base);   // keep both facial poses available between animation ticks
    xc3_nav_line_install(main_base); // [xc3] steady_nav_line: the line to an objective is not blended with other points (xc3_nav_line.cpp)
    xc3_far_animation_install(main_base); // [xc3] far_animation: distant characters move as smoothly as near ones (xc3_far_animation.cpp)
    xc3_release_delay_install(main_base); // [xc3] release_by_time: files given back by the clock, not by frames, above 60 fps (xc3_release_delay.cpp)
    xc3_ether_install(main_base);   // Ether Channels: never more orbs in the air than the game has room for (xc3_ether.cpp)
    xc3_music_install(main_base);   // [xc3] chain_attack_music, menu_music: play on instead of changing to that music; battle_music_*: other battle music (xc3_music.cpp)
    xc3_save_date_install();        // [xc3] save_dates: a save dated later than its file was written is read with the file's time (xc3_save_date.cpp)
    xc3::combat_buttons::install(main_base);    // [pad] combat_by_position: fights and shortcuts by position, menus by label (xc3_combat_buttons.cpp)
    xc3::shortcuts::install(main_base);         // keys and spare pad buttons that open a page at once (F1 menu, Key bindings; xc3_shortcuts.cpp)
    xc3::mark_checked::install(main_base);      // Items-style action for lists with unread markers
    xc3::quit_menu::install(main_base);         // [xc3] quit_in_menus: "Return to Desktop" under System, "Quit Game" on the title screen (xc3_quit_menu.cpp)

    // Only the input to the tick countdown. The manager's elapsed time,
    // presentation, movie playback and the game's own frame gate stay intact.
    nxrt::hook_add_mid(g_main_base + 0x148d448, [](Ctx* c, uint64_t, void*) -> int {
        const auto* lim = nxrt::play::limiter();
        if (lim && !nxrt::frame_limiter_unpaced() && xc3_chain_speed_gate() <= 0)
            c->v[0].f[0] = xc3::tick_elapsed(c->v[0].f[0], c->v[1].f[0], lim->target_fps());
        return 0;
    }, nullptr);

    // The frame-rate gate (xc3/sites/sites-main.txt). XC3 ends each frame in 0x7101443300, spinning on a stopwatch until
    // period * vsyncs * 0.997 seconds have passed (period 1/60, vsyncs 1 on Switch 2): its own 60 fps lock, below the
    // runtime's frame limiter. The midhook at 0x71014433a0 sees v0 = period * vsyncs and lowers it to the limiter's rate
    // when that is above 60 (fps_limit 120 to 240), at most to 240 fps (also with fps_limit 0, unlocked, which leaves the
    // display unpaced). At 60 and below the game's own value is left alone. The world moves by the clock, not per frame: the HUD clock
    // advanced 20 game minutes in 20 s at 60 fps and 29 in 29 s with the gate at 120 fps (~95 fps reached, 2026-12-08), so more frames do
    // not make the game run fast.
    nxrt::hook_add_mid(g_main_base + 0x14433a0, [](Ctx* c, uint64_t, void*) -> int {
        // This wait loop can spin thousands of times in a single frame.
        static uint64_t last_prompt_frame = 0;
        const uint64_t presented = nxrt::diag_frame_count();
        if (presented != last_prompt_frame) {
            last_prompt_frame = presented;
            nxrt::play::external_selftest_tick();
            xc3::combat_buttons::tick();
            xc3::quit_menu::tick();
            xc3::prompts::tick();
            {
                const xc3::title::LogoPlace logo = xc3::title::tick(xc3_hud_title_up()) ? xc3::title::kFirstSwitch : xc3::title::LogoPlace{};
                xc3_hud_title_logo({logo.scale, logo.x, logo.y});
            }
            xc3_rewards_tick();
            xc3_cheats_tick(c);
            xc3_move_speed_tick();
            xc3_far_animation_tick();
            hud_tick(c);
            xc3_chain_speed_tick();
        }
        nxrt::FrameLimiter* lim = g_fast_frames ? nxrt::play::limiter() : nullptr;
        const float rush = xc3_chain_speed_gate();   // a Chain Attack sped up past what the limit gives: its own rate for that long
        if (!lim && rush <= 0) {
            if (g_gate_lifted.load(std::memory_order_relaxed)) {
                g_gate_lifted.store(false, std::memory_order_relaxed);
                nxrt::set_present_smooth_period_ns(0);
            }
            if (c->v[8].f[0] > c->v[0].f[0] * 0.997f) xc3_chain_speed_stretch(c->v[8].f[0]);
            return 0;
        }
        const double fps = rush > 0 ? 1.0 / rush : lim->effective_fps();
        const float own = c->v[0].f[0];
        // Never shorter than 1/240 s on average (the catch-up below takes at most a tenth off single frames), the highest rate the
        // tests were made at. Until v0.1.84 it was 144: at 240 every load of a save crashed, because the game counts frames before it
        // gives a file back (xc3_release_delay.cpp).
        constexpr double kMaxGameFps = 240.0;
        float t = own;
        if (own > 0 && own <= 1.0f / 59.5f && (fps <= 0 || fps > 60.5))
            t = static_cast<float>(1.0 / (fps <= 0 || fps > kMaxGameFps ? kMaxGameFps : fps));
        static float logged = -1;
        g_gate_lifted.store(t > 0 && t < own, std::memory_order_relaxed);
        if (t != logged && rush <= 0) {
            logged = t;
            NXLOG_I("xc3", "frame gate: the game's own wait %.2f ms, used %.2f ms (limiter %.1f fps)", own * 1e3, t * 1e3, fps);
        }
        // The game starts this wait again after every frame, so a frame that is 0.3 ms late moves all later ones: work of 6.2 ms on
        // average but sometimes 7.2 never reached 144. Above 60 fps the next waits are shorter by what was lost, each by a tenth at
        // most and 1.5 ms in all, so the average stays at the limit. A frame over 3 ms late (a load, a hitch) is not made up.
        float use = t;
        static const bool catch_up = nxrt::config_get_bool("xc3", "gate_catch_up", true);
        if (catch_up && t > 0 && t < own) {
            static float lost = 0;
            constexpr float kGate = 0.997f;   // the game's own factor, applied to v0 right after this hook
            use = t - lost < t * 0.9f ? t * 0.9f : t - lost;
            const float spent = c->v[8].f[0];
            if (spent > use * kGate) {        // the wait ends with this turn
                const float late = spent - t * kGate;
                lost = late > 0.003f ? 0.0f : std::clamp(lost + late, 0.0f, 0.0015f);
            }
        }
        c->v[0].f[0] = use;
        const bool sped_up = c->v[8].f[0] > use * 0.997f && xc3_chain_speed_stretch(c->v[8].f[0]);
        // Above 60 fps the render thread holds a present that would come sooner than one gate period after the previous one (less a
        // quarter millisecond), so the frames reach the screen as evenly as the gate hands them over ([nvn] present_smooth).
        {
            const uint64_t want = (t > 0 && t < own && rush <= 0) ? static_cast<uint64_t>(static_cast<double>(t) * 1e9) : 0;
            if (nxrt::present_smooth_period_ns() != want) nxrt::set_present_smooth_period_ns(want);
        }
        // The game's own frame rate (main+0x1b089a0, 30 or 60, set once at start by 0x7100013260 and read through
        // 0x710143d4e0 in about 110 places). The world moves by the clock, but the screen layouts and other per-frame
        // animation step by 30 / this value a frame: with the gate lifted to 120 the objective marker's pulse took 58
        // frames (0.48 s) where it takes 58 frames (0.97 s) at 60, and the title screen's glow 60 frames (0.5 s for 1.0 s).
        // While the gate is lifted the value follows the frame rate actually reached, never under 60: every comparison
        // in the game is "== 30" or ">= 60", so 61 to 240 takes the 60 fps paths. [xc3] rate_sync = false leaves it at 60.
        static const bool sync = nxrt::config_get_bool("xc3", "rate_sync", true);
        if (sync && t > 0 && t < own && !sped_up && rush <= 0) {
            // This hook runs once per turn of the game's wait loop, several times a frame: the count of presented
            // frames says when a new one has begun.
            // Frames over time in windows of a fifth of a second (an average of frame times would lean towards the
            // slow frames and run the animation fast).
            static uint64_t win_ns = 0, win_frames = 0;
            static double avg = 0;   // seconds per frame in the last window
            const uint64_t frames = nxrt::diag_frame_count();
            if (frames != win_frames) {
                const uint64_t now = nxrt::FrameLimiter::now_ns();
                if (win_ns == 0 || frames < win_frames) {
                    win_ns = now;
                    win_frames = frames;
                } else if (now - win_ns >= 200000000ull) {
                    const double dt = static_cast<double>(now - win_ns) * 1e-9 / static_cast<double>(frames - win_frames);
                    if (dt < 0.1) avg = dt;   // a stall (loading, a shader compile) is not the frame rate
                    win_ns = now;
                    win_frames = frames;
                }
            }
            const int cap = static_cast<int>(1.0f / t + 0.5f);
            int want = avg > 0 ? static_cast<int>(1.0 / avg + 0.5) : cap;
            want = want < 60 ? 60 : want > cap ? cap : want;
            uint32_t* rate = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_main_base + 0x1b089a0));
            const int have = static_cast<int>(*rate);
            if (have >= 60 && have <= 1000 && (want - have >= 2 || have - want >= 2 || (want == cap && have != cap))) {
                static bool said = false;
                if (!said) {
                    said = true;
                    NXLOG_I("xc3", "rate sync: the game's own frame rate %d now follows the frame rate reached (60 to %d), so per-frame animation keeps its speed", have, cap);
                }
                *rate = static_cast<uint32_t>(want);
                static const bool trace = std::getenv("XC3_RATE_SYNC_LOG") != nullptr;   // every change, for tests
                if (trace) NXLOG_I("xc3", "rate sync: %d -> %d (frame time %.2f ms)", have, want, avg * 1e3);
            }
        }
        return 0;
    });

    // Field of view (xc3/sites/sites-main.txt): [xc3] fov = degrees added to the 3D camera's vertical field of view, 0..30
    // (default 0: the game's own camera). The hooks sit where the game camera's field of view (degrees) is copied into
    // the render camera, which every projection, frustum and render pass reads, and where one projection reads it
    // directly; each value is fresh from the game camera every frame, so the offset never adds up.
    {
        const double fov = nxrt::config_get_double("xc3", "fov", 0.0);
        static float s_fov_add = 0.0f;
        s_fov_add = static_cast<float>(fov < 0 ? 0 : fov > 30 ? 30 : fov);
        if (s_fov_add > 0) {
            NXLOG_I("xc3", "field of view: +%.1f degrees", s_fov_add);
            // offset in main, the s register that holds the degrees
            static const struct { uint32_t off; int reg; } kFovSites[] = {
                {0x0016234, 0}, {0x00168f8, 0}, {0x0016a9c, 1},
            };
            for (const auto& site : kFovSites)
                nxrt::hook_add_mid(g_main_base + site.off, [](Ctx* c, uint64_t addr, void* user) -> int {
                    const int reg = static_cast<int>(reinterpret_cast<intptr_t>(user));
                    const float own = c->v[reg].f[0];
                    if (own > 1.0f && own < 150.0f) c->v[reg].f[0] = own + s_fov_add;
                    static std::atomic<int> lines{0};
                    if (lines.fetch_add(1) < 10)
                        NXLOG_I("xc3", "field of view at 0x%llx: the game's %.2f degrees, drawn at %.2f", static_cast<unsigned long long>(addr), own, c->v[reg].f[0]);
                    return 0;
                }, reinterpret_cast<void*>(static_cast<intptr_t>(site.reg)));
        }
    }

    // Grass draw distance (xc3/sites/sites-main.txt): [xc3] grass_distance = a multiplier on how far from the camera
    // the map's grass is planted, 1..8 (default 1: the game's own, handed on untouched). The game plants grass in square
    // cells around the camera, one layer of the map per frame; 0x710101ed40 hands each layer's range in metres (s0)
    // to one of three routines, hooked at their entry. Measured on Yzana Plains with 4: the 20 m layer reached 85 m
    // (318 -> 2280 plants) and the three 25 m layers 105 m (40 -> 216 plants each), from a cell pool of 2.9 MB that
    // was under half used. Layers of kind 3 in mode 0 (the densest ground cover) are not changed: the game replaces
    // their range with a fixed 50 m after the hook; [xc3] grass_dense_distance, below, scales that one.
    // The cell bitmap has a bit for each cell of a layer, (2 * range / cell + 1) squared: 4 x 25 m over 20 m cells is 121. The
    // game's is the first 8 KiB of the cell pool's allocation and it never checks it, so a larger range clears and marks the
    // first planted cells behind it, and the next walk over the layer's cells crashes (0x710101feec). The wide dense routine
    // 0x7101023840 is the one that gets there: 10 m cells and one square for each of up to 5 detail levels, so 56 cells
    // to each side is its most in the game's own bitmap. The other two have one square and cells of 10 m or more: 127. The
    // pool is made with a bitmap of 64 KiB (below), which holds 127 cells to each side for all three. The range stops there.
    //
    // The draw distances are read again four times a second, so a change in the F1 menu shows in the running game. The
    // hooks are always there; at 1 they hand the game's own value on untouched. The routines return at once while the
    // camera stays in the cell it was in at their last call (x1 = that position, one per layer), so a changed setting
    // would show only after walking on: grass_replant then writes the -10000 there with which the game itself says "not
    // done yet, go on with this layer". The cells planted already stay, the missing ones follow, at most 26 a call.
    // With a distance above 1 the call goes through xc3_grass_plant (xc3_grass.cpp), which also plants again where the ground
    // came in after the grass.
    static const auto live_mul = [](const char* key, const char* name, std::atomic<float>& cur, std::atomic<int64_t>& next, float hi) -> float {
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (now >= next.load(std::memory_order_relaxed)) {
            next.store(now + 250, std::memory_order_relaxed);
            double g = nxrt::config_get_double("xc3", key, 1.0);
            const float v = static_cast<float>(g >= 1 ? (g > hi ? hi : g) : 1);        // also 1 for a value that is not a number
            if (cur.exchange(v, std::memory_order_relaxed) != v) NXLOG_I("xc3", "%s: x%.2f", name, v);
        }
        return cur.load(std::memory_order_relaxed);
    };
    static std::atomic<bool> s_big_bitmap{false};           // the cell pool was made with the larger bitmap
    static std::atomic<float> s_dense{1.0f};
    static std::atomic<int64_t> s_dense_next{0};
    static const auto grass_replant = [](Ctx* c, float mul, float dense) {
        static std::atomic<uint64_t> s_used[256];           // by layer: the two settings its cells were planted with
        uint32_t a, b;
        std::memcpy(&a, &mul, 4);
        std::memcpy(&b, &dense, 4);
        const uint64_t now = static_cast<uint64_t>(a) << 32 | b;
        const uint64_t was = s_used[c->x[2] & 255].exchange(now, std::memory_order_relaxed);
        if (!was || was == now) return;                     // the first call for a layer plants everything anyway
        const float away = -10000.0f;
        std::memcpy(reinterpret_cast<void*>(c->x[1]), &away, 4);
        std::memcpy(reinterpret_cast<void*>(c->x[1] + 8), &away, 4);
    };
    {
        static std::atomic<float> s_grass{1.0f};
        static std::atomic<int64_t> s_grass_next{0};
        for (const uint32_t off : {0x1022160u, 0x1022d00u, 0x1023840u})
            nxrt::hook_add_entry(g_main_base + off, [](Ctx* c, uint64_t addr, void*) -> int {
                if (xc3_grass_planting()) return 0;         // called from there: the range is set already
                const float mul = live_mul("grass_distance", "grass distance", s_grass, s_grass_next, 8.0f);
                const float dense = live_mul("grass_dense_distance", "dense grass distance", s_dense, s_dense_next, 4.0f);
                grass_replant(c, mul, dense);
                if (mul <= 1.0f) return dense > 1.0f ? xc3_grass_plant(c, addr) : 0;
                const float own = c->v[0].f[0];
                const float most = addr == g_main_base + 0x1023840u && !s_big_bitmap.load(std::memory_order_relaxed) ? 565.0f : 1275.0f;   // what the cell bitmap holds
                if (own > 0.0f && own < 500.0f) c->v[0].f[0] = (std::max)(own, (std::min)(own * mul, most));
                if (own > 0.0f && own < 500.0f && own * mul > most) {
                    static std::atomic<int> capped{0};
                    if (capped.fetch_add(1) < 3)
                        NXLOG_I("xc3", "grass distance: layer %d, the game's %.1f m, stops at %.1f m (the cell bitmap holds no more)", static_cast<int>(c->x[2]), own, c->v[0].f[0]);
                }
                static std::atomic<int> lines{0};
                if (lines.fetch_add(1) < 10)
                    NXLOG_I("xc3", "grass distance at 0x%llx: layer %d, the game's %.1f m, handed on as %.1f m", static_cast<unsigned long long>(addr),
                            static_cast<int>(c->x[2]), own, c->v[0].f[0]);
                return xc3_grass_plant(c, addr);
            });
    }
    // Dense grass distance: [xc3] grass_dense_distance, 1..4 (default 1). The thick carpet of grass is a layer of kind 3
    // in mode 0: 0x7101022d00 throws the range it was handed away and plants it within a fixed 50 m, in 5 m cells. At
    // 0x7101022dd8 the range is settled in s8 and the cell size in w12 for all three modes; this scales s8 when the
    // cells are 5 m. The cost grows with the square of the range, and most of it was not this routine but the instance
    // build that rewrites every planted plant's record each frame (0x7101029620): unlocked in Millick Meadows, 140 fps
    // at 1 and about 90 at 2 with the game's code; since v0.1.60 that build is native (xc3_grass.cpp).
    //
    // Three pieces of memory are as large as the game's own ranges need, and the game checks none of them while it draws:
    //   the cell pool      2.75 MiB  every layer's planted cells. Empty: cells ahead of the party are never planted
    //   the visible list   192 KiB   the cells in view, written anew each frame. Full: it writes over what lies behind it
    //   the plant records  3 MiB     one a plant and a map object in view, each frame. Full: the same
    // The first two, with the cell bitmap of the note above, are one allocation of 3.0 MiB made by 0x71010603a0 when grass is
    // first planted and again when a save is loaded: bitmap, pool from +0x2000, list from +0x2c2000, two small tables. The pool
    // has a free list at +0x128; three quarters of it are in use in Millick Meadows at the game's ranges. When it is made, the
    // allocation grows to what the highest setting needs, whatever the setting is, so that the F1 menu's choice applies in the
    // running game: the pool to 16 times the size (4 squared; the extra memory goes on the free list as a second block: blocks
    // are linked by pointers, never by address, and the allocation is freed whole), and behind it a bitmap of 64 KiB and a list
    // of a tenth of the pool, whose two pointers are put in place of the game's. A listed cell takes at least 128 bytes
    // of the pool and at most 12 of the list, so the pool is empty before the list is full. Measured with the grass at 8 and the
    // dense grass at 4: 20 MiB of the 44 on the Ribbi Flats plain, 188 KiB of list in Millick Meadows while turning.
    // The records' buffer is made once with the renderer, from a size in the program's data (main + 0x1b05ba0, two frames'
    // worth; read by 0x710106ada0 alone): 16 MiB instead of 6. Most measured: 2.2 MiB a frame. xc3_grass.cpp leaves a layer
    // out when the rest of it would not hold the layer; the two smaller builders, 0x710102a260 and 0x710102ac00, and the map
    // objects do not look, so the size is what keeps them safe.
    static std::atomic<float> s_dense_room{1.0f};   // the multiplier the pool was made for
    {
        uint32_t& records = *reinterpret_cast<uint32_t*>(g_main_base + 0x1b05ba0);
        if (records == 0x600000u) records = 0x1000000u;
        else NXLOG_W("xc3", "the plant records' buffer is 0x%x bytes in this program, 0x600000 expected: left alone", records);
    }
    {
        static constexpr uint32_t kPool = 0x2c0000u, kAll = 0x2f5a20u;                 // the game's pool and its whole allocation
        static constexpr uint32_t kExtra = kPool * (4 * 4 - 1);                        // room for 4, the highest setting: the square of it
        static constexpr uint32_t kBitmap = 0x10000u, kList = (kPool + kExtra) / 10 & ~0xfffu;
        static bool s_grown = false;
        nxrt::hook_add_mid(g_main_base + 0x1060df8, [](Ctx* c, uint64_t, void*) -> int {   // w1 = the allocation's size
            s_grown = static_cast<uint32_t>(c->x[1]) == kAll;
            if (s_grown) {
                c->x[1] = kAll + kExtra + kBitmap + kList;
            } else {
                s_dense_room.store(1.0f);
                s_big_bitmap.store(false);
            }
            return 0;
        });
        nxrt::hook_add_mid(g_main_base + 0x1060e8c, [](Ctx* c, uint64_t, void*) -> int {   // the pool's first block is set
            if (!s_grown) return 0;
            const uint64_t pool = c->x[19];
            uint64_t base, first;
            std::memcpy(&base, reinterpret_cast<const void*>(c->x[20] + 0xb8), 8);
            std::memcpy(&first, reinterpret_cast<const void*>(pool + 0x128), 8);
            const uint64_t extra = base + kAll, bitmap = extra + kExtra, list = bitmap + kBitmap;
            std::memset(reinterpret_cast<void*>(extra), 0, 0x58);
            std::memcpy(reinterpret_cast<void*>(extra + 0x1c), &kExtra, 4);
            std::memcpy(reinterpret_cast<void*>(extra + 0x30), &first, 8);   // after the first block on the free list
            std::memcpy(reinterpret_cast<void*>(first + 0x28), &extra, 8);
            std::memcpy(reinterpret_cast<void*>(pool + 0x130), &extra, 8);   // the list's last block
            std::memcpy(reinterpret_cast<void*>(c->x[20] + 0x90), &bitmap, 8);
            std::memcpy(reinterpret_cast<void*>(c->x[20] + 0xa0), &list, 8);
            s_big_bitmap.store(true);
            s_dense_room.store(4.0f);
            NXLOG_I("xc3", "grass: cell pool made %.2f MiB (the game's 2.75), visible list %u KiB (192)", (kPool + kExtra) / 1048576.0, kList >> 10);
            s_grown = false;
            return 0;
        });
    }
    {
        nxrt::hook_add_mid(g_main_base + 0x1022dd8, [](Ctx* c, uint64_t, void*) -> int {
            if (static_cast<uint32_t>(c->x[12]) != 5) return 0;
            float mul = live_mul("grass_dense_distance", "dense grass distance", s_dense, s_dense_next, 4.0f);
            const float room = s_dense_room.load(std::memory_order_relaxed);
            if (mul > room) {
                static std::atomic<bool> said{false};
                if (!said.exchange(true))
                    NXLOG_I("xc3", "dense grass distance: x%.2f asked for, the grass cell pool holds x%.2f", mul, room);
                mul = room;
            }
            if (mul <= 1.0f) return 0;
            const float own = c->v[8].f[0];
            if (own > 0.0f && own < 500.0f) c->v[8].f[0] = own * mul;
            static std::atomic<int> lines{0};
            if (lines.fetch_add(1) < 3)
                NXLOG_I("xc3", "dense grass distance: layer %d, the game's %.1f m, planted to %.1f m", static_cast<int>(c->x[22]), own, c->v[8].f[0]);
            return 0;
        });
    }
    // Field models (including the four machines on Yzana Plains). The common test at 0x710056e690
    // also runs for other systems. Its epilogue restored LR at +0x190, with the 0x50-byte frame still
    // live. Only the two calls in 0x710056f530 have a parent LR at sp + 0x50 + 0x28 that we inspect.
    // The model manager calls that pair at 0x7100577b20. Scale both squared limits (100/120 m for
    // these machines), keeping the gap between appearing and disappearing, height and angle tests.
    {
        static std::atomic<float> s_model{1.0f};
        static std::atomic<int64_t> s_model_next{0};
        nxrt::hook_add_mid(g_main_base + 0x56e82c, [](Ctx* c, uint64_t, void*) -> int {
            if (c->x[30] != g_main_base + 0x56f560 && c->x[30] != g_main_base + 0x56f56c) return 0;
            uint64_t caller;
            std::memcpy(&caller, reinterpret_cast<const void*>(c->x[31] + 0x78), sizeof caller);
            if (caller != g_main_base + 0x577b24) return 0;
            uint32_t origin;
            std::memcpy(&origin, reinterpret_cast<const void*>(c->x[19] + 0x18), sizeof origin);
            if (origin != 1) return 0;   // camera only, never party proximity
            const float mul = live_mul("field_model_distance", "field model distance", s_model, s_model_next, 4.0f);
            if (mul > 1.0f && c->v[4].f[0] > 0.0f) c->v[4].f[0] *= mul * mul;
            return 0;
        });
    }
    // Scenery draw distance (xc3/sites/sites-main.txt): [xc3] scenery_distance = a multiplier on the distances at which
    // the map's own objects (rocks, cliffs, trees, buildings) appear and change to a more detailed model, 1..4
    // (default 1: nothing is changed). 0x71010e51c0 walks the map's visibility tree once per view: a node is skipped
    // when the camera is past its range (0x71010e58c0), an object picks the first of its models whose range reaches
    // the camera and fades out over the last eighth of the last one's (0x71010e5b60). Both compare squared distances,
    // so dividing the camera's squared distance by the square of the setting stretches every range alike. The walk's
    // own near range (s8, which decides between two draw lists) is divided too and so stays where the game has it.
    // The setting is read once per walk: the other three run for every node and object.
    // The objects in view are linked lists and their copies for cross-fading have a counter the game checks, so no table of the
    // game's sets the limit; the time they take to draw does. Objects in view on the Ribbi Flats plain at 1, 2, 3, 4, 8 and 16:
    // 2640, 4310, 5120, 5540, 5950, 5970. Past 4 hardly anything is left to appear.
    {
        static std::atomic<float> s_scenery{1.0f};
        static std::atomic<int64_t> s_scenery_next{0};
        static std::atomic<float> s_scenery_k{1.0f};   // 1 / setting squared
        nxrt::hook_add_entry(g_main_base + 0x10e51c0, [](Ctx*, uint64_t, void*) -> int {
            const float mul = live_mul("scenery_distance", "scenery distance", s_scenery, s_scenery_next, 4.0f);
            s_scenery_k.store(1.0f / (mul * mul), std::memory_order_relaxed);
            return 0;
        });
        nxrt::hook_add_mid(g_main_base + 0x10e58f8, [](Ctx* c, uint64_t, void*) -> int {   // s1 = squared distance to a node
            c->v[1].f[0] *= s_scenery_k.load(std::memory_order_relaxed);
            return 0;
        });
        nxrt::hook_add_mid(g_main_base + 0x10e5bd4, [](Ctx* c, uint64_t, void*) -> int {   // s0 = squared distance to an object
            c->v[0].f[0] *= s_scenery_k.load(std::memory_order_relaxed);
            return 0;
        });
        nxrt::hook_add_mid(g_main_base + 0x10e5d8c, [](Ctx* c, uint64_t, void*) -> int {   // s8 = squared near range
            c->v[8].f[0] *= s_scenery_k.load(std::memory_order_relaxed);
            return 0;
        });
    }
    // Shadow distance (xc3/sites/sites-main.txt): [xc3] shadow_distance = a multiplier on how far from the camera the
    // sun's shadows stay sharp, 1..2 (default 1: the game's own values, nothing is written). The game draws three square
    // shadow maps of 1024 x 1024 around the camera, on a field typically 25, 150 and 762 m in radius; past the middle one
    // a texel covers 1.5 m and a shadow is a soft smudge. The nearest two radii are multiplied as the setup routine
    // (0x7101083740) loads them, and the renderer's own map scale (a float only that routine reads, 1 in the game) is
    // set to the same value, so the near shadows keep their detail over the longer reach and the far map gets finer.
    // The game makes its maps again by itself when their size changes. No radius goes past the far map's.
    // Shadow quality: [xc3] shadow_quality = a multiplier on the maps' size alone, 1..4, on top of that one: finer
    // outlines at the same reach. Both together stop at 8 (8192 x 8192; about 4 GB more video memory than the game's own
    // size), on a card with less than 16 GB at 4. The characters'
    // shadows and those of lamps and fires are in maps of their own, whose sizes the game looks up in a table of six
    // (0x71014edda0, read by 0x710109e750 and 0x710109ed60 alone; the sun on the characters takes the fourth, 1024). The
    // table is scaled too, to kLightMax at most. The game compares each frame and makes the characters' map again.
    {
        static std::atomic<float> s_shadow{1.0f}, s_shadow_q{1.0f};
        static std::atomic<int64_t> s_shadow_next{0}, s_shadow_q_next{0};
        static float s_scale_own = 0.0f;      // the renderer's own scale while ours is in place (only the setup routine's thread)
        nxrt::hook_add_entry(g_main_base + 0x1083740, [](Ctx*, uint64_t, void*) -> int {
            float mul = live_mul("shadow_distance", "shadow distance", s_shadow, s_shadow_next, 2.0f) *
                        live_mul("shadow_quality", "shadow quality", s_shadow_q, s_shadow_q_next, 4.0f);
            if (mul > 4.0f) {
                static uint64_t vram = 0;             // MiB; 0 until the back end knows
                if (!vram) vram = nxrt::nvn::vram_live_info().vram_total_mb;
                mul = (std::min)(mul, vram >= 15000 ? 8.0f : 4.0f);
            }
            {
                constexpr float kLightMax = 4096.0f;
                static float own[6] = {};             // the game's own table while ours is in place
                static float applied = 1.0f;
                const float q = s_shadow_q.load(std::memory_order_relaxed);
                if (q != applied) {
                    float* table = reinterpret_cast<float*>(g_main_base + 0x14edda0);   // in the program's read-only data
                    if (own[0] == 0.0f) std::copy_n(table, 6, own);
                    if (nxrt::mem::protect(g_main_base + 0x14ed000, 0x1000, nxrt::mem::Prot::RW)) {
                        for (int i = 0; i < 6; ++i) table[i] = (std::max)(own[i], (std::min)(own[i] * q, kLightMax));
                        nxrt::mem::protect(g_main_base + 0x14ed000, 0x1000, nxrt::mem::Prot::R);
                    }
                    applied = q;
                }
                // the sizes in use now: the back end releases the maps of other sizes, which the game keeps
                auto& sm = nxrt::gfx::tuning().shadow_maps;
                static float told_mul = 0.0f, told_q = 0.0f;
                if (mul != told_mul || q != told_q) {
                    told_mul = mul;
                    told_q = q;
                    for (int i = 0; i < 6; ++i)
                        sm.width[i].store(static_cast<int>(reinterpret_cast<const float*>(g_main_base + 0x14edda0)[i]), std::memory_order_relaxed);
                    sm.width[6].store(static_cast<int>(1024.0f * (std::max)(mul, 1.0f)), std::memory_order_relaxed);
                    sm.frames.store(0, std::memory_order_relaxed);
                    sm.changes.fetch_add(1, std::memory_order_release);
                }
                sm.frames.fetch_add(1, std::memory_order_relaxed);
            }
            const uint64_t renderer = *reinterpret_cast<const uint64_t*>(g_main_base + 0x1b408c0);
            if (!renderer) return 0;
            float& scale = *reinterpret_cast<float*>(renderer + 0x1cc24);
            if (mul > 1.0f) {
                if (s_scale_own == 0.0f) s_scale_own = scale;
                scale = s_scale_own * mul;
            } else if (s_scale_own != 0.0f) {
                scale = s_scale_own;
                s_scale_own = 0.0f;
            }
            return 0;
        });
        for (const uint32_t off : {0x1083dccu, 0x1083eccu})
            nxrt::hook_add_mid(g_main_base + off, [](Ctx* c, uint64_t, void*) -> int {
                const float mul = s_shadow.load(std::memory_order_relaxed);
                if (mul <= 1.0f) return 0;
                const float own = c->v[2].f[0];
                const float far_radius = *reinterpret_cast<const float*>(c->x[19] + 0x394);
                c->v[2].f[0] = (std::max)(own, (std::min)(own * mul, far_radius));
                return 0;
            });
    }
    // Pickup draw distance (xc3/sites/sites-main.txt): [xc3] pickup_distance = a multiplier on the distance at which
    // a collectable or dropped item on the field stops being a mote of light and shows its item model, 1..4
    // (default 1: the game's own 30 m, handed on untouched). The item's update routine (0x7100bfd5a0) loads the range
    // (DropItem.bin +0x24) into s0 at 0x7100bfdb70 and compares it with the horizontal distance to the party: inside
    // it the model fades in, outside it fades out and only the mote is left. Measured in Everblight Plain with 3:
    // the items between 35 and 87 m, motes at 1, showed their models. Items exist to about 100 m, so 4 covers all:
    // of 7 or 8 items around the party on the Ribbi Flats plain 6 show at 4, 7 at 8, too far away to be seen as more than a dot.
    {
        static std::atomic<float> s_pickup{1.0f};
        static std::atomic<int64_t> s_pickup_next{0};
        nxrt::hook_add_mid(g_main_base + 0xbfdb74, [](Ctx* c, uint64_t, void*) -> int {
            const float mul = live_mul("pickup_distance", "pickup distance", s_pickup, s_pickup_next, 4.0f);
            if (mul <= 1.0f) return 0;
            const float own = c->v[0].f[0];
            if (own > 0.0f && own < 500.0f) c->v[0].f[0] = own * mul;
            static std::atomic<int> lines{0};
            if (lines.fetch_add(1) < 3) NXLOG_I("xc3", "pickup distance: the game's %.1f m, handed on as %.1f m", own, c->v[0].f[0]);
            return 0;
        });
    }
    // Enemies that do not notice the party ([xc3] no_aggro, a developer switch for test runs; off by default and then
    // nothing is hooked). A field enemy that is not fighting runs 0x71001569c0 when it checks for the party (xc3/sites/sites-main.txt):
    // it reads the enemy's sight and hearing ranges and its three detection kinds, tests the party against them
    // (Enemy.bin +0x40/+0x44, FLD_EnemyData FlgLevAttack, the "more than five levels below the party" rule) and starts
    // the notice. Skipped, no enemy notices anyone (Yzana Plains, 2026-12-16: the Light Skeeters leave the party alone).
    if (nxrt::config_get_bool("xc3", "no_aggro", false)) {
        nxrt::hook_add_entry(g_main_base + 0x1569c0, [](Ctx*, uint64_t, void*) -> int {
            static std::atomic<uint64_t> calls{0};
            const uint64_t n = calls.fetch_add(1) + 1;
            if (n == 1 || n == 10 || n == 100 || n == 1000 || n == 10000) NXLOG_I("xc3", "no_aggro: enemy detection skipped (%llu so far)", static_cast<unsigned long long>(n));
            return 1;
        });
    }
    // The 3D view's camera, for AMD FSR: it compares depths in metres and wants the distances of the near and far planes and the field of
    // view, which the game's own call to the console's DLSS does not carry. Where the game sets the view up they stand in s5, s3 and s6
    // (0.1 to 0.35 m, 40 or 80 km, 40 to 70 degrees seen).
    nxrt::hook_add_mid(g_main_base + 0xfcd1a8, [](Ctx* c, uint64_t, void*) -> int {
        const float n = c->v[5].f[0], f = c->v[3].f[0], fov = c->v[6].f[0];
        if (n > 0.0f && n < f && f < 1e9f && fov > 0.05f && fov < 3.0f) {
            nxrt::gfx::tuning().camera_near.store(n, std::memory_order_relaxed);
            nxrt::gfx::tuning().camera_far.store(f, std::memory_order_relaxed);
            nxrt::gfx::tuning().camera_fov_y.store(fov, std::memory_order_relaxed);
        }
        return 0;
    });
    // Keep XC3's 16:9 render targets. Scale the camera and culling aspect by
    // display aspect / (16:9), then fit the HUD on the shorter axis at replay.
    {
        const std::string asp = nxrt::config_get_str("xc3", "aspect", "16:9");
        double ratio = 16.0 / 9.0;
        if (asp == "21:9") ratio = 64.0 / 27.0;        // 2560x1080, 3440x1440 (43:18) is within 1 %
        else if (asp == "16:10") ratio = 16.0 / 10.0;
        else if (asp == "32:9") ratio = 32.0 / 9.0;
        static double s_k = 1.0;
        static bool s_hud_fit = false;
        s_k = ratio / (16.0 / 9.0);
        if (std::fabs(s_k - 1.0) > 0.01) {
            NXLOG_I("xc3", "aspect %s: 3D view ratio %.4f", asp.c_str(), ratio);
            // The battle Arts palette and the Tactics label are a UI layer with a perspective projection of its own at the 3D view's aspect
            // (GitHub issue #2: at 21:9 they sat towards the middle in both HUD modes); the replay widens that layer back by this factor.
            nxrt::gfx::tuning().ui_view_aspect.store(static_cast<float>(s_k));
            // Fit 16:9 UI inside the output. Tall displays use vertical padding.
            if (nxrt::config_get_str("xc3", "hud", "fit") != "stretch") {
                s_hud_fit = true;
                nxrt::gfx::tuning().ui_squeeze.store(static_cast<float>(s_k));
                NXLOG_I("xc3", "aspect: centred 16:9 HUD (ratio scale %.4f)", s_k);
                // The Arts palette (right) and the Tactics label (left) out to the screen's corners, the rest of the HUD stays centred.
                if (s_k > 1.0 && nxrt::config_get_str("xc3", "arts_palette", "hud") == "corner") {
                    nxrt::gfx::tuning().ui_tilted_to_edge.store(true);
                    NXLOG_I("xc3", "aspect: Arts palette in the screen's corners");
                }
            }
            nxrt::hook_add_mid(g_main_base + 0xfcd1a8, [](Ctx* c, uint64_t, void*) -> int {
                nxrt::nvn::set_keep_aspect(false);
                const float a = c->v[4].f[0];
                if (std::fabs(a - 16.0f / 9.0f) < 0.02f) c->v[4].f[0] = static_cast<float>(a * s_k);
                static std::atomic<int> n{0};
                if (n.fetch_add(1) < 2) NXLOG_I("xc3", "display: render view aspect %.4f -> %.4f", a, c->v[4].f[0]);
                return 0;
            });
            nxrt::hook_add_entry(g_main_base + 0x143c230, [](Ctx* c, uint64_t, void*) -> int {
                const uint64_t dev = *reinterpret_cast<const uint64_t*>(g_main_base + 0x1b40b20);
                if (!dev) return 0;
                // The HUD's world-to-screen conversion (markers, name plates; its call returns to 0x7101476200) keeps the real width when
                // the HUD is narrowed: its 16:9 answer, narrowed with the rest of the HUD, lands on the squeezed 3D point.
                if (s_hud_fit && c->x[30] == g_main_base + 0x1476200) return 0;
                const uint64_t fn = *reinterpret_cast<const uint64_t*>(*reinterpret_cast<const uint64_t*>(dev) + 0xb0);
                const uint64_t lr = c->x[30], sp = c->x[31];
                c->x[0] = dev;
                nxrt::dispatch_call(c, fn);      // the device's own getter, then widened
                c->x[30] = lr;
                c->x[31] = sp;
                c->x[0] = static_cast<uint32_t>(static_cast<uint32_t>(c->x[0]) * s_k + 0.5) & ~1u;
                return 1;
            });
        }
    }

    // Debug: log the arguments of Monolith's allocator (the site is compiled in by --sites build\sites-main.txt).
    nxrt::hook_add_entry(g_sdk_base + 0x8f514, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "heap impl: SetHeapSize(out=0x%llx size=0x%llx)\n", (unsigned long long)c->x[1], (unsigned long long)c->x[2]);
        return 0;
    });
    nxrt::hook_add_mid(g_sdk_base + 0x8f52c, [](Ctx* c, uint64_t, void*) -> int {
        std::fprintf(stderr, "heap impl: svcSetHeapSize result=0x%x\n", static_cast<uint32_t>(c->x[0]));
        return 0;
    });    nxrt::hook_add_entry(g_sdk_base + 0x8e514, [](Ctx*, uint64_t, void*) -> int {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_sdk_base + 0x92ccf0)) = g_main_handle;
        std::fprintf(stderr, "boot: boot-parameter hook wrote g_OsBootParamter[0] = 0x%x\\n", g_main_handle);
        return 0;
    });
    // XC2_301_BOOTPARAM=1 (HANDOVER 89): the retail 3.0.1 sdk keeps the main thread's handle in a boot parameter block. Its
    // thread manager ctor (sdk+0x170030, an entry site in build\sites-sdk.txt) reads *(*(sdk+0xe75408)) as that handle, and the
    // block's first word is 0 on our loader path, so every handle comparison degenerates: GetThreadPriority(0)/GetThreadId(0)
    // fail, and once 0 is answered with the calling thread,
    // nn::os::detail::InternalCriticalSectionImplByHorizon::IsLockedByCurrentThread() says "locked by me" and
    // nn::diag::detail::AbortImpl runs (measured: the abort predicate resolves through import slot 0xe7cba0). Writing the handle
    // main_thread_adopt gave the main thread into the block before the ctor reads it makes both correct.
    if (std::getenv("XC2_301_BOOTPARAM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x170030, [](Ctx*, uint64_t, void*) -> int {
            const uint64_t pptr = g_sdk_base + 0xe75408;
            uint64_t block = 0;
            if (nxrt::mem::is_mapped(pptr, 8))
                std::memcpy(&block, reinterpret_cast<const void*>(static_cast<uintptr_t>(pptr)), 8);
            if (block && nxrt::mem::is_mapped(block, 4)) {
                std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(block)), &g_main_handle, 4);
                static std::atomic<int> n{0};
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "3.0.1 boot parameter block 0x%llx: main thread handle 0x%x written",
                            static_cast<unsigned long long>(block), g_main_handle);
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "3.0.1 boot parameter hook armed at sdk+0x170030 (XC2_301_BOOTPARAM)");
    }
    // XC2_301_VAMM=1 (HANDOVER 90): the retail sdk's virtual address memory manager is enabled (GetInfo(16)
    // SystemResourceSize is non-zero), but nothing in this ExeFS calls nn::os::detail::VammManager::InitializeIfEnabled: it is
    // exported for other modules and no module here imports it, so VammManager::AllocateAddressRegion (sdk+0x16dcc0) reads the
    // address-space allocator at manager+0x40 == null and the game ends up memsetting the null region it got back (host AV).
    // Call the initializer once, right before the first AllocateAddressRegion, with the manager that call was handed - what
    // nn::os::Initialize does on the console. The whole register context is put back afterwards.
    if (std::getenv("XC2_301_VAMM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x16dcc0, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t mgr = c->x[0];
            uint64_t inited = 0;
            if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                std::memcpy(&inited, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
            {
                static std::atomic<int> n{0};
                if (n.fetch_add(1) < 4)
                    NXLOG_I("boot", "VammManager::AllocateAddressRegion(mgr 0x%llx, out 0x%llx, size 0x%llx), +0x40 = 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(c->x[1]),
                            static_cast<unsigned long long>(c->x[2]), static_cast<unsigned long long>(inited));
            }
            if (!inited) {
                static std::atomic<int> n{0};
                const Ctx saved = *c;
                c->x[0] = mgr;
                nxrt::dispatch_call(c, g_sdk_base + 0x16daa0);
                *c = saved;
                uint64_t after = 0;
                if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                    std::memcpy(&after, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "VammManager 0x%llx: InitializeIfEnabled called, +0x40 0x%llx -> 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(inited),
                            static_cast<unsigned long long>(after));
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "VAMM init hook armed at sdk+0x16dcc0 (XC2_301_VAMM)");
    }
    // rtld 0x1470: flag-setting helper (writes 1 at rtld+0x3000, returns to its caller). Handled in the host.
    nxrt::hook_add_entry(g_rtld_base + 0x1470, [](Ctx*, uint64_t, void*) -> int {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_rtld_base + 0x3000)) = 1;
        std::fprintf(stderr, "rtld: flag helper -> [rtld+0x3000] = 1\n");
        return 1;
    });
    // XC2_301_OPUS=1: the hardware Opus decoder replaced by the SDK's own software one (x2_opus301.cpp, HANDOVER 90).
    if (std::getenv("XC2_301_OPUS")) xc2_opus301_install();
    if (std::getenv("XC2_301_AUDIO")) xc2_audio301_install();
    // The game reaches NVN only through `nvnBootstrapLoader` (an sdk export): force it to the host NVN shell.
    nxrt::module_override_symbol("nvnBootstrapLoader");
    if (const uint64_t def = nxrt::nxmodule_find_export("nvnBootstrapLoader"))
        if (nxrt::HleFn fn = nxrt::hle_lookup("nvnBootstrapLoader")) nxrt::fn_register(def, fn);

    // 3. link
    if (link == "host") {
        if (!nxrt::module_link_all()) die("linking the modules failed (see the log)");
    } else {
        nxrt::module_protect_all();
    }

    // 4. the guest main thread (main.npdm: 1 MiB, priority 44, core 0)
    const uint64_t stack = static_cast<uint64_t>(nxrt::config_get_int("boot", "main_stack_kb", 1024)) << 10;
    const uint32_t h = nxrt::kernel::main_thread_adopt(stack, "main");
    if (!h) die("cannot create the main thread");
    Ctx *ctx = nxrt::kernel::current_ctx();

    // 5. The console path: enter rtld at offset 0 (--addr overrides, for experiments).
    uint64_t entry = module_base("rtld");
    if (addr_override) entry = addr_override;
    g_main_handle = h;   // the SDK boot-parameter hook (ThreadManagerImplByHorizon) needs it
    if (!nxrt::fn_lookup(entry)) die("the lifted module has no function at 0x%llx", (unsigned long long)entry);
    // x1 stays 0 as in every run so far (the inherited boot passed the handle only on its removed nn::init::Start path);
    // the sdk gets the handle through the boot-parameter hook instead.
    ctx->x[0] = 0;
    ctx->x[1] = 0;
    ctx->x[2] = 0;
    ctx->x[3] = 0;
    ctx->x[30] = 0;
    NXLOG_I("boot", "entering guest at 0x%llx (main thread handle 0x%x)", static_cast<unsigned long long>(entry), h);
    nxrt::dispatch_call(ctx, entry);
    NXLOG_I("boot", "the entry function returned (x0 = 0x%llx)", static_cast<unsigned long long>(ctx->x[0]));
    combat_host.reset();
    nxrt::kernel::main_thread_release();
    nxrt::shutdown();
    return static_cast<int>(ctx->x[0] & 0xff);
}
