// SPDX-License-Identifier: GPL-3.0-or-later
// nxrt::nvn::be::ui_quad_reaches_across (nvn_ui_quad.h): which pieces of the HUD keep the whole width when it is narrowed.
#include <cmath>
#include <limits>

#include "test_framework.h"

#include "nvn/nvn_ui_quad.h"

NXTEST_GROUP(ui_quad)

namespace {

// A picture of w x h units about the middle, as two triangles.
struct Quad { float c[6][2]; };
Quad quad(float w, float h) {
    const float x = w / 2, y = h / 2;
    return {{{-x, -y}, {x, -y}, {x, y}, {-x, -y}, {x, y}, {-x, y}}};
}
// Flat HUD: 2 x 2 units are the picture. Moved by (dx, dy).
struct Place { float m[12]; };
Place flat(float s, float dx = 0, float dy = 0) { return {{s, 0, 0, dx, 0, s, 0, dy, 0, 0, 0, 0}}; }

// A perspective layer of 1 x 9/16 units about (0.5, 9/32), 60 degrees high, with the width of a 21:9 view (4/3 of the console's).
constexpr float kC = 0.487139f, kY = 1.7320508f, kWide = 4.0f / 3.0f;
const float kLayer[16] = {kY * 9 / 16 / kWide, 0, 0, -kY * 9 / 32 / kWide, 0, -kY, 0, kY * 9 / 32, 0, 0, -1, kC, 0, 0, -1, kC};

bool across(const Quad& q, const Place& p, float fit, bool down = false) { return nxrt::nvn::be::ui_quad_reaches_across(q.c, 6, p.m, nullptr, down, fit, 1); }
bool across_layer(const Quad& q, float s, float dz = 0) {
    const float m[12] = {s, 0, 0, 0.5f, 0, s, 0, 9.0f / 32, 0, 0, 0, dz};
    return nxrt::nvn::be::ui_quad_reaches_across(q.c, 6, m, kLayer, false, 0.75f, kWide);
}

}  // namespace

NXTEST(flat_backdrops_keep_the_width) {
    CHECK(across(quad(2, 2), flat(1), 0.75f));
    CHECK(across(quad(2, 0.2f), flat(1, 0, 0.9f), 0.75f));      // a band along the bottom
    CHECK(across(quad(2.02f, 2), flat(1), 0.75f));
    CHECK(!across(quad(1.9f, 2), flat(1), 0.75f));              // a panel
    CHECK(!across(quad(2, 2), flat(1, 0.3f), 0.75f));           // sliding in
}

NXTEST(one_that_still_covers_the_picture_is_narrowed_with_the_rest) {
    CHECK(!across(quad(3, 3), flat(1), 0.75f));
    CHECK(across(quad(2.5f, 2.5f), flat(1), 0.75f));
}

NXTEST(tall_pictures_look_at_top_and_bottom) {
    CHECK(across(quad(2, 2), flat(1), 0.9f, true));
    CHECK(across(quad(0.5f, 2), flat(1), 0.9f, true));
    CHECK(!across(quad(2, 1.5f), flat(1), 0.9f, true));
}

NXTEST(on_a_perspective_layer_only_what_ends_at_the_edges) {
    const float w = kC / (kY * 9 / 32) * 0.5f * 2;              // the width of the picture at the layer's own depth
    const Quad backdrop = quad(w, w * 9 / 16);
    CHECK(across_layer(backdrop, 1));
    CHECK(!across_layer(backdrop, 0.9f));                       // smaller
    CHECK(!across_layer(backdrop, 1.2f));                       // a burst that grows past the edges
    CHECK(!across_layer(backdrop, 1, -0.2f));                   // the same one further away
    CHECK(!across_layer(backdrop, 1, 1));                       // behind the eye
}

NXTEST(corners_that_are_no_numbers) {
    Quad q = quad(2, 2);
    for (auto& c : q.c) c[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!across(q, flat(1), 0.75f));
}
