// SPDX-License-Identifier: GPL-3.0-or-later
// Player-selected orders and the left battle palette. Only the main thread handles orders.
// The layout and UI sound callbacks also need to know when a hero is using the palette.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "xc3_tactics.h"

namespace {
constexpr unsigned kOrders = 0x52c, kActive = 0x52e, kPalette = 0x52f, kCombo = 0x531;
using xc3::tactics::Orders;
constexpr const char* kTag = "xc3";
uint64_t g_base;
std::atomic<bool> g_hero{false};
std::atomic<uint32_t> g_pairs{0};
bool g_show_pairs = false;
int g_pick = -1;
using xc3::tactics::Visit;
Visit g_visit;
enum class Mode { Off, Session, Always };
Mode g_mode = Mode::Off;
bool g_pending = false;

Orders g_orders[2];   // main game, Future Redeemed
constexpr const char* kState[] = {"last_tactics", "last_tactics_fr"};

uint8_t& field(uint64_t a, unsigned offset) {
    return *reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a + offset));
}

template<class T> T read(uint64_t a) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(a), sizeof value);
    return value;
}

uint64_t manager(unsigned at) {
    const auto p = read<uint64_t>(g_base + at);
    return p ? read<uint64_t>(p) : 0;
}

void settings() {
    using namespace std::chrono;
    static steady_clock::time_point next;
    const auto now = steady_clock::now();
    if (now < next) return;
    next = now + milliseconds(250);
    g_show_pairs = nxrt::config_get_str("xc3", "hero_palette", "tactics") == "interlink";
    const auto s = nxrt::config_get_str("xc3", "remember_tactics", "off");
    const auto mode = s == "always" ? Mode::Always : s == "session" ? Mode::Session : Mode::Off;
    if (mode == g_mode) return;
    for (int i = 0; i < 2; ++i) {
        if (mode == Mode::Off) g_orders[i] = {};
        if (mode == Mode::Always) g_orders[i] = Orders::decode(nxrt::config_get_int("xc3", kState[i], 0));
    }
    g_mode = mode;
}

// The three records follow the game's pair order, independent of formation and who is piloting.
// Only offer a live form when its transition has finished.
uint32_t pair_status(uint64_t links) {
    uint32_t status = 1u << 24;
    for (unsigned i = 0; i < 3; ++i) {
        const auto p = links + i * 0xf0;
        const bool present = field(p, 0xd2) < 0xbe && field(p, 0xd3) < 0xbe;
        const bool active = field(p, 0xd4) && !field(p, 0xd7) && read<uint32_t>(p + 0x20);
        const unsigned level = field(p, 0xd0) & 3;
        status |= (present ? (4u | level | (active ? 8u : 0u)) : 0u) << (8 * i);
    }
    return status;
}

// The native selector has just looked for a request for this inactive pair.
// Prefer its choice. Otherwise use the first available pilot just like the
// manual Interlink palette. The game's own eligibility and cooldown checks
// still run before it schedules a transformation.
int request_link(Ctx* c, uint64_t, void*) {
    if (!g_visit.hero || g_visit.phase != Visit::Request) return 0;
    const auto p = c->x[22];
    const auto links = manager(0x1ace1f8);
    if (!links || p != links + 0xf0 * g_visit.pair) return 0;
    g_visit.phase = Visit::Starting;
    c->x[0] = Visit::pilot(static_cast<uint32_t>(c->x[0]), field(p, 0x94) == 1, field(p, 0xbc) == 1);
    return 0;
}

void interlink(Ctx* c, uint64_t b) {
    const auto leader = c->x[21];
    const int pick = g_pick;
    g_pick = -1;
    if (read<uint64_t>(b + 0x478) & 0x1800) {
        g_visit = {};
        return;
    }
    if (pick < 0 || g_visit.hero || !leader || !g_show_pairs || !xc3_hero_pairs() ||
        (field(b, 0x56b) & 1) || !(field(b, 0x53c) & 1) || field(b, 0x538) != 1 ||
        field(b, 0x558) || field(b, 0x556) || !xc3_hero_fighter(c, leader)) return;
    const auto links = manager(0x1ace1f8);
    if (!links) return;
    const auto p = links + 0xf0 * pick;
    if (field(p, 0xd7) || field(p, 0xd2) >= 0xbe || field(p, 0xd3) >= 0xbe) return;
    Visit visit{read<uint32_t>(leader + 0xd0), pick, Visit::Request, 0, b, field(p, 0xd2), field(p, 0xd3)};
    if (field(p, 0xd4)) {
        if (!xc3_change_leader(c, b, leader, read<uint32_t>(p + 0x20), true)) return;
        visit.phase = Visit::Switching;
    }
    g_visit = visit;
}

// Orders stop running when a fight ends. Follow this visit from the battle
// update instead, including the game's handoff from the form to either pilot.
bool follow_visit(Ctx* c, uint64_t leader) {
    const auto b = read<uint64_t>(g_base + 0x1b27b68);
    if (!leader || !g_show_pairs || !b || b != g_visit.battle || (field(b, 0x56b) & 1) ||
        (read<uint64_t>(b + 0x478) & 0x1800) || g_visit.phase == Visit::Request) return false;
    const auto links = manager(0x1ace1f8);
    if (!links) return false;
    const auto p = links + 0xf0 * g_visit.pair;
    const auto id = read<uint32_t>(leader + 0xd0);
    const auto slot = field(leader, 0x164);
    const auto target = read<uint32_t>(p + 0x20);
    const bool active = field(p, 0xd4) != 0;
    const bool locked = field(b, 0x558) || field(b, 0x556);
    switch (g_visit.next(field(b, 0x53c) & 1, active, field(p, 0xd7), active && target == id,
                         id == g_visit.hero, slot, locked)) {
    case Visit::Cancel: return false;
    case Visit::Wait: return true;
    case Visit::TakeForm:
        if (field(b, 0x538) == 1 && xc3_change_leader(c, b, leader, target, true))
            g_visit.phase = Visit::Switching;
        return true;
    case Visit::RestoreHero:
        return !xc3_change_leader(c, b, leader, g_visit.hero, false);
    case Visit::ReturnField:
        g_visit.field_pilot = id;
        return true;
    }
    return false;
}

// The game only reaches this point when orders are allowed. Restore once, before it applies
// new input and selects a target. Never save an object ID or replay a button press.
int restore(Ctx* c, uint64_t, void*) {
    const auto b = c->x[19];
    if (g_pick >= 0 || g_visit.hero) interlink(c, b);
    if (!g_pending || field(b, 0x538) != 1) return 0;
    g_pending = false;
    if (g_mode == Mode::Off) return 0;
    const bool fr = field(b, 0x56b) & 1;
    g_orders[fr].apply(field(b, kActive), field(b, kCombo), fr, (field(b, 0x527) | field(b, 0x524)) & 4);
    return 0;
}

int remember(Ctx* c, uint64_t, void*) {
    const auto b = c->x[19];
    const auto pressed = field(b, kOrders);
    if (!pressed || g_mode == Mode::Off) return 0;
    const bool fr = field(b, 0x56b) & 1;
    Orders& saved = g_orders[fr];
    saved.accept(pressed, static_cast<uint8_t>(c->x[22]), field(b, kCombo), fr);
    if (g_mode == Mode::Always && !nxrt::config_write("xc3", kState[fr], std::to_string(saved.encode())))
        NXLOG_W(kTag, "could not save tactics to the settings file");
    return 0;
}

int palette(Ctx* c, uint64_t, void*) {
    settings();
    const auto b = c->x[19];
    // W23 is last tick's "weapon drawn or in battle" flag (+0x53d). The player
    // can open Tactics and change orders well before the first enemy engages.
    if (!(c->x[23] & 1)) g_pending = true;
    const bool hero = (c->x[8] == 0 || c->x[8] == 3) && !(field(b, 0x54e) & 1) &&
        !((field(b, 0x525) | field(b, 0x522)) & 0x10) && xc3_hero_fighter(c, c->x[21]);
    const auto links = hero && g_show_pairs && !(field(b, 0x56b) & 1) && field(b, 0x230) != 2 &&
        !((field(b, 0x527) | field(b, 0x524)) & 2) ? manager(0x1ace1f8) : 0;
    const bool tactics = hero && !links;
    // Let the game initialise the panel once before switching it to Tactics.
    // Opening directly on Tactics on the first draw leaves the icons unlabelled.
    if (tactics && xc3_hero_tactics()) c->x[8] = 3;
    g_pairs.store(links && c->x[8] == 0 ? pair_status(links) : 0, std::memory_order_relaxed);
    g_hero.store(tactics, std::memory_order_relaxed);
    return 0;
}

int direction(Ctx* c, uint64_t, void*) {
    // At this branch the game has already built its shoulder and leader-switch commands.
    // Only take the Tactics path for a fresh direction, never simulate holding ZL.
    const auto d = c->x[21] & 0xf000;
    if (!d || (c->x[23] & 0xc0) || (c->x[21] & 0x30)) return 0;
    if (xc3_hero_tactics() && field(c->x[19], kPalette) == 3) c->x[23] |= 0x40;
    else if (xc3_hero_pairs() && field(c->x[19], kPalette) == 0) {
        g_pick = xc3::tactics::pair_for(static_cast<uint32_t>(d));
        if (g_pick >= 0) c->x[21] &= ~d;
    }
    return 0;
}
}  // namespace

xc3::tactics::FieldReturn xc3_field_return(uint64_t battle) {
    if (!g_visit.field_pilot || !battle || battle != g_visit.battle ||
        !g_show_pairs || (field(battle, 0x53c) & 1) || (field(battle, 0x56b) & 1) ||
        (read<uint64_t>(battle + 0x478) & 0x1800)) return {};
    return {g_visit.field_pilot, g_visit.hero};
}

void xc3_cancel_visit() { g_visit = {}; }

bool xc3_hero_tactics() { return g_hero.load(std::memory_order_relaxed); }
uint32_t xc3_hero_pairs() { return g_pairs.load(std::memory_order_relaxed); }
void xc3_tactics_end_tick(Ctx* c, uint64_t leader) {
    if (g_visit.hero && !follow_visit(c, leader)) g_visit = {};
    g_pick = -1;  // never defer a blocked input to another tick
    if (leader && (field(leader, 0x187) & 2)) return;
    g_hero.store(false, std::memory_order_relaxed);
    g_pairs.store(0, std::memory_order_relaxed);
}

void xc3_tactics_install(uint64_t base) {
    g_base = base;
    xc3_pairs_panel_install(base);
    nxrt::hook_add_mid(base + 0x256cd0, request_link);
    nxrt::hook_add_mid(base + 0x1b61b8, direction);
    nxrt::hook_add_mid(base + 0x1b744c, palette);
    nxrt::hook_add_mid(base + 0x1b75f8, restore);
    nxrt::hook_add_mid(base + 0x1b77bc, remember);
    // Return before battle teardown locks leader changes, even if the form is still active.
    nxrt::hook_add_entry(base + 0x1b96a0, [](Ctx* c, uint64_t, void*) {
        const auto b = c->x[0];
        if (!g_visit.hero || g_visit.battle != b || g_visit.phase != Visit::Controlling) return 0;
        const auto all = read<uint64_t>(g_base + 0x1b27dd0);
        const auto slot = all ? field(all, 0x677a6) : 0xbe;
        const auto leader = slot < 0xbe ? read<uint64_t>(all + 0xa0 + 32 * slot) : 0;
        g_visit.phase = Visit::Returning;
        if (!follow_visit(c, leader)) g_visit = {};
        return 0;
    });
    nxrt::hook_add_entry(base + 0x1b9640, [](Ctx* c, uint64_t, void*) {
        // Enemy-initiated battle. Don't restore twice if we drew first.
        if (!(field(c->x[0], 0x53d) & 1)) g_pending = true;
        g_visit = {};
        g_pick = -1;
        return 0;
    });
    nxrt::hook_add_entry(base + 0x73d920, [](Ctx* c, uint64_t, void*) {
        if (c->x[30] != g_base + 0x7a1974 || !xc3_hero_tactics()) return 0;
        c->x[0] = UINT64_MAX;   // the sound player's own no-handle result
        return 1;
    });
}
