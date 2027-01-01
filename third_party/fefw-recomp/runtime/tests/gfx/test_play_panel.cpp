// SPDX-License-Identifier: GPL-3.0-or-later
// The F1 side panel (src/gfx/play/play_panel.cpp, play_ui_pages.inl) drawn headless and worked with keys, against a fake host and an nxrt.ini
// of its own. Its state lives as long as the process, so every case has one to itself.
#include "test_framework.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"
#include "nxrt/config.h"
#include "nxrt/graphics_presets.h"
#include "play/play_panel.h"
#include "play/play_ui.h"

NXTEST_GROUP(play_panel)

namespace {

namespace play = nxrt::play;
namespace panel = nxrt::play::panel;
using Kind = panel::Item::Kind;

class Host final : public play::UiHost {
public:
    play::Settings now = play::default_settings();
    int applies = 0, exits = 0, restarts = 0;
    bool waiting = false;
    std::vector<play::InputId> presses;

    play::Settings settings() const override { return now; }
    play::Settings factory() const override { return play::default_settings(); }
    void apply(const play::Settings& s) override { ++applies; now = s; }
    play::LiveStatus status() const override { return {}; }
    std::string settings_path() const override { return "test_settings.ini"; }
    void begin_capture() override { waiting = true; }
    bool capturing() const override { return waiting; }
    bool capture_result(play::InputId* out) override {
        if (presses.empty() || !waiting) return false;
        *out = presses.front();
        presses.erase(presses.begin());
        waiting = false;
        return true;
    }
    void cancel_capture() override { waiting = false; }
    void request_exit() override { ++exits; }
    bool can_restart() const override { return true; }
    void request_restart() override { ++restarts; }
};

struct Menu {
    Host host;
    std::filesystem::path ini = std::filesystem::temp_directory_path() / "nxrt_panel_test.ini";

    explicit Menu(const char* text = "", const char* lang = "en") {
        host.now.fps.menu_lang = lang;
        std::ofstream(ini, std::ios::binary) << text;
        nxrt::config_load_file(ini.string().c_str());
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280, 720);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;      // as the overlay does
        io.Fonts->AddFontDefault();
        panel::add_fonts(io.Fonts);
        unsigned char* px = nullptr;
        int w = 0, h = 0;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
        frames(2);
    }
    ~Menu() {
        ImGui::DestroyContext();
        std::error_code ec;
        std::filesystem::remove(ini, ec);
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            ImGui::NewFrame();
            play::draw_settings_panel(host, nullptr);
            ImGui::Render();
        }
    }
    void key(ImGuiKey k, int times = 1) {
        for (int i = 0; i < times; ++i) {
            ImGui::GetIO().AddKeyEvent(k, true);
            frames(1);
            ImGui::GetIO().AddKeyEvent(k, false);
            frames(2);
        }
    }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frames(3);
    }
    const panel::Item* find(const std::string& id) const {
        for (const panel::Item& i : panel::shown())
            if (i.id == id) return &i;
        return nullptr;
    }
    bool to(const std::string& id) {        // the arrow keys, as a player would
        key(ImGuiKey_Home);
        for (int i = 0; i < 80 && panel::focused() != id; ++i) key(ImGuiKey_DownArrow);
        return panel::focused() == id;
    }
    bool enter(const std::string& id) {
        if (!to(id)) return false;
        key(ImGuiKey_Enter);
        return true;
    }
    void page(int n) { key(ImGuiKey_PageDown, n); }     // from the first page
};

void print_items(const char* what, bool (*pick)(const panel::Row&)) {
    for (const panel::Item& i : panel::shown())
        if (i.kind == Kind::Row && pick(i.row)) std::printf("    %s: %s = %s\n", what, i.id.c_str(), i.row.value.c_str());
}

}  // namespace

NXTEST_ALONE(opens_on_the_presets) {
    Menu m;
    const panel::Item* p = m.find("presets");
    REQUIRE(p != nullptr);
    CHECK_EQ(p->tiles.size(), nxrt::graphics_preset_count());
    for (const panel::Tile& t : p->tiles) CHECK(!t.sub.empty() && !t.help.empty());     // each preset has its two texts
    for (const char* id : {"out_res", "fps_cap", "dlss_up", "wmode", "vol", "prompt_style", "fps_show", "go:search", "go:changed"}) CHECK(m.find(id) != nullptr);
    CHECK_EQ(m.host.applies, 0);
}

// The list of all settings (an empty search) and the pages hold the same ones, and each row can be shown and used.
NXTEST_ALONE(every_setting_is_on_a_page) {
    Menu m("", "zh");
    std::set<std::string> all, seen;
    for (int lang = 0; lang < 2; ++lang) {
        CHECK(m.enter("go:search"));
        for (const panel::Item& i : panel::shown()) {
            if (i.kind != Kind::Row) continue;
            all.insert(i.id);
            const panel::Row& r = i.row;
            const bool ok = !r.label.empty() && (r.button || !r.value.empty()) && (r.stops.empty() || (r.idx >= 0 && r.idx < static_cast<int>(r.stops.size()))) && (r.button || r.disabled || !r.help.empty());
            if (!ok) std::printf("    %s: label '%s' value '%s' idx %d of %d help %d\n", i.id.c_str(), r.label.c_str(), r.value.c_str(), r.idx, static_cast<int>(r.stops.size()), static_cast<int>(r.help.size()));
            CHECK(ok);
        }
        m.key(ImGuiKey_Escape);
        if (lang) break;
        m.page(8);                      // from Chinese to English
        CHECK(m.to("menu_lang"));
        seen.insert("menu_lang");
        m.key(ImGuiKey_RightArrow);
        m.frames(40);
        CHECK(m.find("menu_lang") == nullptr);      // the font of this test has no Chinese, so English does not offer it
        m.page(4);
    }
    const auto note = [&] { for (const panel::Item& i : panel::shown()) if (i.kind == Kind::Row) seen.insert(i.id); };
    for (int p = 0; p < 12; ++p) {
        note();
        std::vector<std::string> links;
        for (const panel::Item& i : panel::shown())
            if (i.id.rfind("go:", 0) == 0 && p > 0) links.push_back(i.id);
        for (const std::string& l : links) {
            CHECK(m.enter(l));
            note();
            m.key(ImGuiKey_Escape);
        }
        m.page(1);
    }
    CHECK(all.size() > 60);
    for (const std::string& id : all) {
        if (!seen.count(id)) std::printf("    on no page: %s\n", id.c_str());
        CHECK(seen.count(id) == 1);
    }
}

NXTEST_ALONE(nothing_is_changed_with_the_settings_as_they_come) {
    Menu m;
    CHECK(m.enter("go:search"));
    print_items("changed", [](const panel::Row& r) { return r.changed; });
    print_items("waiting", [](const panel::Row& r) { return r.waiting; });
    for (const panel::Item& i : panel::shown()) CHECK(!i.row.changed && !i.row.waiting);
}

// controls.ini: saved by itself a moment later; Delete puts the default back.
NXTEST_ALONE(a_changed_setting_is_saved_by_itself) {
    Menu m;
    m.page(1);
    REQUIRE(m.to("keep_ar"));
    const bool was = m.host.now.display.keep_aspect;
    m.key(was ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow);
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
    CHECK_EQ(m.host.applies, 1);
    CHECK(m.find("keep_ar")->row.changed);
    m.key(ImGuiKey_Delete);
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, was);
    CHECK(!m.find("keep_ar")->row.changed);
    // closed right after a change: saved at once
    m.key(was ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow);
    play::settings_closed(nullptr);
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
}

// The same with a controller alone: pages with the shoulder buttons, the d-pad for the rest, and Menu, which quits only when it is not part
// of the View + Menu that opens and closes the menu.
NXTEST_ALONE(a_controller_does_it_all) {
    Menu m;
    const auto down = [&](const char* id) {
        for (int i = 0; i < 80 && panel::focused() != id; ++i) m.key(ImGuiKey_GamepadDpadDown);
        return panel::focused() == id;
    };
    m.key(ImGuiKey_GamepadR1);
    REQUIRE(down("keep_ar"));
    const bool was = m.host.now.display.keep_aspect;
    m.key(was ? ImGuiKey_GamepadDpadLeft : ImGuiKey_GamepadDpadRight);
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
    m.key(ImGuiKey_GamepadFaceLeft);    // back to the default
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, was);
    m.key(ImGuiKey_GamepadFaceDown);    // the next choice
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
    m.key(ImGuiKey_GamepadL1);
    REQUIRE(down("go:search"));         // a page under the first one, and back
    m.key(ImGuiKey_GamepadFaceDown);
    CHECK(m.find("keep_ar") != nullptr);
    m.key(ImGuiKey_GamepadFaceRight);
    CHECK(m.find("presets") != nullptr);
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_GamepadBack, true);
    m.key(ImGuiKey_GamepadStart);
    io.AddKeyEvent(ImGuiKey_GamepadBack, false);
    m.frames(2);
    m.key(ImGuiKey_GamepadDpadLeft);
    m.key(ImGuiKey_GamepadFaceDown);
    CHECK_EQ(m.host.exits, 0);
    m.key(ImGuiKey_GamepadFaceRight);
    m.key(ImGuiKey_GamepadStart);       // the question, with Cancel in front
    m.key(ImGuiKey_GamepadFaceDown);
    CHECK_EQ(m.host.exits, 0);
    m.key(ImGuiKey_GamepadStart);
    m.key(ImGuiKey_GamepadDpadLeft);
    m.key(ImGuiKey_GamepadFaceDown);
    CHECK_EQ(m.host.exits, 1);
}

// nxrt.ini: written by the card at once; what needs a restart is counted until it is as it was.
NXTEST_ALONE(a_restart_setting_waits_for_the_restart) {
    Menu m;
    m.page(1);
    REQUIRE(m.to("uw_mode"));
    m.key(ImGuiKey_RightArrow);
    m.frames(8);
    CHECK(nxrt::config_get_str("xc3", "aspect", "") != "");
    CHECK(m.find("uw_mode")->row.waiting);
    m.key(ImGuiKey_LeftArrow);
    m.frames(8);
    CHECK(!m.find("uw_mode")->row.waiting);
    m.key(ImGuiKey_RightArrow);
    m.frames(8);
    m.key(ImGuiKey_R);                  // the question, with Cancel in front
    m.key(ImGuiKey_Enter);
    CHECK_EQ(m.host.restarts, 0);
    m.key(ImGuiKey_R);
    m.key(ImGuiKey_LeftArrow);
    m.key(ImGuiKey_Enter);
    CHECK_EQ(m.host.restarts, 1);
}

NXTEST_ALONE(presets_ask_before_they_replace_your_own) {
    Menu m;
    CHECK(m.to("presets"));
    m.key(ImGuiKey_DownArrow);          // the second line: Ultra
    m.key(ImGuiKey_Enter);
    CHECK_EQ(nxrt::graphics_preset_current(), std::string("custom"));
    m.key(ImGuiKey_Escape);
    CHECK_EQ(nxrt::graphics_preset_current(), std::string("custom"));
    m.key(ImGuiKey_Enter);
    m.key(ImGuiKey_Enter);
    CHECK_EQ(nxrt::graphics_preset_current(), std::string("ultra"));
    m.frames(20);
    print_items("waiting after Ultra", [](const panel::Row& r) { return r.waiting; });
    m.key(ImGuiKey_RightArrow);         // from one preset to another: no question
    m.key(ImGuiKey_Enter);
    CHECK_EQ(nxrt::graphics_preset_current(), std::string("steam_deck"));
    m.key(ImGuiKey_UpArrow);
    m.key(ImGuiKey_Enter);
    CHECK_EQ(nxrt::graphics_preset_current(), std::string("medium"));
    m.frames(20);
    CHECK(m.enter("go:search"));
    print_items("waiting after Medium", [](const panel::Row& r) { return r.waiting; });
    m.key(ImGuiKey_Escape);
    // changing one of its settings makes it the player's own again
    m.key(ImGuiKey_Home);
    m.page(2);
    CHECK(m.to("game_res"));
    m.key(ImGuiKey_LeftArrow);
    m.frames(40);
    CHECK_EQ(m.host.applies > 0, true);
}

NXTEST_ALONE(a_key_is_bound_and_removed) {
    Menu m;
    m.page(6);
    REQUIRE(m.enter("go:keys"));
    m.key(ImGuiKey_DownArrow);
    const std::string id = panel::focused();
    const size_t n = m.find(id)->keys.size();
    m.key(ImGuiKey_RightArrow, static_cast<int>(n));    // the +
    m.key(ImGuiKey_Enter);
    CHECK(m.host.capturing());
    CHECK_EQ(m.find(id)->listening, static_cast<int>(n));
    m.key(ImGuiKey_DownArrow);                          // the menu waits meanwhile
    CHECK_EQ(panel::focused(), id);
    m.host.presses.push_back({play::InKind::Key, 62});  // F5
    m.frames(40);
    CHECK(!m.host.capturing());
    CHECK_EQ(m.find(id)->keys.size(), n + 1);
    CHECK_EQ(m.host.now.bindings.size(), play::default_settings().bindings.size() + 1);
    m.key(ImGuiKey_Delete);
    m.frames(40);
    CHECK_EQ(m.host.now.bindings.size(), play::default_settings().bindings.size());
    m.key(ImGuiKey_RightArrow, 4);
    m.key(ImGuiKey_Enter);                              // begun and given up: nothing stays behind
    CHECK(m.host.capturing());
    m.host.cancel_capture();
    m.frames(40);
    CHECK_EQ(m.find(id)->keys.size(), n);
    CHECK_EQ(m.host.now.bindings.size(), play::default_settings().bindings.size());
}

NXTEST_ALONE(search_finds_by_name_then_by_help) {
    Menu m;
    CHECK(m.enter("go:search"));
    CHECK_EQ(panel::focused(), std::string("query"));
    m.type("shadow q");
    CHECK(play::settings_typing());
    CHECK(m.find("shadow_quality") != nullptr);
    CHECK(m.find("vsync") == nullptr);
    m.key(ImGuiKey_Backspace, 8);
    m.type("tear");                                     // in V-sync's help only
    CHECK(m.find("vsync") != nullptr);
    m.key(ImGuiKey_DownArrow);
    CHECK(panel::focused() != "query");
    CHECK(!play::settings_typing());
    m.key(ImGuiKey_Escape);
    CHECK(m.find("presets") != nullptr);
}

NXTEST_ALONE(changed_settings_go_back_together) {
    Menu m("[xc3]\ngrass_distance = 4\nshadow_quality = 2\n");
    m.host.now.display.keep_aspect = !m.host.now.display.keep_aspect;
    m.frames(10);
    CHECK(m.enter("go:changed"));
    CHECK(m.find("grass") && m.find("shadow_quality") && m.find("keep_ar"));
    CHECK(m.enter("put_all_back"));
    m.key(ImGuiKey_LeftArrow);
    m.key(ImGuiKey_Enter);
    m.frames(20);
    CHECK_EQ(nxrt::config_get_double("xc3", "grass_distance", 1.0), 1.0);
    CHECK_EQ(nxrt::config_get_double("xc3", "shadow_quality", 1.0), 1.0);
    CHECK_EQ(m.host.now.display.keep_aspect, play::default_settings().display.keep_aspect);
    for (const panel::Item& i : panel::shown()) CHECK(!i.row.changed);
}

NXTEST_ALONE(quit_asks_and_cheats_ask) {
    Menu m;
    m.key(ImGuiKey_Q);
    m.key(ImGuiKey_Enter);              // Cancel is in front
    CHECK_EQ(m.host.exits, 0);
    m.key(ImGuiKey_Q);
    m.key(ImGuiKey_LeftArrow);
    m.key(ImGuiKey_Enter);
    CHECK_EQ(m.host.exits, 1);
    m.key(ImGuiKey_UpArrow, 2);         // from the first thing on the page to the last, and one up
    CHECK_EQ(panel::focused(), std::string("restart_ask"));
    m.key(ImGuiKey_Enter);
    m.key(ImGuiKey_LeftArrow);
    m.key(ImGuiKey_Enter);
    CHECK_EQ(m.host.restarts, 1);
    m.page(10);
    REQUIRE(m.enter("cheats_ask"));
    m.key(ImGuiKey_Enter);
    CHECK(!nxrt::config_get_bool("xc3", "cheats", false));
    m.key(ImGuiKey_Enter);
    m.key(ImGuiKey_LeftArrow);
    m.key(ImGuiKey_Enter);
    CHECK(nxrt::config_get_bool("xc3", "cheats", false));
    m.frames(10);
    CHECK(m.find("reward_exp") != nullptr);
}

// The way to the old menu: the last row of the first page, and the button beside the language. What is not saved yet is saved on the way.
NXTEST_ALONE(the_old_menu_is_one_press_away) {
    Menu m;
    m.key(ImGuiKey_UpArrow);
    CHECK_EQ(panel::focused(), std::string("old_menu"));
    CHECK_EQ(nxrt::config_get_str("xc3", "f1_menu", "panel"), std::string("panel"));
    m.key(ImGuiKey_Enter);
    CHECK_EQ(nxrt::config_get_str("xc3", "f1_menu", "panel"), std::string("window"));
    std::string err;
    REQUIRE(nxrt::config_write("xc3", "f1_menu", "panel", &err));
    m.page(1);
    REQUIRE(m.to("keep_ar"));
    const bool was = m.host.now.display.keep_aspect;
    m.key(was ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow);
    // the button by the mouse: somewhere between the title and the page buttons
    ImGuiIO& io = ImGui::GetIO();
    for (float x = 200.0f; x < 400.0f && nxrt::config_get_str("xc3", "f1_menu", "panel") == "panel"; x += 10.0f) {
        io.AddMousePosEvent(x, 42.0f);
        m.frames(1);
        if (x < 260.0f) continue;       // the language button is not there: this font has no Chinese
        io.AddMouseButtonEvent(0, true);
        m.frames(1);
        io.AddMouseButtonEvent(0, false);
        m.frames(1);
    }
    CHECK_EQ(nxrt::config_get_str("xc3", "f1_menu", "panel"), std::string("window"));
    play::settings_closed(nullptr);     // what the window menu does first
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
}

// A click on a row only chooses it, so that its help can be read; what changes a setting with two choices is a click on the choice (#105).
NXTEST_ALONE(a_click_on_a_row_changes_nothing) {
    Menu m;
    m.page(1);
    const bool was = m.host.now.display.keep_aspect;
    ImGuiIO& io = ImGui::GetIO();
    const auto click = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        m.frames(1);
        io.AddMouseButtonEvent(0, true);
        m.frames(1);
        io.AddMouseButtonEvent(0, false);
        m.frames(1);
    };
    m.key(ImGuiKey_End);
    for (int i = 0; i < 80 && panel::focused() != "keep_ar"; ++i) m.key(ImGuiKey_UpArrow);
    m.key(ImGuiKey_UpArrow);                     // on the page, but not chosen
    REQUIRE(panel::focused() != "keep_ar");
    float y = 600.0f;                            // upwards: a chosen row opens its choices below its name
    while (y > 90.0f && panel::focused() != "keep_ar") click(150.0f, y -= 8.0f);
    REQUIRE(panel::focused() == "keep_ar");
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, was);
    click(150.0f, y);                            // once more, now that it is chosen
    m.frames(40);
    CHECK_EQ(m.host.now.display.keep_aspect, was);
    // the other choice: one of the two halves under the name
    for (float d = 0.0f; d < 80.0f && m.host.now.display.keep_aspect == was; d += 8.0f) {
        click(was ? 200.0f : 380.0f, y + d);
        m.frames(40);
    }
    CHECK_EQ(m.host.now.display.keep_aspect, !was);
}

NXTEST_ALONE(a_slow_frame_is_no_key_repeat) {
    Menu m;
    m.key(ImGuiKey_DownArrow, 2);       // off the tiles, whose two rows are steps too
    const std::string from = panel::focused();
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    m.frames(1);
    const std::string next = panel::focused();
    CHECK(next != from);
    io.DeltaTime = 0.6f;                // the game stands still for a moment
    m.frames(1);
    io.DeltaTime = 1.0f / 60.0f;
    m.frames(3);
    CHECK_EQ(panel::focused(), next);
    m.frames(40);                       // held on purpose
    CHECK(panel::focused() != next);
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    m.frames(2);
}
