// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_chain_speed: Chain Attack and Heroes' Vault Arts ([xc3] chain_attack_speed, off unless switched on).
//
// Every Art picked in a Chain Attack plays about six seconds of animation, and the finisher ten, before the next choice (GitHub issue
// #46). The game has no way past them. Nothing is cut here: the whole game runs faster while such an animation plays, so hits, damage,
// TP and the chain's own steps come out as always, only sooner. Choosing an order and an Art stays at normal speed.
//
// How: each frame the game measures how long the frame before took and moves everything by that. The measurement starts at a time
// stamp taken when the frame began, the same one its frame gate waits on. As the gate's wait ends (the midhook in xc3_boot.cpp), the
// stamp is moved back, so the game counts 2, 4 or 8 times the time. Two limits:
//   - No frame counts for more than 1/30 s. That is the longest step the game's 30 Hz logic keeps up with, and the step of its own 30
//     fps mode. More speed therefore takes more frames: 60 a second for 2x, 120 for 4x, 240 for 8x. Where the player's limit gives
//     fewer, the gate opens further and the port shows only some of the frames (nxrt::set_present_skip_period_ns).
//   - Scenes, screens and effects step by 30 / the game's own frame rate value a frame, so that value goes along. It must never become
//     30: the game then keeps two of everything it draws from instead of three, and changing that while it runs crashes its render
//     thread (seen 2026-12-25, an effect list read while it was being written).
//
// At 2x and 4x that is while a button is held: the one [xc3] chain_attack_button names (X at first), or whatever is bound to "Speed up
// Arts" in the key bindings. Both are only looked at, so a button goes on doing what the game has it for.
// Everything runs on the game's main thread, between two frames.
#include <algorithm>
#include <cstdint>
#include <string>

#include "nxrt/config.h"
#include "nxrt/frame_limiter.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "play_types.h"
#include "xc3_chain_speed.h"
#include "xc3_combat_buttons.h"

namespace {
constexpr float kStep = 1.0f / 30.0f;
constexpr uint64_t kShowEveryNs = 15000000ull;      // while frames are left out: about 60 shown a second
constexpr uint64_t kChainHolder = 0x1acc910;        // in main: -> holder -> the Chain Attack
constexpr uint64_t kChainState = 0x127;             // u8: its step (0: no Chain Attack)
constexpr uint64_t kRate = 0x1b089a0;               // in main: the game's own frame rate, u32
constexpr uint64_t kFrameState = 0x1b0ca20;         // in main: -> the main loop's state
constexpr uint64_t kFrameStart = 0x2fb0;            // in it: when this frame began, in ticks

// The steps that only play something. An order that ends in something bigger leaves the usual way at 111, for steps of its own.
constexpr bool plays(int step) {
    return (step >= 101 && step <= 113)     // from the picked Art to its end, and the usual finisher
        || step == 153 || step == 154       // the finisher of an Ouroboros Order
        || (step >= 180 && step <= 183);    // Future Redeemed: the attack of two members together that ends some orders
}
// Choosing an order (50 to 52, 150 to 152), who and which Art (53 to 55), and the result (201 to 204) stay at normal speed.
static_assert(!plays(0) && !plays(2) && !plays(55) && plays(101) && plays(113) && !plays(114));
static_assert(!plays(152) && plays(153) && plays(154) && !plays(155) && plays(180) && plays(183) && !plays(201));

constexpr int kSkip = 8;

uint64_t g_base = 0;
int g_speed = 1;       // how many times as fast this frame runs
bool g_rush = false;   // the player's limit gives too few frames for that
uint32_t g_rate = 0;   // the game's own rate value while ours is in its place

template <class T> T& at(uint64_t a) { return *reinterpret_cast<T*>(static_cast<uintptr_t>(a)); }

int chain_state() {
    const uint64_t holder = at<uint64_t>(g_base + kChainHolder), chain = holder ? at<uint64_t>(holder) : 0;
    return chain ? at<uint8_t>(chain + kChainState) : 0;
}

int wanted() {
    static int setting = 1;       // 2 and 4: while the button is held
    static uint32_t button = xc3::combat_buttons::kX;
    static uint64_t looked = 0;
    const uint64_t now = nxrt::FrameLimiter::now_ns();
    if (now - looked >= 250000000ull) {
        looked = now;
        const std::string s = nxrt::config_get_str("xc3", "chain_attack_speed", "off");
        setting = s == "2x" ? 2 : s == "4x" ? 4 : s == "skip" ? kSkip : 1;
        button = xc3::chain_speed::button(nxrt::config_get_str("xc3", "chain_attack_button", "x"));
    }
    if (setting == 1) return 1;
    if (!plays(chain_state()) && !xc3::combat_buttons::vault_art_playing()) return 1;
    const bool held = (xc3::combat_buttons::held() & button) || nxrt::play::act_held(static_cast<int>(nxrt::play::Act::SpeedUp));
    return setting == kSkip || held ? setting : 1;
}
}  // namespace

void xc3_chain_speed_install(uint64_t main_base) { g_base = main_base; }

// Once a frame.
void xc3_chain_speed_tick() {
    if (!g_base) return;
    g_speed = wanted();
    if (g_speed == 1 && g_rush) {
        g_rush = false;
        nxrt::set_present_skip_period_ns(0);
    }
}

float xc3_chain_speed_gate() { return g_rush ? kStep / static_cast<float>(g_speed) : 0.0f; }

bool xc3_chain_speed_stretch(float spent) {
    if (g_speed == 1 && !g_rate) return false;
    uint32_t& rate = at<uint32_t>(g_base + kRate);
    const uint64_t loop = at<uint64_t>(g_base + kFrameState);
    const float want = std::min(spent * static_cast<float>(g_speed), kStep);
    if (g_speed == 1 || want <= spent || !loop) {   // also a frame that took longer than 1/30 s by itself
        if (g_rate) rate = g_rate;
        g_rate = 0;
        return false;
    }
    if (!g_rush && spent * static_cast<float>(g_speed) > kStep * 1.05f) {
        g_rush = true;
        nxrt::set_present_skip_period_ns(kShowEveryNs);
    }
    static bool said = false;
    if (!said) {
        said = true;
        NXLOG_I("xc3", "%s: Arts at %dx speed%s", xc3::combat_buttons::vault_art_playing() ? "Heroes' Vault" : "chain attack",
                g_speed, g_rush ? ", some frames are not shown" : "");
    }
    if (!g_rate) g_rate = rate;
    rate = std::max(31u, static_cast<uint32_t>(1.0f / want + 0.5f));
    at<int64_t>(loop + kFrameStart) -= static_cast<int64_t>((want - spent) * static_cast<double>(nxrt::kernel::tick_hz()));
    return true;
}
