// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_leader: the hero travelling with the party can lead it ([xc3] hero_leader, off unless switched on).
//
// Holding ZL shows who the player can switch to with L and R. The game takes the next one from a list of six
// character numbers in its memory (0x7101b3f170: 1 to 6, the main six), starting at the current leader's place in it
// and going round (0x7100e56ee0, 0x7100e576e0). A member whose number is not in the list is passed over, which is all
// that keeps a hero from being led: once chosen, the game hands a hero the controls, the camera, the palette with
// their own Arts and the lead in a fight like anyone else.
//
// So before the game looks, the list is filled for the leader of the moment: the leader first, those that follow in
// the party's own order behind, those before from the end. With seven in the party one of them has no place, the one
// furthest away; it gets one as soon as the leader changes. Without a hero, or switched off, it is the game's own
// 1 to 6. A hero who leads while the setting is switched off keeps a place, or the player could not switch away.
//
// A fight has a second list, in the battle object (0x7101b27b68): the fighters' slots, one byte each at +0x3e8, how
// many at +0x3f8, made once a fight and again when the party changes (0x71001b7e20, +0x566 says it is made). Again only
// the main six are put in. ZL with L or R uses it in a fight (0x71001b8460), also while the leader is knocked out: the
// game leaves the lead with someone who is down, hero or not, until they are revived or the player switches. The hero
// is added at the end, the place the hero has in the party.
//
// Future Redeemed has a first list of its own (0x7101b3f188: 0x24 to 0x29, its main six) and the same second one. The
// one hero there is the seventh member of the party.
//
// The two functions that use the first list (0x7100e56220 every frame, 0x7100e57cf0 for a button) are called through a
// table, so they are wrapped and no lifter site is needed. Runs on the game's main thread.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kUpdate  = 0x7100e56220ull;   // (control): every frame
constexpr uint64_t kButton  = 0x7100e57cf0ull;   // (control, action): a button of the player's
constexpr uint64_t kWorldOf = 0x7100e614e0ull;   // (control) -> world
constexpr uint64_t kPartyIn = 0x7100f93420ull;   // (&world) -> what holds the party list
constexpr uint64_t kIdAt    = 0x7100d048b0ull;   // (party, index) -> object number
constexpr uint64_t kObject  = 0x7100ce89e0ull;   // (world, object number) -> character
constexpr uint64_t kIsHero  = 0x7100370120ull;   // (character number) -> bit 0: a hero (CHR_PC)
constexpr uint64_t kNext    = 0x7100e56ee0ull;   // (control, step, 0) -> the next leader; its first call fills both lists
constexpr uint64_t kMember   = 0x7101a92160ull;  // function table of a party member (Ouroboros forms are in the party list too, with another)
constexpr uint64_t kRedeemed = 0x7100e71140ull;  // (world) -> bit 0: Future Redeemed
constexpr uint64_t kBattle   = 0x7101b27b68ull;  // -> the battle object
constexpr uint64_t kFighters = 0x7101ace1e0ull;  // -> -> what holds all fighters
constexpr uint64_t kFighter  = 0x7100217940ull;  // (that, object number) -> fighter
constexpr uint32_t kPlaces = 6, kNobody = 0xffffff;

struct List {
    uint64_t made, at;   // bit 0: the list is filled; six u32
    uint32_t first;      // the game's own: this character number and the five after it
    bool main(uint32_t number) const { return number - first < kPlaces; }
};
constexpr List kGame = {0x7101b3f160ull, 0x7101b3f170ull, 1}, kExpansion = {0x7101b3f168ull, 0x7101b3f188ull, 0x24};

uint64_t g_base = 0;
nxrt::GuestFn g_update = nullptr, g_button = nullptr;

uint64_t at(uint64_t guest) { return g_base + (guest - 0x7100000000ull); }

uint64_t gcall(Ctx* c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    nxrt::dispatch_call(c, fn);
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

template <class T> T rd(uint64_t a) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v);
    return v;
}

bool switched_on() {
    static bool on = false;
    static int64_t next = 0;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now >= next) {
        next = now + 250;
        const bool was = on;
        on = nxrt::config_get_bool("xc3", "hero_leader", false);
        if (on != was) NXLOG_I(kTag, "hero as leader: %s", on ? "on" : "off");
    }
    return on;
}

void fill(Ctx* c) {
    const bool on = switched_on();
    const uint64_t control = c->x[0];
    const uint64_t world = gcall(c, at(kWorldOf), control);
    if (!world) return;
    const List& own = gcall(c, at(kRedeemed), world) & 1 ? kExpansion : kGame;
    const uint64_t holder = gcall(c, at(kPartyIn), reinterpret_cast<uintptr_t>(&world));
    const uint64_t list_at = holder ? rd<uint64_t>(holder + 0x40) : 0;
    if (!list_at) return;
    const uint64_t party = list_at - 8;
    const uint32_t count = static_cast<uint32_t>(gcall(c, rd<uint64_t>(rd<uint64_t>(party) + 0x18), party));
    const int32_t leader = rd<int32_t>(party + 0x54);
    if (leader < 0 || static_cast<uint32_t>(leader) >= count) return;

    const auto number_of = [&](uint32_t i) -> uint32_t {   // the character number of a member who may lead, else 0
        const uint64_t who = gcall(c, at(kObject), world, gcall(c, at(kIdAt), party, i) & 0xffffffffu);
        if (!who || rd<uint64_t>(who) != at(kMember)) return 0;
        const uint32_t n = rd<uint16_t>(who + 0xc4);
        if (own.main(n)) return n;
        return (on || i == static_cast<uint32_t>(leader)) && (gcall(c, at(kIsHero), n) & 1) ? n : 0;
    };

    const uint64_t battle = rd<uint64_t>(at(kBattle));
    if (battle && (rd<uint8_t>(battle + 0x566) & 1)) {
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t number = number_of(i);
            if (!number || own.main(number)) continue;
            const uint64_t all = rd<uint64_t>(rd<uint64_t>(at(kFighters)));
            const uint64_t who = all ? gcall(c, at(kFighter), all, gcall(c, at(kIdAt), party, i) & 0xffffffffu) : 0;
            if (!who) continue;
            const uint8_t slot = rd<uint8_t>(who + 0x164);
            uint8_t* slots = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(battle + 0x3e8));
            const uint64_t n = rd<uint64_t>(battle + 0x3f8);
            if (n >= 16 || std::find(slots, slots + n, slot) != slots + n) continue;
            slots[n] = slot;
            *reinterpret_cast<uint64_t*>(static_cast<uintptr_t>(battle + 0x3f8)) = n + 1;
        }
    }

    uint32_t list[kPlaces];
    for (uint32_t k = 0; k < kPlaces; ++k) list[k] = own.first + k;
    if (on || !own.main(number_of(static_cast<uint32_t>(leader)))) {
        uint32_t who[16], n = 0, self = 0;
        bool hero = false, found = false;
        for (uint32_t i = 0; i < count && n < 16; ++i) {
            const uint32_t v = number_of(i);
            if (!v) continue;
            if (i == static_cast<uint32_t>(leader)) { self = n; found = true; }
            hero = hero || !own.main(v);
            who[n++] = v;
        }
        if (hero && found) {
            for (uint32_t& v : list) v = kNobody;
            list[0] = who[self];
            for (uint32_t left = n - 1, k = 1; left && k < kPlaces; ++k) {   // 1 ahead, 1 back, 2 ahead, 2 back, 3 ahead
                const uint32_t step = (k + 1) / 2;
                if (k & 1) list[step] = who[(self + step) % n];
                else list[kPlaces - step] = who[(self + n - step) % n];
                --left;
            }
        }
    }
    if (!(rd<uint8_t>(at(own.made)) & 1)) gcall(c, at(kNext), control, 1, 0);
    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(at(own.at))), list, sizeof list);
}

void update(Ctx* c) { fill(c); g_update(c); }
void button(Ctx* c) { fill(c); g_button(c); }

void wrap(uint64_t guest, nxrt::GuestFn& orig, nxrt::GuestFn with) {
    orig = nxrt::fn_lookup(at(guest));
    if (!orig) { NXLOG_W(kTag, "hero as leader: no lifted function at 0x%llx", static_cast<unsigned long long>(guest)); return; }
    nxrt::fn_register(at(guest), with);
}
}  // namespace

void xc3_leader_install(uint64_t main_base) {
    g_base = main_base;
    wrap(kUpdate, g_update, update);
    wrap(kButton, g_button, button);
}
