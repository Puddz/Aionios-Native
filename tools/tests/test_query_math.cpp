// SPDX-License-Identifier: GPL-3.0-or-later
// Build with the lift's C++20 flags and include paths plus xc3/src.
#include "xc3_query.h"
#include <cassert>
#include <initializer_list>
#include <limits>

int main() {
    const Xc3Point a{0, 0, 0}, b{1, 0, 0}, c{0, 1, 0};
    for (bool reverse : {false, true}) {
        auto miss = [&](Xc3Point p) {
            return reverse ? xc3_outside(a, c, b, p) : xc3_outside(a, b, c, p);
        };
        assert(!miss(a));
        assert(!miss({0.2f, 0.3f, 0}));
        assert(!miss({0.5f, 0.5f, 0}));
        assert(!miss({0.5f, -0.01f, 0}));
        assert(!miss({-0.007f, -0.007f, 0}));
        assert(miss({0.5f, -0.0101f, 0}));
        assert(miss({-0.008f, -0.008f, 0}));
        assert(miss({0.6f, 0.6f, 0}));
        assert(!miss({std::numeric_limits<float>::quiet_NaN(), 0, 0}));
    }
    assert(!xc3_outside(a, b, b, {1, 1, 0}));
}
