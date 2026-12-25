// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_vault_walk: Heroes' Vault without the short slow-down at every attack ([xc3] vault_steady_walk, off unless
// switched on).
//
// In the Vault the led character attacks by themselves while the player keeps walking. When an attack starts, the
// game leaves the walking state, and leaving it sets the character's speed to zero (0x7100c70440 -> 0x7100c58010). The
// next state walks on, but builds the speed up from nothing, 3 km/h each step of 1/30 s, so the character is below
// their full 16 km/h for 4 to 5 steps. The game does that at every frame rate.
//
// Switched on, the speed the character had is put back before the next state's first step, but only while the stick is
// still held: whoever lets go stops as before. Only the led character, never an enemy, and nothing outside the Vault.
//
// All functions here are reached through tables, so they are wrapped and no lifter site is needed. Fighters are updated
// side by side on several threads; the one that is led is on one of them at a time.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kVault     = 0x710029a2e0ull;   // (Vault): every step; +0xe4e78 the world
constexpr uint64_t kLeave     = 0x7100c70440ull;   // (walking state): leaves it, speed to zero
constexpr uint64_t kWalk[]    = {0x7100c6b760ull, 0x7100c6c190ull, 0x7100c6cdc0ull};   // (state): one step of moving, attacking, standing
constexpr uint64_t kLeader    = 0x7100ce82e0ull;   // (world) -> the led character's object number
constexpr uint64_t kPlace     = 0x7100ce8cb0ull;   // (world, object number) -> their place in the world
constexpr uint64_t kController = 0x7100c54010ull;  // (state) -> what moves the character
constexpr uint64_t kStick     = 0x7100c556f0ull;   // (out, controller): direction, +0x10 how far (0 to 1)
constexpr uint64_t kPartOf    = 0x7100046de0ull;   // (character, class) -> that part of them; the place's is at +0x38
constexpr uint64_t kPlaceClass = 0x7101b0e578ull;
constexpr uint32_t kBodySlot = 0x110, kSpeedX = 0x1c0, kSpeedZ = 0x1c8;

uint64_t g_base = 0;
nxrt::GuestFn g_vault = nullptr, g_leave = nullptr, g_walk[3] = {};
std::atomic<uint64_t> g_led{0};          // the led character's place, while the Vault runs and the setting is on
std::atomic<int64_t> g_seen{INT64_MIN / 2};
std::mutex g_mutex;
struct { uint64_t body; float x, z; int64_t at; } g_kept = {};

uint64_t at(uint64_t guest) { return g_base + (guest - 0x7100000000ull); }
template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v); return v; }
void wr(uint64_t a, float v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }
int64_t ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t call(Ctx* c, uint64_t target, uint64_t a0, uint64_t a1 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0; c->x[1] = a1;
    nxrt::dispatch_call(c, target);
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

// The led character's body when this state is theirs, else 0.
uint64_t led_body(Ctx* c, uint64_t state, uint64_t& controller) {
    const uint64_t led = g_led.load(std::memory_order_relaxed);
    if (!led || ms() - g_seen.load(std::memory_order_relaxed) > 100) return 0;
    const uint64_t link = rd<uint64_t>(state + 8), who = link ? rd<uint64_t>(link) : 0;
    const uint64_t part = who ? call(c, at(kPartOf), who, at(kPlaceClass)) : 0;
    if (!part || rd<uint64_t>(part + 0x38) != led) return 0;
    controller = call(c, at(kController), state);
    return controller ? call(c, rd<uint64_t>(rd<uint64_t>(controller) + kBodySlot), controller, 1) : 0;
}

void leave(Ctx* c) {
    uint64_t controller = 0;
    if (const uint64_t body = led_body(c, c->x[0], controller)) {
        const std::lock_guard lock(g_mutex);
        g_kept = {body, rd<float>(body + kSpeedX), rd<float>(body + kSpeedZ), ms()};
    }
    g_leave(c);
}

template <int I>
void walk(Ctx* c) {
    uint64_t controller = 0;
    if (const uint64_t body = led_body(c, c->x[0], controller)) {
        const std::lock_guard lock(g_mutex);
        const auto kept = g_kept;
        g_kept.body = 0;
        if (kept.body == body && ms() - kept.at <= 100 && rd<float>(body + kSpeedX) == 0 && rd<float>(body + kSpeedZ) == 0) {
            alignas(16) float stick[8] = {};
            call(c, at(kStick), reinterpret_cast<uintptr_t>(stick), controller);
            if (stick[4] > 0) { wr(body + kSpeedX, kept.x); wr(body + kSpeedZ, kept.z); }
        }
    }
    g_walk[I](c);
}

void vault(Ctx* c) {
    static int64_t looked = INT64_MIN / 2;
    static bool on = false;
    const int64_t now = ms();
    if (now - looked >= 250) { looked = now; on = nxrt::config_get_bool("xc3", "vault_steady_walk", false); }
    const uint64_t world = on ? rd<uint64_t>(c->x[0] + 0xe4e78) : 0;
    const uint64_t number = world ? call(c, at(kLeader), world) & 0xffffffff : 0;
    g_led.store(number ? call(c, at(kPlace), world, number) : 0, std::memory_order_relaxed);
    g_seen.store(now, std::memory_order_relaxed);
    g_vault(c);
}

bool find(uint64_t guest, nxrt::GuestFn& orig) {
    orig = nxrt::fn_lookup(at(guest));
    if (!orig) NXLOG_W(kTag, "steady walk in Heroes' Vault: no lifted function at 0x%llx, it stays off", static_cast<unsigned long long>(guest));
    return orig != nullptr;
}
}  // namespace

void xc3_vault_walk_install(uint64_t main_base) {
    g_base = main_base;
    if (!find(kVault, g_vault) || !find(kLeave, g_leave) || !find(kWalk[0], g_walk[0]) || !find(kWalk[1], g_walk[1]) || !find(kWalk[2], g_walk[2])) return;
    nxrt::fn_register(at(kVault), vault);
    nxrt::fn_register(at(kLeave), leave);
    nxrt::fn_register(at(kWalk[0]), walk<0>);
    nxrt::fn_register(at(kWalk[1]), walk<1>);
    nxrt::fn_register(at(kWalk[2]), walk<2>);
}
