// SPDX-License-Identifier: GPL-3.0-or-later
// The ImGui overlay: toggle key through the input queue, which events it consumes, relative mouse released while it is shown and
// restored when hidden, extra panels, the configured toggle key.
#include <SDL3/SDL.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

#include "gfx_test_util.h"
#include "nxrt/config.h"
#include "nxrt/hud_parts.h"
#include "nxrt/input_source.h"
#include "nxrt/overlay.h"
#include "nxrt/services_api.h"
#include "imgui.h"
#include "play/play_hud_edit.h"
NXTEST_GROUP(gfx_overlay)

using namespace gfxtest;

namespace {

struct Rig {
    std::unique_ptr<Device> dev;
    std::unique_ptr<Renderer> rend;
    FrameLimiter limiter;
    std::unique_ptr<Overlay> overlay;
    bool window = false;

    bool make(bool with_window) {
        window = with_window;
        if (window) {
            if (!platform::init()) return false;
            platform::WindowDesc wd;
            wd.hidden = true;
            if (!platform::create_window(wd)) return false;
        }
        DeviceDesc dd;
        dd.validation = 1;
        dd.headless = 1;
        dev = Device::create(dd);
        if (!dev) return false;
        RendererDesc rd;
        rd.headless_width = 800;
        rd.headless_height = 450;
        rend = Renderer::create(*dev, rd);
        if (!rend) return false;
        Overlay::Context oc;
        oc.device = dev.get();
        oc.renderer = rend.get();
        oc.limiter = &limiter;
        oc.has_window = window;
        overlay = Overlay::create(oc);
        if (!overlay) return false;
        overlay->install_on_renderer();
        return true;
    }

    // One frame: the overlay draws inside end_frame when visible.
    void frame() {
        FrameInfo fi;
        if (!rend->begin_frame(&fi)) return;
        VkClearColorValue clear = {{0.1f, 0.1f, 0.1f, 1.f}};
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        (void)clear; (void)rng;
        VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        att.imageView = fi.view;
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.clearValue.color = clear;
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, fi.extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(fi.cmd, &ri);
        vkCmdEndRendering(fi.cmd);
        rend->end_frame();
    }

    ~Rig() {
        overlay.reset();
        rend.reset();
        dev.reset();
        if (window) {
            platform::destroy_window();
            platform::shutdown();
        }
    }
};

input::Event key(int scancode, bool down, bool repeat = false) {
    input::Event e;
    e.type = down ? input::EventType::KeyDown : input::EventType::KeyUp;
    e.flags = repeat ? input::kFlagRepeat : 0;
    e.u.key.scancode = scancode;
    return e;
}

input::Event motion(float x, float y) {
    input::Event e;
    e.type = input::EventType::MouseMotion;
    e.u.motion.x = x;
    e.u.motion.y = y;
    return e;
}

}  // namespace

NXTEST(toggle_key_through_the_input_queue) {
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    CHECK_EQ(o.toggle_scancode(), static_cast<int>(SDL_SCANCODE_F1));
    CHECK(!o.visible());
    CHECK(!o.wants_input());
    CHECK(!o.handle_event(key(SDL_SCANCODE_A, true)));          // hidden: nothing consumed
    CHECK(!o.handle_event(motion(30, 30)));
    CHECK(o.handle_event(key(SDL_SCANCODE_F1, true)));          // the toggle key is consumed
    CHECK(o.visible());
    CHECK(o.handle_event(key(SDL_SCANCODE_F1, true, true)));    // auto-repeat: consumed, no second toggle
    CHECK(o.visible());
    CHECK(o.handle_event(key(SDL_SCANCODE_F1, false)));         // release: consumed too
    CHECK(o.visible());
    CHECK(o.handle_event(key(SDL_SCANCODE_F1, true)));
    CHECK(!o.visible());
    // the same through the real queue
    input::queue_clear();
    input::queue_push(key(SDL_SCANCODE_F1, true));
    input::Event e;
    while (input::queue_pop(&e)) o.handle_event(e);
    CHECK(o.visible());
    rig.frame();
    CHECK(o.frames_drawn() >= 1);
}

NXTEST(mouse_is_wanted_only_over_the_menu) {
    // ImGui decides hover while it builds a frame: the pointer position goes in with the event, the answer is there after the next
    // drawn frame (wants_mouse), and button events are consumed on that state.
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    o.set_visible(true);
    for (int i = 0; i < 3; ++i) rig.frame();    // ImGui learns where its window is (16,16, 420 wide)
    o.handle_event(motion(100, 60));
    rig.frame();
    std::printf("    pointer over the menu: wants_mouse %d\n", o.wants_mouse());
    CHECK(o.wants_mouse());
    input::Event click;
    click.type = input::EventType::MouseButtonDown;
    click.u.button = {1, 1, 100.f, 60.f};
    CHECK(o.handle_event(click));               // a click on the menu is the menu's
    click.type = input::EventType::MouseButtonUp;
    CHECK(o.handle_event(click));
    o.handle_event(motion(780, 430));           // bottom right corner: nothing there
    for (int i = 0; i < 4; ++i) rig.frame();    // ImGui trickles queued mouse events in, one change per frame
    std::printf("    pointer outside the menu: wants_mouse %d\n", o.wants_mouse());
    CHECK(!o.wants_mouse());
    click.type = input::EventType::MouseButtonDown;
    click.u.button = {1, 1, 780.f, 430.f};
    CHECK(!o.handle_event(click));              // the game gets it
    click.type = input::EventType::MouseButtonUp;
    CHECK(!o.handle_event(click));
    for (int i = 0; i < 3; ++i) rig.frame();
    input::Event w;
    w.type = input::EventType::MouseWheel;
    w.u.wheel.dy = 1.f;
    CHECK(!o.handle_event(w));
    o.set_visible(false);
    CHECK(!o.wants_mouse());
    CHECK(!o.handle_event(motion(100, 60)));    // hidden: nothing is consumed
}

NXTEST(relative_mouse_is_released_while_shown_and_restored_when_hidden) {
    Rig rig;
    REQUIRE(rig.make(true));
    Overlay& o = *rig.overlay;
    REQUIRE(platform::set_relative_mouse(true));
    CHECK(platform::relative_mouse());
    o.set_visible(true);
    CHECK(!platform::relative_mouse());      // the menu needs the pointer
    o.set_visible(false);
    CHECK(platform::relative_mouse());       // and the game gets raw aim back
    // a game that was not in relative mode stays out of it
    platform::set_relative_mouse(false);
    o.set_visible(true);
    o.set_visible(false);
    CHECK(!platform::relative_mouse());
}

NXTEST(extra_panels_run_only_while_the_overlay_is_visible) {
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    int runs = 0;
    o.add_panel("extra panel", [&] { ++runs; });
    rig.frame();
    rig.frame();
    CHECK_EQ(runs, 0);
    o.set_visible(true);
    rig.frame();
    rig.frame();
    CHECK_EQ(runs, 2);
    o.set_visible(false);
    rig.frame();
    CHECK_EQ(runs, 2);
    CHECK_EQ(rig.dev->validation_stats().errors, 0ull);
    CHECK_EQ(rig.dev->validation_stats().warnings, 0ull);
}

NXTEST(configured_toggle_key) {
    _putenv_s("NXRT_GFX_OVERLAY_KEY", "F9");
    Rig rig;
    const bool ok = rig.make(false);
    _putenv_s("NXRT_GFX_OVERLAY_KEY", "");
    REQUIRE(ok);
    Overlay& o = *rig.overlay;
    CHECK_EQ(o.toggle_scancode(), static_cast<int>(SDL_SCANCODE_F9));
    CHECK(!o.handle_event(key(SDL_SCANCODE_F1, true)));
    CHECK(!o.visible());
    CHECK(o.handle_event(key(SDL_SCANCODE_F9, true)));
    CHECK(o.visible());
    o.set_toggle_scancode(SDL_SCANCODE_GRAVE);
    CHECK(o.handle_event(key(SDL_SCANCODE_GRAVE, true)));
    CHECK(!o.visible());
}

NXTEST(menu_changes_are_applied_between_frames) {
    // The menu cannot recreate the swapchain in the middle of a frame; apply_pending() does it before the next one.
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    o.set_visible(true);
    rig.frame();
    const uint64_t creates = rig.rend->stats().swapchain_creates;
    o.apply_pending();   // nothing pending: nothing happens
    CHECK_EQ(rig.rend->stats().swapchain_creates, creates);
    CHECK_EQ(rig.dev->validation_stats().errors, 0ull);
}

NXTEST(the_press_that_closes_the_keyboard_does_nothing_in_the_menu) {
    // Play mode gives the keyboard and the menu the same pad, with nothing held back in between (play.cpp poll_pads).
    namespace sk = nxrt::services::swkbdui;
    namespace hid = nxrt::hid;
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    int confirms = 0;
    o.set_menu([&] { confirms += ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false); });
    o.set_visible(true);
    rig.frame();
    bool ok = false;
    std::string text;
    std::thread game([&] {
        sk::Request r;
        r.initial = "Noah";
        ok = sk::ask(r, &text);
    });
    while (!sk::pending(nullptr)) std::this_thread::yield();
    const auto poll = [&](uint64_t b) {
        uint64_t held = o.set_keyboard_pad(b, 0, 0);
        held |= o.set_menu_pad(b, 0, 0);
        rig.frame();
        rig.frame();
        return held;
    };
    const uint64_t a = hid::btn(hid::kBtnA);
    poll(0);
    CHECK(o.keyboard_open());
    for (hid::NpadButtonBit b : {hid::kBtnUp, hid::kBtnUp, hid::kBtnLeft}) {   // to the last key of the last row: OK
        poll(hid::btn(b));
        poll(0);
    }
    poll(a);
    const bool closed = !o.keyboard_open();
    if (!closed) sk::answer(sk::pending(nullptr), false, "");
    game.join();
    REQUIRE(closed);
    CHECK(ok);
    CHECK(text == "Noah");
    for (int i = 0; i < 3; ++i) CHECK_EQ(poll(a) & a, a);   // still down: not for the game, and the menu has not seen it
    CHECK_EQ(confirms, 0);
    poll(0);
    CHECK_EQ(confirms, 0);
    poll(a);                                                // a press of its own
    CHECK_EQ(confirms, 1);
    poll(0);
}

NXTEST(hud_editor_names_the_buttons_of_the_pad_in_use) {
    using namespace nxrt::play;
    PadSettings pad;
    const auto help = [&](PromptStyle s, int kind) { return hud_edit_pad_help(external_menu_glyphs(s, pad, kind), false); };
    const auto has = [](const std::string& s, const char* t) { return s.find(t) != std::string::npos; };
    CHECK(has(help(PromptStyle::Auto, 3), "ZL and ZR size, - and + opacity, L and R pick, A hide, X reset, Y filter, B done."));
    CHECK(has(help(PromptStyle::Auto, 1), "LT and RT size, View and Menu opacity, LB and RB pick, B hide, Y reset, X filter, A done."));
    CHECK(has(help(PromptStyle::Auto, 2), "L2 and R2 size, Create and Options opacity, L1 and R1 pick, Circle hide, Triangle reset, Square filter, Cross done."));
    pad.confirm_a = true;
    CHECK(has(help(PromptStyle::Auto, 1), "A hide, Y reset, X filter, B done."));
    pad.confirm_a = false;
    pad.label_abxy = true;
    CHECK(has(help(PromptStyle::Auto, 1), "A hide, X reset, Y filter, B done."));
}

NXTEST(hud_editor_with_mouse_keyboard_and_pad) {
    namespace hud = nxrt::hud;
    namespace hid = nxrt::hid;
    using nxrt::play::hud_edit_active;
    static constexpr hud::Part kParts[] = {   // the window is 800 x 450: 1 pixel is 2.4 HUD units
        {"list", "", "List", true, true, 0, 0, 240, 600, 0, 0},
        {"map", "", "Map", true, false, 1680, 0, 240, 240, 1920, 0},
        {"arts", "", "Arts", false, true, 1200, 720, 600, 240, 1920, 1080, false, false, false, true},
        {"speech", "", "Speech", false, false, 120, 900, 1680, 110, 960, 1010, true},
        {"quest_marker", "", "Marker", false, false, 96, 240, 120, 132, 156, 300, true, false, true},
    };
    const auto ini = std::filesystem::temp_directory_path() / "nxrt_hud_edit_test.ini";
    { std::ofstream(ini) << "; kept\n[xc3]\nhud_custom = false\n"; }
    nxrt::config_load_file(ini.string().c_str());
    Rig rig;
    REQUIRE(rig.make(false));
    Overlay& o = *rig.overlay;
    hud::set_parts(kParts, 5);
    hud::set_battle(false);
    hud::set_enabled(false);
    hud::set_picture(0, 0, 1, 1);
    bool open = false;
    o.set_menu([&] {
        if (open) nxrt::play::hud_edit_open(o);
        open = false;
        if (hud_edit_active()) nxrt::play::hud_edit_draw(o, false);
    });
    o.set_visible(true);
    open = true;
    const auto frames = [&](int n) { while (n--) rig.frame(); };
    const auto pad = [&](hid::NpadButtonBit b) {   // a short press
        CHECK(o.set_menu_pad(hid::btn(b), 0, 0) == ~0ull);
        frames(2);
        o.set_menu_pad(0, 0, 0);
        frames(2);
    };
    const auto press = [&](int sc) {
        o.handle_event(key(sc, true));
        frames(2);
        o.handle_event(key(sc, false));
        frames(2);
    };
    frames(4);
    REQUIRE(hud_edit_active());
    CHECK(hud::enabled() && hud::editing());

    // The mouse drags the map from the middle of its frame by 100 pixels left and 50 down.
    const auto button = [&](bool down, float x, float y) {
        input::Event e;
        e.type = down ? input::EventType::MouseButtonDown : input::EventType::MouseButtonUp;
        e.u.button = {1, 1, x, y};
        o.handle_event(e);
        frames(3);
    };
    o.handle_event(motion(750, 50));
    frames(3);
    button(true, 750, 50);
    o.handle_event(motion(650, 100));
    frames(3);
    button(false, 650, 100);
    std::printf("    dragged: %s\n", hud::format().c_str());
    CHECK(std::fabs(hud::place(1).x + 240.0f) < 12.0f && std::fabs(hud::place(1).y - 120.0f) < 12.0f);   // 12: it may have snapped
    CHECK_EQ(nxrt::config_get_str("xc3", "hud_layout"), hud::format());
    CHECK(nxrt::config_get_bool("xc3", "hud_custom"));

    // The pad: R picks the next part of the field (the Arts are not one), X puts a part back, A hides, ZR sizes.
    pad(hid::kBtnX);
    CHECK(hud::place(1).own());
    pad(hid::kBtnR);
    pad(hid::kBtnA);
    CHECK(hud::place(0).hidden && !hud::place(1).hidden);
    pad(hid::kBtnA);
    pad(hid::kBtnZR);
    CHECK(!hud::place(0).hidden && std::fabs(hud::place(0).scale - 1.01f) < 0.001f);
    pad(hid::kBtnRight);
    CHECK(hud::place(0).x == 1.0f && hud::place(0).y == 0.0f);
    pad(hid::kBtnY);          // the battle's parts
    pad(hid::kBtnL);
    pad(hid::kBtnA);
    CHECK(hud::place(2).hidden);

    // The keyboard: Shift moves ten units, + and - size.
    press(SDL_SCANCODE_H);
    o.handle_event(key(SDL_SCANCODE_LSHIFT, true));
    frames(2);
    press(SDL_SCANCODE_UP);
    o.handle_event(key(SDL_SCANCODE_LSHIFT, false));
    frames(2);
    press(SDL_SCANCODE_MINUS);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99"));

    // The menu's pieces have a filter of their own, which is empty while no page is open. The selection follows its piece when the page changes.
    // Before it comes the Chain Attack's, where the Arts are the only one here.
    pad(hid::kBtnY);
    pad(hid::kBtnL);
    pad(hid::kBtnRight);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 1 -10 99"));
    pad(hid::kBtnLeft);
    pad(hid::kBtnY);
    const std::string before = hud::format();
    press(SDL_SCANCODE_RIGHT);
    CHECK_EQ(hud::format(), before);
    hud::set_menu_parts({{{"page/mc_A"}, "", "A", {0, 0, 200, 100}}, {{"page/mc_B"}, "", "B", {0, 300, 200, 100}}});
    frames(3);
    pad(hid::kBtnR);
    press(SDL_SCANCODE_RIGHT);
    CHECK_EQ(hud::format(), before + ", page/mc_B 1 0 100");
    hud::set_menu_parts({{{"page/mc_B"}, "", "B", {0, 300, 200, 100}}, {{"page/mc_C"}, "", "C", {0, 500, 200, 100}}});
    frames(3);
    press(SDL_SCANCODE_RIGHT);
    CHECK_EQ(hud::format(), before + ", page/mc_B 2 0 100");
    pad(hid::kBtnX);
    CHECK_EQ(hud::format(), before);
    // Two panels edge to edge: the corner that sizes D, at its lower right, and E's at its upper right are 10 units (4 pixels) apart. Each is
    // sized by its own, though E is the smaller one.
    hud::set_menu_parts({{{"page/mc_D"}, "", "D", {0, 100, 200, 300}}, {{"page/mc_E"}, "", "E", {10, 410, 180, 300}}});
    frames(3);
    o.handle_event(motion(83, 166));   // left of the panel
    frames(3);
    button(true, 83, 166);
    o.handle_event(motion(103, 196));
    frames(3);
    button(false, 103, 196);
    std::printf("    sized: %s\n", hud::format().c_str());
    CHECK(hud::format().find("page/mc_D") != std::string::npos && hud::format().find("page/mc_E") == std::string::npos);
    CHECK(hud::place(5).scale > 1.05f);
    pad(hid::kBtnX);
    CHECK_EQ(hud::format(), before);
    hud::set_menu_parts({});
    frames(3);

    // The opacity: - and + on the pad, O and P, the wheel with Ctrl held; X puts it back with the rest. A part of neither group (the
    // subtitles) has a filter of its own and is drawn with a sample while it is selected.
    CHECK(hud::sample() == -1);
    pad(hid::kBtnY);
    CHECK(hud::sample() == 3);
    pad(hid::kBtnMinus);
    pad(hid::kBtnMinus);
    pad(hid::kBtnPlus);
    press(SDL_SCANCODE_O);
    press(SDL_SCANCODE_O);
    press(SDL_SCANCODE_P);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99, speech 0 0 100 90%"));
    o.handle_event(key(SDL_SCANCODE_LCTRL, true));
    o.handle_event(motion(65, 385));   // beside the panel
    frames(2);
    {
        input::Event e;
        e.type = input::EventType::MouseWheel;
        e.u.wheel = {0, -2.0f};
        o.handle_event(e);
    }
    frames(2);
    o.handle_event(key(SDL_SCANCODE_LCTRL, false));
    frames(2);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99, speech 0 0 100 80%"));
    pad(hid::kBtnX);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99"));

    // A part that stands over the world cannot be moved, by hand or by key. Its size can be changed.
    pad(hid::kBtnR);
    CHECK(hud::sample() == 4);
    press(SDL_SCANCODE_RIGHT);
    pad(hid::kBtnDown);
    o.handle_event(motion(65, 125));
    frames(3);
    button(true, 65, 125);
    o.handle_event(motion(95, 145));
    frames(3);
    button(false, 95, 145);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99"));
    pad(hid::kBtnZR);
    CHECK_EQ(hud::format(), std::string("list 1 0 101, arts 0 -10 99, quest_marker 0 0 101"));
    pad(hid::kBtnX);

    pad(hid::kBtnB);          // done: saved, X and Y no longer reach ImGui
    CHECK(!hud_edit_active());
    CHECK_EQ(nxrt::config_get_str("xc3", "hud_layout"), std::string("list 1 0 101, arts 0 -10 99"));
    std::string text;
    { std::ifstream f(ini); text.assign(std::istreambuf_iterator<char>(f), {}); }
    CHECK(text.find("; kept") != std::string::npos && text.find("list 1 0 101, arts 0 -10 99") != std::string::npos);
    nxrt::config_load_string("");
    std::filesystem::remove(ini);
    hud::set_parts(nullptr, 0);
}
