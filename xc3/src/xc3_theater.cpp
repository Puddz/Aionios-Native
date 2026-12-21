// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_theater: Event Theater scenes that never load with an older save ([xc3] theater_outfits).
//
// The Event Theater can dress the party in chosen outfits ("Custom Settings"); the choice is kept as six row numbers
// of the outfit table RSC_PcCostumeOpen, one per party member. The game's last outfit update put four new rows in the
// middle of that table (28 to 31) and renumbers the outfits inside a game save when it loads one from before
// (0x7100370d20, called from 0x710035db60), but not the theater's kept choice. A choice made before then, such as 31
// for everyone, now names a row that has a model for three of the six members only. The scene's start (0x7100e22740)
// writes it to all six, the character with no model never finishes loading, and the theater stays on its loading
// screen for good (seen with a Switch 1 save from 1.3.0: every scene, "A Brief Respite" and the Prologue among them).
//
// Here the six numbers are looked at right before the game uses them. A number whose row has nothing for that member
// (no unlock flag in the row's column for them), or that lies past the table, cannot have been chosen in this version:
// the set is then from before the update, and all six are renumbered the way the game does it for a save. What still
// fits no row after that becomes 0, the scene's own outfit. A set that fits is left alone.
//
// 0x7100e22740 is a state function the game calls through a pointer, so it is wrapped in the function table and no
// lifter site is needed. Runs on the game's main thread.
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kSceneStart = 0x7100e22740ull;   // theater scene: apply the outfits, then jump to the map
constexpr uint64_t kSaveOf     = 0x7100e1cef0ull;   // (task) -> the save data it works on
constexpr uint64_t kTablesOf   = 0x7100356d50ull;   // (save) -> the game's tables
constexpr uint64_t kTable      = 0x710031cd10ull;   // (tables, index) -> table
constexpr uint64_t kFirstRow   = 0x7100312090ull;   // (table) -> first row number
constexpr uint64_t kLastRow    = 0x71003120a0ull;   // (table) -> last row number
constexpr uint64_t kUnlockFlag = 0x71003111b0ull;   // (outfit table, row, member - 1) -> that member's unlock flag, 0: none
constexpr uint32_t kOutfitTable = 0x194;
constexpr uint64_t kOutfits = 0xb6;                 // six u16 in the scene task, members 1 to 6
constexpr uint32_t kNewRowsFrom = 28, kNewRows = 4, kOldLastRow = 35;   // the game's own renumbering (0x7100370d20)

uint64_t g_base = 0;
nxrt::GuestFn g_orig = nullptr;
bool g_on = true;

uint64_t gcall(Ctx* c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    nxrt::dispatch_call(c, g_base + (fn - 0x7100000000ull));
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

// Does the outfit row have anything for this member (1 to 6)? 0 is the scene's own outfit and always fits.
bool fits(Ctx* c, uint64_t table, uint32_t first, uint32_t last, uint32_t row, uint32_t member) {
    if (!row) return true;
    if (row < first || row > last) return false;
    return (gcall(c, kUnlockFlag, table, row, member - 1) & 0xffff) != 0;
}

void check(Ctx* c) {
    const uint64_t self = c->x[0];
    if (!nxrt::mem::is_mapped(self + kOutfits, 12)) return;
    uint16_t ids[6];
    std::memcpy(ids, reinterpret_cast<const void*>(static_cast<uintptr_t>(self + kOutfits)), sizeof ids);
    bool any = false;
    for (const uint16_t v : ids) any = any || v != 0;
    if (!any) return;
    const uint64_t save = gcall(c, kSaveOf, self);
    if (!save) return;
    const uint64_t table = gcall(c, kTable, gcall(c, kTablesOf, save), kOutfitTable);
    if (!table) return;
    const uint32_t first = static_cast<uint32_t>(gcall(c, kFirstRow, table)), last = static_cast<uint32_t>(gcall(c, kLastRow, table));
    if (last < kNewRowsFrom + kNewRows) return;   // a table without the new rows: nothing was renumbered
    bool stale = false;
    for (uint32_t i = 0; i < 6; ++i) stale = stale || !fits(c, table, first, last, ids[i], i + 1);
    if (!stale) return;
    uint16_t out[6];
    for (uint32_t i = 0; i < 6; ++i) {
        uint32_t v = ids[i];
        if (v >= kNewRowsFrom) v = (v < kOldLastRow ? v : kOldLastRow) + kNewRows;
        out[i] = fits(c, table, first, last, v, i + 1) ? static_cast<uint16_t>(v) : 0;
    }
    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(self + kOutfits)), out, sizeof out);
    NXLOG_I(kTag, "theater: the kept outfit choice is numbered as before the last outfit update (%u %u %u %u %u %u), used as %u %u %u %u %u %u",
            ids[0], ids[1], ids[2], ids[3], ids[4], ids[5], out[0], out[1], out[2], out[3], out[4], out[5]);
}

void scene_start(Ctx* c) {
    if (g_on) check(c);
    g_orig(c);
}
}  // namespace

void xc3_theater_install(uint64_t main_base) {
    g_base = main_base;
    g_on = nxrt::config_get_bool("xc3", "theater_outfits", true);
    if (!g_on) { NXLOG_I(kTag, "theater: the kept outfit choice is used as it is ([xc3] theater_outfits = false)"); return; }
    const uint64_t at = main_base + (kSceneStart - 0x7100000000ull);
    g_orig = nxrt::fn_lookup(at);
    if (!g_orig) { NXLOG_W(kTag, "theater: no lifted function at 0x%llx, the outfit check is off", static_cast<unsigned long long>(at)); return; }
    nxrt::fn_register(at, scene_start);
}
