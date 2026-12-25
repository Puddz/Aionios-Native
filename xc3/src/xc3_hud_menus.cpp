// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_hud_menus: the game's menus in the HUD editor (GitHub issue #12). A page (main menu, Characters, Quests, ...) is one or a few layouts of
// some hundred nodes (xc3_ui_nodes.h). While the editor is open, page_pieces() works out which groups of nodes make up the panels a player
// would call one thing; what the player does to a piece is kept by the names of its groups and applied here every frame.
//
// What a move does to a group: the game multiplies it in after the group's own place in the layout, so it counts in HUD units whatever the
// group is in. Only below something that hangs in a layout from another file (the coins, the Flame Clock) is there the size of the holder to
// take into account, which the bounds the game keeps for each node give away.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "nxrt/hud_parts.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "xc3_ui_nodes.h"

namespace {
namespace hud = nxrt::hud;
using namespace xc3ui;

// More of a node. Bounds: where it ends on the screen, 0 to 1 of the HUD's width and height.
constexpr uint64_t kGroupClass = 0x7101ab0a68ull, kTextClass = 0x7101ab0568ull;                             // vtables: a group; a text
constexpr uint64_t kMaskClass = 0x7101ab0910ull, kParticleClass = 0x7101ab07f0ull, kListClass = 0x7101ab0b08ull;   // these show nothing of their own, or no fixed size
constexpr uint64_t kAppliedPositionAt = 0x3c0, kAppliedScaleAt = 0x3cc, kRightAt = 0x400, kBottomAt = 0x404, kLeftAt = 0x408, kTopAt = 0x40c, kWidthAt = 0x424;
// Of a group. Names: its resource (+0x118) and its number in it (+0x648). Children: groups, and rectangles that each hold a list of nodes. What
// is drawn, and in which order: a list of numbers of commands (12 bytes: kind, placement record, rectangle, child group).
constexpr uint64_t kFileAt = 0x118, kFilesNamesAt = 0x3c, kNumberAt = 0x648, kRecordsOwnerAt = 0x5a8, kRecordsAt = 0x30, kRectsAt = 0x650, kRectCountAt = 0x658;
constexpr uint64_t kGroupsAt = 0x660, kGroupCountAt = 0x668, kDrawListAt = 0x6e0, kCommandsAt = 0x730, kNodeSize = 0x740;
constexpr uint64_t kRectSize = 0x68, kRecordSize = 0xd0, kRecordAlphaAt = 0x8c, kRecordFlagsAt = 0xc2;
constexpr int kDeepest = 24;

bool is_node(uint64_t n) { return n > 0x10000 && (n & 7) == 0 && nxrt::mem::is_mapped(n, 0x5b0); }
uint64_t class_of(uint64_t n) { return at<uint64_t>(n) - g_base + 0x7100000000ull; }
bool is_group(uint64_t n) { return is_node(n) && class_of(n) == kGroupClass && nxrt::mem::is_mapped(n, kNodeSize); }

// The table of a group's names in its file, and its own row in it; 0 for none.
uint64_t names_row(uint64_t group, uint64_t* table) {
    const uint64_t file = at<uint64_t>(group + kFileAt);
    if (!file || !nxrt::mem::is_mapped(file, kFilesNamesAt + 4)) return 0;
    const uint32_t off = at<uint32_t>(file + kFilesNamesAt);
    if (!off) return 0;
    *table = file + off;
    return *table + at<uint32_t>(*table) + 0x1cull * at<uint32_t>(group + kNumberAt);
}
std::string_view text_at(uint64_t a) {
    if (!nxrt::mem::is_mapped(a, 1)) return {};
    const char* s = reinterpret_cast<const char*>(static_cast<uintptr_t>(a));
    return {s, strnlen(s, 64)};
}
std::string_view group_name(uint64_t group) {
    uint64_t table = 0;
    const uint64_t row = names_row(group, &table);
    return row ? text_at(table + at<uint32_t>(row + 0x18)) : std::string_view{};
}
std::string_view rect_name(uint64_t group, uint32_t rect) {
    uint64_t table = 0;
    const uint64_t row = names_row(group, &table);
    const uint32_t off = row ? at<uint32_t>(row + 0x10) : 0;
    if (!off) return {};
    const uint64_t list = table + off;
    return rect < at<uint32_t>(list) ? text_at(table + at<uint32_t>(list + at<uint32_t>(list + 4) + 32ull * rect)) : std::string_view{};
}

// A name as it is kept: numbers become '*', so that the seven cards of the party, or a list's lines, are one thing.
std::string general(std::string_view name) {
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        const bool digit = std::isdigit(static_cast<unsigned char>(name[i])) != 0;
        if (digit && !out.empty() && out.back() == '*') continue;
        const char c = name[i];
        out += digit ? '*' : (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';   // kept in a line of an ini file
    }
    return out;
}

struct Moves {   // a group's own space on the screen: a point p of it is at (x, y) + scale * p, before the player's move
    float scale = 1.0f, x = 0.0f, y = 0.0f;
};
// For something below a node that hangs in the layout from another file. False while it is not on the screen: its bounds say nothing then.
bool space_of(uint64_t node, Moves* m) {
    const float width = at<int16_t>(node + kWidthAt), s = at<float>(node + kAppliedScaleAt);
    const float left = at<float>(node + kLeftAt) * hud::kWidth, right = at<float>(node + kRightAt) * hud::kWidth;
    if (!shown(node) || width < 1.0f || !(s > 0.01f) || !(right - left > 0.5f)) return false;
    m->scale = (right - left) / (s * width);
    m->x = left - m->scale * at<float>(node + kAppliedPositionAt);
    m->y = at<float>(node + kTopAt) * hud::kHeight - m->scale * at<float>(node + kAppliedPositionAt + 4);
    return std::isfinite(m->scale) && std::isfinite(m->x) && std::isfinite(m->y);
}

// ---- the player's places

// Every group that `path` ("mc_LeftAll", "mc_All/mc_Status*", "" for the node itself) names below `node`. `hung`: it is in something from
// another file.
template <class F> void each(uint64_t node, std::string_view path, bool hung, const F& fn) {
    if (path.empty()) return fn(node, hung);
    if (!is_group(node)) return;
    const size_t cut = path.find('/');
    const std::string_view head = path.substr(0, cut), rest = cut == std::string_view::npos ? std::string_view{} : path.substr(cut + 1);
    if (const uint64_t groups = at<uint64_t>(node + kGroupsAt)) {
        const uint32_t n = at<uint32_t>(node + kGroupCountAt);
        for (uint32_t i = 0; i < n && nxrt::mem::is_mapped(groups + 8ull * i, 8); ++i)
            if (const uint64_t g = at<uint64_t>(groups + 8ull * i); is_group(g) && general(group_name(g)) == head) each(g, rest, hung, fn);
    }
    if (const uint64_t rects = at<uint64_t>(node + kRectsAt)) {
        const uint32_t n = at<uint32_t>(node + kRectCountAt);
        for (uint32_t i = 0; i < n && nxrt::mem::is_mapped(rects + kRectSize * i, 8); ++i)
            if (general(rect_name(node, i)) == head)
                for (uint64_t it = at<uint64_t>(rects + kRectSize * i); it && nxrt::mem::is_mapped(it, 0x18); it = at<uint64_t>(it + 8))
                    if (const uint64_t g = at<uint64_t>(it + 0x10); is_group(g)) each(g, rest, true, fn);
    }
}

void place_groups(Ctx* c, Live& v, const std::vector<hud::MenuRoot>& saved, uint64_t version) {
    if (v.version != version) {
        v.version = version;
        for (Live::Group& g : v.groups) g.root = {};
        for (const hud::MenuRoot& r : saved) {
            const size_t cut = r.path.find('/');
            if (cut != v.name.size() || r.path.compare(0, cut, v.name) != 0) continue;
            const std::string path = r.path.substr(cut + 1);
            auto it = std::find_if(v.groups.begin(), v.groups.end(), [&](const Live::Group& g) { return g.path == path; });
            if (it == v.groups.end()) it = v.groups.insert(it, {path, {}, false});
            it->root = r.root;
            it->root.opacity = std::max(it->root.opacity, kFaintest);
        }
        std::erase_if(v.groups, [](const Live::Group& g) { return !g.changed && g.root.scale == 1.0f && g.root.x == 0.0f && g.root.y == 0.0f && !g.root.hidden && g.root.opacity == 1.0f; });
    }
    if (v.groups.empty()) return;
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    if (!is_group(root) || at<uint64_t>(root + kParentAt)) return;
    for (Live::Group& g : v.groups)
        each(root, g.path, false, [&](uint64_t node, bool hung) {
            hud::Root r = g.root;
            if (hung) {
                Moves m;
                if (!space_of(node, &m)) return;
                r.x = (r.x + (r.scale - 1.0f) * m.x) / m.scale;
                r.y = (r.y + (r.scale - 1.0f) * m.y) / m.scale;
            }
            g.changed |= place_node(c, node, r);
        });
}

// ---- the pieces of the page on the screen

// What some groups are called, and that each is one piece. nullptr: never one (it belongs to a picture that stays). The others are named after
// the game's own name for the group. Two rows with the same name that touch are one piece.
struct Known { std::string_view path; const char* zh; const char* en; };
constexpr Known kKnown[] = {
    {"mnu619_cont01/", "按键提示", "Button hints"},
    {"mnu101_cont02/", "页面标题", "Page title"},
    {"mnu102_cont01/mc_LeftAll", "菜单列表", "Menu list"},
    {"mnu102_cont01/mc_Status*", "队伍", "Party"},
    {"mnu102_cont01/mc_StatusBg*", "队伍", "Party"},
    {"mnu102_cont01/mc_Guest", "客人", "Guests"},
    {"mnu102_cont01/mc_FireAll", "命火时钟", "Flame Clock"},
    {"mnu102_cont01/mc_FireBg", "命火时钟", "Flame Clock"},
    {"mnu102_cont01/mc_VigilanceAll", "警戒等级", "Warning level"},
    {"mnu102_cont01/mc_VigilanceBg", "警戒等级", "Warning level"},
    {"mnu102_cont01/rect_Money", "硬币与金钱", "Coins and gold"},
    {"mnu104_cont01/", "角色切换", "Character tabs"},
    {"mnu104_cont02/", "页面列表", "Page list"},
    {"mnu104_cont03/mc_All/mc_NameAll", "姓名与等级", "Name and level"},
    {"mnu104_cont03/mc_All/mc_ClassAll", "职业", "Class"},
    {"mnu104_cont03/mc_All/mc_SkillAll", "技能", "Skills"},
    {"mnu104_cont03/mc_All/mc_ArtsAll", "战技", "Arts"},
    {"mnu104_cont03/mc_All/mc_AccessoryAll", "饰品", "Accessories"},
    {"mnu104_cont03/mc_All/mc_GemAll", "宝石", "Gems"},
    {"mnu617_cont01/", "能力值", "Stats"},
    {"mnu105_cont01/mc_ClassAll", "职业选择", "Class selection"},
    {"mnu105_cont01/mc_Hero", "英雄选择", "Hero selection"},
    {"mnu106_cont01/mc_ClassAll", "战技选择", "Arts selection"},
    {"mnu107_cont01/mc_Skill", "技能选择", "Skill selection"},
    {"mnu114_cont01/mc_GroupWorldMap/mc_GroupList", "地区列表", "Region list"},
    {"mnu114_cont01/mc_GroupWorldMap/mc_GroupMap", nullptr, nullptr},
    {"mnu120_cont01/mc_Detail", "殖民地状态", "Colony status"},
    {"mnu120_cont01/mc_LeaderPrf", "领导者", "Leader"},
    {"mnu120_cont01/mc_CommonZoom", "缩放", "Zoom"},
    {"mnu125_cont01/mc_GroupInfo", "任务详情", "Quest details"},
    {"mnu125_cont01/mc_GroupList", "任务列表", "Quest list"},
    {"mnu126_cont01/mc_mnu*", "道具详情", "Item details"},
    {"mnu126_cont01/mc_GroupList", "道具列表", "Item list"},
    {"mnu126_cont01/mc_Category", "道具分类", "Item categories"},
    {"mnu126_cont01/mc_Money", "硬币与金钱", "Coins and gold"},
    {"mnu127_cont01/mc_Party", "队伍成员", "Party members"},
    {"mnu127_cont01/mc_Save*", "存档", "Save files"},
    {"mnu134_cont01/mc_GroupList", "选项列表", "Option list"},
};
const Known* known(const std::string& path) {
    for (const Known& k : kKnown)
        if (k.path == path) return &k;
    return nullptr;
}

// Layouts that are no menu: the HUD (its own parts, and what stands over the world), fades, the menus' moving background.
bool no_menu(const Live& v) {
    if (v.part >= 0) return true;
    for (const char* p : {"mnu00", "mnu3", "mnu4", "mnu609", "mnu615", "mnu623", "mnu70", "mnu_group", "mnu102_bg"})
        if (v.name.starts_with(p)) return true;
    return false;
}

struct Rect {
    float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    bool any() const { return r > l && b > t; }
    float w() const { return r - l; }
    float h() const { return b - t; }
    void add(const Rect& o) { l = std::min(l, o.l); t = std::min(t, o.t); r = std::max(r, o.r); b = std::max(b, o.b); }
    bool backdrop() const { return w() >= 0.8f * hud::kWidth && h() >= 0.9f * hud::kHeight; }
};

// The nodes under a group that are drawn now, with their names.
template <class F> void each_drawn(uint64_t group, const F& fn) {
    const uint64_t owner = at<uint64_t>(group + kRecordsOwnerAt), list = at<uint64_t>(group + kDrawListAt), commands = at<uint64_t>(group + kCommandsAt);
    const uint64_t groups = at<uint64_t>(group + kGroupsAt), rects = at<uint64_t>(group + kRectsAt);
    if (!owner || !nxrt::mem::is_mapped(owner, 0x38) || !list || !commands) return;
    const uint64_t records = at<uint64_t>(owner + kRecordsAt);
    for (uint32_t i = 0; i < 2000 && nxrt::mem::is_mapped(list + 4ull * i, 4); ++i) {
        const uint32_t entry = at<uint32_t>(list + 4ull * i);
        if (entry == 0x7fffffffu) break;
        const uint64_t cmd = commands + 12ull * (entry & 0xfffffffu);
        if (!nxrt::mem::is_mapped(cmd, 12)) break;
        const uint8_t kind = at<uint8_t>(cmd);
        if (kind > 1) continue;   // plain shapes and masks
        const uint64_t rec = records + kRecordSize * at<uint16_t>(cmd + 4);
        if (nxrt::mem::is_mapped(rec, kRecordSize) && ((at<uint16_t>(rec + kRecordFlagsAt) & 1) || at<float>(rec + kRecordAlphaAt) < 0.004f)) continue;
        if (kind == 0) {
            const uint64_t slot = groups + 8ull * at<uint16_t>(cmd + 8);
            if (const uint64_t g = nxrt::mem::is_mapped(slot, 8) ? at<uint64_t>(slot) : 0; is_group(g) && shown(g)) fn(g, group_name(g));
        } else {
            const uint32_t rect = at<uint16_t>(cmd + 6);
            if (!nxrt::mem::is_mapped(rects + kRectSize * rect, 8)) continue;
            for (uint64_t it = at<uint64_t>(rects + kRectSize * rect); it && nxrt::mem::is_mapped(it, 0x18); it = at<uint64_t>(it + 8))
                if (const uint64_t g = at<uint64_t>(it + 0x10); is_node(g) && shown(g)) fn(g, rect_name(group, rect));
        }
    }
}

// The box round the pictures in a node, or round its texts when it has none: a text's bounds are the room it may take, not what it takes. One
// line of text above or below the pictures counts for its height, though (the line of a list that is chosen has a glow and no picture).
constexpr float kOneLine = 64.0f;
void boxes(uint64_t node, int depth, Rect* pictures, std::vector<Rect>* texts) {
    if (depth > kDeepest) return;
    const uint64_t cls = class_of(node);
    if (cls == kGroupClass) return each_drawn(node, [&](uint64_t n, std::string_view) { boxes(n, depth + 1, pictures, texts); });
    if (cls == kMaskClass || cls == kParticleClass || cls == kListClass) return;
    const Rect r{at<float>(node + kLeftAt) * hud::kWidth, at<float>(node + kTopAt) * hud::kHeight, at<float>(node + kRightAt) * hud::kWidth, at<float>(node + kBottomAt) * hud::kHeight};
    if (!r.any()) return;
    if (cls == kTextClass) texts->push_back(r);
    else pictures->add(r);
}
Rect box_of(uint64_t node, int depth) {
    Rect box;
    std::vector<Rect> texts;
    boxes(node, depth, &box, &texts);
    const bool pictures = box.any();
    for (const Rect& t : texts) {
        if (!pictures) box.add(t);
        else if (t.h() <= kOneLine && t.l < box.r && t.r > box.l) { box.t = std::min(box.t, t.t); box.b = std::max(box.b, t.b); }
    }
    return box;
}

struct Piece {
    Rect box;
    std::vector<std::string> paths;
    const Known* name = nullptr;
};

class Page {
public:
    explicit Page(const std::vector<hud::MenuRoot>& saved) : saved_(saved) {}

    void look(const Live& v, uint64_t root) {
        std::vector<Piece> found;
        cut(v, root, v.name + "/", false, 0, &found);
        pieces_.insert(pieces_.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }

    std::vector<hud::MenuPart> parts() {
        // From the top down and from left to right, for the arrows to the next piece.
        std::stable_sort(pieces_.begin(), pieces_.end(), [](const Piece& a, const Piece& b) {
            const int ra = static_cast<int>(a.box.t / 60.0f), rb = static_cast<int>(b.box.t / 60.0f);
            return ra != rb ? ra < rb : a.box.l < b.box.l;
        });
        std::vector<hud::MenuPart> out;
        for (Piece& p : pieces_) {
            hud::MenuPart m;
            m.box = {p.box.l, p.box.t, p.box.w(), p.box.h()};
            m.zh = p.name ? p.name->zh : spoken(p.paths.front());
            m.en = p.name ? p.name->en : spoken(p.paths.front());
            m.paths = std::move(p.paths);
            out.push_back(std::move(m));
        }
        return out;
    }

private:
    const std::vector<hud::MenuRoot>& saved_;
    std::vector<Piece> pieces_;

    bool moved(const Live& v, const std::string& path) const {   // by the player, now or a moment ago
        for (const hud::MenuRoot& r : saved_)
            if (r.path == path) return true;
        for (const Live::Group& g : v.groups)
            if (g.changed && path.size() == v.name.size() + 1 + g.path.size() && path.ends_with(g.path)) return true;
        return false;
    }

    // Does the game itself use the node's transform? Then it moves the node about, and a move by the player would be lost.
    static bool games_own(uint64_t node) {
        const uint64_t user = at<uint64_t>(node + kUserTransformAt);
        return user && nxrt::mem::is_mapped(user, kColourAt + 16) &&
               (at<float>(user + kPositionAt) != 0.0f || at<float>(user + kPositionAt + 4) != 0.0f || at<float>(user + kScaleAt) != 1.0f || at<float>(user + kScaleAt + 4) != 1.0f);
    }

    // `node` as one piece, or as the pieces it is made of when it covers much of the screen and all in it is groups.
    void cut(const Live& v, uint64_t node, const std::string& path, bool hung, int depth, std::vector<Piece>* out) const {
        const Known* name = known(path);
        if (name && !name->en) return;
        Rect box = box_of(node, depth);
        if (!box.any() || box.w() < 2.0f || box.h() < 2.0f || depth > kDeepest) return;
        const bool own_move = moved(v, path);
        struct Child { uint64_t node; std::string path; bool hung; };
        std::vector<Child> groups;
        bool splits = !name && !own_move && is_group(node) && (box.w() > 0.55f * hud::kWidth || box.h() > 0.62f * hud::kHeight);
        if (splits)
            each_drawn(node, [&](uint64_t n, std::string_view child) {
                if (is_group(n)) {
                    // A name from a rectangle: what hangs in it is from another file.
                    const bool from_rect = child.starts_with("rect_");
                    std::string p = path + (path.back() == '/' ? "" : "/") + general(child);
                    if (games_own(n) && !moved(v, p)) splits = false;
                    groups.push_back({n, std::move(p), hung || from_rect});
                } else if (const Rect r = box_of(n, depth + 1); r.any() && !r.backdrop()) {
                    splits = false;
                }
            });
        if (splits && !groups.empty()) {
            std::vector<Piece> found;
            for (const Child& g : groups) cut(v, g.node, g.path, g.hung, depth + 1, &found);
            join(&found);
            out->insert(out->end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
            return;
        }
        if (own_move && !undo(node, hung, &box)) return;
        if (box.backdrop()) return;
        out->push_back({box, {path}, name});
    }

    // The box where it would be without the player's move, the one the game last drew it with.
    static bool undo(uint64_t node, bool hung, Rect* box) {
        Moves m;
        if (hung && !space_of(node, &m)) return false;
        const float s = at<float>(node + kAppliedScaleAt);
        if (!(s > 0.01f)) return false;
        const float x = (1.0f - s) * m.x + m.scale * at<float>(node + kAppliedPositionAt), y = (1.0f - s) * m.y + m.scale * at<float>(node + kAppliedPositionAt + 4);
        *box = {(box->l - x) / s, (box->t - y) / s, (box->r - x) / s, (box->b - y) / s};
        return true;
    }

    static float shared(const Rect& a, const Rect& b) {   // of the smaller one's area
        const float w = std::min(a.r, b.r) - std::max(a.l, b.l), h = std::min(a.b, b.b) - std::max(a.t, b.t);
        return w <= 0.0f || h <= 0.0f ? 0.0f : w * h / std::max(1.0f, std::min(a.w() * a.h(), b.w() * b.h()));
    }
    // Groups of the same general name are one piece (they share their place), and so are groups that lie over each other to a good part.
    static void join(std::vector<Piece>* list) {
        for (size_t i = 0; i < list->size(); ++i)
            for (size_t j = i + 1; j < list->size(); ++j) {
                Piece &a = (*list)[i], &b = (*list)[j];
                const bool same = std::find_first_of(a.paths.begin(), a.paths.end(), b.paths.begin(), b.paths.end()) != a.paths.end();
                const bool named = a.name && b.name;
                const bool one = named ? !std::strcmp(a.name->en, b.name->en) : shared(a.box, b.box) > 0.3f;
                if (!same && !one) continue;
                a.box.add(b.box);
                if (!a.name) a.name = b.name;
                for (std::string& p : b.paths)
                    if (std::find(a.paths.begin(), a.paths.end(), p) == a.paths.end()) a.paths.push_back(std::move(p));
                list->erase(list->begin() + static_cast<std::ptrdiff_t>(j));
                i = static_cast<size_t>(-1);   // from the start again: the box has grown
                break;
            }
    }

    // "mnu134_cont01/mc_GroupItem/mc_ListAll" -> "Group item, list": a name for a piece that has none here.
    static std::string spoken(const std::string& path) {
        std::vector<std::string> words;
        size_t from = 0;
        while (from < path.size()) {
            size_t to = path.find('/', from);
            if (to == std::string::npos) to = path.size();
            std::string s = path.substr(from, to - from);
            from = to + 1;
            for (const char* p : {"mc_", "rect_"})
                if (s.starts_with(p)) s.erase(0, std::strlen(p));
            if (s.ends_with("All") && s.size() > 3) s.erase(s.size() - 3);
            std::string w;
            for (size_t i = 0; i < s.size(); ++i) {
                const char c = s[i];
                if (c == '*' || c == '_') { if (!w.empty() && w.back() != ' ') w += ' '; continue; }
                if (i && std::isupper(static_cast<unsigned char>(c)) && !std::isupper(static_cast<unsigned char>(s[i - 1])) && !w.empty() && w.back() != ' ') w += ' ';
                w += w.empty() ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            while (!w.empty() && w.back() == ' ') w.pop_back();
            if (!w.empty() && w != "Top" && w != "All") words.push_back(w);
        }
        if (words.size() > 1) words.erase(words.begin());   // the file's name says nothing to a player, unless there is no other
        return words.empty() ? "Panel" : words.back();
    }
};
}  // namespace

bool xc3_hud_group_drawn(const xc3ui::Live& v, const char* name) {
    const uint64_t root = at<uint64_t>(v.layout + kRootAt);
    bool drawn = false;
    if (is_group(root)) each_drawn(root, [&](uint64_t, std::string_view n) { drawn |= n == name; });
    return drawn;
}

void xc3_hud_each_group(uint64_t root, const std::function<void(uint64_t group, std::string_view name)>& fn) {
    if (!is_group(root)) return;
    const uint64_t groups = at<uint64_t>(root + kGroupsAt);
    const uint32_t n = groups ? at<uint32_t>(root + kGroupCountAt) : 0;
    for (uint32_t i = 0; i < n && nxrt::mem::is_mapped(groups + 8ull * i, 8); ++i)
        if (const uint64_t g = at<uint64_t>(groups + 8ull * i); is_group(g)) fn(g, group_name(g));
}

void xc3_hud_menus_tick(Ctx* c, bool quarter, std::vector<xc3ui::Live>& live) {
    static std::vector<hud::MenuRoot> saved;
    static uint64_t version = 0;
    if (const uint64_t now = hud::menu_roots(nullptr); now != version) version = hud::menu_roots(&saved);
    for (Live& v : live) place_groups(c, v, saved, version);

    static bool was_editing = false;
    const bool editing = hud::editing(), look = editing && (quarter || !was_editing) && !hud::menu_changing();
    if (!quarter && !look) return;
    if (was_editing && !editing) hud::set_menu_parts({});
    was_editing = editing;
    bool open = false;
    Page page(saved);
    for (const Live& v : live) {
        if (no_menu(v)) continue;
        const uint64_t root = at<uint64_t>(v.layout + kRootAt);
        if (!is_group(root) || !shown(root) || at<uint64_t>(root + kParentAt)) continue;
        open = true;
        if (look) page.look(v, root);
    }
    hud::set_menu(open);
    if (look) hud::set_menu_parts(page.parts());
}
