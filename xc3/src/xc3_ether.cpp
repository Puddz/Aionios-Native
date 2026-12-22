// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_ether: harvesting an Ether Channel can never have more orbs in the air than the game has room for.
//
// While the party harvests an Ether Channel, orbs fly from it to the player. The game keeps those in the air in a list
// of 8 slots and adds to it (0x7100521c60) without looking whether one is free: a 9th lands on the list's own count,
// and the game crashes on the next update. An orb comes every 5 updates of 30 a second and is gone after one second,
// so at the game's own pace at most 6 are in the air and nothing here acts (measured at 60 to 123 fps). Another port's
// player did get past 8; with orbs made to last longer the crash was reproduced here on the 9th.
//
// The two states that add an orb (0x7100522c40 each one, 0x7100522fb0 the last, large one) are called through a
// pointer, so they are wrapped in the function table and no lifter site is needed. When all 8 slots are taken, the
// oldest orb, the nearest to the player, is let go early and the others move up. The harvest and the gold are counted
// by the state itself, so nothing is lost but the end of that orb's flight. Runs on the game's main thread.
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kAddSmall = 0x7100522c40ull;   // state: one harvest, adds a small orb
constexpr uint64_t kAddLarge = 0x7100522fb0ull;   // state: the last harvest, adds the large orb
constexpr uint64_t kRelease  = 0x7100392070ull;   // (effect handle): let the effect end and clear the handle
constexpr uint64_t kSlots = 0x100;                // in the harvest object: 8 slots, each starting with its effect handle
constexpr uint64_t kSlotSize = 0x30, kSlotCount = 8;
constexpr uint64_t kCount = kSlots + kSlotCount * kSlotSize;   // 0x280, right behind the last slot

uint64_t g_base = 0;
nxrt::GuestFn g_small = nullptr, g_large = nullptr;

void make_room(Ctx* c) {
    if (!nxrt::mem::is_mapped(c->x[0] + 8, 8)) return;
    uint64_t self = 0, count = 0;
    std::memcpy(&self, reinterpret_cast<const void*>(static_cast<uintptr_t>(c->x[0] + 8)), sizeof self);
    if (!self || !nxrt::mem::is_mapped(self + kSlots, kSlotCount * kSlotSize + 8)) return;
    std::memcpy(&count, reinterpret_cast<const void*>(static_cast<uintptr_t>(self + kCount)), sizeof count);
    if (count != kSlotCount) return;
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = self + kSlots;
    nxrt::dispatch_call(c, g_base + (kRelease - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
    auto* slots = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(self + kSlots));
    std::memmove(slots, slots + kSlotSize, (kSlotCount - 1) * kSlotSize);
    std::memset(slots + (kSlotCount - 1) * kSlotSize, 0, 8);   // its effect now belongs to the slot before
    count = kSlotCount - 1;
    std::memcpy(slots + kSlotCount * kSlotSize, &count, sizeof count);
    static bool told = false;
    if (!told) { told = true; NXLOG_I(kTag, "ether: all 8 orb slots were taken, the oldest orb was let go early"); }
}

void add_small(Ctx* c) { make_room(c); g_small(c); }
void add_large(Ctx* c) { make_room(c); g_large(c); }

void wrap(uint64_t guest, nxrt::GuestFn& orig, nxrt::GuestFn with) {
    const uint64_t at = g_base + (guest - 0x7100000000ull);
    orig = nxrt::fn_lookup(at);
    if (!orig) { NXLOG_W(kTag, "ether: no lifted function at 0x%llx, the orb limit is off for it", static_cast<unsigned long long>(at)); return; }
    nxrt::fn_register(at, with);
}
}  // namespace

void xc3_ether_install(uint64_t main_base) {
    g_base = main_base;
    wrap(kAddSmall, g_small, add_small);
    wrap(kAddLarge, g_large, add_large);
}
