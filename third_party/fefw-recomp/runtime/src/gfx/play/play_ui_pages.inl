// SPDX-License-Identifier: GPL-3.0-or-later
// The pages of the side panel (play_panel.h). Included by play_ui.cpp, inside its unnamed namespace: the settings are the cards of its
// tabs, collected as rows (Collect), and this file says which page each one is on and what happens when it is used. A setting that is on
// no list below still shows: at the end of its tab's page.

#include "play_ui_text.inl"

namespace pages {

using panel::Action;
using panel::Item;

enum Page_ : int {
    kHome, kDisplay, kGraphics, kWorld, kHud, kSound, kControls, kGame, kOverlay, kIris, kCheats, kReport, kRailPages,
    kSearch = kRailPages, kChanged, kHdr, kColour, kAdvanced, kKeys, kSticks, kPages
};
struct PageInfo {
    const char *zh, *en, *icon;
    int up;                             // the page B goes back to
};
constexpr PageInfo kInfo[kPages] = {
    {"首页", "Home", "M3.5 11.5L12 4l8.5 7.5M6 10v10h12V10M10 20v-6h4v6", -1},
    {"显示", "Display", "R 3 4 18 12|M9 20h6M12 16v4", -1},
    {"画质", "Graphics", "M4 7h9M17 7h3M4 12h3M11 12h9M4 17h11M19 17h1|O 15 7 2|O 9 12 2|O 17 17 2", -1},
    {"世界", "World", "M2 19l7-12 4 6 2-3 7 9z|O 17 5.5 2", -1},
    {"HUD", "HUD", "R 3 4 18 16|M6 8h5M6 11h3|O 17 8.5 1.8|M14 16h4M16 14v4", -1},
    {"声音", "Sound", "M4 9.5v5h4l5 4v-13l-5 4zM16 9c1.6 1.7 1.6 4.3 0 6M18.5 6.5c3 3.2 3 7.8 0 11", -1},
    {"控制", "Controls", "M7 7H17C20 7 21 10 21.5 14C22 18 19.5 19 17 16H7C4.5 19 2 18 2.5 14C3 10 4 7 7 7ZM8 10v4M6 12h4|O 16 12 1", -1},
    {"玩法", "Game", "M5 19L17 7l3-3-1 5L8 20M5 15l4 4", -1},
    {"界面", "Overlay", "A 12 14.13 8.5 160.3 379.7|M12 15l4-6", -1},
    {"Iris", "Iris", "M2.5 12C5 7.5 8.3 5.5 12 5.5C15.7 5.5 19 7.5 21.5 12C19 16.5 15.7 18.5 12 18.5C8.3 18.5 5 16.5 2.5 12Z|O 12 12 3", -1},
    {"金手指", "Cheats", "M12 3l2.6 5.8 6.4.7-4.8 4.2 1.4 6.3L12 16.8 6.4 20l1.4-6.3L3 9.5l6.4-.7z", -1},
    {"报告", "Report", "M5 21V4M5 5h13l-3 4 3 4H5", -1},
    {"查找设置", "Find a setting", "", kHome},
    {"与默认不同的设置", "Changed settings", "", kHome},
    {"HDR", "HDR", "", kGraphics},
    {"画面色调", "Colour", "", kGraphics},
    {"高级画质", "Advanced graphics", "", kGraphics},
    {"按键绑定", "Key bindings", "", kControls},
    {"摇杆", "Sticks", "", kControls},
};
const char* title(int page) { return tr(kInfo[page].zh, kInfo[page].en); }

// What is on a page and in which order. id nullptr: a heading.
struct Entry {
    int page;
    const char *id, *zh, *en;
};
constexpr Entry kEntries[] = {
    {kDisplay, nullptr, "画面与窗口", "Picture & window"},
    {kDisplay, "out_res"}, {kDisplay, "uw_mode"}, {kDisplay, "wmode"}, {kDisplay, "mon"}, {kDisplay, "wsize"}, {kDisplay, "use_cur_sz"}, {kDisplay, "keep_ar"},
    {kDisplay, nullptr, "帧率", "Frame rate"},
    {kDisplay, "fps_cap"}, {kDisplay, "vsync"}, {kDisplay, "vrr_cap"},
    {kDisplay, nullptr, "低延迟", "Low latency"},
    {kDisplay, "lat_mode"}, {kDisplay, "lat_ahead"},

    {kGraphics, nullptr, "清晰度与速度", "Sharpness & speed"},
    {kGraphics, "dlss_up"}, {kGraphics, "game_res"}, {kGraphics, "dlss_preset"}, {kGraphics, "dlss_sharp"}, {kGraphics, "frame_gen"}, {kGraphics, "scene_scaling"}, {kGraphics, "aniso"},
    {kGraphics, nullptr, "颜色", "Colour"},
    {kGraphics, "go:hdr"}, {kGraphics, "go:colour"},
    {kGraphics, nullptr, "更多", "More"},
    {kGraphics, "go:advanced"},

    {kHdr, "hdr_mode"}, {kHdr, "hdr_style"}, {kHdr, "hdr_boost"}, {kHdr, "hdr_peak"}, {kHdr, "hdr_paper"}, {kHdr, "hdr_ui"}, {kHdr, "hdr_deband"}, {kHdr, "hdr_fmt"}, {kHdr, "hdr_pattern"},

    {kColour, "pic_neutral"}, {kColour, "pic_vivid"}, {kColour, "pic_con"}, {kColour, "pic_sat"}, {kColour, "pic_blk"}, {kColour, "pic_gam"},

    {kAdvanced, nullptr, "渲染", "Rendering"},
    {kAdvanced, "op_mode"}, {kAdvanced, "lod_bias"}, {kAdvanced, "astc"}, {kAdvanced, "prewarm"}, {kAdvanced, "fast_vram"}, {kAdvanced, "mirror_cap"}, {kAdvanced, "cpu_assist"}, {kAdvanced, "barriers"}, {kAdvanced, "hwdec"},
    {kAdvanced, nullptr, "窗口锐化", "Sharpening for the window"},
    {kAdvanced, "up_mode"}, {kAdvanced, "up_sharp"},

    {kWorld, nullptr, "显示距离", "Draw distance"},
    {kWorld, "grass"}, {kWorld, "grass_dense"}, {kWorld, "scenery_distance"}, {kWorld, "field_model_distance"}, {kWorld, "far_animation"}, {kWorld, "pickup"},
    {kWorld, nullptr, "阴影", "Shadows"},
    {kWorld, "shadow_quality"}, {kWorld, "shadow_distance"},
    {kWorld, nullptr, "镜头", "Camera"},
    {kWorld, "fov"},

    {kHud, nullptr, "布局", "Layout"},
    {kHud, "hud_edit"}, {kHud, "hud_custom"},
    {kHud, nullptr, "大小与位置", "Size & place"},
    {kHud, "combat_ui_scale"}, {kHud, "combat_ui_left"}, {kHud, "combat_ui_right"}, {kHud, "field_ui_left"}, {kHud, "field_ui_right"},
    {kHud, nullptr, "超宽屏", "Ultrawide"},
    {kHud, "uw_hud"}, {kHud, "arts_palette"},

    {kControls, nullptr, "按键", "Buttons"},
    {kControls, "go:keys"}, {kControls, "prompt_style"}, {kControls, "btn_layout"}, {kControls, "combat_buttons"}, {kControls, "confirm_a"},
    {kControls, nullptr, "镜头", "Camera"},
    {kControls, "look_s"}, {kControls, "pad_invy"}, {kControls, "mouse_cap"}, {kControls, "mouse_scale"},
    {kControls, nullptr, "震动", "Rumble"},
    {kControls, "rumble"}, {kControls, "rumble_s"}, {kControls, "hd_rumble"},
    {kControls, nullptr, "摇杆", "Sticks"},
    {kControls, "go:sticks"},

    {kSticks, nullptr, "范围", "Range"},
    {kSticks, "ls_dz"}, {kSticks, "ls_max"}, {kSticks, "rs_dz"},
    {kSticks, nullptr, "中位", "Centre"},
    {kSticks, "ls_cal_set"}, {kSticks, "ls_cal_x"}, {kSticks, "ls_cal_y"}, {kSticks, "rs_cal_set"}, {kSticks, "rs_cal_x"}, {kSticks, "rs_cal_y"},
};
constexpr int kTabPage[] = {kDisplay, kAdvanced, kSound, kControls, kGame, kOverlay, kIris, kCheats};   // for the rest of each tab

// Choices that go from less to more, so that the line up to the chosen one is filled.
constexpr const char* kScales[] = {"out_res", "aniso", "grass", "grass_dense", "scenery_distance", "field_model_distance", "pickup", "shadow_distance", "shadow_quality", "fov", "fps_detail",
                                   "reward_exp", "reward_class_exp", "reward_class_unlock", "reward_gold", "meal_duration", "support_radius", "arts_fill", "talent_arts_fill", "chain_gauge_fill", "move_speed", "item_amount",
                                   "pickup_reach", "affinity_points", "vault_hero_hp", "vault_target_hp", "vault_build_points", "iris_retention"};
// Not settings of how the game looks or plays, or gone with the menu: "Changed settings" leaves them out.
constexpr const char* kNoDefault[] = {"menu_lang", "f1_menu", "hdr_pattern", "cheats_on", "graphics_preset", "mon", "adev"};

struct PresetText {
    const char *id, *sub_zh, *sub_en, *zh, *en;
};
constexpr PresetText kPresets[] = {
    {"low", "3D 画面 50%", "3D at 50%", "最快。3D 画面以一半分辨率渲染，并关闭较耗性能的画面选项。", "The fastest: the 3D picture is drawn at half the resolution and the costly extras are off."},
    {"medium", "3D 画面 67%", "3D at 67%", "速度与清晰度的平衡。", "A balance of speed and sharpness."},
    {"high", "全尺寸 3D", "Full size 3D", "3D 画面以全分辨率渲染。", "The 3D picture is drawn at the full resolution."},
    {"ultra", "更远的视野", "Far views", "全分辨率，并在更远处显示草丛、景物和阴影。需要较快的电脑。", "Full resolution, with grass, scenery and shadows further away. Needs a fast PC."},
    {"steam_deck", "720p，30 FPS", "720p, 30 FPS", "1280 x 720、16:10、掌机画面与 30 FPS，适合 Steam Deck。", "1280 x 720 at 16:10, handheld graphics and 30 FPS, for the Steam Deck."},
    {"steam_machine", "FSR，60 FPS", "FSR, 60 FPS", "AMD FSR 质量模式与 60 FPS，适合 Steam Machine。分辨率不变。", "AMD FSR in its Quality mode and 60 FPS, for the Steam Machine. Your resolution stays."},
};

struct Base {                           // a restart setting as it was when the game started
    int idx = -1;
    size_t n = 0;
    float pos = 0.0f;
    std::string value;
};

struct State {
    bool open = false;
    UiHost* host = nullptr;
    int page = kHome;
    bool zh = false;
    std::vector<Got> rows;
    std::map<std::string, size_t> at;                                     // id: its place in rows
    std::vector<std::pair<std::string, std::string>> notes;
    std::map<std::string, Got> defaults;
    std::map<std::string, Base> base;
    bool have_base = false;
    double next_collect = 0.0, apply_at = 0.0;
    panel::View view;
    bool rebuild = true;
    std::string dialog;                 // the open question
    std::string query;
    std::vector<std::pair<int, std::string>> changed;                     // "Changed settings" as it was when it was opened
    std::string toast;
    bool toast_warn = false;
    double toast_until = 0.0, toast_at = 0.0;
    std::string toast_focus;            // what had the focus then: moving on takes an ordinary one away
    std::string slide;                  // a slider that is being dragged: its card gets the value a few times a second
    float slide_t = 0.0f;
    double slide_at = 0.0;
    bool report_shown = false;
};
State s;
std::atomic<bool> g_typing{false};

template <size_t N>
bool one_of(const char* const (&list)[N], const std::string& id) {
    for (const char* k : list)
        if (id == k) return true;
    return false;
}

const Got* find(const std::string& id) {
    const auto i = s.at.find(id);
    return i == s.at.end() ? nullptr : &s.rows[i->second];
}

int page_of(const Got& g) {
    for (const Entry& e : kEntries)
        if (e.id && g.row.id == e.id) return e.page;
    return kTabPage[std::clamp(g.tab, 0, 7)];
}

void say(const std::string& text, bool warn = false) {
    s.toast = text;
    s.toast_warn = warn;
    s.toast_at = ImGui::GetTime();
    s.toast_focus = panel::focused();
    s.toast_until = ImGui::GetTime() + (warn ? 7.0 : 3.5);
}

// ---- collecting ----

void run_tab(UiHost& host, const LiveStatus& live, Page& p, int tab) {
    g_col.tab = tab;
    g_col.group.clear();
    switch (tab) {
        case 0: tab_display(live, p, 0.0f); break;
        case 1: tab_graphics(host, live, p, 0.0f); break;
        case 2: tab_audio(live, p, 0.0f); break;
        case 3: tab_controls(host, live, p, 0.0f); break;
        case 4: tab_gameplay(live, p, 0.0f); break;
        case 5: tab_overlay(host, live, p, 0.0f); break;
        case 6: tab_iris(live, p, 0.0f); break;
        case 7: if (cheats_on()) tab_cheats(live, p, 0.0f); break;
        default: break;
    }
}

Collect run_all(UiHost& host, const LiveStatus& live, Page& p, bool defaults) {
    g_col = {};
    g_col.on = true;
    g_col.defaults = defaults;
    for (int t = 0; t < 8; ++t) run_tab(host, live, p, t);
    return std::exchange(g_col, Collect{});
}

void collect_defaults(UiHost& host, const LiveStatus& live, const Page& p) {
    s.defaults.clear();
    for (int pass = 0; pass < 3; ++pass) {      // the second and third for the settings that show with one choice of another only
        Page q;
        q.edit = host.factory();
        q.monitors = p.monitors;
        q.monitors_at = ImGui::GetTime();
        if (pass) {
            q.edit.game3d.upscaler = pass == 1 ? "fsr" : "dlss";
            q.edit.extras.upscale.mode = extras::UpscaleMode::Fsr1;
            q.edit.extras.hdr.style = extras::HdrStyle::Vivid;
        }
        for (Got& g : run_all(host, live, q, true).rows)
            if (const std::string id = g.row.id; !s.defaults.count(id)) s.defaults.emplace(id, std::move(g));
    }
}

int default_index(const Got& g) {               // among the choices it has now, -1: not there
    const auto d = s.defaults.find(g.row.id);
    if (d == s.defaults.end() || d->second.info.idx < 0 || d->second.info.idx >= static_cast<int>(d->second.info.names.size())) return -1;
    const std::string& name = d->second.info.names[static_cast<size_t>(d->second.info.idx)];
    for (size_t i = 0; i < g.info.names.size(); ++i)
        if (g.info.names[i] == name) return static_cast<int>(i);
    return -1;
}

Base base_of(const Got& g) { return {g.info.idx, g.info.names.size(), g.row.pos, g.row.value}; }
bool same(const Base& a, const Base& b) { return a.n == b.n && a.n ? a.idx == b.idx : a.n || b.n ? a.value == b.value : std::fabs(a.pos - b.pos) < 1e-4f; }

std::string tidy_group(std::string t, int tab) {
    if (tab == 7) return t;                     // a mod's name
    for (const char* cut : {" (", "（", " （"})
        if (const size_t p = t.find(cut); p != std::string::npos && p > 0) t.resize(p);
    for (size_t i = t.find(' '); i != std::string::npos; i = t.find(' ', i + 1)) {      // "Game Music": as this panel writes its headings
        const auto up = [&](size_t k) { return k < t.size() && t[k] >= 'A' && t[k] <= 'Z'; };
        if (up(i + 1) && !up(i + 2) && t.compare(i + 1, 4, "Iris") != 0) t[i + 1] = static_cast<char>(t[i + 1] + 32);
    }
    return t;
}
// "Window size (windowed mode only)": the help says the rest, and the value needs the room.
std::string tidy_label(std::string t, int tab) {
    if (tab == 7 || t.empty() || t.back() != ')') return t;
    if (const size_t p = t.rfind(" ("); p != std::string::npos && p > 0 && t.size() - p > 6) t.resize(p);
    return t;
}
std::string tidy_help(const std::string& id, std::string t) {
    for (const HelpText& h : kHelp)
        if (id == h.id) return tr(h.zh, h.en);
    for (const char* cut : kSaidElsewhere)
        for (size_t p = t.find(cut); p != std::string::npos; p = t.find(cut)) t.erase(p, std::strlen(cut));
    while (!t.empty() && (t.back() == ' ' || t.back() == '\n')) t.pop_back();
    return t;
}

float menu_share(const char* key, float def, float lo, float hi) {        // [xc3] f1_menu_size, f1_menu_background
    const double v = config_get_double("xc3", key, def);
    return std::isfinite(v) ? static_cast<float>(std::clamp<double>(v, lo, hi)) : def;
}

// Reads every setting again. `first`: what is in force now is what the game started with.
void collect(UiHost& host, Page& p) {
    const LiveStatus live = host.status();
    if (!p.dirty && !host.capturing() && p.rebind < 0) p.edit = host.settings();     // changed elsewhere: Alt+Enter, F10
    if (s.defaults.empty()) collect_defaults(host, live, p);
    Collect c = run_all(host, live, p, false);
    s.rows = std::move(c.rows);
    s.notes = std::move(c.notes);
    s.at.clear();
    for (size_t i = 0; i < s.rows.size(); ++i) {
        Got& g = s.rows[i];
        panel::Row& r = g.row;
        const std::string& id = r.id;
        s.at.emplace(id, i);
        r.group = tidy_group(r.group, g.tab);
        r.label = tidy_label(r.label, g.tab);
        for (size_t q = r.value.find("  "); q != std::string::npos; q = r.value.find("  ", q)) r.value.erase(q, 1);
        r.help = tidy_help(id, r.help);
        r.scale = one_of(kScales, id);
        if (const auto d = s.defaults.find(id); d != s.defaults.end() && !one_of(kNoDefault, id)) {
            if (r.slider) {
                r.def_pos = d->second.row.pos;
                const double step = g.info.hi > g.info.lo ? g.info.step / (g.info.hi - g.info.lo) : 1.0;
                r.changed = std::fabs(static_cast<double>(r.def_pos - r.pos)) > step * 0.01;
            } else if (const int n = default_index(g); n >= 0) {
                r.changed = n != r.idx;
            }
        }
        // what waits for the next start
        if (!s.have_base) s.base.emplace(id, base_of(g));
        const auto b = s.base.find(id);
        if (b == s.base.end()) continue;
        if (r.restart && !r.button) r.waiting = !same(b->second, base_of(g));
        if (id == "fps_cap") {
            const auto lifted = [](const std::string& v) { const int n = std::atoi(v.c_str()); return n == 0 || n > 60; };
            r.waiting = lifted(r.value) && !lifted(b->second.value);
        }
        if (id == "dlss_up") r.waiting = p.edit.game3d.upscaler == "dlss" && !extras::temporal_dlss_started() && extras::temporal_dlss_available();
    }
    s.have_base = true;
    for (const auto& [id, text] : s.notes) {
        const auto i = s.at.find(id);
        if (i == s.at.end() || id == "cheat_0") continue;
        std::string t = text;
        for (const char* cut : {" (output resolution", "（输出分辨率见"})
            if (const size_t q = t.find(cut); q != std::string::npos) t.resize(q);
        std::string& note = s.rows[i->second].row.note;
        note += (note.empty() ? "" : "\n") + t;
    }
    if (const auto i = s.at.find("f1_menu_size"); i != s.at.end()) {
        const ImVec2 d = ImGui::GetIO().DisplaySize;
        const float size = menu_share("f1_menu_size", 1.0f, panel::kSizeMin, panel::kSizeMax), want = panel::unit_for(d, 1.0f) * size, u = panel::unit_for(d, size, g_zh);
        if (u > want * 1.001f) s.rows[i->second].row.note = tr("在这个窗口中已是仍可阅读的最小尺寸。", "As small as it stays readable in this window.");
        else if (u < want * 0.999f) s.rows[i->second].row.note = tr("在这个窗口中已是最大尺寸。", "As large as fits this window.");
    }
    s.next_collect = ImGui::GetTime() + 0.1;
    s.rebuild = true;
}

// The first opening of either menu: remembers what the game started with, for "needs a restart".
void first_look(UiHost& host) {
    Page& p = settings_page();
    if (!p.loaded) {
        p.edit = host.settings();
        g_zh = p.edit.fps.menu_lang != "en";
        refresh_out_text(p);
        p.loaded = true;
    }
    refresh_cheats();
    collect(host, p);
}

// ---- using a setting ----

void use(UiHost& host, Page& p, const std::string& id, int code, bool fast = false, double set_to = 0.0) {
    const Got* g = find(id);
    if (!g || g->row.disabled) return;
    const int tab = g->tab;
    const bool button = g->row.button, live = g->row.live || g->row.slider;
    p.notice.clear();
    g_col = {};
    g_col.on = true;
    g_col.act = id;
    g_col.code = code;
    g_col.fast = fast;
    g_col.set_to = set_to;
    run_tab(host, host.status(), p, tab);
    g_col = {};
    g_pane.held = false;
    if (!p.notice.empty() && (p.notice_warn || button)) say(p.notice, p.notice_warn);
    p.notice.clear();
    if (p.dirty) {                      // steps through a list are saved once it rests, so that no window mode or screen on the way is tried
        const double now = ImGui::GetTime();
        if (!live) s.apply_at = now + 0.45;
        else if (s.apply_at <= now) s.apply_at = now + 0.12;
    }
    s.next_collect = 0.0;
}

double slider_value(const Got& g, float t) {
    const CardInfo& i = g.info;
    double v = i.lo + static_cast<double>(t) * (i.hi - i.lo);
    if (i.step > 0.0) v = i.lo + std::round((v - i.lo) / i.step) * i.step;
    if (i.min_nonzero > 0) v = v < i.min_nonzero * 0.5 ? 0.0 : std::max<double>(v, i.min_nonzero);
    return std::clamp(v, std::min(i.lo, 0.0), i.hi);
}

void put_back(UiHost& host, Page& p, const std::string& id) {
    const Got* g = find(id);
    if (!g || !g->row.changed) return;
    if (g->row.slider) {
        use(host, p, id, kSetTo, false, s.defaults.at(id).info.val);
    } else if (const int n = default_index(*g); n >= 0) {
        use(host, p, id, kPick + n);
    }
}

void save(UiHost& host, Page& p) {      // [controls.ini]; nxrt.ini is written by the cards themselves
    p.edit.fps = host.settings().fps;
    sanitize(p.edit);
    host.apply(p.edit);
    p.dirty = false;
    s.apply_at = 0.0;
}

// ---- the pages ----

Item heading(const std::string& text, const std::string& right = {}) {
    Item i;
    i.kind = Item::Kind::Heading;
    i.text = text;
    i.right = right;
    return i;
}
Item words(const std::string& text) {
    Item i;
    i.kind = Item::Kind::Text;
    i.text = text;
    return i;
}
Item button(const std::string& id, const std::string& label, const std::string& value, const std::string& help) {
    Item i;
    i.id = i.row.id = id;
    i.row.label = label;
    i.row.value = value;
    i.row.help = help;
    i.row.button = true;
    return i;
}
Item setting(const Got& g) {
    Item i;
    i.id = g.row.id;
    i.row = g.row;
    return i;
}

int count_changed(int page = -1) {
    int n = 0;
    for (const Got& g : s.rows) n += g.row.changed && (page < 0 || page_of(g) == page) ? 1 : 0;
    return n;
}

Item link(const std::string& id) {
    if (id == "go:hdr") {
        const Got* m = find("hdr_mode");
        return button(id, "HDR", m ? m->row.value : "", tr("HDR 的开关、亮度与测试图。", "HDR on or off, its brightness and its test pictures."));
    }
    if (id == "go:colour")
        return button(id, title(kColour), count_changed(kColour) ? tr("自定义", "Your own") : tr("游戏原本", "The game's own"), tr("对比度、饱和度、黑位与伽马。", "Contrast, saturation, black level and gamma."));
    if (id == "go:advanced") return button(id, title(kAdvanced), "", tr("贴图转换、着色器、显存与视频解码。", "Texture conversion, shaders, video memory and film decoding."));
    if (id == "go:keys") return button(id, title(kKeys), "", tr("键盘与鼠标的按键，以及直接打开游戏页面的快捷键。", "What the keyboard and mouse do, and keys that open the game's pages at once."));
    return button(id, title(kSticks), "", tr("查看摇杆与按键的状态，设置死区与中位。", "See what the sticks and buttons report, and set dead zones and the centre."));
}
int link_page(const std::string& id) {
    return id == "go:hdr" ? kHdr : id == "go:colour" ? kColour : id == "go:advanced" ? kAdvanced : id == "go:keys" ? kKeys : id == "go:sticks" ? kSticks : id == "go:search" ? kSearch : id == "go:changed" ? kChanged : -1;
}

void add_listed(std::vector<Item>& v, int page) {
    const Entry* head = nullptr;
    for (const Entry& e : kEntries) {
        if (e.page != page) continue;
        if (!e.id) { head = &e; continue; }
        const bool go = !std::strncmp(e.id, "go:", 3);
        const Got* g = go ? nullptr : find(e.id);
        if (!go && !g) continue;
        if (head) v.push_back(heading(tr(head->zh, head->en)));
        head = nullptr;
        v.push_back(go ? link(e.id) : setting(*g));
    }
    std::string group;                  // and what is on no list, under its own headings
    for (const Got& g : s.rows) {
        if (page_of(g) != page) continue;
        bool listed = false;
        for (const Entry& e : kEntries) listed |= e.id && g.row.id == e.id;
        if (listed) continue;
        if (g.row.group != group && g.row.group != g.row.label && g.row.group != title(page)) v.push_back(heading(g.row.group));
        group = g.row.group;
        if (g.row.id == "cheat_0")
            for (const auto& [id, text] : s.notes)
                if (id == g.row.id) v.push_back(words(text));
        v.push_back(setting(g));
    }
}

const PresetText* preset_text(const std::string& id) {
    for (const PresetText& t : kPresets)
        if (id == t.id) return &t;
    return nullptr;
}

void build_home(std::vector<Item>& v, bool can_restart) {
    const std::string cur = graphics_preset_current();
    const bool custom = !graphics_preset_find(cur.c_str());
    v.push_back(heading(tr("画质预设", "Graphics presets"), custom ? tr("当前为自定义", "Now: your own") : ""));
    Item t;
    t.kind = Item::Kind::Tiles;
    t.id = "presets";
    for (size_t i = 0; i < graphics_preset_count(); ++i) {
        const GraphicsPreset* g = graphics_preset_at(i);
        const PresetText* x = preset_text(g->id);
        t.tiles.push_back({g->id, g->label, x ? tr(x->sub_zh, x->sub_en) : "", x ? tr(x->zh, x->en) : "", cur == g->id});
    }
    v.push_back(std::move(t));
    v.push_back(heading(tr("常用设置", "Everyday settings")));
    for (const char* id : {"out_res", "fps_cap", "dlss_up", "wmode", "vol", "prompt_style", "fps_show", "hud_edit"})
        if (const Got* g = find(id)) v.push_back(setting(*g));
    v.push_back(heading(tr("全部设置", "All settings")));
    v.push_back(button("go:search", title(kSearch), "", tr("按名称查找设置，也可以在一页中浏览全部设置。", "Type part of a name, or look through every setting on one page.")));
    const int n = count_changed();
    v.push_back(button("go:changed", title(kChanged), std::to_string(n), tr("查看与默认值不同的设置，并可逐项或全部恢复。", "Everything that is not on its default, with a way back for each or for all.")));
    if (can_restart)
        v.push_back(button("restart_ask", tr("重新启动游戏", "Restart the game"), "", tr("让启动器或模组中的更改生效。会先询问。", "For changes to mods, or in the launcher. It asks first.")));
    v.push_back(button("old_menu", tr("使用旧菜单", "Use the old menu"), "", tr("换回之前的设置窗口，设置相同。窗口上方的“新菜单”可返回此处。", "Back to the settings window as it was before, with the same settings. Its New menu button leads here again.")));
}

std::string lower(const std::string& t) {
    std::string r = t;
    for (char& c : r) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return r;
}

void build_search(std::vector<Item>& v) {
    Item q;
    q.kind = Item::Kind::Search;
    q.id = "query";
    q.text = s.query;
    q.right = tr("输入名称的一部分", "Type part of a name");
    v.push_back(std::move(q));
    std::vector<std::string> parts;
    for (size_t i = 0; i < s.query.size();) {
        const size_t e = std::min(s.query.find(' ', i), s.query.size());
        if (e > i) parts.push_back(lower(s.query.substr(i, e - i)));
        i = e + 1;
    }
    const auto hit = [&](const Got& g, bool deep) {
        std::string t = lower(g.row.label + " " + g.row.group + " " + title(page_of(g)));
        if (deep) {
            t += " " + lower(g.row.help);
            for (const std::string& n : g.info.names) t += " " + lower(n);
        }
        for (const std::string& p : parts)
            if (t.find(p) == std::string::npos) return false;
        return true;
    };
    bool deep = !parts.empty();         // the explanations and the choices count only when no name fits
    for (const Got& g : s.rows)
        if (deep && hit(g, false)) deep = false;
    static constexpr int kOrder[] = {kDisplay, kGraphics, kHdr, kColour, kAdvanced, kWorld, kHud, kSound, kControls, kSticks, kGame, kOverlay, kIris, kCheats};
    bool any = false;
    for (const int page : kOrder) {
        bool head = false;
        for (const Got& g : s.rows) {
            if (page_of(g) != page || !hit(g, deep)) continue;
            if (!head) v.push_back(heading(title(page)));
            head = any = true;
            v.push_back(setting(g));
        }
    }
    if (!any) v.push_back(words(tr("没有找到。请换一个词。", "Nothing found. Try another word.")));
}

void note_changed() {
    s.changed.clear();
    for (int page = 0; page < kPages; ++page)
        for (const Got& g : s.rows)
            if (g.row.changed && page_of(g) == page) s.changed.emplace_back(page, g.row.id);
}

void build_changed(std::vector<Item>& v) {
    int last = -1, left = 0;
    for (const auto& [page, id] : s.changed) {
        const Got* g = find(id);
        if (!g) continue;
        if (page != last) v.push_back(heading(title(page)));
        last = page;
        left += g->row.changed ? 1 : 0;
        v.push_back(setting(*g));
    }
    if (last < 0) {
        v.push_back(words(tr("所有设置都是默认值。", "Every setting is on its default.")));
        return;
    }
    v.push_back(heading(tr("全部", "All of them")));
    Item all = button("put_all_back", tr("全部恢复默认", "Put all back"), std::to_string(left), tr("按键绑定与 HUD 布局保持不变。", "Key bindings and your HUD layout stay."));
    all.row.disabled = left == 0;
    v.push_back(std::move(all));
}

void build_keys(std::vector<Item>& v, UiHost& host, const Page& p) {
    v.push_back(words(tr("选择一个按键可重新绑定，+ 增加一个按键。鼠标灵敏度在「控制」页。", "Pick a key to change it, + adds one. A key does one thing only: what it did before loses it.")));
    std::vector<Act> acts = bindable_acts();
    bool pages_started = false, first = true;
    for (Act a : acts) {
        if (first && !is_page_act(a)) v.push_back(heading(tr("游戏", "In the game")));
        first = false;
        if (is_page_act(a) && !pages_started) {
            pages_started = true;
            v.push_back(heading(tr("快捷键：直接打开页面", "Straight to a page")));
            v.push_back(words(shortcuts_note()));
        }
        Item i;
        i.kind = Item::Kind::Keys;
        i.id = "key:" + std::to_string(static_cast<int>(a));
        i.row.id = i.id;
        i.row.label = act_label(a);
        for (const int row : bindings_of(p, a)) {
            if (row == p.rebind && host.capturing()) i.listening = static_cast<int>(i.keys.size());
            i.keys.push_back(pretty_input(p.edit.bindings[static_cast<size_t>(row)].in));
        }
        if (i.listening < 0 && host.capturing() && p.rebind >= 0 && p.rebind < static_cast<int>(p.edit.bindings.size())) {
            const Binding& b = p.edit.bindings[static_cast<size_t>(p.rebind)];
            if (b.act == a && b.in.kind == InKind::None) i.listening = static_cast<int>(i.keys.size());
        }
        v.push_back(std::move(i));
    }
    v.push_back(heading(tr("全部", "All of them")));
    v.push_back(button("keys_back", tr("恢复默认按键", "Reset keys"), "", tr("所有按键恢复为默认绑定。", "Puts every key back to what it does by default.")));
}

void build_sticks(std::vector<Item>& v, UiHost& host, const Page& p) {
    const LivePadConfig c = live_pad_config();
    const LiveStatus live = host.status();
    Item i;
    i.kind = Item::Kind::Sticks;
    i.id = "sticks";
    const auto unit = [](int n) { return static_cast<float>(n) / 32767.0f; };
    i.sticks.push_back({tr("左", "Left"), c.raw_ls_x, c.raw_ls_y, unit(p.edit.pad.ls_center_x), unit(p.edit.pad.ls_center_y)});
    i.sticks.push_back({tr("右", "Right"), c.raw_rs_x, c.raw_rs_y, unit(p.edit.pad.rs_center_x), unit(p.edit.pad.rs_center_y)});
    for (const SwitchButton& b : kSwitchButtons) i.lights.emplace_back(b.name, (live.out.buttons & hid::btn(b.bit)) != 0);
    v.push_back(std::move(i));
    add_listed(v, kSticks);
}

void build(UiHost& host, const Page& p) {
    panel::View& v = s.view;
    v.items.clear();
    v.page = s.page;
    v.sub = kInfo[s.page].up >= 0;
    v.rail_on = v.sub ? kInfo[s.page].up : s.page;
    v.title = title(s.page);
    v.own = s.page == kReport;
    v.zh = g_zh;
    v.lang = g_zh ? "EN" : can_draw_chinese() ? "中文" : "";
    v.other = v.sub ? "" : tr("旧菜单", "Old menu");        // the long titles are on the pages below another one
    v.rail.clear();
    for (int i = 0; i < kRailPages; ++i) v.rail.push_back({i, kInfo[i].icon, title(i)});
    switch (s.page) {
        case kHome: build_home(v.items, host.can_restart()); break;
        case kSearch: build_search(v.items); break;
        case kChanged: build_changed(v.items); break;
        case kKeys: build_keys(v.items, host, p); break;
        case kSticks: build_sticks(v.items, host, p); break;
        case kReport: break;
        case kCheats:
            if (!cheats_on()) {
                v.items.push_back(words(cheats_question()));
                v.items.push_back(button("cheats_ask", tr("开启金手指", "Turn on cheats"), "", ""));
                break;
            }
            [[fallthrough]];
        default: add_listed(v.items, s.page); break;
    }
    int waiting = 0;
    for (const Got& g : s.rows) waiting += g.row.waiting ? 1 : 0;
    v.can_restart = host.can_restart();
    char t[96] = "";
    if (waiting) std::snprintf(t, sizeof t, waiting == 1 ? tr("%d 项更改需要重启", "%d change needs a restart") : tr("%d 项更改需要重启", "%d changes need a restart"), waiting);
    v.restart = t;
    t[0] = 0;
    if (const int n = gfx::shader_backlog(); n > 0) std::snprintf(t, sizeof t, tr("正在准备着色器：剩余 %d", "Preparing shaders: %d left"), n);
    v.status = t;
    s.rebuild = false;
}

void go(int page) {
    if (page == s.page) return;
    if (s.page == kReport) leave_report();
    s.page = page;
    if (page == kChanged) note_changed();
    if (page == kSearch) {
        s.query.clear();
        panel::focus("query");
    }
    s.report_shown = false;
    s.rebuild = true;
}

// ---- questions ----

bool question(panel::Dialog& d) {
    d = {};
    d.id = s.dialog;
    d.no = tr("取消", "Cancel");
    const char* lost = tr("上次存档之后的进度将会丢失。", "Progress since your last save is lost.");
    if (s.dialog == "restart") {
        d.title = tr("重新启动游戏？", "Restart the game?");
        d.text = lost;
        d.yes = tr("重新启动", "Restart");
        d.danger = true;
    } else if (s.dialog == "quit") {
        d.title = tr("退出游戏？", "Quit the game?");
        d.text = lost;
        d.yes = tr("退出", "Quit");
        d.danger = true;
    } else if (s.dialog == "cheats") {
        d.title = tr("开启金手指？", "Turn on cheats?");
        d.text = cheats_question();
        d.yes = tr("开启", "Turn on");
        d.no = tr("暂不", "Not now");
        d.danger = true;
    } else if (s.dialog == "all") {
        d.title = tr("全部恢复默认？", "Put all settings back?");
        d.text = tr("此列表中的设置将恢复为默认值。按键绑定与 HUD 布局保持不变。", "The settings on this list go back to their defaults. Key bindings and your HUD layout stay.");
        d.yes = tr("全部恢复", "Put back");
        d.danger = true;
    } else if (s.dialog == "keys") {
        d.title = tr("恢复默认按键？", "Reset all keys?");
        d.text = tr("你自己的按键绑定将被替换。", "Your own key bindings are replaced.");
        d.yes = tr("恢复", "Reset");
        d.danger = true;
    } else if (s.dialog.rfind("preset:", 0) == 0) {
        const GraphicsPreset* g = graphics_preset_find(s.dialog.c_str() + 7);
        d.title = std::string(tr("使用预设：", "Use the preset ")) + (g ? g->label : "") + tr("？", "?");
        d.text = tr("你自己调整过的画质设置将被替换。", "Your own graphics settings are replaced.");
        d.yes = tr("使用", "Use it");
    } else {
        s.dialog.clear();
        return false;
    }
    return true;
}

void use_preset(UiHost& host, Page& p, const char* id) {
    if (!apply_graphics_preset(host, p, id)) return;
    p.notice.clear();
    s.apply_at = 0.0;
    const GraphicsPreset* g = graphics_preset_find(id);
    say(std::string(tr("已使用预设：", "Preset in use: ")) + (g ? g->label : id));
    s.next_collect = 0.0;
}

void answer_yes(UiHost& host, Page& p, const std::string& id) {
    if (id == "restart" || id == "quit") {
        if (p.dirty) save(host, p);
        if (id == "restart") host.request_restart();
        else host.request_exit();
    } else if (id == "cheats") {
        std::string err;
        if (config_write("xc3", "cheats", "true", &err)) refresh_cheats();
        else say(std::string(tr("无法写入 ", "Could not save ")) + "cheats: " + err, true);
        s.defaults.clear();
    } else if (id == "all") {
        for (const auto& c : std::vector<std::pair<int, std::string>>(s.changed)) put_back(host, p, c.second);
        s.apply_at = ImGui::GetTime();
    } else if (id == "keys") {
        p.edit.bindings = host.factory().bindings;
        mark(p);
        s.apply_at = ImGui::GetTime();
        say(tr("按键已恢复默认", "All keys are back to their defaults"));
    } else if (id.rfind("preset:", 0) == 0) {
        use_preset(host, p, id.c_str() + 7);
    }
    s.next_collect = 0.0;
}

// ---- one frame ----

Act act_of(const std::string& id) { return static_cast<Act>(std::atoi(id.c_str() + 4)); }

void old_menu(Page& p) {
    if (use_menu(p, "window")) return;              // the next frame draws it, and leave() saves what is not saved yet
    say(p.notice, true);
    p.notice.clear();
}

void handle(UiHost& host, gfx::Overlay* ov, Page& p, const Action& a) {
    using K = Action::Kind;
    switch (a.kind) {
        case K::Page: go(a.n); break;
        case K::Back: go(std::max<int>(kHome, kInfo[s.page].up)); break;
        case K::Close: if (ov) ov->request_hide(); break;
        case K::Quit: s.dialog = "quit"; break;
        case K::Restart: s.dialog = "restart"; break;
        case K::No: s.dialog.clear(); break;
        case K::Yes: s.dialog.clear(); answer_yes(host, p, a.id); break;
        case K::Language: {
            g_zh = !g_zh;
            FpsSettings f = host.settings().fps;
            f.menu_lang = g_zh ? "zh" : "en";
            set_fps_live(host, f);
            break;
        }
        case K::Other: old_menu(p); break;
        case K::Pick: use(host, p, a.id, kPick + a.n); break;
        case K::Step: use(host, p, a.id, a.n, a.fast); break;
        case K::Reset: put_back(host, p, a.id); break;
        case K::Slide:
            s.slide = a.id;
            s.slide_t = a.t;
            break;
        case K::KeyBind:
        case K::KeyRemove: {
            const std::vector<int> rows = bindings_of(p, act_of(a.id));
            if (a.n < 0 || a.n >= static_cast<int>(rows.size())) break;
            if (a.kind == K::KeyBind) rebind_key(host, p, rows[static_cast<size_t>(a.n)]);
            else {
                remove_key(p, rows[static_cast<size_t>(a.n)]);
                p.notice.clear();
                s.apply_at = ImGui::GetTime();
            }
            break;
        }
        case K::KeyAdd: add_key(host, p, act_of(a.id)); break;
        case K::Click:
            if (a.id == "presets") {
                const GraphicsPreset* g = graphics_preset_at(static_cast<size_t>(a.n));
                const std::string cur = graphics_preset_current();
                if (!g || cur == g->id) break;
                if (graphics_preset_find(cur.c_str())) use_preset(host, p, g->id);
                else s.dialog = std::string("preset:") + g->id;
            } else if (const int page = link_page(a.id); page >= 0) {
                go(page);
            } else if (a.id == "old_menu") {
                old_menu(p);
            } else if (a.id == "restart_ask") {
                s.dialog = "restart";
            } else if (a.id == "cheats_ask") {
                s.dialog = "cheats";
            } else if (a.id == "put_all_back") {
                s.dialog = "all";
            } else if (a.id == "keys_back") {
                s.dialog = "keys";
            } else {
                use(host, p, a.id, 2);
            }
            break;
    }
    s.rebuild = true;
}

void type_query() {
    const ImGuiIO& io = ImGui::GetIO();
    const std::string was = s.query;
    for (const ImWchar c : io.InputQueueCharacters) {
        if (c < 0x20 || c == 0x7f || s.query.size() > 60) continue;
        char b[5];
        if (const int n = ImTextCharToUtf8(b, c) ? static_cast<int>(std::strlen(b)) : 0; n > 0) s.query.append(b, static_cast<size_t>(n));
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !s.query.empty()) {
        if (io.KeyCtrl) s.query.clear();
        else {
            while (!s.query.empty() && (static_cast<unsigned char>(s.query.back()) & 0xc0) == 0x80) s.query.pop_back();
            if (!s.query.empty()) s.query.pop_back();
        }
    }
    if (s.query != was) s.rebuild = true;
}

void set_nav(bool on) {
    constexpr ImGuiConfigFlags kNav = ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGuiIO& io = ImGui::GetIO();
    if (on) io.ConfigFlags |= kNav;
    else io.ConfigFlags &= ~kNav;
}

// The panel gives the screen back: to the window, to the HUD editor, or because the menu closes.
void leave(gfx::Overlay* ov) {
    if (!s.open) return;
    s.open = false;
    g_typing = false;
    Page& p = settings_page();
    if (s.host) {
        if (!s.slide.empty())
            if (const Got* g = find(s.slide)) use(*s.host, p, s.slide, kSetTo, false, slider_value(*g, s.slide_t));
        stop_rebind(*s.host, p);
        if (p.dirty) save(*s.host, p);
    }
    s.slide.clear();
    s.dialog.clear();
    s.toast.clear();
    s.host = nullptr;
    if (s.page == kReport) leave_report();
    s.report_shown = false;
    set_nav(true);
    if (ov) ov->set_pad_all_buttons(false);
}

void frame(UiHost& host, gfx::Overlay* ov) {
    Page& p = settings_page();
    if (!s.open) {
        s.open = true;
        refresh_cheats();               // a mod may have been added or changed
        s.defaults.clear();
        s.next_collect = 0.0;
        if (s.page == kChanged || s.page == kSearch) s.page = kHome;
        panel::opened(ov && ov->opened_by_pad());
    }
    s.host = &host;
    if (ov) ov->set_pad_all_buttons(true);
    const double now = ImGui::GetTime();

    p.notice.clear();
    poll_capture(host, p);
    if (!p.notice.empty()) {
        say(p.notice, p.notice_warn);
        p.notice.clear();
        s.next_collect = 0.0;
        if (p.dirty && !host.capturing()) s.apply_at = now;
    }

    panel::Dialog d;
    bool ask = !s.dialog.empty() && question(d);
    const bool own_busy = s.page == kReport && (ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
    for (const Action& a : panel::input(ask ? &d : nullptr, host.capturing(), own_busy)) handle(host, ov, p, a);
    if (s.page == kSearch && !ask && !host.capturing()) type_query();
    if (!ask && !own_busy && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) go(kSearch);
    if (!s.slide.empty() && now >= s.slide_at) {
        const std::string id = std::exchange(s.slide, {});
        if (const Got* g = find(id)) use(host, p, id, kSetTo, false, slider_value(*g, s.slide_t));
        s.slide_at = now + 0.05;
    }
    if (p.dirty && s.apply_at <= 0.0) s.apply_at = now + 0.45;
    if (p.dirty && now >= s.apply_at && !host.capturing()) save(host, p);
    if (s.zh != g_zh) {
        s.zh = g_zh;
        s.defaults.clear();
        s.next_collect = 0.0;
        s.toast.clear();
    }

    if (now >= s.next_collect) collect(host, p);
    if (s.rebuild || s.page == kSticks || s.page == kKeys) build(host, p);
    if (s.page == kHdr && chosen_pattern() != extras::HdrPattern::None) extras::set_hdr_pattern(chosen_pattern(), static_cast<float>(p.edit.extras.hdr.peak_nits));
    if (s.page == kGame) nxrt::services::amiibo::choosing();

    panel::View& v = s.view;
    v.glyphs = glyphs_now(p.edit.prompts.style, p.edit.pad);
    v.size = menu_share("f1_menu_size", 1.0f, panel::kSizeMin, panel::kSizeMax);
    v.ground = menu_share("f1_menu_background", panel::kGround, panel::kGroundMin, 1.0f);
    v.sliding = !s.slide.empty();
    v.typing = s.page == kSearch && panel::focused() == "query";
    g_typing = v.typing;
    if (host.capturing()) {
        v.toast = tr("请按键盘按键、鼠标按键或手柄的额外按键。Esc 取消。", "Press a key, a mouse button or a spare controller button. Esc cancels.");
        v.toast_warn = false;
    } else {
        if (!s.toast_warn && now - s.toast_at > 0.8 && panel::focused() != s.toast_focus) s.toast_until = 0.0;
        v.toast = now < s.toast_until ? s.toast : std::string();
        v.toast_warn = s.toast_warn;
    }
    ask = !s.dialog.empty() && question(d);
    set_nav(v.own && !ask);
    panel::draw(v, ask ? &d : nullptr);

    if (v.own) {
        const ImVec4 b = panel::body();
        ImGui::SetNextWindowPos(ImVec2(b.x, b.y));
        ImGui::SetNextWindowSize(ImVec2(b.z, b.w));
        if (!s.report_shown) ImGui::SetNextWindowFocus();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);       // the window's dark fields would vanish on the panel
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.15f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.24f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.89f, 0.33f, 0.16f, 0.75f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.89f, 0.33f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.75f, 0.26f, 0.12f, 1.0f));
        // The form is made for the window menu, whose text keeps its size on a large picture; here it grows with the panel.
        const ImGuiStyle& st = ImGui::GetStyle();
        const float font = ImGui::GetFontSize(), one = std::max(1.0f, 15.5f * panel::unit() / panel::scale() / font);
        const float grow = std::max(one * panel::scale(), std::min(one, 14.0f / font));       // in a small panel not below 14 pixels: there is room
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(st.FramePadding.x * grow, st.FramePadding.y * grow));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x * grow, st.ItemSpacing.y * grow));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(st.ItemInnerSpacing.x * grow, st.ItemInnerSpacing.y * grow));
        ImGui::PushFont(nullptr, st.FontSizeBase * grow);
        if (ask) ImGui::BeginDisabled();
        if (ImGui::Begin("##f1_report", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings))
            draw_report(g_zh, !s.report_shown);
        ImGui::End();
        if (ask) ImGui::EndDisabled();
        ImGui::PopFont();
        ImGui::PopStyleColor(7);
        ImGui::PopStyleVar(5);
        s.report_shown = true;
    }
}

}  // namespace pages
