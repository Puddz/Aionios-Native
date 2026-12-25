// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_hud: puts the parts of the game's HUD where the player wants them (GitHub issue #12): the plain settings ([xc3] combat_ui_scale,
// combat_ui_left, combat_ui_right, field_ui_left, field_ui_right) and on top of them the layout made in the HUD editor of the F1 menu
// ([xc3] hud_custom, hud_layout; nxrt/hud_parts.h has the geometry, gfx/play/play_hud_edit.cpp the editor).
//
// Every screen of the HUD is a layout of the game's own UI library (xc3_ui_nodes.h). Its root node takes a position, a scale and a colour (its
// alpha fades the whole screen, on top of the game's own fading), which nothing else in the game sets for these. The
// library hands every new layout to one function and every layout goes through one destructor, both called through a pointer, so both are
// wrapped in the function table and no lifter site is needed: that gives the list of the layouts that are alive, by name.
//
// The Arts palette and the Tactics side are one layout on a perspective layer, so they are placed draw by draw in the replay
// (ui_place_piece in nvn_replay.cpp), each side for itself; for them only the numbers go to gfx::tuning() here.
//
// The marker of a quest's destination, the icons and names over people and the balloons with what they say stand over the world: the game
// moves their root nodes, so what is right under the root is sized (kPinned). The rest over the world is left alone: the markers of places,
// the names of enemies, damage numbers.
//
// The screens of a Chain Attack are groups of a few layouts (kChainGroups).
//
// The game's menus are done in xc3_hud_menus.cpp.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/hud_parts.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_ui_nodes.h"

namespace nxrt::media { bool media_film_active(); }   // video_codec.cpp: a film is playing

namespace {
namespace hud = nxrt::hud;
constexpr const char* kTag = "xc3";
using namespace xc3ui;
constexpr uint64_t kLayoutMade  = 0x7100f85580ull;    // (factory, x1 layout): keeps a new layout; called twice for each
constexpr uint64_t kLayoutGone  = 0x7100f77c30ull;    // the layout's deleting destructor
constexpr uint64_t kChainAttack = 0x7101acc910ull, kChainStateAt = 0x127;   // -> -> the Chain Attack; its state, 0 = none is running
constexpr uint8_t kPickState = 51;                    // the Chain Orders are on the screen (50: they come in)

// The parts, in the order the editor walks them. The boxes were measured in pictures at 16:9, each at its largest (seven in the party, both
// sets of Arts, a two-line place name).
enum { kParty, kEnemy, kTactics, kArts, kSheathe, kCounter, kMap, kGauge, kGoal, kItems, kSold, kShortcuts, kHints, kSubtitles,
       kQuestMarker, kPeople, kSpeech,
       kChainGauge, kOrders, kOrder, kMembers, kChainArts, kDamage, kPoints, kBonuses, kNotice, kEndChain, kPartCount };
constexpr hud::Part kParts[kPartCount] = {
    {"party", "队伍 HP", "Party", true, true, 0, 12, 306, 680, 0, 0, false, false, false, true},
    {"enemy", "敌人 HP", "Enemy HP", true, true, 520, 24, 880, 116, 960, 0, false, false, false, true},
    {"tactics", "战术与左侧战技", "Tactics, left Arts", false, true, 170, 760, 740, 270, 0, 1080},
    {"arts", "战技", "Arts", false, true, 1030, 715, 740, 330, 1920, 1080},
    {"sheathe", "收刀提示", "Sheathe prompt", false, true, 1600, 520, 155, 170, 1920, 540},
    {"enemy_count", "敌人计数", "Enemy counter", false, true, 1700, 70, 130, 70, 1920, 0},
    {"minimap", "小地图", "Minimap", true, false, 1600, 8, 305, 435, 1920, 0},
    {"gauge", "小地图旁的槽", "Gauge", true, false, 1455, 165, 152, 155, 1920, 0},
    {"objective", "目标", "Objective", true, false, 1275, 705, 645, 365, 1920, 1080},
    {"items", "获得的道具", "Picked-up items", true, true, 1065, 430, 400, 280, 1065, 570},
    {"auto_sold", "自动出售提示", "Auto-Sold notice", true, true, 1440, 478, 480, 100, 1920, 528},
    {"shortcuts", "快捷菜单（按住 ZL）", "Shortcuts (hold ZL)", true, false, 1165, 830, 755, 172, 1920, 1080},
    {"shortcut_hints", "快捷菜单的按键提示", "Shortcut button hints", true, false, 860, 1018, 1035, 56, 1920, 1080},
    {"subtitles", "字幕", "Subtitles", false, false, 360, 900, 1200, 110, 960, 1010, true},   // in scenes, films and the party's talk in the field
    {"quest_marker", "任务目的地标记", "Quest marker", false, false, 420, 240, 126, 132, 483, 303, true, false, true},   // where the editor draws samples of these three
    {"npc_icons", "人物图标与名字", "NPC icons and names", false, false, 250, 480, 342, 108, 332, 564, true, false, true},
    {"npc_speech", "对话气泡", "Speech balloons", false, false, 1340, 700, 480, 122, 1580, 822, true, false, true},
    {"chain_gauge", "连锁攻击槽", "Chain Attack gauge", false, true, 1604, 490, 290, 270, 1920, 540},
    // During a Chain Attack. Where a piece stands somewhere else for a while (the order in the middle when it is done), the box is its usual place.
    {"chain_orders", "选择连锁指令", "Chain Orders to pick", false, false, 390, 120, 1140, 770, 960, 540, false, false, false, true},
    {"chain_order", "当前指令与战术点", "Order and Tactical Points", false, false, 1385, 0, 535, 525, 1920, 0, false, false, false, true},
    {"chain_members", "连锁攻击角色", "Chain characters", false, false, 30, 765, 785, 205, 0, 1080, false, false, false, true, true},
    {"chain_arts", "连锁攻击战技", "Chain Arts", false, false, 837, 800, 865, 250, 1920, 1080, false, false, false, true},
    {"chain_damage", "伤害倍率与连锁攻击槽", "Chain damage and gauge", false, false, 1395, 665, 505, 225, 1920, 1080, false, false, false, true, true},
    {"chain_points", "本次攻击的点数", "Attack's points", false, false, 860, 190, 200, 155, 960, 267, false, false, false, true},
    {"chain_bonuses", "点数加成", "Point bonuses", false, false, 480, 390, 960, 515, 960, 647, false, false, false, true},
    {"chain_notice", "特殊攻击提示", "Special attack notice", false, false, 340, 680, 480, 75, 580, 717, false, false, false, true},
    {"chain_end", "结束连锁攻击提示", "End Chain Attack prompt", false, false, 18, 984, 337, 78, 0, 1080, false, false, false, true},
};
// Screens over the world, one for each marker, and the point of it that says where: the middle of the quest's hexagon, the tip of a
// bubble's or balloon's tail. It stays put when the size changes. In the screen's own units, from its top left. `side`, `above`, `below`: how
// far the drawing reaches from there, for one that the game keeps on the screen when what it marks is not (a quest's: it stops at the edge,
// with an arrow).
struct Pinned { int part; float x, y, side = 0.0f, above = 0.0f, below = 0.0f; };
constexpr Pinned kPinned[] = {{kQuestMarker, 132.0f, 78.0f, 78.0f, 42.0f, 68.0f}, {kPeople, 140.0f, 180.0f}, {kSpeech, 466.0f, 557.0f}};
constexpr int kArtsScreen = kPartCount;               // the layout of the Arts and Tactics: only looked at, for hud::set_battle
// The menu of shortcuts that shows on the field while ZL is held. Its layout also holds the page where they are chosen, and the line of button
// hints under it is one layout for this and for every menu page (a panel there, xc3_hud_menus.cpp): sort_shortcuts tells which it is.
constexpr const char* kShortcutsScreen = "mnu501_cont01";
constexpr const char* kShortcutsPage = "mc_Edit";
constexpr const char* kHintsScreen = "mnu619_cont01";
// The gauge of a fight and the screens of a Chain Attack: several parts in one layout, each one or more groups of it (named by their path from
// the root). The gauge's group is the button of a fight and, in a Chain Attack, stands beside the damage. Where the orders are picked the dark
// backdrop hangs beside the cards and stays, and so do the banners across the screen and the cut-ins.
constexpr const char* kGaugeScreen = "mnu414_cont01";
constexpr const char* kChainScreen = "mnu414_cont02";
struct ChainGroup { const char* screen; std::string_view path; int part; };
constexpr ChainGroup kChainGroups[] = {
    {kGaugeScreen, "mc_GroupGauge", kDamage}, {kGaugeScreen, "mc_Score", kDamage},
    {kChainScreen, "mc_GroupOrder/mc_GroupOrderAnim/mc_Order01", kOrders}, {kChainScreen, "mc_GroupOrder/mc_GroupOrderAnim/mc_Order02", kOrders},
    {kChainScreen, "mc_GroupOrder/mc_GroupOrderAnim/mc_Order03", kOrders}, {kChainScreen, "mc_GroupOrder/mc_GroupOrderAnim/mc_CompBonus", kOrders},
    {kChainScreen, "mc_GroupOrder/mc_GroupOrderAnim/mc_TxtChainOrder", kOrders},
    {kChainScreen, "mc_GroupInfo", kOrder}, {kChainScreen, "mc_GroupTp/mc_GroupTpGauge", kOrder},
    {kChainScreen, "mc_GroupTp/mc_GroupTpPool", kPoints}, {kChainScreen, "mc_GroupTp/mc_GroupTpCount", kBonuses}, {kChainScreen, "mc_GroupTp/mc_GroupTpRole", kBonuses},
    {kChainScreen, "mc_GroupRoleSel", kMembers}, {kChainScreen, "mc_Guide", kEndChain},
};
struct Screen { const char* name; int part; };
constexpr Screen kScreens[] = {
    {"mnu402_cont01", kParty},   {"mnu401_cont01", kEnemy}, {"mnu426_cont01", kCounter}, {"mnu302_cont01", kMap}, {"mnu609_cont02", kGauge},
    {"mnu420_cont01", kSheathe}, {"mnu303_cont01", kGoal},  {"mnu329_cont01", kGoal},   {"mnu330_cont01", kGoal},
    {"mnu316_cont01", kItems},   {"mnu318_cont01", kSold},   {"mnu702_cont01", kSubtitles},
    {"mnu417_cont01", kArtsScreen},
    {"mnu304_cont01", kQuestMarker}, {"mnu308_cont01", kPeople}, {"mnu307_cont01", kSpeech},
    {"mnu414_cont06", kChainArts}, {"mnu414_cont07", kNotice},
};

std::mutex g_mu;            // layouts are made on the game's loading threads too
std::vector<Live> g_live;
nxrt::GuestFn g_made = nullptr, g_gone = nullptr, g_window_bounds = nullptr, g_draw_list = nullptr;
std::atomic<bool> g_moved{false};   // some part stands elsewhere than the game puts it

void made(Ctx* c) {
    const uint64_t layout = c->x[1];
    g_made(c);
    if (!layout || at<uint64_t>(layout) != g_base + (kLayoutClass - 0x7100000000ull)) return;
    const uint64_t res = at<uint64_t>(layout + kResourceAt);
    if (!res || !nxrt::mem::is_mapped(res, kNameAt + 64)) return;
    const char* path = reinterpret_cast<const char*>(static_cast<uintptr_t>(res + kNameAt));
    Live v;
    v.layout = layout;
    v.name.assign(path, strnlen(path, 64));
    if (const size_t cut = v.name.rfind('/'); cut != std::string::npos) v.name.erase(0, cut + 1);
    for (const Screen& s : kScreens)
        if (v.name == s.name) v.part = s.part;
    std::lock_guard<std::mutex> lk(g_mu);
    std::erase_if(g_live, [layout](const Live& o) { return o.layout == layout; });
    g_live.push_back(std::move(v));
}

void gone(Ctx* c) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const uint64_t layout = c->x[0];
        std::erase_if(g_live, [layout](const Live& v) { return v.layout == layout; });
    }
    g_gone(c);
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
    return root && nxrt::mem::is_mapped(root, kFlagsAt + 4) && shown(root);
}

void place(Ctx* c, Live& v, const hud::Root& r) {
    const bool own = r.scale == 1.0f && r.x == 0.0f && r.y == 0.0f && r.opacity == 1.0f && !r.hidden;
    if (own && !v.changed) return;
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (own && v.changed != root) { v.changed = 0; return; }
    if (place_node(c, root, r)) v.changed = root;
}

void place_pinned(Ctx* c, Live& v, const Pinned& p, const hud::Root& now) {
    const bool own = now.scale == 1.0f && now.opacity == 1.0f && !now.hidden;
    if (own && !v.changed) return;
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (own && v.changed != root) { v.changed = 0; return; }
    hud::Root r = now;
    r.x = (1.0f - r.scale) * p.x;
    r.y = (1.0f - r.scale) * p.y;
    if (const uint64_t moved = at<uint64_t>(root + kUserTransformAt); r.scale > 1.0f && p.side > 0.0f && moved && nxrt::mem::is_mapped(moved, kColourAt)) {
        const float x = at<float>(moved + kPositionAt) + p.x, y = at<float>(moved + kPositionAt + 4) + p.y;   // where it is: larger, it may need to come in a little
        r.x += std::clamp(x, r.scale * p.side, hud::kWidth - r.scale * p.side) - x;
        r.y += std::clamp(y, r.scale * p.above, hud::kHeight - r.scale * p.below) - y;
    }
    xc3_hud_each_group(root, [&](uint64_t group, std::string_view) {
        if (place_node(c, group, r)) v.changed = root;
    });
}

uint8_t chain_attack() {   // the state of the one that is running, 0 for none
    const uint64_t p = at<uint64_t>(g_base + (kChainAttack - 0x7100000000ull)), chain = p ? at<uint64_t>(p) : 0;
    return chain ? at<uint8_t>(chain + kChainStateAt) : 0;
}

void place_chain(Ctx* c, Live& v, const hud::Root (&roots)[kPartCount], bool running) {
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    if (!root || !nxrt::mem::is_mapped(root, kUserTransformAt + 8)) return;
    if (v.changed != root) {   // nothing to do before the player has changed one of its parts
        v.changed = 0;
        const auto own = [](const hud::Root& r) { return r.scale == 1.0f && r.x == 0.0f && r.y == 0.0f && r.opacity == 1.0f && !r.hidden; };
        if (std::all_of(std::begin(kChainGroups), std::end(kChainGroups), [&](const ChainGroup& g) { return v.name != g.screen || own(roots[g.part]); }) &&
            (v.name != kGaugeScreen || own(roots[kChainGauge]))) return;
    }
    const auto walk = [&](const auto& self, uint64_t node, const std::string& in) -> void {
        xc3_hud_each_group(node, [&](uint64_t group, std::string_view name) {
            const std::string path = in + std::string(name);
            bool deeper = false;
            for (const ChainGroup& g : kChainGroups) {
                if (v.name != g.screen || !g.path.starts_with(path)) continue;
                if (g.path.size() > path.size()) deeper |= g.path[path.size()] == '/';
                else if (place_node(c, group, roots[g.part == kDamage && !running ? kChainGauge : g.part])) v.changed = root;
            }
            if (deeper) self(self, group, path + "/");
        });
    };
    walk(walk, root, "");
}

// The game does not draw what is wholly outside the HUD's own area: neither a window (portraits, bars and the map are drawn in windows of their
// own) nor a node of a list (the map's sheets, the markers on it and at its rim, the names and levels over people and enemies). It tests
// their bounds, 0 to 1 across that area. Beside a centred HUD the screen goes on, so the bounds it looks at reach further out by the empty
// side; over and under one only once a part was moved, because until then the picture of the HUD ends there (ui_past_top).
constexpr uint64_t kWindowBounds = 0x71011623b0ull, kDrawList = 0x7101169440ull;   // (window): works its bounds out; (list): draws its nodes
constexpr uint64_t kBoundsAt = 0x400, kFirstInListAt = 0x578, kNextInListAt = 0x10;
struct Bounds {   // as they lie in a node
    float right, bottom, left, top;
    bool operator==(const Bounds&) const = default;
};
struct Beyond {   // how far the screen goes on past the HUD's area
    float x = empty_side(), y = g_moved.load(std::memory_order_relaxed) ? empty_top() : 0.0f;
    bool any() const { return x > 0.0f || y > 0.0f; }
    Bounds operator()(const Bounds& b) const { return {b.right + x, b.bottom + y, b.left - x, b.top - y}; }
};

void window_bounds(Ctx* c) {   // the window itself (+0x570) is worked out before and stays the game's own
    const uint64_t window = c->x[0];
    g_window_bounds(c);
    if (const Beyond wider; window && wider.any()) at<Bounds>(window + kBoundsAt) = wider(at<Bounds>(window + kBoundsAt));
}

void draw_list(Ctx* c) {
    const Beyond wider;
    if (!wider.any()) return g_draw_list(c);
    std::vector<std::pair<uint64_t, Bounds>> own;
    for (uint64_t node = at<uint64_t>(c->x[0] + kFirstInListAt); node; node = at<uint64_t>(node + kNextInListAt)) {
        Bounds& b = at<Bounds>(node + kBoundsAt);
        own.emplace_back(node, b);
        b = wider(b);
    }
    g_draw_list(c);
    for (const auto& [node, was] : own)   // unless the game's main thread has worked them out anew meanwhile
        if (Bounds& b = at<Bounds>(node + kBoundsAt); b == wider(was)) b = was;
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

// The shortcuts and their hints are parts of the HUD while they show on the field, and nothing of it on the page where they are chosen or on
// any other. Let go, the hints fade out a moment after the shortcuts are gone.
void sort_shortcuts() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point seen{};
    const Clock::time_point now = Clock::now();
    for (Live& v : g_live) {
        if (v.name != kShortcutsScreen) continue;
        const bool showing = on_screen(v), page = showing && xc3_hud_group_drawn(v, kShortcutsPage);
        v.part = page ? -1 : kShortcuts;
        if (page) seen = {};
        else if (showing) seen = now;
    }
    const bool hints = seen != Clock::time_point{} && now - seen < std::chrono::milliseconds(300);
    for (Live& v : g_live)
        if (v.name == kHintsScreen) v.part = hints ? kHints : -1;
}

// The title screen's logo, a group of its own (Future Redeemed's is another, mc_title02). Not when the player has moved it in the HUD editor.
hud::Root g_logo;
void place_logo(Ctx* c, Live& v) {
    const bool own = g_logo.scale == 1.0f && g_logo.x == 0.0f && g_logo.y == 0.0f;
    if ((own && !v.changed) || std::any_of(v.groups.begin(), v.groups.end(), [](const Live::Group& g) { return g.path == "mc_title"; })) return;
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    xc3_hud_each_group(root, [&](uint64_t group, std::string_view name) {
        if (name == "mc_title" && place_node(c, group, g_logo)) v.changed = root;
    });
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
    wrap(kDrawList, g_draw_list, draw_list);
}

void xc3_hud_title_logo(const hud::Root& r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_logo = r;
}

bool xc3_hud_title_up() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::any_of(g_live.begin(), g_live.end(), [](const Live& v) { return v.name.starts_with("mnu001_cont01"); });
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
        if (!kParts[i].pinned) moved |= roots[i].x != 0.0f || roots[i].y != 0.0f || roots[i].scale != 1.0f;
    }
    moved |= hud::menu_moved();
    g_moved.store(moved, rlx);
    t.ui_past_top.store(moved && hud::enabled(), rlx);
    std::lock_guard<std::mutex> lk(g_mu);
    sort_shortcuts();
    const uint8_t state = chain_attack();
    const bool chain = state != 0, pick = state == kPickState || state == kPickState - 1;
    hud::set_chain(chain);
    hud::set_away(kMembers, pick ? 538.0f : 0.0f, pick ? 80.0f : 0.0f);   // in the middle, and lower down, while an order is picked
    hud::set_away(kDamage, 0.0f, pick ? 166.0f : 0.0f);
    bool battle = false;
    for (Live& v : g_live) {
        const auto pin = std::find_if(std::begin(kPinned), std::end(kPinned), [&](const Pinned& p) { return p.part == v.part; });
        if (v.part == kArtsScreen) battle |= on_screen(v);
        else if (pin != std::end(kPinned)) place_pinned(c, v, *pin, roots[v.part]);
        else if (v.part >= 0) place(c, v, roots[v.part]);
        else if (v.name == kGaugeScreen || v.name == kChainScreen) place_chain(c, v, roots, chain);
        else if (v.name.starts_with("mnu001_cont01")) place_logo(c, v);   // one file for each language
        else if (v.changed) place(c, v, hud::Root{});   // was a part a moment ago (sort_shortcuts)
    }
    hud::set_battle(battle);
    t.ui_tilted_shown.store(battle, rlx);   // the Characters page has panels turned like the palette
    xc3_hud_menus_tick(c, quarter, g_live);
}
