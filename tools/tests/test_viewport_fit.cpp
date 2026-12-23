// SPDX-License-Identifier: GPL-3.0-or-later
// nvn_viewport_fit.h: a viewport over the whole target must reach the last pixel row of its rounded image at every scale.
#include "nvn_viewport_fit.h"
#include <cmath>
#include <cstdio>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using nxrt::nvn::scale_viewport_side;

int main() {
    // Xenoblade Chronicles 3 at 1080p with its scene at 75 %: ambient occlusion maps of 240 x 135 at 1.5.
    float at = 0, len = 135;
    scale_viewport_side(at, len, 1.5f, 135, 203);
    assert(at == 0 && len == 203);

    unsigned short_before = 0;
    for (int out = 360; out <= 4320; out += 8)
        for (uint32_t size = 1; size <= 1280; ++size) {
            const float scale = static_cast<float>(out) / 720.0f;
            const uint32_t image = static_cast<uint32_t>(std::lround(size * scale));
            if (!image) continue;
            at = 0, len = static_cast<float>(size);
            scale_viewport_side(at, len, scale, size, image);
            assert(at == 0 && len == static_cast<float>(image));
            short_before += static_cast<float>(size) * scale <= static_cast<float>(image) - 0.5f;   // the last pixel's centre missed
            // the far half of the target: ends on the image's edge, starts where the near half ends
            const float half = static_cast<float>(size / 2);
            float a = 0, n = half, b = half, m = static_cast<float>(size) - half;
            scale_viewport_side(a, n, scale, size, image);
            scale_viewport_side(b, m, scale, size, image);
            assert(size < 2 || a + n == b);
            assert(std::fabs(b + m - static_cast<float>(image)) < 0.001f);
        }
    // Anything that does not end on the target's edge is multiplied, as before.
    at = 10, len = 50;
    scale_viewport_side(at, len, 1.5f, 135, 203);
    assert(at == 15 && len == 75);
    at = 0, len = 4096;
    scale_viewport_side(at, len, 1.5f, 135, 203);
    assert(at == 0 && len == 6144);
    std::printf("viewport sides: whole targets covered at every scale, %u of them were a row short before\n", short_before);
}
