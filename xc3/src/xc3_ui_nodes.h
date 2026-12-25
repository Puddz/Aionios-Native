// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own UI library as xc3_hud.cpp and xc3_hud_menus.cpp read and move it: what a layout and its nodes look like in memory, and the
// few functions of the game that change a node.
//
// A screen or a menu page is a layout, 1920 x 1080, named by its resource file ("menu/image/mnu402_cont01"). It is a tree of nodes. A node
// has a transform for its owner's use (position, size, colour) on top of its place in the layout, which the game leaves alone for most nodes
// and which stays until it is set again. A node keeps three copies of it and takes them in turn, 30 times a second.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/dispatch.h"
#include "nxrt/hud_parts.h"
#include "nxrt/memory.h"

namespace xc3ui {
constexpr uint64_t kSetPosition = 0x7101150760ull;    // (node, s0 x, s1 y): moves a node from its place in the layout
constexpr uint64_t kSetScale    = 0x7101150860ull;    // (node, s0 x, s1 y): 1 is the layout's own size
constexpr uint64_t kSetColour   = 0x7101150940ull;    // (node, x1 four floats: red, green, blue, alpha): times the colours of everything under it
constexpr uint64_t kLayoutClass = 0x7101aaa698ull;    // a layout's vtable
constexpr uint64_t kResourceAt = 0x30, kRootAt = 0x38, kNameAt = 0x2c;                 // of a layout; the name inside its resource
constexpr uint64_t kFlagsAt = 0x108, kUserTransformAt = 0x140, kParentAt = 0x560;      // of a node
constexpr uint64_t kPositionAt = 0x10, kScaleAt = 0x1c, kColourAt = 0x30;              // of its transform
constexpr uint32_t kShown = 0x20000, kOutOfSight = 0x10000;                            // flags: shown; not drawn because it, or what it is in, is not
constexpr float kFaintest = 0.002f;   // under 1/255: nothing is seen, and the game still takes the node for a visible one

inline uint64_t g_base = 0;           // where the game's program is

template <class T> T& at(uint64_t a) { return *reinterpret_cast<T*>(static_cast<uintptr_t>(a)); }

// A layout that is alive.
struct Live {
    uint64_t layout = 0;
    std::string name;       // of its file, without the folders
    int part = -1;          // of the HUD (xc3_hud.cpp), -1 for none
    uint64_t changed = 0;   // its root node, once it has been given a size or a place other than the game's own
    struct Group { std::string path; nxrt::hud::Root root; bool changed = false; };
    std::vector<Group> groups;   // what the player has moved in it (xc3_hud_menus.cpp)
    uint64_t version = 0;        // of the saved layout `groups` was made from
};

inline bool shown(uint64_t node) { return (at<uint32_t>(node + kFlagsAt) & (kShown | kOutOfSight)) == kShown; }

inline void call_node(Ctx* c, uint64_t fn, uint64_t node, uint64_t x1, float x, float y) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = node;
    c->x[1] = x1;
    c->v[0].f[0] = x;
    c->v[1].f[0] = y;
    nxrt::dispatch_call(c, g_base + (fn - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
}

// Gives a node the size, place and opacity of `r`, unless it has them. True when it was changed. Because of the three copies this is asked
// again every frame for as long as the node lives, also once it is back at the game's own place.
inline bool place_node(Ctx* c, uint64_t node, const nxrt::hud::Root& r) {
    const float x = r.x, y = r.hidden ? -4.0f * nxrt::hud::kHeight : r.y;
    const uint64_t user = at<uint64_t>(node + kUserTransformAt);
    if (!user || !nxrt::mem::is_mapped(user, kColourAt + 16)) return false;
    bool changed = false;
    if (at<float>(user + kColourAt + 12) != r.opacity) {
        float rgba[4];
        std::memcpy(rgba, &at<float>(user + kColourAt), sizeof rgba);
        rgba[3] = r.opacity;
        call_node(c, kSetColour, node, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rgba)), 0.0f, 0.0f);
        changed = true;
    }
    const auto is = [](uint64_t a, float v, float near) { return std::fabs(at<float>(a) - v) <= near; };   // some are worked out anew each time
    if (is(user + kScaleAt, r.scale, 0.0005f) && is(user + kScaleAt + 4, r.scale, 0.0005f) && is(user + kPositionAt, x, 0.02f) && is(user + kPositionAt + 4, y, 0.02f))
        return changed;
    call_node(c, kSetScale, node, 0, r.scale, r.scale);
    call_node(c, kSetPosition, node, 0, x, y);
    return true;
}
}  // namespace xc3ui

// xc3_hud_menus.cpp: the player's places for the pieces of the game's menus, and the list of those pieces for the HUD editor.
void xc3_hud_menus_tick(Ctx* c, bool quarter, std::vector<xc3ui::Live>& live);
// Gives the logo on the title screen this size and place; {} is the game's own.
void xc3_hud_title_logo(const nxrt::hud::Root& r);
// Is the title screen's layout there (drawn or not)?
bool xc3_hud_title_up();
// Is the group of that name drawn now, in the top of the layout?
bool xc3_hud_group_drawn(const xc3ui::Live& v, const char* name);
// Calls fn for each group right under a layout's root node, drawn or not.
void xc3_hud_each_group(uint64_t root, const std::function<void(uint64_t group, std::string_view name)>& fn);
