// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_touch.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

int main() {
    int x, y;
    auto test = [&](int w, int h, float scale, int left, int top) {
        auto hit = [&](int px, int py) { return xc3::map_touch(px, py, w, h, scale, x, y); };
        assert(hit(w/2, h/2) && x == 640 && y == 360);
        assert(hit(left, top) && !x && !y);
        assert(hit(w-left-1, h-top-1) && x == 1279 && y == 719);
        assert(!hit(left-1, top) && !hit(left, top-1));
        assert(!hit(w-left, h/2) && !hit(w/2, h-top));
    };
    test(1280, 800, .9f, 0, 40);
    test(1920, 1200, .9f, 0, 60);
    test(1280, 720, 1, 0, 0);
    test(2560, 1080, 4.f/3, 320, 0);
    test(2560, 720, 2, 640, 0);
    test(1280, 800, 1, 0, 0);
    assert(!xc3::map_touch(0, 0, 0, 0, .9f, x, y));
}
