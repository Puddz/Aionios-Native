// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_combat_buttons: menus by label, fights and shortcuts by position ([pad] combat_by_position in controls.ini, off unless switched on).
//
// With the Xbox (by label) button layout the button marked A is the Switch's A: right in a menu, where it confirms, but in a fight the
// game puts the Arts where the buttons are on a Switch, so the bottom button uses the Art shown on the right. The input stays mapped by
// label (LiveInput in xc3_boot.cpp). With the setting on, A trades places with B and X with Y for those parts of the game alone where
// the place counts:
//
//   A fight: the functions that read the pad for it (kReaders) see the words traded for as long as they run; nothing else reads them
//     then. Only while the leader's weapon is out: with it away A still draws it, picks up and talks. A button keeps the meaning it had
//     when it was pressed until it is let go (Trade in the header).
//   A Chain Attack: its page gets its buttons as menu events, which are traded on their way in.
//   The shortcuts while ZL is held: two constant tables say which place a button stands for and which letter is shown there.
//   Heroes' Vault: picking a hero's Art.
//
// What names such a button on the screen changes with it: the shortcuts' letters, the prompt to put the weapon away (xc3_prompts.h), the
// texts about fights and shortcuts (kTips) and the Control Guide's pages about them. The Arts and a Chain Attack show no letters.
//
// The keys of a keyboard are bound to Switch buttons one by one, so nothing is traded while the face buttons are pressed there.
// Nothing here needs a lifter site: every function is called through a table and is wrapped in it.
#include "xc3_combat_buttons.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <utility>

#include "nxrt/abi.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/play.h"

namespace xc3::combat_buttons {
namespace {
constexpr const char* kTag = "xc3";

constexpr uint64_t kBattle   = 0x7101b27b68ull;   // -> the battle object, +8 the world
constexpr uint64_t kPadList  = 0x7101b00088ull;   // which of the world's parts is the list of pads
constexpr uint64_t kFighters = 0x7101b27dd0ull;   // -> what holds all fighters
constexpr uint64_t kReaders[] = {
    0x71001bb750ull,    // the battle's update: Arts, ZL's Arts, Interlink, holding A (main thread)
    0x7100bf53c0ull,    // a fighter's update: is A still held after raising an ally or putting the weapon away (the workers)
    0x7100f64250ull,    // a tip shown to who holds A for 1.5 s in a fight (main thread)
    0x710029a2e0ull,    // Heroes' Vault: picking a hero's Art (main thread)
};
constexpr size_t kVault = 3;
constexpr uint64_t kChainEvent = 0x71009caee0ull;   // (listener, event): the Chain Attack's page
constexpr uint64_t kGuide      = 0x7100ae9a70ull;   // (page, time): the Control Guide's update; +0x150 its panel once it is made
constexpr uint64_t kFind       = 0x7100706e30ull;   // (layout, name), result in x8: a group of a layout
constexpr uint64_t kSetPicture = 0x7100708200ull;   // (group, name, picture)

uint64_t g_base = 0;
std::atomic<bool> g_from_pad{true};
nxrt::GuestFn g_reader[std::size(kReaders)] = {}, g_chain = nullptr, g_guide = nullptr;

uint64_t at(uint64_t guest) { return g_base + (guest - 0x7100000000ull); }
uint8_t* ptr(uint64_t a) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)); }
template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, ptr(a), sizeof v); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(ptr(a), &v, sizeof v); }
int64_t ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- the pad's words in a fight ---------------------------------------------------------------------------------------------------

std::mutex g_mutex;
Trade g_trade;
int g_inside = 0;               // readers running now: fighters are updated side by side
uint8_t* g_words = nullptr;     // the words that are traded at the moment, and both versions of them
Pad g_raw, g_ours;
std::atomic<int64_t> g_vault_ms{INT64_MIN / 2};

// The player's pad: the first entry of the list, the way the game takes itself (0x7100011880, 0x710003a0b0).
uint8_t* player_pad() {
    const uint64_t battle = rd<uint64_t>(at(kBattle)), world = battle ? rd<uint64_t>(battle + 8) : 0;
    const uint64_t parts = world ? rd<uint64_t>(world) : 0;
    const uint32_t which = rd<uint32_t>(at(kPadList));
    if (!parts || which == ~0u) return nullptr;
    const uint64_t list = rd<uint64_t>(rd<uint64_t>(parts + 0x238) + 8ull * which);
    const uint64_t first = list ? rd<uint64_t>(list + 0x10) : 0, end = list ? rd<uint64_t>(list + 0x18) : 0;
    return first && end >= first + 0x34 ? ptr(first) : nullptr;
}

// The leader's fighter (0x71002185a0) and the bit the battle's update tests itself (0x71001b6094). It stays set in Ouroboros form.
bool weapon_out() {
    const uint64_t all = rd<uint64_t>(at(kFighters));
    const uint8_t slot = all ? rd<uint8_t>(all + 0x677a6) : 0xff;
    const uint64_t who = slot <= 0xbd ? rd<uint64_t>(all + 0xa0 + 32ull * slot) : 0;
    return who && (rd<uint8_t>(who + 0x187) & 2);
}

void enter() {
    const std::lock_guard lock(g_mutex);
    if (g_inside++) return;
    uint8_t* words = player_pad();
    if (!words) return;
    std::memcpy(&g_raw, words, sizeof g_raw);
    g_ours = g_trade.words(g_raw, in_force() && (weapon_out() || ms() - g_vault_ms.load(std::memory_order_relaxed) < 500));
    if (g_ours == g_raw) return;
    std::memcpy(words, &g_ours, sizeof g_ours);
    g_words = words;
}

void leave() {
    const std::lock_guard lock(g_mutex);
    if (--g_inside || !g_words) return;
    if (std::memcmp(g_words, &g_ours, sizeof g_ours) == 0) std::memcpy(g_words, &g_raw, sizeof g_raw);
    g_words = nullptr;
}

template <size_t I>
void reader(Ctx* c) {
    if constexpr (I == kVault) g_vault_ms.store(ms(), std::memory_order_relaxed);
    enter();
    g_reader[I](c);
    leave();
}

// ---- a Chain Attack ---------------------------------------------------------------------------------------------------------------

void chain_event(Ctx* c) {
    constexpr uint16_t kRow = 25;       // event: +0 the row of the menu actions (the Chain Attack's), +2 the action, +4 its name's hash
    struct Action { uint16_t number; uint32_t name; };
    static constexpr Action kPairs[][2] = {{{1, 0x6b0735f2}, {82, 0x7e5616af}}, {{80, 0x998cde4d}, {81, 0xc470faa6}}};      // A and B, X and Y
    const uint64_t event = c->x[1];
    if (!event || !in_force() || rd<uint16_t>(event) != kRow) { g_chain(c); return; }
    const uint16_t number = rd<uint16_t>(event + 2);
    const uint32_t name = rd<uint32_t>(event + 4);
    for (const auto& p : kPairs)
        for (int i = 0; i < 2; ++i)
            if (name == p[i].name) { wr(event + 2, p[1 - i].number); wr(event + 4, p[1 - i].name); }
    g_chain(c);
    wr(event + 2, number);
    wr(event + 4, name);
}

// ---- names on the screen ----------------------------------------------------------------------------------------------------------

// The shortcuts: the place (0 top, 1 left, 2 right, 3 bottom) of A, B, Y and X, and each place's letter as a picture of the button
// sheet. Only that menu reads them (0x7100952f00, 0x7100951c20). [0] is the game's own, [1] traded.
constexpr uint64_t kPlaces = 0x71014da5a0ull, kLetters = 0x71014d93c0ull;
constexpr uint64_t kPlace[2][4] = {{2, 3, 1, 0}, {3, 2, 0, 1}};
constexpr uint32_t kLetter[2][4] = {{4, 5, 6, 7}, {5, 4, 7, 6}};

template <class T>
bool write_constants(uint64_t guest, const T (&from)[4], const T (&to)[4]) {
    if (std::memcmp(ptr(at(guest)), from, sizeof from) != 0) return false;     // not what this was written for: a mod's
    const uint64_t page = at(guest) & ~0xfffull;
    if (!nxrt::mem::protect(page, 0x1000, nxrt::mem::Prot::RW)) return false;
    std::memcpy(ptr(at(guest)), to, sizeof to);
    nxrt::mem::protect(page, 0x1000, nxrt::mem::Prot::R);
    return true;
}

// The texts in the loaded tables. The game keeps 21 lists of {hash of the name, table} (0x7100e1b340). Returns how many it changed.
int name_tips(bool on) {
    constexpr uint64_t kLists = 0x7101ae7940ull;
    constexpr uint32_t kTable = 0xbbf540e7, kRowSize = 10;      // msg_mnu_tutorial_tips: key u32, u16, offset of the text u32
    static std::array<uint32_t, std::size(kTips)> row{};        // where each was the last time
    int changed = 0;
    const uint64_t lists = rd<uint64_t>(at(kLists));
    for (uint64_t l = lists; lists && l < lists + 21 * 16; l += 16) {
        const uint64_t v = rd<uint64_t>(l) ? rd<uint64_t>(l + 8) : 0;
        if (!v || !nxrt::mem::is_mapped(v, 16)) continue;
        const uint64_t first = rd<uint64_t>(v), end = rd<uint64_t>(v + 8);
        if (!first || end <= first || end - first > 0x10000 || !nxrt::mem::is_mapped(first, end - first)) continue;
        for (uint64_t r = first; r < end; r += 16) {
            if (rd<uint32_t>(r) != kTable) continue;
            const uint64_t t = rd<uint64_t>(r + 8);
            if (!t || !nxrt::mem::is_mapped(t, 0x30) || rd<uint32_t>(t + 0x24) != kRowSize) continue;
            const uint32_t rows = rd<uint32_t>(t + 0xc), texts = rd<uint32_t>(t + 0x2c);
            const uint64_t at_rows = t + rd<uint32_t>(t + 0x20), at_texts = t + rd<uint32_t>(t + 0x28);
            if (!nxrt::mem::is_mapped(at_rows, uint64_t{rows} * kRowSize) || !nxrt::mem::is_mapped(at_texts, texts)) continue;
            const auto key = [&](uint32_t i) { return rd<uint32_t>(at_rows + uint64_t{i} * kRowSize); };
            for (size_t i = 0; i < std::size(kTips); ++i) {
                if (row[i] >= rows || key(row[i]) != kTips[i].key)
                    for (row[i] = 0; row[i] < rows && key(row[i]) != kTips[i].key; ++row[i]) {}
                const uint32_t text = row[i] < rows ? rd<uint32_t>(at_rows + uint64_t{row[i]} * kRowSize + 6) : texts;
                if (text >= texts) continue;
                const char *own = kTips[i].game, *ours = kTips[i].traded;
                changed += rename_buttons(reinterpret_cast<char*>(ptr(at_texts + text)), texts - text, on ? own : ours, on ? ours : own);
            }
        }
    }
    return changed;
}

// The Control Guide's pages about the shortcuts and the fight. A page's buttons are X, Y, B and A from `first` on (or without A).
struct GuidePage { const char* name; int first, count; const char* picture; };
constexpr GuidePage kPages[] = {{"mc_Page2", 3, 4, "rect_IconBtnR"}, {"mc_Page4", 4, 4, "rect_IconBtn"}, {"mc_Page6", 4, 4, "rect_IconBtn"}};
constexpr GuidePage kRedeemed[] = {{"mc_Page2", 3, 4, "rect_IconBtnR"}, {"mc_Page3", 4, 4, "rect_IconBtn"}, {"mc_Page4", 3, 3, "rect_IconBtnR"}};
constexpr uint32_t kSheet[2][4] = {{4, 5, 7, 6}, {5, 4, 6, 7}};

void guide_update(Ctx* c) {
    static bool traded_now = false;
    const uint64_t page = c->x[0];
    g_guide(c);
    const uint64_t panel = rd<uint64_t>(page + 0x150);
    const bool on = in_force();
    if (!panel || (!on && !traded_now)) { traded_now = false; return; }
    traded_now = on;            // the panel is made anew behind this function's back, so its pictures are set every time
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    for (const GuidePage& p : rd<uint8_t>(panel + 0x10c) == 1 ? kRedeemed : kPages) {
        uint64_t group[2] = {};
        c->x[0] = panel + 0x70; c->x[1] = reinterpret_cast<uintptr_t>(p.name); c->x[8] = reinterpret_cast<uintptr_t>(group);
        nxrt::dispatch_call(c, at(kFind));
        for (int i = 0; i < p.count; ++i) {
            char name[40];
            std::snprintf(name, sizeof name, "mc_RBtn%02d/%s", p.first + i, p.picture);
            c->x[0] = reinterpret_cast<uintptr_t>(group); c->x[1] = reinterpret_cast<uintptr_t>(name); c->x[2] = kSheet[on][i];
            nxrt::dispatch_call(c, at(kSetPicture));
        }
    }
    std::memcpy(c, &saved, sizeof saved);
}

bool wrap(uint64_t guest, nxrt::GuestFn& orig, nxrt::GuestFn ours) {
    orig = nxrt::fn_lookup(at(guest));
    if (orig) nxrt::fn_register(at(guest), ours);
    else NXLOG_W(kTag, "combat buttons: no function at 0x%llx", static_cast<unsigned long long>(guest));
    return orig != nullptr;
}
}  // namespace

bool in_force() {
    const nxrt::play::LivePadConfig pad = nxrt::play::live_pad_config();
    return pad.label_abxy && pad.combat_by_position && g_from_pad.load(std::memory_order_relaxed);
}

uint32_t held() {
    const uint8_t* words = player_pad();
    return words ? rd<uint32_t>(reinterpret_cast<uintptr_t>(words) + 8) : 0;
}

void face_buttons_from(bool pad) { g_from_pad.store(pad, std::memory_order_relaxed); }

void install(uint64_t main_base) {
    g_base = main_base;
    [&]<size_t... I>(std::index_sequence<I...>) { (wrap(kReaders[I], g_reader[I], reader<I>), ...); }(std::make_index_sequence<std::size(kReaders)>{});
    wrap(kChainEvent, g_chain, chain_event);
    wrap(kGuide, g_guide, guide_update);
}

void tick() {
    static int64_t next = 0;
    static bool was = false;
    const int64_t now = ms();
    if (!g_base || now < next) return;
    next = now + 250;
    const bool on = in_force();
    if (on != was) {
        const bool places = write_constants(kPlaces, kPlace[was], kPlace[on]), letters = write_constants(kLetters, kLetter[was], kLetter[on]);
        NXLOG_I(kTag, "combat buttons: %s%s", on ? "by position, menus by label" : "as in menus", places && letters ? "" : " (not the shortcuts: other constants)");
    }
    if (on || was) {
        const int n = name_tips(on);
        if (n) NXLOG_I(kTag, "combat buttons: %d of %zu texts name them %s", n, std::size(kTips), on ? "by position" : "as in menus");
    }
    was = on;
}

}  // namespace xc3::combat_buttons
