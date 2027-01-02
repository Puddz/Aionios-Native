// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_far_animation.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace xc3::far_animation;

int main() {
    assert(every_step(2, false, 0.0025f));          // 42 m away in Colony 9, in full view
    assert(every_step(3, false, 0.0004f));          // 112 m away on Yzana Plains
    assert(!every_step(0, false, 0.1f) && !every_step(1, false, 0.02f));   // near: the game does it already
    assert(!every_step(3, true, 0.0025f));          // out of the camera's view
    assert(!every_step(2, false, 0.0f));            // behind a wall
    assert(!every_step(2, false, std::nanf("")));
    assert(!every_step(-1, false, 0.1f));

    assert(without_waiting(0x2) == 0 && without_waiting(0x4) == 0 && without_waiting(0x6) == 0);
    assert(without_waiting(0xfff7) == 0xfff1);      // the other flags stay, the forced full step (bit 4) too
    std::puts("far animation: passed");
}
