// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_music: play on instead of changing to the Chain Attack or menu music ([xc3] chain_attack_music, menu_music).
//
// The game's music controller tells the sound engine which music to play through named states; 30 times a second its
// update (0x7100e74f60) works out what each state should be. Two of the reasons to change them can be switched off here:
//
//   Chain Attack: its start (0x7100e77800) only leaves a request in the controller (the counter at +0x760 and flag 0x100
//     at +0x5c), which the next update turns into the state "chain". The request is taken back before the update sees it,
//     and so is the matching one at the end, so the battle's own music goes on.
//   Menu: while the main menu is open the update sets the state "field" to "menu", unless the map's own list has a name
//     for it: up to four entries at +0x6b0, each a condition and a name, the first whose condition holds is taken and
//     condition 0 always holds. For the length of the update the first entry is the name the state had before the menu.
//     The list is filled when a map is loaded, never during the update.
//
// The update is called from one method of the sound component (0x7100e7a650, the controller is at +0x88 in it), which the
// game reaches through a pointer. That one is wrapped in the function table, so no lifter site is needed. With both
// settings on, the default, nothing is read or written. Both are read on every update and apply at once. Runs on the
// thread the game runs the component on.
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kUpdate   = 0x7100e7a650ull;   // sound component: update (component, time)
constexpr uint64_t kMenuOpen = 0x710076fd50ull;   // (world, menu, player) -> is that menu open
constexpr uint32_t kMainMenu = 0x2c;
constexpr uint64_t kWorld = 0x08, kController = 0x88;   // in the component

// In the controller. A state is 0x50 bytes: changed (u8), +4 its name, +0x24 the name's length, +0x28 the name before,
// +0x48 that one's length, +0x4c the name's hash.
constexpr uint64_t kFlags = 0x5c, kField = 0x104, kList = 0x6b0, kListCount = 0x710, kChain = 0x760;
constexpr uint64_t kSize = 0x768;
constexpr uint32_t kChainFlag = 0x100;
constexpr uint64_t kName = 4, kNameLen = 0x24, kBefore = 0x28, kBeforeLen = 0x48, kNameMax = 0x20;

uint64_t g_base = 0;
nxrt::GuestFn g_orig = nullptr;
bool g_chain_held = false;   // this Chain Attack's start was taken back, so its end is too

template <typename T>
T rd(const uint8_t* p) { T v; std::memcpy(&v, p, sizeof v); return v; }
template <typename T>
void wr(uint8_t* p, T v) { std::memcpy(p, &v, sizeof v); }

void hold_chain(uint8_t* m) {
    const int32_t step = rd<int32_t>(m + kChain);   // 1 start, 2 running, 3 and 4 end, 5 the end's music plays
    if (step == 1) {
        if (nxrt::config_get_bool("xc3", "chain_attack_music", true)) { g_chain_held = false; return; }
        if (!g_chain_held) NXLOG_I(kTag, "music: a Chain Attack starts, the battle's music goes on ([xc3] chain_attack_music = false)");
        g_chain_held = true;
    } else if (!g_chain_held || (step != 3 && step != 4)) {
        return;
    } else {
        g_chain_held = false;
    }
    wr<int32_t>(m + kChain, 0);
    wr<uint32_t>(m + kFlags, rd<uint32_t>(m + kFlags) & ~kChainFlag);
}

// The question the component's own update starts with, asked the same way.
bool main_menu_open(Ctx* c) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = rd<uint64_t>(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(c->x[0] + kWorld))); c->x[1] = kMainMenu; c->x[2] = 0;
    nxrt::dispatch_call(c, g_base + (kMenuOpen - 0x7100000000ull));
    const bool open = (c->x[0] & 1) != 0;
    std::memcpy(c, &saved, sizeof saved);
    return open;
}

void update(Ctx* c) {
    const uint64_t at = c->x[0] + kController;
    if (!nxrt::mem::is_mapped(c->x[0], kController + kSize)) { g_orig(c); return; }
    auto* m = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(at));
    hold_chain(m);

    // The name to stay with: the state's own, or the one before when the menu's music plays already (switched off with the menu open).
    uint8_t* field = m + kField;
    static bool told = false;
    if (nxrt::config_get_bool("xc3", "menu_music", true) || !main_menu_open(c)) {
        told = false;
        g_orig(c);
        return;
    }
    char name[kNameMax] = {};
    std::memcpy(name, field + kName, kNameMax - 1);
    if (!std::strcmp(name, "menu") && rd<uint32_t>(field + kBeforeLen) != 0) std::memcpy(name, field + kBefore, kNameMax - 1);
    const std::size_t len = std::strlen(name);
    if (!len) { g_orig(c); return; }   // no name yet
    if (!told) { told = true; NXLOG_I(kTag, "music: the main menu is open, the music stays at '%s' ([xc3] menu_music = false)", name); }

    uint8_t kept[kListCount + 8 - kList];
    std::memcpy(kept, m + kList, sizeof kept);
    // While the world stands still under the menu, the update puts the name before back, to end the menu's music. Nothing was
    // changed here, so there is nothing to put back.
    const uint32_t before = rd<uint32_t>(field + kBeforeLen);
    if (std::strcmp(name, reinterpret_cast<const char*>(field + kBefore)) != 0) wr<uint32_t>(field + kBeforeLen, 0);
    wr<uint32_t>(m + kList, 0);                       // condition
    std::memcpy(m + kList + 4, name, len + 1);        // name
    wr<uint64_t>(m + kListCount, 1);
    g_orig(c);
    std::memcpy(m + kList, kept, sizeof kept);
    if (rd<uint32_t>(field + kBeforeLen) == 0) wr<uint32_t>(field + kBeforeLen, before);
}
}  // namespace

void xc3_music_install(uint64_t main_base) {
    g_base = main_base;
    const uint64_t at = main_base + (kUpdate - 0x7100000000ull);
    g_orig = nxrt::fn_lookup(at);
    if (!g_orig) {
        NXLOG_W(kTag, "music: no lifted function at 0x%llx, the music settings do nothing", static_cast<unsigned long long>(at));
        return;
    }
    nxrt::fn_register(at, update);
}
