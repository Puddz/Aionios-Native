// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_combat_ui: the party's HP bars and the enemy's HP bar at the size of [xc3] combat_ui_scale (GitHub issue #12).
//
// The Arts palette and the Tactics side are made smaller draw by draw (ui_place_piece in nvn_replay.cpp), because they are on a
// perspective layer of their own. The HP bars are on the flat HUD together with everything else, where a draw does not tell
// which screen it belongs to, so for them the game's own screens are used: each is a layout whose root node takes a position
// and a scale, which nothing else in the game sets for these two and which stay until they are set again.
//
// Both screens are tasks whose function for a frame is called through a pointer with the task in x0, so it is wrapped in the
// function table and no lifter site is needed. That function runs only while the task and its layout exist.
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/dispatch.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kSetPosition = 0x7101150760ull;   // (node, s0 x, s1 y): moves a node from its place in the layout
constexpr uint64_t kSetScale    = 0x7101150860ull;   // (node, s0 x, s1 y): 1 is the layout's own size
constexpr uint64_t kInstanceAt = 0x30, kRootAt = 0x38, kUserTransformAt = 0x140, kScaleAt = 0x1c;
constexpr float kLayoutWidth = 1920.0f;              // the HUD's layouts are 1920 x 1080 whatever the resolution
constexpr int kCopies = 8;                           // more than the copies of its transform a node takes in turn (three were seen)

struct Screen {
    uint64_t frame;      // the task's function for a frame
    const char* name;
    float anchor;        // the point across the HUD the screen shrinks towards: 0 left, 0.5 middle. Always the top edge.
    nxrt::GuestFn orig = nullptr;
    uint64_t changed = 0;   // the root node last given a size other than the game's own
    float said = 1.0f;      // the size the log last told of
    int right = 0;          // calls in a row that found the wanted size
};
Screen g_party{0x7100b29de0ull, "party HP bars", 0.0f};
Screen g_enemy{0x7100a7f980ull, "enemy HP bar", 0.5f};
uint64_t g_base = 0;

template <class T> T& at(uint64_t a) { return *reinterpret_cast<T*>(static_cast<uintptr_t>(a)); }

void set_node(Ctx* c, uint64_t fn, uint64_t node, float x, float y) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = node;
    c->v[0].f[0] = x;
    c->v[1].f[0] = y;
    nxrt::dispatch_call(c, g_base + (fn - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
}

void size_screen(Ctx* c, Screen& s, uint64_t task) {
    const float want = nxrt::gfx::tuning().ui_tilted_scale.load(std::memory_order_relaxed);
    if (want == 1.0f && !s.changed) return;
    const uint64_t layout = task ? at<uint64_t>(task + kInstanceAt) : 0;
    if (!layout || !nxrt::mem::is_mapped(layout, kRootAt + 8)) return;
    const uint64_t root = at<uint64_t>(layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (want == 1.0f && s.changed != root) { s.changed = 0; return; }   // the screen that was changed is gone
    const uint64_t user = at<uint64_t>(root + kUserTransformAt);
    if (!user || !nxrt::mem::is_mapped(user + kScaleAt, 8)) return;
    if (at<float>(user + kScaleAt) == want && at<float>(user + kScaleAt + 4) == want) {
        // A node keeps several copies of its transform and works on them in turn: back at the game's own size, the screen is
        // done with when all of them have it.
        if (++s.right >= kCopies && want == 1.0f) s.changed = 0;
        return;
    }
    s.right = 0;
    set_node(c, kSetScale, root, want, want);
    set_node(c, kSetPosition, root, s.anchor * kLayoutWidth * (1.0f - want), 0.0f);
    s.changed = root;
    if (s.said != want) NXLOG_I(kTag, "combat UI: %s, size %.2f", s.name, want);
    s.said = want;
}

void party_frame(Ctx* c) {
    const uint64_t task = c->x[0];
    size_screen(c, g_party, task);
    g_party.orig(c);
}
void enemy_frame(Ctx* c) {
    const uint64_t task = c->x[0];
    size_screen(c, g_enemy, task);
    g_enemy.orig(c);
}

void wrap(Screen& s, nxrt::GuestFn with) {
    const uint64_t fn = g_base + (s.frame - 0x7100000000ull);
    s.orig = nxrt::fn_lookup(fn);
    if (!s.orig) {
        NXLOG_W(kTag, "combat UI: no lifted function at 0x%llx, the %s keep their size", static_cast<unsigned long long>(fn), s.name);
        return;
    }
    nxrt::fn_register(fn, with);
}
}  // namespace

void xc3_combat_ui_install(uint64_t main_base) {
    g_base = main_base;
    wrap(g_party, party_frame);
    wrap(g_enemy, enemy_frame);
}
