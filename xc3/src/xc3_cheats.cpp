// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_cheats: cheats for fights, falls, pick-ups and Affinity Points ([xc3] damage_taken, no_fall_damage, arts_ready, talent_arts_ready,
// chain_gauge_full, arts_fill, talent_arts_fill, chain_gauge_fill, pickup_reach, item_amount, affinity_points). The rates on battle rewards and meals are in xc3_rewards.cpp.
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

#include "nxrt/abi.h"
#include "nxrt/cheats.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_cheat_overlap.h"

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

// An Art's slot: +0x25 its place on the palette, 0 to 5 the Arts and Master Arts, 15 the Talent Art; others are not on it.
constexpr uint64_t kPlace = 0x25;
constexpr uint8_t kLastArt = 5, kTalentArt = 15;

uint64_t g_main = 0;
std::atomic<float> g_damage{1.0f}, g_reach{1.0f}, g_items{1.0f}, g_affinity{1.0f};
std::atomic<float> g_arts_fill{1.0f}, g_talent_fill{1.0f}, g_chain_fill{1.0f};
std::atomic<bool> g_arts{false}, g_talent{false}, g_chain{false}, g_no_fall{false};

template <class T> T rd(uint64_t a) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v);
    return v;
}
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }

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
        g_arts_fill = rate("arts_fill", 1.0f, 10.0f);
        g_talent_fill = rate("talent_arts_fill", 1.0f, 10.0f);
        g_chain_fill = rate("chain_gauge_fill", 1.0f, 10.0f);
        g_arts = flag("arts_ready");
        g_talent = flag("talent_arts_ready");
        g_chain = flag("chain_gauge_full");
        g_no_fall = flag("no_fall_damage");
        any = g_arts || g_talent || g_chain;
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
        if (m > 1.0f && c->x[30] == g_main + 0xbfce94 && can_be_many(static_cast<uint16_t>(c->x[1]))) c->x[2] = more(static_cast<uint32_t>(c->x[2]), m, 999);
        return 0;
    });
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
