// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>

namespace nxrt::nvn::be {
// Does a quad of the HUD reach from one side of the picture to the other (`down`: from its top to its bottom), and would it not any more if it
// were narrowed by `fit` (below 1) about the centre? Such a piece (a fade, a tint, a backdrop) keeps the whole width when the HUD is narrowed.
//   corner   its n corners, two numbers each
//   place    its 3x4 transform, by rows
//   layer    null for the flat HUD, else the 4x4 matrix of its perspective layer, by rows; `widened` is what that layer's width is then
//            multiplied by
// XC3: the darkening behind "Who will you assist?" at 21:9. On a perspective layer only a quad that ends at the picture's edges counts: the
// burst of light on that same screen grows past them.
inline bool ui_quad_reaches_across(const float (*corner)[2], unsigned n, const float place[12], const float* layer, bool down, float fit, float widened) {
    float lo = 1e9f, hi = -1e9f;
    for (unsigned j = 0; j < n; ++j) {
        const float u = corner[j][0], v = corner[j][1];
        const float x = place[0] * u + place[1] * v + place[3], y = place[4] * u + place[5] * v + place[7];
        float side = down ? y : x;
        if (layer) {
            const float z = place[8] * u + place[9] * v + place[11], *r = layer + (down ? 4 : 0);
            const float w = layer[14] * z + layer[15];
            if (!(w > 1e-6f)) return false;
            side = (r[0] * x + r[1] * y + r[2] * z + r[3]) / w * widened;
        }
        lo = std::min(lo, side);
        hi = std::max(hi, side);
    }
    if (!(lo <= -0.98f && hi >= 0.98f)) return false;   // corners that are no numbers too
    if (layer) return lo >= -1.06f && hi <= 1.06f;
    return lo * fit > -1.0f || hi * fit < 1.0f;
}
}  // namespace nxrt::nvn::be
