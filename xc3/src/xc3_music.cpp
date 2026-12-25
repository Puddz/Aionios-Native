// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_music: play on instead of changing to the Chain Attack or menu music ([xc3] chain_attack_music, menu_music), and other music
// for each kind of battle ([xc3] battle_music_*, xc3_battle_music.h).
//
// The game's music controller tells the sound engine which music to play through named states; 30 times a second its
// update (0x7100e74f60) works out what each state should be. What it does here:
//
//   Chain Attack: its start (0x7100e77800) only leaves a request in the controller (the counter at +0x760 and flag 0x100
//     at +0x5c), which the next update turns into the state "chain". The request is taken back before the update sees it,
//     and so is the matching one at the end, so the battle's own music goes on.
//   Menu: while the main menu is open the update sets the state "field" to "menu", unless the map's own list has a name
//     for it: up to four entries at +0x6b0, each a condition and a name, the first whose condition holds is taken and
//     condition 0 always holds. For the length of the update the first entry is the name the state had before the menu.
//     The list is filled when a map is loaded, never during the update.
//   Battle: the update looks the battle's number (+0x6a8) up in a table of names in the program (0x7101a9d3a0) when the byte after it says it
//     changed. The names of the kinds a player chose music for are replaced there. The rest is in xc3_battle_music.h.
//
// The update is called from one method of the sound component (0x7100e7a650, the controller is at +0x88 in it), which the
// game reaches through a pointer. That one is wrapped in the function table, so no lifter site is needed. With every
// setting at its default nothing is written. All are read on every update and apply at once. Runs on the thread the
// game runs the component on.
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_battle_music.h"

namespace {
namespace bm = xc3::battle_music;
constexpr const char* kTag = "xc3";
constexpr uint64_t kUpdate   = 0x7100e7a650ull;   // sound component: update (component, time)
constexpr uint64_t kMenuOpen = 0x710076fd50ull;   // (world, menu, player) -> is that menu open
constexpr uint64_t kSetState = 0x710128ee40ull;   // the sound engine: (group, name)
constexpr uint64_t kNames    = 0x7101a9d3a0ull;   // const char*[33], the battle state's name for each number
constexpr uint32_t kMainMenu = 0x2c;
constexpr uint64_t kWorld = 0x08, kController = 0x88;   // in the component

// In the controller. A state is 0x50 bytes: changed (u8), +4 its name, +0x24 the name's length, +0x28 the name before,
// +0x48 that one's length, +0x4c the name's hash.
constexpr uint64_t kFlags = 0x5c, kField = 0x104, kBattle = 0x154, kList = 0x6b0, kListCount = 0x710, kChain = 0x760;
constexpr uint64_t kNumber = 0x6a8, kNumberNew = 0x6a9;   // u8 each: the battle's number, and the same while its music is still to be set
constexpr uint64_t kEndEnemy = 0x718, kEndPart = 0x71c, kEndShares = 0x720, kEndStep = 0x728;   // the ending the battle's enemy asks for (u32, u8, two floats, u32)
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

void set_state(Ctx* c, const char* group, const char* name) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = reinterpret_cast<uintptr_t>(group); c->x[1] = reinterpret_cast<uintptr_t>(name);
    nxrt::dispatch_call(c, g_base + (kSetState - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
}

const bm::Music* g_chosen[bm::kKindCount] = {};   // what the name table holds for each kind, nullptr or the first: the game's own
uint64_t g_own_name[bm::kKindCount][2] = {};      // the game's own pointers, kept when one is first replaced
const char* g_field = nullptr;                    // the name the "field" state holds for the battle's music, nullptr: the game's
char g_field_over[kNameMax] = {};                 // ... instead of this one

// An add-on's sound files are only loaded when the player has it.
bool have_add_on(int index) {
    static int8_t have[10] = {};   // 0 not looked yet, 1 yes, -1 no
    if (index <= 0 || index >= 10) return true;
    if (have[index] == 0) {
        std::error_code ec;
        const std::string dir = nxrt::config_get_str("aoc", "dir", "game/dlc") + "/010074f01326300" + std::to_string(index) + "/romfs";
        have[index] = std::filesystem::is_directory(std::filesystem::path(reinterpret_cast<const char8_t*>(dir.c_str())), ec) ? 1 : -1;
    }
    return have[index] > 0;
}

// Before the game's update: the table's names follow the settings.
void choose_battle_music(uint8_t* m) {
    for (std::size_t k = 0; k < bm::kKindCount; ++k) {
        const bm::Music* want = &bm::music(nxrt::config_get_str("xc3", bm::kKinds[k].key, "game"));
        if (want == (g_chosen[k] ? g_chosen[k] : &bm::kMusic[0])) continue;
        g_chosen[k] = want;
        const bool own = !want->state || !have_add_on(want->add_on);
        NXLOG_I(kTag, "music: %s = %s%s", bm::kKinds[k].key, want->choice, want->state && own ? ": needs the Expansion Pass, the game's own plays" : "");
        for (int i = 0; i < 2; ++i) {
            const uint8_t number = bm::kKinds[k].numbers[i];
            if (!number) continue;
            auto* at = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(g_base + (kNames - 0x7100000000ull) + 8ull * number));
            if (!g_own_name[k][i]) g_own_name[k][i] = rd<uint64_t>(at);
            const uint64_t page = reinterpret_cast<uintptr_t>(at) & ~(nxrt::mem::kPage - 1);   // the table is in memory the loader made read-only
            if (!nxrt::mem::protect(page, nxrt::mem::kPage, nxrt::mem::Prot::RW)) return;
            wr<uint64_t>(at, own ? g_own_name[k][i] : reinterpret_cast<uintptr_t>(want->state));
            nxrt::mem::protect(page, nxrt::mem::kPage, nxrt::mem::Prot::R);
            // In such a battle now, and no Chain Attack: say again that the number is new, so the update sets the name.
            if (rd<uint8_t>(m + kNumber) == number && rd<int32_t>(m + kChain) == 0) wr<uint8_t>(m + kNumberNew, number);
        }
    }
}

// Also before it: a change the engine would only make later is led over a piece it goes to at once (`waits` in xc3_battle_music.h). It has to
// have seen that piece's name before the next one comes, so the update gets the number a tenth of a second later.
void hurry_battle_music(Ctx* c, uint8_t* m) {
    static uint8_t held = 0;
    static int updates = 0;
    if (held) {
        if (updates > 0) --updates;
        const uint8_t now = rd<uint8_t>(m + kNumber), fresh = rd<uint8_t>(m + kNumberNew);
        if (now == held && fresh == 0) {
            if (updates > 0 || rd<int32_t>(m + kChain) != 0) return;
            wr<uint8_t>(m + kNumberNew, held);
            held = 0;
            return;
        }
        held = 0;   // the battle is over, or a stronger enemy has joined it
    }
    const uint8_t number = rd<uint8_t>(m + kNumberNew);
    const std::size_t k = bm::kind_of(number);
    const bm::Music* music = k < bm::kKindCount ? g_chosen[k] : nullptr;
    if (!music || !music->waits || !have_add_on(music->add_on)) return;
    if (std::strncmp(reinterpret_cast<const char*>(m + kBattle + kName), "normal", kNameMax) != 0) return;
    set_state(c, "battle", "n00");
    wr<uint8_t>(m + kNumberNew, 0);
    held = number;
    updates = 3;
}

// After it: what the music that plays now needs.
void support_battle_music(Ctx* c, uint8_t* m) {
    const std::size_t k = bm::kind_of(rd<uint8_t>(m + kNumber));
    const bm::Music* music = k < bm::kKindCount ? g_chosen[k] : nullptr;
    const char* playing = reinterpret_cast<const char*>(m + kBattle + kName);
    if (music && (!music->state || std::strncmp(playing, music->state, kNameMax) != 0)) music = nullptr;   // the game's own, or a Chain Attack's

    static const bm::Music* told = nullptr;
    if (music != told && music) NXLOG_I(kTag, "music: this battle plays %s (%s)", music->choice, bm::kKinds[k].key);
    told = music;

    if (music && !music->ending && rd<uint8_t>(m + kEndPart) != 0) {   // as the game does at the end of one
        wr<uint32_t>(m + kEndEnemy, 0);
        wr<uint8_t>(m + kEndPart, 0);
        wr<uint64_t>(m + kEndShares, 0);
        wr<uint32_t>(m + kEndStep, 1);
    }

    const char* field = reinterpret_cast<const char*>(m + kField + kName);
    const char* want = music ? music->field : nullptr;
    if (want && (want != g_field || std::strncmp(g_field_over, field, kNameMax) != 0)) {   // not yet, or the game has set another since
        std::memcpy(g_field_over, field, kNameMax - 1);
        set_state(c, "field", want);
    } else if (!want && g_field) {
        set_state(c, "field", field);
    }
    g_field = want;
}

void update_field(Ctx* c, uint8_t* m);

void update(Ctx* c) {
    const uint64_t at = c->x[0] + kController;
    if (!nxrt::mem::is_mapped(c->x[0], kController + kSize)) { g_orig(c); return; }
    auto* m = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(at));
    hold_chain(m);
    choose_battle_music(m);
    hurry_battle_music(c, m);
    update_field(c, m);
    support_battle_music(c, m);
}

// The game's own update, with the main menu's music held off.
void update_field(Ctx* c, uint8_t* m) {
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
