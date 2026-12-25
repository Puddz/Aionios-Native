// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_theater: two things for the Event Theater. Scenes that never load with an older save ([xc3] theater_outfits), and
// scenes played one after the other ([xc3] theater_sequence, off unless switched on).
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
//
// One after the other: a scene is a task with a state function for each step: ask for the scene's file (0x7100e22390),
// jump to its map (0x7100e22740), start the event (0x7100e22d60), wait for its end and jump back to the title's map
// (0x7100e22590). When an event has ended and another scene follows, the task gets that scene's numbers and goes back to
// its first step instead. The numbers are made the way the menu makes them when a scene is chosen (0x7100a91d20), by the
// menu's own functions on the menu's own memory: it is still there, waiting for the task to end. That covers the weather
// and the time of day, which the menu draws by lot where a scene has none of its own; the outfits stay as chosen. What
// follows is the next scene in the menu's order that the save has unlocked, up to the end of the chapter or of the list.
// Holding X skips a scene as before and goes to the next one; B held in the last three seconds of a scene or while it is
// skipped leads back to the menu.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <tuple>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_combat_buttons.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kSceneStart = 0x7100e22740ull;   // theater scene: apply the outfits, then jump to the map
constexpr uint64_t kSaveOf     = 0x7100e1cef0ull;   // (task) -> the save data it works on
constexpr uint64_t kTablesOf   = 0x7100356d50ull;   // (save) -> the game's tables
constexpr uint64_t kTable      = 0x710031cd10ull;   // (tables, index) -> table
constexpr uint64_t kFirstRow   = 0x7100312090ull;   // (table) -> first row number
constexpr uint64_t kLastRow    = 0x71003120a0ull;   // (table) -> last row number
constexpr uint64_t kUnlockFlag = 0x71003111b0ull;   // (outfit table, row, member - 1) -> that member's unlock flag, 0: none
constexpr uint64_t kLine       = 0x7100e1c7f0ull;   // (table + 0x18, row) -> that row
constexpr uint32_t kOutfitTable = 0x194, kScenesMain = 0x18c, kScenesRedeemed = 0x1f9;
constexpr uint64_t kOutfits = 0xb6;                 // six u16 in the scene task, members 1 to 6
constexpr uint32_t kNewRowsFrom = 28, kNewRows = 4, kOldLastRow = 35;   // the game's own renumbering (0x7100370d20)

constexpr uint64_t kSceneFile  = 0x7100e22390ull;   // theater scene: ask for the scene's file, the first step
constexpr uint64_t kSceneEnd   = 0x7100e22590ull;   // theater scene: wait for the event's end, then leave
constexpr uint64_t kMenuStart  = 0x7100a92950ull;   // (+8 the menu): make the scene task
constexpr uint64_t kEventsOf   = 0x7100f93220ull;   // (&save) -> +0xe9: bits 0, 2, 3 while an event plays
constexpr uint64_t kPartyReset = 0x7100371060ull;   // (save): done after a scene
constexpr uint64_t kIsRedeemed = 0x7100e71140ull;   // (save) -> bit 0: Future Redeemed
constexpr uint64_t kIsUnlocked = 0x7100337bb0ull;   // (save, theater row) -> bit 0
constexpr uint64_t kFixedHour  = 0x7100a909d0ull;   // (menu, event): the event's own hour, or 0xffff
constexpr uint64_t kWeathers   = 0x7100a8fbc0ull;   // (menu, event, area, row): lists the weather it can have
constexpr uint64_t kLot        = 0x7101464f40ull;   // (from, to) -> a number
constexpr uint64_t kScenes = 0xfb18, kSceneSize = 0x68, kSceneCount = 500;   // the menu's list of all scenes
constexpr uint64_t kChoice = 0x24150;               // the menu's choices; from +0x40 the numbers a scene task is made with
constexpr uint64_t kNumbers = 0xac, kNumbersSize = 0x30;                     // where the task keeps them

uint64_t g_base = 0, g_menu = 0;
int64_t g_back_ms = INT64_MIN / 2;             // when B was last seen held in a scene
nxrt::GuestFn g_orig = nullptr, g_end = nullptr, g_start = nullptr;
bool g_on = true;

uint64_t gcall(Ctx* c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2; c->x[3] = a3;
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

template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }

struct Scene {
    uint64_t at = 0;                           // in the menu's list
    uint32_t row = 0;
    uint16_t event = 0, place = 0;             // place: in its chapter
    uint8_t part = 0, chapter = 0, area = 0;   // part: main story, heroes, quests
    auto order() const { return std::tuple(part, chapter, place, row); }
};

// The unlocked scene that comes after this one, in the chapter or in all of the list; row 0: none.
Scene after(Ctx* c, uint64_t save, uint32_t row, bool whole_list) {
    const uint64_t table = gcall(c, kTable, gcall(c, kTablesOf, save), (gcall(c, kIsRedeemed, save) & 1) ? kScenesRedeemed : kScenesMain);
    if (!table) return {};
    const uint32_t first = static_cast<uint32_t>(gcall(c, kFirstRow, table)), last = static_cast<uint32_t>(gcall(c, kLastRow, table));
    const auto read = [&](uint64_t at) {
        Scene s{at, rd<uint32_t>(at + 4), rd<uint16_t>(at + 0x4e), 0, rd<uint8_t>(at + 0x40), rd<uint8_t>(at + 0x41), rd<uint8_t>(at + 0x4c)};
        if (s.row < first || s.row > last) return Scene{};
        const uint64_t line = gcall(c, kLine, table + 0x18, s.row);
        s.place = line ? rd<uint16_t>(line + 8) : 0;
        return s;
    };
    Scene now, next;
    for (uint64_t i = 0; i < kSceneCount && !now.row; ++i)
        if (rd<uint32_t>(g_menu + kScenes + i * kSceneSize + 4) == row) now = read(g_menu + kScenes + i * kSceneSize);
    if (!now.row) return {};
    for (uint64_t i = 0; i < kSceneCount; ++i) {
        const Scene s = read(g_menu + kScenes + i * kSceneSize);
        if (!s.row || !s.event || s.order() <= now.order()) continue;
        if (!whole_list && (s.part != now.part || s.chapter != now.chapter)) continue;
        if (!(gcall(c, kIsUnlocked, save, s.row) & 1)) continue;
        if (!next.row || s.order() < next.order()) next = s;
    }
    return next;
}

// What the menu does with a chosen scene (0x7100a91d20), for this one.
void choose(Ctx* c, uint64_t task, const Scene& s) {
    const uint64_t menu = g_menu, at = menu + kChoice;
    wr<uint16_t>(at + 0x40, static_cast<uint16_t>(s.row));
    wr<uint16_t>(at + 0x42, s.event);
    gcall(c, kFixedHour, menu, s.event);
    uint16_t hour = rd<uint16_t>(at + 0xa0);
    if (hour == 0xffff) { hour = static_cast<uint16_t>(gcall(c, kLot, 0, 0x18)); wr<uint16_t>(at + 0xa0, hour); }
    wr<uint16_t>(at + 0x46, hour);
    gcall(c, kWeathers, menu, s.event, s.area, s.row);
    const uint32_t many = rd<uint32_t>(at + 0x1c), pick = static_cast<uint32_t>(gcall(c, kLot, 0, many > 1 ? many - 1 : 1));
    wr<uint16_t>(at + 0x44, static_cast<uint16_t>(rd<uint32_t>(at + 0x70 + 8ull * (pick < 6 ? pick : 0))));
    if (rd<uint8_t>(at + 0xd82) && !(gcall(c, kIsRedeemed, gcall(c, kSaveOf, task)) & 1)) {   // chosen outfits: not every scene shows the headgear
        const bool bare = rd<uint8_t>(s.at + 0x65) != 0;
        for (uint32_t i = 0; i < 6; ++i) wr<uint16_t>(at + 0x56 + 2 * i, bare ? uint16_t{0} : rd<uint16_t>(at + 0xd76 + 2 * i));
    }
    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(task + kNumbers)), reinterpret_cast<const void*>(static_cast<uintptr_t>(at + 0x40)), kNumbersSize);
}

int64_t ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void menu_start(Ctx* c) {
    g_back_ms = INT64_MIN / 2;
    g_menu = rd<uint64_t>(c->x[0] + 8);
    g_start(c);
}

void scene_end(Ctx* c) {
    const uint64_t task = c->x[0];
    const std::string how = nxrt::config_get_str("xc3", "theater_sequence", "off");
    if (xc3::combat_buttons::held() & xc3::combat_buttons::kB) g_back_ms = ms();
    if (g_menu && (how == "chapter" || how == "all") && ms() - g_back_ms > 3000) {
        const uint64_t save = gcall(c, kSaveOf, task);
        const uint64_t link = save;
        const uint64_t events = gcall(c, kEventsOf, reinterpret_cast<uintptr_t>(&link));
        if (events && !(rd<uint8_t>(events + 0xe9) & 0xd)) {   // the event is over
            const uint32_t row = rd<uint16_t>(task + kNumbers);
            if (const Scene next = after(c, save, row, how == "all"); next.row) {
                NXLOG_I(kTag, "theater: scene %u is over, %u follows ([xc3] theater_sequence = %s)", row, next.row, how.c_str());
                gcall(c, kPartyReset, save);
                choose(c, task, next);
                nxrt::dispatch_call(c, g_base + (kSceneFile - 0x7100000000ull));
                return;
            }
        }
    }
    g_end(c);
}

bool wrap(uint64_t guest, nxrt::GuestFn& orig, nxrt::GuestFn with) {
    const uint64_t at = g_base + (guest - 0x7100000000ull);
    orig = nxrt::fn_lookup(at);
    if (orig) nxrt::fn_register(at, with);
    else NXLOG_W(kTag, "theater: no lifted function at 0x%llx", static_cast<unsigned long long>(at));
    return orig != nullptr;
}
}  // namespace

void xc3_theater_install(uint64_t main_base) {
    g_base = main_base;
    if (wrap(kMenuStart, g_start, menu_start)) wrap(kSceneEnd, g_end, scene_end);
    g_on = nxrt::config_get_bool("xc3", "theater_outfits", true);
    if (!g_on) { NXLOG_I(kTag, "theater: the kept outfit choice is used as it is ([xc3] theater_outfits = false)"); return; }
    wrap(kSceneStart, g_orig, scene_start);
}
