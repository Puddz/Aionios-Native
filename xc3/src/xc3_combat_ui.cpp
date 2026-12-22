// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_combat_ui: the party's HP bars and the enemy's HP bar at the size of [xc3] combat_ui_scale, and the two sides of the field's
// HUD at the place of [xc3] field_ui_left and field_ui_right (both GitHub issue #12).
//
// The Arts palette and the Tactics side are made smaller draw by draw (ui_place_piece in nvn_replay.cpp), because they are on a
// perspective layer of their own. The HP bars are on the flat HUD together with everything else, where a draw does not tell
// which screen it belongs to, so for them the game's own screens are used: each is a layout whose root node takes a position
// and a scale, which nothing else in the game sets for these and which stay until they are set again.
//
// The field's HUD: left the party's HP bars (the same screen in a fight), right the minimap with the place and the time, the round
// gauge beside it, the enemy counter, the objective with its button hint and "Navigation On". The enemy's HP bar stays in the middle.
//
// The screens are tasks whose function for a frame is called through a pointer with the task in x0, so it is wrapped in the
// function table and no lifter site is needed. That function runs only while the task and its layouts exist.
#include <algorithm>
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
constexpr uint64_t kRootAt = 0x38, kUserTransformAt = 0x140, kPositionAt = 0x10, kScaleAt = 0x1c;
constexpr float kLayoutWidth = 1920.0f;              // the HUD's layouts are 1920 x 1080 whatever the resolution
constexpr int kCopies = 8;                           // more than the copies of its transform a node takes in turn (three were seen)

struct Part {
    uint32_t at = 0;        // where the task keeps the layout
    uint64_t changed = 0;   // the root node last given a size or a place other than the game's own
    int right = 0;          // calls in a row that found the wanted size and place
};
struct Screen {
    uint64_t frame;      // the task's function for a frame
    const char* name;
    int side;            // which side of the field's HUD it belongs to: -1 left, 1 right, 0 neither
    bool scaled;         // takes [xc3] combat_ui_scale
    float anchor;        // the point across the HUD the screen shrinks towards: 0 left, 0.5 middle. Always the top edge.
    Part parts[3];
    nxrt::GuestFn orig = nullptr;
    float said_scale = 1.0f, said_x = 0.0f;   // what the log last told of
};
Screen g_party{0x7100b29de0ull, "party HP bars", -1, true, 0.0f, {{0x30}}};
Screen g_enemy{0x7100a7f980ull, "enemy HP bar", 0, true, 0.5f, {{0x30}}};
Screen g_map{0x7100b10330ull, "minimap", 1, false, 0.0f, {{0xb0}}};
Screen g_gauge{0x7100aa05d0ull, "gauge beside the minimap", 1, false, 0.0f, {{0xb8}}};
Screen g_goal{0x7100996fa0ull, "objective", 1, false, 0.0f, {{0x40}, {0x188}, {0x208}}};
Screen g_count{0x7100a7d5c0ull, "enemy counter", 1, false, 0.0f, {{0x30}}};
float g_left = 0.0f, g_right = 0.0f;   // [xc3] field_ui_left, field_ui_right; set and used on the game's main thread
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

float empty_side() {   // beside a centred HUD, in HUD widths; 0 when the HUD fills the screen
    const float k = nxrt::gfx::tuning().ui_squeeze.load(std::memory_order_relaxed);
    return k > 1.0f ? 0.5f * (k - 1.0f) : 0.0f;
}

// How far a side of the field's HUD stands from the game's own place, in the layout's units, right is positive. Outwards at most to the
// screen's edge: by the empty side beside a centred HUD, and not at all when the HUD fills the screen.
float side_shift(int side) {
    if (!side) return 0.0f;
    return static_cast<float>(-side) * std::max(side < 0 ? g_left : g_right, -empty_side()) * kLayoutWidth;
}

void place_part(Ctx* c, Part& p, uint64_t task, float scale, float x) {
    const bool own = scale == 1.0f && x == 0.0f;
    if (own && !p.changed) return;
    const uint64_t layout = at<uint64_t>(task + p.at);
    if (!layout || !nxrt::mem::is_mapped(layout, kRootAt + 8)) return;
    const uint64_t root = at<uint64_t>(layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (own && p.changed != root) { p.changed = 0; return; }   // the screen that was changed is gone
    const uint64_t user = at<uint64_t>(root + kUserTransformAt);
    if (!user || !nxrt::mem::is_mapped(user, kScaleAt + 8)) return;
    if (at<float>(user + kScaleAt) == scale && at<float>(user + kScaleAt + 4) == scale && at<float>(user + kPositionAt) == x) {
        // A node keeps several copies of its transform and works on them in turn: back at the game's own size and place, the screen
        // is done with when all of them have it.
        if (++p.right >= kCopies && own) p.changed = 0;
        return;
    }
    p.right = 0;
    set_node(c, kSetScale, root, scale, scale);
    set_node(c, kSetPosition, root, x, 0.0f);
    p.changed = root;
}

void place_screen(Ctx* c, Screen& s) {
    const uint64_t task = c->x[0];
    if (!task) return;
    const float scale = s.scaled ? nxrt::gfx::tuning().ui_tilted_scale.load(std::memory_order_relaxed) : 1.0f;
    const float x = s.anchor * kLayoutWidth * (1.0f - scale) + side_shift(s.side);
    for (Part& p : s.parts)
        if (p.at) place_part(c, p, task, scale, x);
    if (s.said_scale != scale || s.said_x != x) NXLOG_I(kTag, "HUD: %s, size %.2f, moved by %.0f of %.0f", s.name, scale, x, kLayoutWidth);
    s.said_scale = scale;
    s.said_x = x;
}

template <Screen& S> void frame(Ctx* c) {
    place_screen(c, S);
    S.orig(c);
}

// Portraits, bars and the map are drawn in windows of their own. This works out a window's bounds, 0 to 1 across the HUD, and the game
// leaves out a window that is wholly outside them. Beside a centred HUD such a window is on the screen, so the bounds kept for that
// test reach further out by the empty side. The window itself (+0x570) is worked out before and stays the game's own.
constexpr uint64_t kWindowBounds = 0x71011623b0ull, kBoundRightAt = 0x400, kBoundLeftAt = 0x408;
nxrt::GuestFn g_window_bounds = nullptr;
void window_bounds(Ctx* c) {
    const uint64_t window = c->x[0];
    g_window_bounds(c);
    const float free = g_left != 0.0f || g_right != 0.0f ? empty_side() : 0.0f;
    if (free == 0.0f || !window) return;
    at<float>(window + kBoundRightAt) += free;
    at<float>(window + kBoundLeftAt) -= free;
}

void wrap(Screen& s, nxrt::GuestFn with) {
    const uint64_t fn = g_base + (s.frame - 0x7100000000ull);
    s.orig = nxrt::fn_lookup(fn);
    if (!s.orig) {
        NXLOG_W(kTag, "HUD: no lifted function at 0x%llx, no size or place for: %s", static_cast<unsigned long long>(fn), s.name);
        return;
    }
    nxrt::fn_register(fn, with);
}
}  // namespace

void xc3_combat_ui_install(uint64_t main_base) {
    g_base = main_base;
    wrap(g_party, frame<g_party>);
    wrap(g_enemy, frame<g_enemy>);
    wrap(g_map, frame<g_map>);
    wrap(g_gauge, frame<g_gauge>);
    wrap(g_goal, frame<g_goal>);
    wrap(g_count, frame<g_count>);
    const uint64_t bounds = main_base + (kWindowBounds - 0x7100000000ull);
    g_window_bounds = nxrt::fn_lookup(bounds);
    if (g_window_bounds) nxrt::fn_register(bounds, window_bounds);
    else NXLOG_W(kTag, "HUD: no lifted function at 0x%llx, windows moved past the HUD's edge stay empty", static_cast<unsigned long long>(bounds));
}

void xc3_field_ui_set(float left, float right) {
    g_left = left;
    g_right = right;
}
