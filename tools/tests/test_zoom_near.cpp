// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_zoom_near.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

static int bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++bad; } } while (0)

static float cot(double degrees) { return static_cast<float>(1.0 / std::tan(degrees * 3.14159265358979 / 360.0)); }

int main() {
    using xc3::zoomed_near_plane;
    // the field camera and anything wider: the game's value to the bit
    for (double d : {40.0, 40.01, 45.0, 65.0, 100.0}) CHECK(zoomed_near_plane(0.1f, cot(d)) == 0.1f);
    // the two shots of issue #32
    CHECK(std::fabs(zoomed_near_plane(0.1f, 7.08941f) - 0.387f) < 0.001f);
    CHECK(std::fabs(zoomed_near_plane(0.1f, 5.90784f) - 0.323f) < 0.001f);
    // it only grows with the zoom, without a step, and the picture at the near plane is never more than half as high again
    float last = 0.1f;
    for (double d = 40.0; d > 1.0; d -= 0.05) {
        const float c = cot(d), n = zoomed_near_plane(0.1f, c);
        CHECK(n >= last && n < last * 1.12f);
        CHECK(n / c <= 0.1f / xc3::kFieldCot * 1.5001f);
        last = n;
    }
    // nonsense is left alone
    CHECK(zoomed_near_plane(0.0f, 7.0f) == 0.0f);
    CHECK(zoomed_near_plane(0.1f, 0.0f) == 0.1f);
    CHECK(zoomed_near_plane(0.1f, -7.0f) == 0.1f);
    CHECK(zoomed_near_plane(0.1f, std::numeric_limits<float>::infinity()) == 0.1f);
    CHECK(zoomed_near_plane(0.1f, std::numeric_limits<float>::quiet_NaN()) == 0.1f);
    std::puts(bad ? "FAILED" : "test_zoom_near: ok");
    return bad != 0;
}
