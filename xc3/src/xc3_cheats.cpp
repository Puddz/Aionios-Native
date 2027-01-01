// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_cheats: cheats for fights, falls, pick-ups and Affinity Points ([xc3] damage_taken, no_fall_damage, arts_ready, talent_arts_ready,
// chain_gauge_full, arts_fill, talent_arts_fill, chain_gauge_fill, pickup_reach, item_amount, affinity_points, support_radius). The rates on battle rewards and meals are in xc3_rewards.cpp.
//
// All of it only with `[xc3] cheats = true` (the player agreed in the F1 menu's Cheats tab). The settings are read four times a
// second. Nothing here is kept in a save except what the player got while a cheat was on. One that a mod's cheat does already
// does nothing (xc3_cheat_overlap.h).
//
// Fighters: 0x7101ace1e0 -> -> the list of everyone in the fight, 0x20 bytes each from +0xa0 (the fighter, then its object number),
// a sorted index of bytes at +0x65b80, how many at +0x65c40 (0x7100217940 looks one up that way). A fighter's actor (+0x38) holds
// the palette at +0xa8: 16 Arts from +0x90, 0x30 bytes each, with the Art at +0x22 and its gauge at +0x10 (0 empty, 1 ready). The
// palette's byte +0x3c1 is 1 for the player's side alone, so enemies keep waiting for theirs.
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/cheats.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_cheat_overlap.h"
#include "xc3_exact_items.h"
#include "xc3_support_radius.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint32_t kSetGauge   = 0x1b1760;   // (Art slot, s0 = 0..1): sets the gauge, but leaves it empty while the story has not unlocked Arts
constexpr uint32_t kAddChain   = 0x1b9d20;   // (battle, s0 = amount, 0, 0): fills the Chain Attack gauge up to its maximum, with the notice when it is full
constexpr uint32_t kUnlocked   = 0x1b82d0;   // (battle, what) -> bit 0: the story has unlocked it (12 = Chain Attacks)
constexpr uint32_t kBattle     = 0x1b27b68;  // -> the battle object
constexpr uint32_t kFighters   = 0x1ace1e0;  // -> -> the list of fighters
constexpr uint32_t kChainRules = 0x1b27f28;  // -> +0x120 (s32): the full Chain Attack gauge
constexpr uint32_t kPartyActor = 0x1a2a890;  // function table of a party member's actor (an enemy's: 0x1a2b420)
constexpr uint32_t kChainAttack = 0x1acc910;  // -> -> the Chain Attack; +0x127 its state, 0 = none is running

// Who can be picked as the party's hero. The game keeps three marks for each character (bit = number - 1): has turned up or travels along as
// a guest, has joined for good, and one more that counts like joined.
constexpr uint32_t kHeroAway   = 0x72c240;   // (world, character) -> bit 0: greyed out on the Heroes page
constexpr uint32_t kHeroList   = 0x72bfe0;   // (&world, rows, characters, w3 = everyone): fills the Heroes page; its one caller leaves w3 at 0
constexpr uint32_t kHeroesLocked = 0x370c70; // (world) -> bit 0: the story lets nobody change the hero at the moment
constexpr uint32_t kIsHero     = 0x370120;   // (character) -> bit 0
constexpr uint32_t kPartyState = 0x356c70;   // (world) -> the party; the marks are at +0x40, +0x48 and +0x50
constexpr uint32_t kCharacter  = 0x356ca0;   // (world, character) -> its record; +0x3018 the level
constexpr uint32_t kFirstLevel = 0x341b40;   // (record, world): the level and statistics the game gives someone who turns up for the first time
constexpr uint32_t kRedeemed   = 0xe71140;   // (world) -> bit 0: Future Redeemed
constexpr uint32_t kLastCharacter = 44;

// A condition on what the player holds: (world, &row of FLD_ConditionItem) -> bit 0. The game calls it through a table of pointers, one for each
// kind of condition. A row: +4 the item, +6 the fewest, +7 the most.
constexpr uint32_t kHoldsItem  = 0x361750;
constexpr uint32_t kHowMany    = 0x32e400;   // (the player's things, item) -> how many of it
constexpr uint32_t kThings     = 0x358010;   // (world) -> the player's things
constexpr uint32_t kTables     = 0x356d50;   // (world) -> the game's tables
constexpr uint32_t kTable      = 0x31cd10;   // (tables, number) -> a table
constexpr uint32_t kFirstRow   = 0x312090, kLastRow = 0x3120a0;   // (table)
constexpr uint32_t kRow        = 0xe1c7f0;   // (table + 0x18, number) -> the row
constexpr uint32_t kItemConditions = 0xa2;
constexpr uint32_t kWorldOf    = 0x47f50;    // (something on the field) -> world
enum { kOwnRule = 0, kMetHeroes = 1, kAllHeroes = 2 };

// An Art's slot: +0x25 its place on the palette, 0 to 5 the Arts and Master Arts, 15 the Talent Art; others are not on it.
constexpr uint64_t kPlace = 0x25;
constexpr uint8_t kLastArt = 5, kTalentArt = 15;

uint64_t g_main = 0;
std::atomic<float> g_damage{1.0f}, g_reach{1.0f}, g_items{1.0f}, g_affinity{1.0f};
std::atomic<float> g_support_radius{1.0f};
std::atomic<float> g_arts_fill{1.0f}, g_talent_fill{1.0f}, g_chain_fill{1.0f};
std::atomic<bool> g_arts{false}, g_talent{false}, g_chain{false}, g_no_fall{false};
std::atomic<int> g_heroes{kOwnRule};
std::atomic<bool> g_early_level_down{false};
std::atomic<uint32_t> g_hero_hp{1}, g_target_hp{1}, g_build_points{1};
uint32_t pending_target_hp = 1; // stage setup and the mission HUD run on the game thread

template <class T> T rd(uint64_t a) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v);
    return v;
}
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }

// The Art loader stores the source table in bits 13..14 (0 party, 1 enemy),
// ArtsType in 19..23, Target in 60..63 and RangeType in the next word at bit 32.
// Scale the unpacked radius at use, never the shared Art record or its cast distance.
template <unsigned Reg>
int support_radius(Ctx* c, uint64_t, void*) {
    const float rate = g_support_radius.load(std::memory_order_relaxed);
    if (rate <= 1.0f) return 0;
    const uint64_t art = c->x[Reg];
    if (xc3::circular_support_art(rd<uint64_t>(art), rd<uint8_t>(art + 12)))
        c->v[0].f[0] *= rate;
    return 0;
}

uint64_t gcall(Ctx* c, uint32_t fn, uint64_t a0, float s0, uint64_t a1 = 0, uint64_t a2 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    c->v[0].f[0] = s0;
    nxrt::dispatch_call(c, g_main + fn);
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

uint64_t fighter_list() {
    const uint64_t p = rd<uint64_t>(g_main + kFighters);
    return p ? rd<uint64_t>(p) : 0;
}

uint64_t fighter_by_id(uint32_t id) {
    const uint64_t all = id ? fighter_list() : 0;
    if (!all) return 0;
    int32_t lo = 0, hi = rd<int32_t>(all + 0x65c40) - 1;
    while (lo <= hi) {
        const int32_t mid = (lo + hi) / 2;
        const uint64_t e = all + 0xa0 + 0x20ull * rd<uint8_t>(all + 0x65b80 + static_cast<uint32_t>(mid));
        const uint32_t v = rd<uint32_t>(e + 8);
        if (v == id) return rd<uint64_t>(e);
        if (v < id) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

// The palette of a fighter on the player's side, else 0.
uint64_t party_palette(uint64_t fighter) {
    const uint64_t actor = fighter ? rd<uint64_t>(fighter + 0x38) : 0;
    return actor && rd<uint8_t>(actor + 0xa8 + 0x3c1) == 1 ? actor + 0xa8 : 0;
}

// Someone of the party, also outside a fight, when the palette's byte is still 0: heroes and Ouroboros forms have the same class of actor.
bool in_party(uint64_t fighter) {
    const uint64_t actor = fighter ? rd<uint64_t>(fighter + 0x38) : 0;
    return actor && rd<uint64_t>(actor) == g_main + kPartyActor;
}

// Item numbers with more than one to have: accessories, collectables and materials, cylinders, gems, the two Nopon Coins. Key items are left alone.
bool can_be_many(uint16_t item) {
    return (item >= 1 && item <= 890) || (item >= 2001 && item <= 3460) || (item >= 6001 && item <= 6003) || (item >= 12001 && item <= 12201) ||
           item == 16090 || item == 16091;
}

uint32_t more(uint32_t n, float m, uint32_t most) {
    const int32_t own = static_cast<int32_t>(n);
    if (own <= 0 || n >= most) return n;
    return static_cast<uint32_t>((std::min)(static_cast<double>(most), std::round(static_cast<double>(n) * m)));
}

// The rows that ask for an exact number, read from the game's table once. Pick-ups and conditions come from several threads.
const std::vector<xc3::exact_items::Exact>& exact_items(Ctx* c, uint64_t world) {
    static std::vector<xc3::exact_items::Exact> s_all;
    static const std::vector<xc3::exact_items::Exact> s_none;
    static std::atomic<bool> s_read{false};
    static std::mutex s_lock;
    if (s_read.load(std::memory_order_acquire)) return s_all;
    std::lock_guard<std::mutex> hold(s_lock);
    if (s_read.load(std::memory_order_relaxed)) return s_all;
    const uint64_t tables = world ? gcall(c, kTables, world, 0) : 0;
    const uint64_t table = tables ? gcall(c, kTable, tables, 0, kItemConditions) : 0;
    if (!table || !rd<uint64_t>(table + 0x18)) return s_none;
    const uint32_t first = static_cast<uint32_t>(gcall(c, kFirstRow, table, 0)), last = static_cast<uint32_t>(gcall(c, kLastRow, table, 0));
    for (uint32_t i = first; i <= last && i - first < 4096; ++i) {
        const uint64_t row = gcall(c, kRow, table + 0x18, 0, i);
        if (!row) continue;
        const uint16_t item = rd<uint16_t>(row + 4);
        const uint8_t least = rd<uint8_t>(row + 6), most = rd<uint8_t>(row + 7);
        if (least && least == most && can_be_many(item)) s_all.push_back({i, item, least});
    }
    s_read.store(true, std::memory_order_release);
    return s_all;
}

nxrt::GuestFn g_holds_item = nullptr;
void holds_item(Ctx* c) {
    const uint64_t world = c->x[0], at = c->x[1];
    g_holds_item(c);
    if (c->x[0] & 1) return;
    const uint32_t row = rd<uint32_t>(at);
    const auto& exact = exact_items(c, world);
    // Asked for its item only where more than one could do.
    if (!xc3::exact_items::first_container(exact, row, UINT32_MAX)) return;
    const uint32_t held = static_cast<uint32_t>(gcall(c, kHowMany, gcall(c, kThings, world, 0), 0, xc3::exact_items::kAttackStone));
    if (!xc3::exact_items::first_container(exact, row, held)) return;
    static std::atomic<bool> s_told{false};
    if (!s_told.exchange(true)) NXLOG_I(kTag, "first container: %u Attack Stones held, as good as the one the tutorial waits for", held);
    c->x[0] = 1;
}

// Left out: Future Redeemed's own people (34 to 43) and two who only travel along in a story chapter (14 and 28). The game has no picture of
// them for the page, and the two have no class name.
constexpr bool can_be_picked(uint32_t n) { return n && n <= kLastCharacter && n != 14 && n != 28 && (n < 34 || n > 43); }

// The Heroes page is the main game's alone: Future Redeemed's party is its story's.
bool pick_anyone(Ctx* c, uint64_t world) {
    return world && g_heroes.load(std::memory_order_relaxed) != kOwnRule && !(gcall(c, kRedeemed, world, 0) & 1);
}

bool has_turned_up(Ctx* c, uint64_t world, uint32_t character) {
    const uint64_t party = gcall(c, kPartyState, world, 0);
    return party && ((rd<uint64_t>(party + 0x40) | rd<uint64_t>(party + 0x48) | rd<uint64_t>(party + 0x50)) >> (character - 1) & 1);
}

void fight_tick(Ctx* c) {
    const uint64_t battle = rd<uint64_t>(g_main + kBattle);
    if (!battle || !(rd<uint8_t>(battle + 0x53c) & 1)) return;
    const uint64_t all = fighter_list();
    if (!all) return;
    const int32_t count = std::clamp(rd<int32_t>(all + 0x65c40), 0, 0xbe);
    for (int32_t i = 0; i < count; ++i) {
        const uint64_t f = rd<uint64_t>(all + 0xa0 + 0x20ull * rd<uint8_t>(all + 0x65b80 + static_cast<uint32_t>(i)));
        const uint64_t pal = party_palette(f);
        if (!pal) continue;
        for (uint64_t s = pal + 0x90; s < pal + 0x90 + 16 * 0x30; s += 0x30) {
            if (!rd<uint16_t>(s + 0x22) || rd<uint8_t>(s + 0x2b) || rd<float>(s + 0x10) >= 1.0f) continue;
            // An Ouroboros form's Arts are always ready anyway.
            const uint8_t place = rd<uint8_t>(s + kPlace);
            if (place <= kLastArt ? g_arts.load(std::memory_order_relaxed)
                           : place == kTalentArt && g_talent.load(std::memory_order_relaxed)) gcall(c, kSetGauge, s, 1.0f);
        }
    }
    // Not during a Chain Attack: it ends when the gauge has run out.
    const uint64_t chain_at = g_chain.load(std::memory_order_relaxed) ? rd<uint64_t>(g_main + kChainAttack) : 0;
    const uint64_t chain = chain_at ? rd<uint64_t>(chain_at) : 0;
    if (chain && !rd<uint8_t>(chain + 0x127)) {
        const uint64_t rules = rd<uint64_t>(g_main + kChainRules);
        if (rules && rd<float>(battle + 0x4d4) < static_cast<float>(rd<int32_t>(rules + 0x120)) && (gcall(c, kUnlocked, battle, 0, 12) & 1))
            gcall(c, kAddChain, battle, 100000.0f);
    }
}
}  // namespace

void xc3_cheats_tick(Ctx* c) {
    if (!g_main) return;
    static int64_t next = 0;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    static bool any = false;
    if (now >= next) {
        next = now + 250;
        const bool on = nxrt::config_get_bool("xc3", "cheats", false);
        const auto rate = [on](const char* key, float lo, float hi) {
            const double v = on && !nxrt::cheats::taken_by_mod(key) ? nxrt::config_get_double("xc3", key, 1.0) : 1.0;
            return std::isfinite(v) ? std::clamp(static_cast<float>(v), lo, hi) : 1.0f;
        };
        const auto flag = [on](const char* key) { return on && nxrt::config_get_bool("xc3", key, false) && !nxrt::cheats::taken_by_mod(key); };
        g_damage = rate("damage_taken", 0.0f, 1.0f);
        g_reach = rate("pickup_reach", 1.0f, 100.0f);
        g_items = rate("item_amount", 1.0f, 10.0f);
        g_affinity = rate("affinity_points", 1.0f, 10.0f);
        const float radius = rate("support_radius", 1.0f, 5.0f);
        if (g_support_radius.exchange(radius) != radius)
            NXLOG_I(kTag, "cheats: support Art radius x%.2f", radius);
        g_arts_fill = rate("arts_fill", 1.0f, 10.0f);
        g_talent_fill = rate("talent_arts_fill", 1.0f, 10.0f);
        g_chain_fill = rate("chain_gauge_fill", 1.0f, 10.0f);
        g_arts = flag("arts_ready");
        g_talent = flag("talent_arts_ready");
        g_chain = flag("chain_gauge_full");
        g_no_fall = flag("no_fall_damage");
        g_early_level_down = flag("early_level_down");
        g_hero_hp = static_cast<uint32_t>(rate("vault_hero_hp", 1, 10));
        g_target_hp = static_cast<uint32_t>(rate("vault_target_hp", 1, 10));
        g_build_points = static_cast<uint32_t>(rate("vault_build_points", 1, 10));
        any = g_arts || g_talent || g_chain;
        const std::string heroes = on && !nxrt::cheats::taken_by_mod("any_hero") ? nxrt::config_get_str("xc3", "any_hero", "off") : "off";
        const int who = heroes == "all" ? kAllHeroes : heroes == "met" ? kMetHeroes : kOwnRule;
        if (g_heroes.exchange(who) != who) NXLOG_I(kTag, "cheats: heroes to pick from: %s", who == kAllHeroes ? "all" : who == kMetHeroes ? "all who have turned up" : "the game's own");
        static float logged[7] = {1, 1, 1, 1, 1, 1, 1};
        static bool lf[4] = {};
        const float v[7] = {g_damage, g_reach, g_items, g_affinity, g_arts_fill, g_talent_fill, g_chain_fill};
        const bool b[4] = {g_arts, g_talent, g_chain, g_no_fall};
        if (!std::equal(v, v + 7, logged) || !std::equal(b, b + 4, lf)) {
            NXLOG_I(kTag, "cheats: damage taken x%.2f, pick-up range x%.0f, items x%.2f, Affinity Points x%.2f, Arts ready %s, Talent Arts ready %s, Chain Attack gauge full %s, "
                    "fill rates: Arts x%.2f, Talent Arts x%.2f, Chain Attack x%.2f, fall damage %s%s",
                    v[0], v[1], v[2], v[3], b[0] ? "on" : "off", b[1] ? "on" : "off", b[2] ? "on" : "off", v[4], v[5], v[6], b[3] ? "none" : "the game's own", on ? "" : " (cheats off)");
            std::copy(v, v + 7, logged);
            std::copy(b, b + 4, lf);
        }
    }
    if (any) fight_tick(c);
}

void xc3_cheats_install(uint64_t main_base) {
    g_main = main_base;
    std::vector<nxrt::cheats::OwnCheat> own;
    for (const auto& o : xc3::cheat_overlap::list()) {
        const std::string key = o.key;
        own.push_back({key, [key](uint64_t at, uint64_t size) { return xc3::cheat_overlap::same_code(key, at, size); },
                       [key](const std::string& title) { return xc3::cheat_overlap::same_title(key, title); }});
    }
    nxrt::cheats::set_own_cheats(std::move(own));
    nxrt::hook_add_mid(main_base + 0x1f3030, support_radius<26>);
    nxrt::hook_add_mid(main_base + 0x1f0110, support_radius<21>);
    nxrt::hook_add_mid(main_base + 0x1f2a80, support_radius<8>);
    nxrt::hook_add_mid(main_base + 0x250818, support_radius<25>);
    nxrt::hook_add_mid(main_base + 0x25084c, support_radius<25>);
    // Override only the Bonus EXP menu's local unlock check. The game still owns the
    // minimum level, confirmation, EXP transfer and the actual story unlock.
    nxrt::hook_add_mid(main_base + 0xa196f4, [](Ctx* c, uint64_t, void*) -> int {
        if (g_early_level_down) c->x[0] = 1;
        return 0;
    });
    // Vault builds a private copy of the two ends of each hero's HP curve.
    nxrt::hook_add_mid(main_base + 0x2768ac, [](Ctx* c, uint64_t, void*) -> int {
        const uint32_t rate = g_hero_hp;
        if (rate > 1) {
            const uint64_t hp = c->x[25];
            wr(hp, rd<float>(hp) * rate);
            wr(hp + 0x20, rd<float>(hp + 0x20) * rate);
        }
        return 0;
    });
    // The results screen and the award use this same field. Leave ranking and
    // the separate first-clear bonus alone. w25 holds the game's points cap.
    nxrt::hook_add_mid(main_base + 0x2a2998, [](Ctx* c, uint64_t, void*) -> int {
        const uint32_t rate = g_build_points;
        if (rate > 1) {
            const uint32_t earned = static_cast<uint32_t>(c->x[8]);
            c->x[8] = std::min<uint64_t>(uint64_t{earned} * rate, static_cast<uint32_t>(c->x[25]));
            NXLOG_I(kTag, "Vault Build Points %u -> %u", earned, static_cast<unsigned>(c->x[8]));
        }
        return 0;
    });
    // Mission type 1 is protection. Wait until the game has resolved the target
    // and apply the stage's multiplier once, even though the HUD polls every frame.
    nxrt::hook_add_mid(main_base + 0x2a3af8, [](Ctx* c, uint64_t, void*) -> int {
        pending_target_hp = static_cast<uint32_t>(c->x[8]) == 1 ? g_target_hp.load() : 1;
        return 0;
    });
    nxrt::hook_add_mid(main_base + 0x2a49fc, [](Ctx* c, uint64_t, void*) -> int {
        if (pending_target_hp <= 1) return 0;
        if (g_target_hp <= 1) {
            pending_target_hp = 1;
            return 0;
        }
        // Same status accessor used by the HP ratio calculation at main+0xc9ec40.
        const Ctx saved = *c;
        nxrt::dispatch_call(c, rd<uint64_t>(rd<uint64_t>(c->x[0]) + 0x38));
        const uint64_t status = c->x[0];
        *c = saved;
        const uint32_t hp = rd<uint32_t>(status + 0x14), max = rd<uint32_t>(status + 0x98);
        if (!max || hp > max) return 0;
        const uint32_t rate = pending_target_hp;
        pending_target_hp = 1;
        if (max > UINT32_MAX / rate) return 0;
        wr(status + 0x98, max * rate);
        wr(status + 0x14, hp * rate);
        NXLOG_I(kTag, "Vault protection target HP %u/%u x%u", hp, max, rate);
        return 0;
    });
    // The end of queueing a change of HP: x8 = the entry, +0x20 who does it, +0x24 who gets it, +0x34 the amount, +0x5a flags (bit 0: healing).
    nxrt::hook_add_inline(main_base + 0x233fdc, [](Ctx* c, uint64_t, void*) {
        const uint64_t e = c->x[8];
        const uint32_t to = rd<uint32_t>(e + 0x24), amount = rd<uint32_t>(e + 0x34), flags = rd<uint32_t>(e + 0x5a);
        const float m = g_damage.load(std::memory_order_relaxed);
        if (m >= 1.0f || !amount || (flags & 1) || !party_palette(fighter_by_id(to))) return;
        wr<uint32_t>(e + 0x34, m <= 0.0f ? 0u : (std::max)(1u, static_cast<uint32_t>(static_cast<double>(amount) * m)));
    });
    // What a fall costs: x0 = who fell (+0x38 -> +0x34 the object number). Gives back the HP to lose in the low half and the fall as a share
    // of a deadly one in the high half, both 0 when it was not far. Its two callers take the HP and pick the landing.
    nxrt::hook_add_entry(main_base + 0xc5a480, [](Ctx* c, uint64_t, void*) -> int {
        if (!g_no_fall.load(std::memory_order_relaxed)) return 0;
        const uint64_t who = rd<uint64_t>(c->x[0] + 0x38);
        if (!who || !in_party(fighter_by_id(rd<uint32_t>(who + 0x34)))) return 0;   // an enemy thrown off a cliff still gets hurt
        c->x[0] = 0;
        return 1;
    });
    // The Heroes page. Greyed out: x0 = world, w1 = the character. The story may still put its own guest in the hero's place, and after it the
    // party is what the story makes of it. A challenge battle's own choice of who may take part (return address in 0x71002e5a00) stays.
    nxrt::hook_add_entry(main_base + kHeroAway, [](Ctx* c, uint64_t, void*) -> int {
        const uint32_t n = static_cast<uint32_t>(c->x[1]);
        if (!can_be_picked(n) || c->x[30] == g_main + 0x2e5b18) return 0;
        if (!pick_anyone(c, c->x[0]) || !(gcall(c, kIsHero, n, 0) & 1)) return 0;
        if (g_heroes.load(std::memory_order_relaxed) == kMetHeroes && !has_turned_up(c, c->x[0], n)) return 0;
        c->x[0] = 0;
        return 1;
    });
    nxrt::hook_add_entry(main_base + kHeroesLocked, [](Ctx* c, uint64_t, void*) -> int {
        if (!pick_anyone(c, c->x[0])) return 0;
        c->x[0] = 0;
        return 1;
    });
    // Everyone, also those the player has not met: they get the level the game would give them now, or they would stand there at level 1.
    // Their marks are not touched, so the story still brings them in its own way later. The game itself leaves out who belongs to an
    // add-on that is not installed.
    nxrt::hook_add_entry(main_base + kHeroList, [](Ctx* c, uint64_t, void*) -> int {
        static bool own_call = false;  // the page is filled on the game's main thread alone
        if (own_call || g_heroes.load(std::memory_order_relaxed) != kAllHeroes) return 0;
        const uint64_t world = rd<uint64_t>(c->x[0]), rows = c->x[1], people = c->x[2];
        if (!people || !pick_anyone(c, world)) return 0;
        for (uint32_t n = 1; n <= kLastCharacter; ++n) {
            if (!can_be_picked(n) || !(gcall(c, kIsHero, n, 0) & 1) || has_turned_up(c, world, n)) continue;
            const uint64_t record = gcall(c, kCharacter, world, 0, n);
            if (record && rd<uint32_t>(record) == n && rd<uint32_t>(record + 0x3018) <= 1) gcall(c, kFirstLevel, record, 0, world);
        }
        c->x[3] = 1;
        own_call = true;
        gcall(c, kHeroList, c->x[0], 0, rows, people);
        own_call = false;
        uint64_t kept = 0;
        const uint64_t count = (std::min)(rd<uint64_t>(people + 0xb0), uint64_t{kLastCharacter});
        for (uint64_t i = 0; i < count; ++i) {
            const uint32_t n = rd<uint32_t>(people + i * 4);
            if (!can_be_picked(n) && !has_turned_up(c, world, n)) continue;
            if (rows) wr<uint32_t>(rows + kept * 4, rd<uint32_t>(rows + i * 4));
            wr<uint32_t>(people + kept++ * 4, n);
        }
        if (rows) wr<uint64_t>(rows + 0xb0, kept);
        wr<uint64_t>(people + 0xb0, kept);
        return 1;
    });
    // An Art's gauge recharges: x0 = its slot, s0 = how much, as a share of the full gauge or in the Art's own units. Less than 0 drains it. Reached by every
    // way an Art recharges, time, auto-attacks and what a class does for its Talent Art.
    nxrt::hook_add_entry(main_base + 0x1b1870, [](Ctx* c, uint64_t, void*) -> int {
        const float arts = g_arts_fill.load(std::memory_order_relaxed), talent = g_talent_fill.load(std::memory_order_relaxed);
        if ((arts <= 1.0f && talent <= 1.0f) || !(c->v[0].f[0] > 0.0f)) return 0;
        const uint64_t slot = c->x[0], pal = rd<uint64_t>(slot);
        if (!pal || rd<uint8_t>(pal + 0x3c1) != 1) return 0;                 // the player's side only
        const uint8_t place = rd<uint8_t>(slot + kPlace);
        c->v[0].f[0] *= place <= kLastArt ? arts : place == kTalentArt ? talent : 1.0f;
        return 0;
    });
    // The Chain Attack gauge changes: s0 = how much, w1 bit 0 = also during a Chain Attack. Those are the steps of the Chain Attack itself and
    // stay the game's: multiplied, one might never end.
    nxrt::hook_add_entry(main_base + kAddChain, [](Ctx* c, uint64_t, void*) -> int {
        const float m = g_chain_fill.load(std::memory_order_relaxed);
        if (m > 1.0f && c->v[0].f[0] > 0.0f && !(c->x[1] & 1)) c->v[0].f[0] *= m;
        return 0;
    });
    // An item given to the player, whoever gives it: w1 = item, w2 = how many. Only what is picked up on the field counts here (return
    // address in 0x7100bfcd80: what enemies and chests drop, collectables), not what is bought, crafted or given for a quest.
    nxrt::hook_add_entry(main_base + 0x32f850, [](Ctx* c, uint64_t, void*) -> int {
        const float m = g_items.load(std::memory_order_relaxed);
        const uint16_t item = static_cast<uint16_t>(c->x[1]);
        if (m <= 1.0f || c->x[30] != g_main + 0xbfce94 || !can_be_many(item)) return 0;
        const uint32_t own = static_cast<uint32_t>(c->x[2]), many = more(own, m, 999);
        if (many == own) return 0;
        // Not past a number the game waits for exactly (xc3_exact_items.h). x0 = the player's things, x20 = the item on the field.
        const auto& exact = exact_items(c, gcall(c, kWorldOf, c->x[20], 0));
        const uint32_t held = static_cast<uint32_t>(gcall(c, kHowMany, c->x[0], 0, item));
        const uint32_t now = xc3::exact_items::pick_up(exact, item, held, own, many);
        if (now != many) NXLOG_I(kTag, "pick-up: item %u, %u instead of %u: the game waits for an exact number of it (%u held)", item, now, many, held);
        c->x[2] = now;
        return 0;
    });
    // The tutorial at the first container, for a save with more than one of its item. Works without cheats too: the save stays as it is.
    g_holds_item = nxrt::fn_lookup(main_base + kHoldsItem);
    if (g_holds_item) nxrt::fn_register(main_base + kHoldsItem, holds_item);
    else NXLOG_W(kTag, "first container: no function at main+0x%x", kHoldsItem);
    // Ether for the party's cylinders: w1 = how much. The two callers in an Ether Channel's harvest; the third takes full cylinders out.
    nxrt::hook_add_entry(main_base + 0x3570b0, [](Ctx* c, uint64_t, void*) -> int {
        const float m = g_items.load(std::memory_order_relaxed);
        if (m > 1.0f && (c->x[30] == g_main + 0x522ce4 || c->x[30] == g_main + 0x5220ac)) c->x[1] = more(static_cast<uint32_t>(c->x[1]), m, 5000);
        return 0;
    });
    // Affinity Points for a colony: w1 = the colony, w2 = how many (the game stops at the colony's maximum by itself).
    nxrt::hook_add_entry(main_base + 0x364e10, [](Ctx* c, uint64_t, void*) -> int {
        const float m = g_affinity.load(std::memory_order_relaxed);
        if (m > 1.0f) c->x[2] = more(static_cast<uint32_t>(c->x[2]), m, 30000);
        return 0;
    });
    // How near a field item must be to be picked up (1.8 m in this version): x0 + 0xa70, reachable where the show range is read.
    nxrt::hook_add_mid(main_base + 0xbfdb74, [](Ctx* c, uint64_t, void*) -> int {
        static std::mutex s_lock;   // several of the game's threads update items at once
        static std::atomic<bool> s_used{false};
        static uint64_t s_at = 0;
        static float s_own = 0, s_wrote = 0;
        const uint64_t at = c->x[0] + 0xa70;
        const float m = g_reach.load(std::memory_order_relaxed);
        if (m <= 1.0f && !s_used.load(std::memory_order_relaxed)) return 0;
        std::lock_guard<std::mutex> hold(s_lock);
        s_used = true;
        const float cur = rd<float>(at);
        if (at != s_at || cur != s_wrote) { s_at = at; s_own = cur; }
        const float want = s_own * m;
        if (want != cur && s_own > 0.0f && s_own < 50.0f) {
            wr(at, want);
            NXLOG_I(kTag, "pick-up range: the game's %.1f m, now %.1f m", s_own, want);
        }
        s_wrote = want;
        return 0;
    });
}
