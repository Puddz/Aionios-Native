// SPDX-License-Identifier: GPL-3.0-or-later
// The F1 side panel (src/gfx/play/play_panel.cpp, play_ui_pages.inl) drawn headless and worked with keys, against a fake host and an nxrt.ini
// of its own. Its state lives as long as the process, so every case has one to itself.
#include "test_framework.h"

#include <cmath>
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

    explicit Menu(const char* text = "", const char* lang = "en", ImVec2 display = ImVec2(1280, 720)) {
        host.now.fps.menu_lang = lang;
        std::ofstream(ini, std::ios::binary) << text;
        nxrt::config_load_file(ini.string().c_str());
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = display;
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_RendererHasTextures;      // as the overlay does
        io.Fonts->AddFontDefault();
        panel::add_fonts(io.Fonts);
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
            for (ImTextureData* t : ImGui::GetPlatformIO().Textures) {      // the renderer's part: letters are made in the size they are drawn in
                if (t->Status == ImTextureStatus_WantDestroy) {
                    t->SetTexID(ImTextureID_Invalid);
                    t->SetStatus(ImTextureStatus_Destroyed);
                } else if (t->Status != ImTextureStatus_OK && t->Status != ImTextureStatus_Destroyed) {
                    t->SetTexID(1);
                    t->SetStatus(ImTextureStatus_OK);
                }
            }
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
        for (int i = 0; i < 160 && panel::focused() != id; ++i) key(ImGuiKey_DownArrow);
        return panel::focused() == id;
    }
    bool enter(const std::string& id) {
        if (!to(id)) return false;
        key(ImGuiKey_Enter);
        return true;
    }
    void mouse(float x, float y) {
        ImGui::GetIO().AddMousePosEvent(x, y);
        frames(1);
    }
    void button(bool down) {
        ImGui::GetIO().AddMouseButtonEvent(0, down);
        frames(1);
    }
    double ini_value(const char* key, double def) const { return nxrt::config_get_double("xc3", key, def); }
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

// ---- the panel's size and how see-through it is (#43) ----

NXTEST_ALONE(the_size_keeps_the_text_readable_and_the_panel_on_the_screen) {
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    CHECK(near(panel::unit_for(ImVec2(1280, 720), 1.0f), 1.0f));
    CHECK(near(panel::unit_for(ImVec2(3840, 2160), 1.0f), 3.0f));
    CHECK(near(panel::unit_for(ImVec2(3840, 2160), 0.5f), 1.5f));
    CHECK(near(panel::unit_for(ImVec2(1920, 1080), 0.5f), 0.75f));
    CHECK(near(panel::unit_for(ImVec2(1280, 720), 0.5f), 0.75f));       // smaller could not be read
    CHECK(near(panel::unit_for(ImVec2(1920, 1080), 0.5f, true), 0.95f));        // Chinese needs more pixels
    CHECK(near(panel::unit_for(ImVec2(1280, 720), 1.0f, true), 1.0f));
    CHECK(near(panel::unit_for(ImVec2(3840, 2160), 0.5f, true), 1.5f));
    CHECK(near(panel::unit_for(ImVec2(640, 360), 0.5f), 0.5f));         // and a small window is as it was before
    CHECK(near(panel::unit_for(ImVec2(1280, 720), 1.3f), 1.3f));
    CHECK(near(panel::unit_for(ImVec2(820, 720), 1.3f), 1.0f));         // the widest page needs all of it
    CHECK(near(panel::unit_for(ImVec2(1280, 720), 50.0f), 1.3f));
}

// Every page and two of the questions, on screens of all shapes: what can be clicked is on the screen, and a draw list holds it all.
NXTEST_ALONE(every_page_fits_at_every_size) {
    const ImVec2 screens[] = {{1280, 720}, {1280, 800}, {1920, 1080}, {3440, 1440}, {3840, 2160}, {5120, 1440}, {1024, 768}, {1080, 1920}};
    Menu m;
    std::string err;
    int most = 0;
    const auto look = [&](const char* what) {
        m.frames(2);
        const ImDrawData* d = ImGui::GetDrawData();
        for (const ImDrawList* l : d->CmdLists) {
            most = std::max(most, l->VtxBuffer.Size);
            CHECK(l->VtxBuffer.Size < 65536);
        }
        if (!panel::inside()) std::printf("    off the screen: %s at %.0f x %.0f, size %g\n", what, static_cast<double>(d->DisplaySize.x), static_cast<double>(d->DisplaySize.y), m.ini_value("f1_menu_size", 1.0));
        CHECK(panel::inside());
    };
    for (const ImVec2 s : screens) {
        ImGui::GetIO().DisplaySize = s;
        for (const char* size : {"0.5", "1", "1.3"}) {
            REQUIRE(nxrt::config_write("xc3", "f1_menu_size", size, &err));
            REQUIRE(nxrt::config_write("xc3", "f1_menu_background", "0.1", &err));
            for (int p = 0; p < 12; ++p) {
                look("a page");
                if (p == 0) {
                    m.key(ImGuiKey_Q);
                    look("the quit question");
                    m.key(ImGuiKey_Escape);
                    REQUIRE(m.enter("go:search"));          // the longest page there is
                    look("all settings");
                    m.key(ImGuiKey_Escape);
                }
                if (p == 10) {
                    REQUIRE(m.enter("cheats_ask"));
                    look("the cheats question");
                    m.key(ImGuiKey_Escape);
                }
                m.page(1);
            }
        }
    }
    std::printf("    points in the fullest list: %d\n", most);
}

NXTEST_ALONE(a_smaller_panel_holds_more) {
    Menu m;
    const float all = panel::body().w / panel::unit(), wide = panel::covered();
    std::string err;
    REQUIRE(nxrt::config_write("xc3", "f1_menu_size", "0.75", &err));
    m.frames(2);
    CHECK(panel::body().w / panel::unit() > all * 1.4f);
    CHECK(panel::covered() < wide * 0.76f);
    REQUIRE(nxrt::config_write("xc3", "f1_menu_size", "1.3", &err));
    m.frames(2);
    CHECK(panel::covered() > wide * 1.29f);
}

// The size waits until the slider is let go. On a page that is long enough at both sizes the slider is still under the mouse then (the list of
// all settings); a short one that no longer fills the panel moves up.
NXTEST_ALONE(a_dragged_size_waits_for_the_mouse) {
    Menu m("", "en", ImVec2(2560, 1440));
    REQUIRE(m.enter("go:search"));
    for (const float to : {0.05f, 0.95f, 0.5f}) {
        REQUIRE(m.to("f1_menu_size"));
        m.key(ImGuiKey_DownArrow, 6);       // away from the lower edge, where a larger row would not fit
        m.key(ImGuiKey_UpArrow, 6);
        m.frames(60);
        const panel::Spot t = panel::track("f1_menu_size");
        REQUIRE(t.w > 0.0f);
        const float u = panel::unit(), x = t.x + t.w * to;
        m.mouse(t.x + t.w * 0.3f, t.y);
        m.button(true);
        for (int i = 1; i <= 10; ++i) {
            m.mouse(t.x + t.w * (0.3f + (to - 0.3f) * static_cast<float>(i) / 10.0f), t.y);
            CHECK_EQ(panel::unit(), u);
            CHECK(std::fabs(panel::track("f1_menu_size").x - t.x) < 0.01f && std::fabs(panel::track("f1_menu_size").y - t.y) < 0.01f);
        }
        m.frames(10);
        const double set = m.ini_value("f1_menu_size", 1.0);
        CHECK(std::fabs(set - (0.5 + 0.8 * static_cast<double>(to))) < 0.026);      // already written
        m.button(false);
        m.frames(10);
        CHECK(std::fabs(panel::unit() - 2.0f * static_cast<float>(set)) < 1e-3f);
        const panel::Spot n = panel::track("f1_menu_size");
        CHECK(n.w > 0.0f && std::fabs(n.y - t.y) < n.h * 0.5f);
        std::printf("    %.2f: the line went from y %.0f to %.0f, half its height is %.0f; the mouse at x %.0f, the line %.0f to %.0f\n", set, static_cast<double>(t.y), static_cast<double>(n.y),
                    static_cast<double>(n.h * 0.5f), static_cast<double>(x), static_cast<double>(n.x), static_cast<double>(n.x + n.w));
        CHECK_EQ(panel::focused(), std::string("f1_menu_size"));
        CHECK_EQ(m.ini_value("f1_menu_size", 1.0), set);        // letting go changed nothing by itself
    }
    m.key(ImGuiKey_Delete);
    m.frames(5);
    CHECK_EQ(m.ini_value("f1_menu_size", 0.0), 1.0);
    CHECK_EQ(panel::unit(), 2.0f);
}

// Keyboard and controller: every step shows at once, the row stays chosen, and the default is one button away from anywhere.
NXTEST_ALONE(size_and_ground_with_keys_and_back) {
    Menu m("", "en", ImVec2(1920, 1080));
    const ImGuiKey sets[2][3] = {{ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Delete}, {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadFaceLeft}};
    m.page(8);
    for (const auto& k : sets) {
        REQUIRE(m.to("f1_menu_size"));
        m.key(k[0]);
        CHECK(std::fabs(panel::unit() - 1.5f * 0.95f) < 1e-3f);
        m.key(k[0], 20);
        CHECK(std::fabs(m.ini_value("f1_menu_size", 1.0) - 0.5) < 1e-6);
        CHECK_EQ(panel::focused(), std::string("f1_menu_size"));
        m.key(k[1], 30);
        CHECK(std::fabs(m.ini_value("f1_menu_size", 1.0) - 1.3) < 1e-6);
        CHECK(panel::track("f1_menu_size").w > 0.0f);
        m.key(k[2]);
        CHECK_EQ(m.ini_value("f1_menu_size", 0.0), 1.0);
        REQUIRE(m.to("f1_menu_background"));
        CHECK(!m.find("f1_menu_background")->row.changed);
        m.key(k[0], 30);
        CHECK(std::fabs(m.ini_value("f1_menu_background", 1.0) - 0.1) < 1e-6);
        m.key(k[1], 30);
        CHECK_EQ(m.ini_value("f1_menu_background", 0.0), 1.0);
        m.key(k[2]);
        CHECK(std::fabs(m.ini_value("f1_menu_background", 0.0) - 0.95) < 1e-6);
        CHECK(!m.find("f1_menu_background")->row.changed);
    }
}

NXTEST_ALONE(odd_values_from_the_file_do_no_harm) {
    Menu m;
    std::string err;
    for (const char* v : {"99", "-3", "0", "nan", "inf", "small", "0.93"}) {
        REQUIRE(nxrt::config_write("xc3", "f1_menu_size", v, &err));
        REQUIRE(nxrt::config_write("xc3", "f1_menu_background", v, &err));
        m.frames(10);
        CHECK(panel::unit() >= 0.75f && panel::unit() <= 1.3f);
        CHECK(panel::inside());
    }
    m.page(8);
    for (const char* id : {"f1_menu_size", "f1_menu_background"}) {
        REQUIRE(nxrt::config_write("xc3", id, "99", &err));
        REQUIRE(m.to(id));
        m.key(ImGuiKey_Delete);
        CHECK(std::fabs(m.ini_value(id, 0.0) - (std::string(id) == "f1_menu_size" ? 1.0 : 0.95)) < 1e-6);
    }
}
