// SPDX-License-Identifier: GPL-3.0-or-later
// The HUD editor's geometry and its saved text (nxrt/hud_parts.h).
#include "test_framework.h"

#include <cmath>
#include <string>
#include <vector>

#include "nxrt/gfx_tuning.h"
#include "nxrt/hud_parts.h"

NXTEST_GROUP(gfx_hud_parts)

namespace {

namespace hud = nxrt::hud;
constexpr hud::Part kParts[] = {
    {"list", "", "List", true, true, 0, 10, 300, 600, 0, 0},
    {"map", "", "Map", true, false, 1600, 0, 300, 400, 1920, 0},
    {"arts", "", "Arts", false, true, 1000, 700, 700, 300, 1920, 1080},
    {"speech", "", "Speech", false, false, 360, 900, 1200, 110, 960, 1010, true},
};
void start() {
    hud::set_parts(kParts, 4);
    hud::set_enabled(true);
    nxrt::gfx::tuning().ui_squeeze.store(1.0f);
}
bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

}  // namespace

NXTEST(own_place_is_untouched) {
    start();
    for (int i = 0; i < 4; ++i) {
        const hud::Root r = hud::root(i);
        CHECK(r.scale == 1.0f && r.x == 0.0f && r.y == 0.0f && !r.hidden && r.opacity == 1.0f);
    }
    CHECK(hud::format().empty());
}

NXTEST(size_keeps_the_anchor) {
    start();
    hud::set_place(1, {-100.0f, 50.0f, 0.5f, false});
    const hud::Root r = hud::root(1);
    CHECK(near(r.x + r.scale * 1920.0f, 1820.0f));   // the anchor, moved by the place alone
    CHECK(near(r.y, 50.0f));
    const hud::Box b = hud::box(1);
    CHECK(near(b.x, 1660.0f) && near(b.y, 50.0f) && near(b.w, 150.0f) && near(b.h, 200.0f));
}

NXTEST(place_comes_after_the_base) {
    start();
    hud::set_base(2, {0.5f, 960.0f - 40.0f, 540.0f});   // half the size in the corner, moved in by 40
    hud::set_place(2, {10.0f, -20.0f, 2.0f, false});
    const hud::Root r = hud::root(2);
    CHECK(near(r.scale, 1.0f));
    CHECK(near(r.x + r.scale * 1920.0f, 1920.0f - 40.0f + 10.0f));
    CHECK(near(r.y + r.scale * 1080.0f, 1080.0f - 20.0f));
}

NXTEST(off_keeps_the_places) {
    start();
    hud::set_place(0, {5.0f, 6.0f, 1.0f, true});
    hud::set_enabled(false);
    CHECK(hud::root(0).x == 0.0f && !hud::root(0).hidden);
    hud::set_enabled(true);
    CHECK(hud::root(0).x == 5.0f && hud::root(0).hidden);
}

NXTEST(text_round_trip) {
    start();
    hud::set_place(1, {-24.4f, 10.0f, 0.9f, false});
    hud::set_place(2, {0.0f, 0.0f, 1.0f, true});
    const std::string t = hud::format();
    CHECK_EQ(t, std::string("map -24 10 90, arts 0 0 100 hidden"));
    hud::reset();
    hud::parse(t);
    CHECK_EQ(hud::format(), t);
    CHECK(near(hud::place(1).scale, 0.9f) && hud::place(2).hidden && hud::place(0).own());
}

NXTEST(opacity_in_the_text) {
    start();
    hud::set_place(1, {5.0f, 0.0f, 1.0f, false, 0.35f});
    hud::set_place(2, {0.0f, 0.0f, 1.0f, true, 0.5f});
    hud::set_place(3, {0.0f, 0.0f, 1.0f, false, 0.0f});
    const std::string t = hud::format();
    CHECK_EQ(t, std::string("map 5 0 100 35%, arts 0 0 100 hidden 50%, speech 0 0 100 0%"));
    hud::reset();
    CHECK(hud::root(1).opacity == 1.0f);
    hud::parse(t);
    CHECK_EQ(hud::format(), t);
    CHECK(near(hud::root(1).opacity, 0.35f) && !hud::root(1).hidden && hud::root(2).hidden && hud::root(3).opacity == 0.0f);
    hud::set_enabled(false);
    CHECK(hud::root(1).opacity == 1.0f);
    hud::set_enabled(true);
    hud::parse("map 0 0 100 40% hidden, arts 0 0 100 900%, list 0 0 100 -5%, speech 0 0 100 soon");   // the words in any order, out of range, unknown
    CHECK(hud::place(1).hidden && near(hud::place(1).opacity, 0.4f) && hud::place(2).own() && hud::place(0).opacity == 0.0f && hud::place(3).own());
    hud::set_place(1, {0.0f, 0.0f, 1.0f, false, NAN});
    CHECK(hud::place(1).opacity == 1.0f);
}

NXTEST(sample_only_while_the_editor_is_open) {
    start();
    hud::set_sample(3);
    hud::edit_frame();
    CHECK(hud::sample() == 3);
    hud::set_sample(-1);
    CHECK(hud::sample() == -1);
}

// What stands over the world is where the game puts it: only its size, its opacity and hiding are the player's.
NXTEST(a_pinned_part_has_no_place) {
    static constexpr hud::Part kPinned[] = {{"marker", "", "Marker", false, false, 400, 200, 120, 130, 460, 260, true, false, true}};
    hud::set_parts(kPinned, 1);
    hud::set_enabled(true);
    hud::set_place(0, {-3000.0f, 70.0f, 1.5f, false, 0.8f});
    CHECK_EQ(hud::format(), std::string("marker 0 0 150 80%"));
    const hud::Place far = hud::keep_in_view(0, {5000.0f, 0.0f, 1.0f, false});
    CHECK(far.x == 5000.0f);
    hud::parse("marker 90 -40 50");
    CHECK_EQ(hud::format(), std::string("marker 0 0 50"));
    const hud::Box b = hud::box(0);
    CHECK(near(b.x, 430.0f) && near(b.y, 230.0f) && near(b.w, 60.0f));   // about its own point
    start();
}

NXTEST(broken_text_is_harmless) {
    start();
    hud::parse("nothing 1 2 3, map 1 2, ,, list 7 8 9999 hidden, arts nan 0 100, map -99999 0 100, list");
    CHECK(near(hud::place(0).scale, hud::kMaxScale) && hud::place(0).hidden && hud::place(0).x == 7.0f);
    CHECK(hud::place(2).own());
    CHECK(hud::place(1).x >= -4.0f * hud::kWidth);
    hud::parse("");
    CHECK(hud::format().empty());
}

NXTEST(load_leaves_an_unchanged_text_alone) {
    start();
    hud::load("map 10 0 100");
    CHECK(hud::place(1).x == 10.0f);
    hud::set_place(1, {33.0f, 0.0f, 1.0f, false});
    const std::string t = hud::save();
    hud::load(t);
    CHECK(hud::place(1).x == 33.0f);
    hud::set_place(1, {44.0f, 0.0f, 1.0f, false});       // never saved: the saved text wins
    hud::load(t);
    CHECK(hud::place(1).x == 33.0f);
}

// The pieces of a menu page (set_menu_parts): numbered after the parts, their places kept by path.
NXTEST(menu_pieces_come_after_the_parts) {
    start();
    hud::set_menu_parts({{{"page/mc_List"}, "", "List", {100, 200, 400, 600}}, {{"page/mc_Card*", "page/mc_Back*"}, "", "Cards", {1400, 700, 500, 300}}});
    CHECK_EQ(hud::count(), 4);        // not before the editor's next frame
    hud::edit_frame();
    REQUIRE(hud::count() == 6);
    CHECK(hud::part(4).menu && !hud::part(4).field && std::string(hud::part(5).id) == "page/mc_Card*");
    hud::set_place(5, {-100.0f, 20.0f, 0.5f, false});   // at the lower right, so it shrinks towards that corner
    const hud::Box b = hud::box(5);
    CHECK(near(b.x + b.w, 1800.0f) && near(b.y + b.h, 1020.0f) && near(b.w, 250.0f));
    CHECK(near(hud::place(5).x, -100.0f) && near(hud::place(5).y, 20.0f));
    CHECK(hud::menu_changing() && hud::menu_moved());

    // The game module gets the place for every path, as a move of the whole HUD: (x, y) + scale * p for a point p of it.
    std::vector<hud::MenuRoot> roots;
    hud::menu_roots(&roots);
    REQUIRE(roots.size() == 2);
    for (const hud::MenuRoot& r : roots)
        CHECK(near(r.root.scale, 0.5f) && near(r.root.x + 0.5f * 1900.0f, 1800.0f) && near(r.root.y + 0.5f * 1000.0f, 1020.0f));

    // The same page again changes nothing; another one leaves the places of this one alone.
    hud::set_menu_parts({{{"other/"}, "", "Other", {0, 0, 300, 100}}});
    hud::edit_frame();
    CHECK_EQ(hud::count(), 5);
    CHECK(hud::place(4).own() && hud::part(5).id[0] == 0);
    CHECK_EQ(hud::menu_roots(&roots), hud::menu_roots(nullptr));
    CHECK_EQ(roots.size(), size_t{2});
    hud::reset();
    CHECK(!hud::menu_moved());
}

NXTEST(menu_places_in_the_text) {
    start();
    const std::string t = "map 5 0 100, other/ 0 -20 100 50%, page/mc_Card* 850 520 50, page/mc_List/mc_Row* -30 0 100 hidden";
    hud::parse(t);
    CHECK_EQ(hud::format(), t);       // without the page on the screen
    std::vector<hud::MenuRoot> roots;
    const uint64_t before = hud::menu_roots(&roots);
    REQUIRE(roots.size() == 3);
    CHECK(roots[0].path == "other/" && near(roots[0].root.opacity, 0.5f) && roots[2].root.hidden);
    hud::set_enabled(false);
    CHECK(!hud::menu_moved() && hud::menu_roots(&roots) != before && roots.empty());
    hud::set_enabled(true);
    CHECK(hud::menu_roots(&roots) != before && roots.size() == 3);

    // A piece put back to the game's place leaves the text.
    hud::set_menu_parts({{{"page/mc_Card*"}, "", "Cards", {1400, 700, 500, 300}}});
    hud::edit_frame();
    REQUIRE(hud::count() == 5);
    CHECK(near(hud::place(4).scale, 0.5f) && near(hud::place(4).x, -100.0f) && near(hud::place(4).y, 20.0f));
    hud::set_place(4, {});
    CHECK_EQ(hud::format(), std::string("map 5 0 100, other/ 0 -20 100 50%, page/mc_List/mc_Row* -30 0 100 hidden"));
    hud::parse("page/ 0 0 100, /x 1, page/mc_A nan 0 100");
    CHECK(hud::format().empty());
}

NXTEST(all_of_a_part_that_roams_stays_in_view) {
    static constexpr hud::Part part[] = {{"row", "", "Row", false, false, 30, 765, 785, 205, 0, 1080, false, false, false, true, true}};
    hud::set_parts(part, 1);
    hud::set_enabled(true);
    nxrt::gfx::tuning().ui_squeeze.store(1.0f);
    hud::set_away(0, 538.0f, 80.0f);                     // the game shows it in the middle for now
    CHECK(near(hud::box(0).x, 568.0f) && near(hud::box(0).y, 845.0f));
    CHECK(near(hud::root(0).x, 0.0f) && near(hud::root(0).y, 0.0f));
    hud::set_place(0, {-516.0f, -145.0f});
    CHECK(near(hud::box(0).x, 52.0f) && near(hud::root(0).x, -516.0f));
    hud::set_away(0, 0.0f, 0.0f);                        // and now at the left: the same move would take it off the screen
    CHECK(near(hud::box(0).x, 0.0f) && near(hud::root(0).x, -30.0f) && near(hud::box(0).y, 620.0f));
    CHECK(near(hud::place(0).x, -516.0f));               // the player's place stays
    CHECK(near(hud::keep_in_view(0, hud::place(0)).x, -30.0f));
    hud::set_place(0, {0.0f, 0.0f, 0.5f});
    hud::set_away(0, 538.0f, 80.0f);
    CHECK(near(hud::box(0).x, 284.0f) && near(hud::box(0).w, 392.5f));
}

NXTEST(some_of_a_part_stays_in_view) {
    start();
    hud::Place p = hud::keep_in_view(1, {5000.0f, -5000.0f, 1.0f, false});
    hud::Box b = hud::box_at(1, p);
    CHECK(near(b.x, 1920.0f - hud::kKeepInView) && near(b.y + b.h, hud::kKeepInView));
    nxrt::gfx::tuning().ui_squeeze.store(4.0f / 3.0f);   // a centred HUD at 21:9 has 320 units free on each side
    p = hud::keep_in_view(1, {5000.0f, 0.0f, 1.0f, false});
    b = hud::box_at(1, p);
    CHECK(near(b.x, 2240.0f - hud::kKeepInView));
    CHECK(near(hud::view().x, -320.0f) && near(hud::view().w, 2560.0f));
    nxrt::gfx::tuning().ui_squeeze.store(0.9f);          // 16:10: 60 units over and under it
    CHECK(near(hud::view().y, -60.0f) && near(hud::view().h, 1200.0f));
    nxrt::gfx::tuning().ui_squeeze.store(1.0f);
}
