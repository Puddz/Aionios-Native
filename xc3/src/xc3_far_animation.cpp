// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_far_animation: distant characters move as smoothly as near ones ([xc3] far_animation; issue #101).
//
// The game gives every character 30 poses a second and draws the pictures between two of them itself. Further away it saves
// poses. 0x7100c931a0 decides that once a step for each character, from a level of detail that follows the distance (15, 30 and
// 60 m) and the size on the screen: at level 2 one step in five has a new pose, mixed in slowly, at level 3 one step in three,
// and the old pose stands still in between. It leaves out characters in
// certain states by itself; which ones is not known for sure.
//
// With the setting on, both flags are taken off again for a character who can be seen, which is what the game does for a near
// one. Time, events and movement go on in every step either way, so nothing but the picture changes. Enemies and townspeople
// have this part alike. Whoever is out of view or hidden behind something keeps the game's own rate.
//
// The routine is reached through function tables only, so it is wrapped and no lifter site is needed.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "xc3_far_animation.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kDecide = 0x7100c931a0ull;   // (a character's detail component)
constexpr uint32_t kSeen = 0x120, kLevel = 0x12c, kOutside = 0x132, kFlags = 0x188, kToSkip = 0x18c;

nxrt::GuestFn g_decide = nullptr;
std::atomic<bool> g_on{false};

template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }

void decide(Ctx* c) {
    const uint64_t who = c->x[0];
    g_decide(c);
    if (!g_on.load(std::memory_order_relaxed)) return;
    if (!xc3::far_animation::every_step(rd<int8_t>(who + kLevel), rd<uint8_t>(who + kOutside) & 1, rd<float>(who + kSeen))) return;
    const uint16_t flags = rd<uint16_t>(who + kFlags), want = xc3::far_animation::without_waiting(flags);
    if (want != flags) wr<uint16_t>(who + kFlags, want);       // other code sets bits in here too
    wr<uint8_t>(who + kToSkip, 0);
}
}  // namespace

void xc3_far_animation_tick() {
    static int64_t next = 0;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!g_decide || now < next) return;
    next = now + 250;
    const bool on = nxrt::config_get_bool("xc3", "far_animation", false);
    if (g_on.exchange(on, std::memory_order_relaxed) != on) NXLOG_I(kTag, "distant characters: %s", on ? "a new pose in every step" : "the game's own rate");
}

void xc3_far_animation_install(uint64_t main_base) {
    const uint64_t at = main_base + (kDecide - 0x7100000000ull);
    g_decide = nxrt::fn_lookup(at);
    if (!g_decide) {
        NXLOG_W(kTag, "distant characters: no lifted function at 0x%llx, left to the game", static_cast<unsigned long long>(at));
        return;
    }
    nxrt::fn_register(at, decide);
}
