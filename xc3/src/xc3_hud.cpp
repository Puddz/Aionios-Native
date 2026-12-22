// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_hud: puts the parts of the game's HUD where the player wants them (GitHub issue #12): the plain settings ([xc3] combat_ui_scale,
// combat_ui_left, combat_ui_right, field_ui_left, field_ui_right) and on top of them the layout made in the HUD editor of the F1 menu
// ([xc3] hud_custom, hud_layout; nxrt/hud_parts.h has the geometry, gfx/play/play_hud_edit.cpp the editor).
//
// Every screen of the HUD is a layout of the game's own UI library, 1920 x 1080, named by its resource file ("menu/image/mnu402_cont01").
// Its root node takes a position, a scale and a colour (its alpha fades the whole screen, on top of the game's own fading), which nothing
// else in the game sets for these and which stay until they are set again. The
// library hands every new layout to one function and every layout goes through one destructor, both called through a pointer, so both are
// wrapped in the function table and no lifter site is needed: that gives the list of the layouts that are alive, by name.
//
// The Arts palette and the Tactics side are one layout on a perspective layer, so they are placed draw by draw in the replay
// (ui_place_piece in nvn_replay.cpp), each side for itself; for them only the numbers go to gfx::tuning() here.
//
// Left alone on purpose: what stands over the world (the "!" marker, names, damage numbers) and the menus.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/hud_parts.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::media { bool media_film_active(); }   // video_codec.cpp: a film is playing

namespace {
namespace hud = nxrt::hud;
constexpr const char* kTag = "xc3";
constexpr uint64_t kSetPosition = 0x7101150760ull;    // (node, s0 x, s1 y): moves a node from its place in the layout
constexpr uint64_t kSetScale    = 0x7101150860ull;    // (node, s0 x, s1 y): 1 is the layout's own size
constexpr uint64_t kSetColour   = 0x7101150940ull;    // (node, x1 four floats: red, green, blue, alpha): times the colours of everything under it
constexpr uint64_t kLayoutMade  = 0x7100f85580ull;    // (factory, x1 layout): keeps a new layout; called twice for each
constexpr uint64_t kLayoutGone  = 0x7100f77c30ull;    // the layout's deleting destructor
constexpr uint64_t kLayoutClass = 0x7101aaa698ull;    // its vtable
constexpr uint64_t kResourceAt = 0x30, kRootAt = 0x38, kNameAt = 0x2c, kFlagsAt = 0x108, kUserTransformAt = 0x140, kPositionAt = 0x10, kScaleAt = 0x1c, kColourAt = 0x30;

// The parts, in the order the editor walks them. The boxes were measured in pictures at 16:9, each at its largest (seven in the party, both
// sets of Arts, a two-line place name).
enum { kParty, kEnemy, kTactics, kArts, kSheathe, kCounter, kMap, kGauge, kGoal, kItems, kSold, kSubtitles, kPartCount };
constexpr hud::Part kParts[kPartCount] = {
    {"party", "队伍 HP", "Party", true, true, 0, 12, 306, 680, 0, 0},
    {"enemy", "敌人 HP", "Enemy HP", true, true, 520, 24, 880, 116, 960, 0},
    {"tactics", "战术与左侧战技", "Tactics, left Arts", false, true, 170, 760, 740, 270, 0, 1080},
    {"arts", "战技", "Arts", false, true, 1030, 715, 740, 330, 1920, 1080},
    {"sheathe", "收刀提示", "Sheathe prompt", false, true, 1600, 520, 155, 170, 1920, 540},
    {"enemy_count", "敌人计数", "Enemy counter", false, true, 1700, 70, 130, 70, 1920, 0},
    {"minimap", "小地图", "Minimap", true, false, 1600, 8, 305, 435, 1920, 0},
    {"gauge", "小地图旁的槽", "Gauge", true, false, 1455, 165, 152, 155, 1920, 0},
    {"objective", "目标", "Objective", true, false, 1275, 705, 645, 365, 1920, 1080},
    {"items", "获得的道具", "Picked-up items", true, true, 1065, 430, 400, 280, 1065, 570},
    {"auto_sold", "自动出售提示", "Auto-Sold notice", true, true, 1440, 478, 480, 100, 1920, 528},
    {"subtitles", "字幕", "Subtitles", false, false, 360, 900, 1200, 110, 960, 1010, true},   // in scenes, films and the party's talk in the field
};
constexpr int kArtsScreen = kPartCount;               // the layout of the Arts and Tactics: only looked at, for hud::set_battle
struct Screen { const char* name; int part; };
constexpr Screen kScreens[] = {
    {"mnu402_cont01", kParty},   {"mnu401_cont01", kEnemy}, {"mnu426_cont01", kCounter}, {"mnu302_cont01", kMap}, {"mnu609_cont02", kGauge},
    {"mnu420_cont01", kSheathe}, {"mnu303_cont01", kGoal},  {"mnu329_cont01", kGoal},   {"mnu330_cont01", kGoal},
    {"mnu316_cont01", kItems},   {"mnu318_cont01", kSold},   {"mnu702_cont01", kSubtitles},
    {"mnu417_cont01", kArtsScreen},
};

struct Live {
    uint64_t layout = 0;
    int part = 0;
    uint64_t changed = 0;   // its root node, once it has been given a size or a place other than the game's own
};
std::mutex g_mu;            // layouts are made on the game's loading threads too
std::vector<Live> g_live;
uint64_t g_base = 0;
nxrt::GuestFn g_made = nullptr, g_gone = nullptr, g_window_bounds = nullptr;
std::atomic<bool> g_moved{false};   // some part stands elsewhere than the game puts it

template <class T> T& at(uint64_t a) { return *reinterpret_cast<T*>(static_cast<uintptr_t>(a)); }

void made(Ctx* c) {
    const uint64_t layout = c->x[1];
    g_made(c);
    if (!layout || at<uint64_t>(layout) != g_base + (kLayoutClass - 0x7100000000ull)) return;
    const uint64_t res = at<uint64_t>(layout + kResourceAt);
    if (!res || !nxrt::mem::is_mapped(res, kNameAt + 64)) return;
    const char* path = reinterpret_cast<const char*>(static_cast<uintptr_t>(res + kNameAt));
    const std::string name(path, strnlen(path, 64));
    int part = -1;
    for (const Screen& s : kScreens)
        if (name.ends_with(s.name)) part = s.part;
    std::lock_guard<std::mutex> lk(g_mu);
    std::erase_if(g_live, [layout](const Live& v) { return v.layout == layout; });
    if (part >= 0) g_live.push_back({layout, part});
}

void gone(Ctx* c) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const uint64_t layout = c->x[0];
        std::erase_if(g_live, [layout](const Live& v) { return v.layout == layout; });
    }
    g_gone(c);
}

void set_node(Ctx* c, uint64_t fn, uint64_t node, float x, float y) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = node;
    c->v[0].f[0] = x;
    c->v[1].f[0] = y;
    nxrt::dispatch_call(c, g_base + (fn - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
}

void set_colour(Ctx* c, uint64_t node, float* rgba) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = node;
    c->x[1] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rgba));
    nxrt::dispatch_call(c, g_base + (kSetColour - 0x7100000000ull));
    std::memcpy(c, &saved, sizeof saved);
}

float empty_side() {   // beside a centred HUD, in HUD widths; 0 when the HUD fills the screen
    const float k = nxrt::gfx::tuning().ui_squeeze.load(std::memory_order_relaxed);
    return k > 1.0f ? 0.5f * (k - 1.0f) : 0.0f;
}
float empty_top() {    // over and under one on a tall display, in HUD heights
    const float k = nxrt::gfx::tuning().ui_squeeze.load(std::memory_order_relaxed);
    return k > 0.0f && k < 1.0f ? 0.5f * (1.0f / k - 1.0f) : 0.0f;
}

bool on_screen(const Live& v) {
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    return root && nxrt::mem::is_mapped(root, kFlagsAt + 4) && (at<uint32_t>(root + kFlagsAt) & 0xc0) == 0;   // the node's two "not shown" bits
}

void place(Ctx* c, Live& v, const hud::Root& r) {
    const float x = r.x, y = r.hidden ? -4.0f * hud::kHeight : r.y;
    const bool own = r.scale == 1.0f && x == 0.0f && y == 0.0f && r.opacity == 1.0f;
    if (own && !v.changed) return;
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (own && v.changed != root) { v.changed = 0; return; }
    // A node keeps three copies of its transform and takes them in turn, 30 times a second, so a screen that was changed once is looked at
    // each frame for as long as it lives, also when it is back at the game's own place.
    const uint64_t user = at<uint64_t>(root + kUserTransformAt);
    if (!user || !nxrt::mem::is_mapped(user, kColourAt + 16)) return;
    if (at<float>(user + kColourAt + 12) != r.opacity) {
        float rgba[4];
        std::memcpy(rgba, &at<float>(user + kColourAt), sizeof rgba);
        rgba[3] = r.opacity;
        set_colour(c, root, rgba);
        v.changed = root;
    }
    if (at<float>(user + kScaleAt) == r.scale && at<float>(user + kScaleAt + 4) == r.scale && at<float>(user + kPositionAt) == x &&
        at<float>(user + kPositionAt + 4) == y)
        return;
    set_node(c, kSetScale, root, r.scale, r.scale);
    set_node(c, kSetPosition, root, x, y);
    v.changed = root;
}

// Portraits, bars and the map are drawn in windows of their own. This works out a window's bounds, 0 to 1 across the HUD, and the game
// leaves out a window that is wholly outside them. Beside a centred HUD such a window is on the screen, so the bounds kept for that
// test reach further out by the empty side. The window itself (+0x570) is worked out before and stays the game's own.
constexpr uint64_t kWindowBounds = 0x71011623b0ull, kBoundRightAt = 0x400, kBoundBottomAt = 0x404, kBoundLeftAt = 0x408, kBoundTopAt = 0x40c;
void window_bounds(Ctx* c) {
    const uint64_t window = c->x[0];
    g_window_bounds(c);
    if (!window || !g_moved.load(std::memory_order_relaxed)) return;
    if (const float side = empty_side(); side > 0.0f) {
        at<float>(window + kBoundRightAt) += side;
        at<float>(window + kBoundLeftAt) -= side;
    }
    if (const float top = empty_top(); top > 0.0f) {
        at<float>(window + kBoundBottomAt) += top;
        at<float>(window + kBoundTopAt) -= top;
    }
}

float setting(const char* key, double def, double lo, double hi) {
    const double v = nxrt::config_get_double("xc3", key, def);
    return static_cast<float>(v >= lo && v <= hi ? v : v > hi ? hi : v < lo ? lo : def);   // def for a value that is not a number
}

// A film fills the HUD's own 16:9 area and nothing is drawn beside it, so while one plays its subtitles stay inside that area.
void keep_on_film(hud::Root& r) {
    const hud::Part& p = kParts[kSubtitles];
    if (r.hidden || !nxrt::media::media_film_active()) return;
    const float w = r.scale * p.w, h = r.scale * p.h, left = r.x + r.scale * p.x, top = r.y + r.scale * p.y;
    r.x += (w >= hud::kWidth ? 0.5f * (hud::kWidth - w) : std::clamp(left, 0.0f, hud::kWidth - w)) - left;
    r.y += std::clamp(top, 0.0f, std::max(0.0f, hud::kHeight - h)) - top;
}

// The plain settings as each part's base, and the Arts' two sides for the replay.
void read_settings() {
    auto& t = nxrt::gfx::tuning();
    const float s = setting("combat_ui_scale", 1.0, 0.1, 1.0), l = setting("combat_ui_left", 0.0, -0.5, 0.5), r = setting("combat_ui_right", 0.0, -0.5, 0.5);
    const float s0 = t.ui_tilted_scale.exchange(s), l0 = t.ui_tilted_left.exchange(l), r0 = t.ui_tilted_right.exchange(r);
    if (s != s0 || l != l0 || r != r0) NXLOG_I(kTag, "combat UI: size %.2f, left side moved in by %.2f, right side by %.2f of the HUD's width", s, l, r);

    // A side's move is counted towards the middle, and outwards it ends at the screen's edge: by the empty side beside a centred HUD, and not
    // at all when the HUD fills the screen. The Arts and Tactics have a tenth of the HUD's width more, which the game leaves free there.
    const float empty = empty_side();
    const float left = std::max(setting("field_ui_left", 0.0, -0.5, 0.5), -empty) * hud::kWidth;
    const float right = -std::max(setting("field_ui_right", 0.0, -0.5, 0.5), -empty) * hud::kWidth;
    const float corner = empty > 0.0f && t.ui_tilted_to_edge.load(std::memory_order_relaxed) ? empty : 0.0f;
    const auto side = [&](float in) { return std::min(corner - in, empty + 0.1f * s) * hud::kWidth; };
    hud::set_base(kParty, {s, left, 0.0f});
    hud::set_base(kEnemy, {s, 0.5f * hud::kWidth * (1.0f - s), 0.0f});
    hud::set_base(kTactics, {s, -side(l), hud::kHeight * (1.0f - s)});
    hud::set_base(kArts, {s, hud::kWidth * (1.0f - s) + side(r), hud::kHeight * (1.0f - s)});
    for (int p : {kCounter, kMap, kGauge, kGoal}) hud::set_base(p, {1.0f, right, 0.0f});   // the others have no plain setting

    if (!hud::editing()) {
        hud::load(nxrt::config_get_str("xc3", "hud_layout", ""));
        hud::set_enabled(nxrt::config_get_bool("xc3", "hud_custom", false));
    }
}

void note_layout() {   // the log's line about the player's layout, once it has stood for a second
    static std::string said, seen;
    static int same = 0;
    const std::string now = hud::enabled() ? hud::format() : std::string();
    if (now != seen) {
        seen = now;
        same = 0;
    } else if (++same == 4 && now != said) {
        said = now;
        NXLOG_I(kTag, "HUD layout: %s", now.empty() ? "the game's own" : now.c_str());
    }
}

bool wrap(uint64_t fn, nxrt::GuestFn& orig, nxrt::GuestFn with) {
    const uint64_t a = g_base + (fn - 0x7100000000ull);
    orig = nxrt::fn_lookup(a);
    if (orig) nxrt::fn_register(a, with);
    else NXLOG_W(kTag, "HUD: no lifted function at 0x%llx", static_cast<unsigned long long>(a));
    return orig != nullptr;
}
}  // namespace

void xc3_hud_install(uint64_t main_base) {
    g_base = main_base;
    hud::set_parts(kParts, kPartCount);
    if (!wrap(kLayoutGone, g_gone, gone)) return;   // without it a layout that is gone would stay in the list
    wrap(kLayoutMade, g_made, made);
    wrap(kWindowBounds, g_window_bounds, window_bounds);
}

// Each presented frame, on the game's main thread. `quarter`: a quarter of a second has passed, time to read the settings again.
void xc3_hud_tick(Ctx* c, bool quarter) {
    if (quarter) {
        read_settings();
        note_layout();
    }
    auto& t = nxrt::gfx::tuning();
    constexpr auto rlx = std::memory_order_relaxed;
    for (int i = 0; i < 2; ++i) {
        const hud::Place p = hud::enabled() ? hud::place(i ? kArts : kTactics) : hud::Place{};
        t.ui_side_scale[i].store(p.scale, rlx);
        t.ui_side_x[i].store(p.x / hud::kWidth, rlx);
        t.ui_side_y[i].store(p.hidden ? 2.0f : p.y / hud::kHeight, rlx);
        t.ui_side_opacity[i].store(p.opacity, rlx);
    }
    hud::Root roots[kPartCount];
    bool moved = false;
    for (int i = 0; i < kPartCount; ++i) {
        roots[i] = hud::root(i);
        if (i == kSubtitles) {
            keep_on_film(roots[i]);
            if (hud::sample() == i) roots[i].opacity = 0.0f;   // the editor shows a sample in its place
        }
        moved |= roots[i].x != 0.0f || roots[i].y != 0.0f || roots[i].scale != 1.0f;
    }
    g_moved.store(moved, rlx);
    t.ui_past_top.store(moved && hud::enabled(), rlx);
    std::lock_guard<std::mutex> lk(g_mu);
    bool battle = false;
    for (Live& v : g_live) {
        if (v.part == kArtsScreen) battle |= on_screen(v);
        else place(c, v, roots[v.part]);
    }
    hud::set_battle(battle);
}
