// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace nxrt::nvn {
// One side of a viewport (its start and length, in the game's pixels) on a target drawn at a resolution scale. A target whose scaled size
// is not a whole number is rounded to one: 135 rows at 1.5 are 202.5, the image has 203. An edge of the viewport that lies on the target's
// edge therefore goes to the image's own edge, or the last row is never drawn: Xenoblade Chronicles 3's ambient occlusion kept a black one,
// and its blur spread that into a dark band along the bottom of the picture. Every other edge is multiplied by the scale.
inline void scale_viewport_side(float& at, float& len, float scale, uint32_t target, uint32_t image) {
    const float end = at + len, edge = static_cast<float>(target);
    const bool at_edge = target != 0 && end == edge;
    at *= scale;
    len = at_edge ? static_cast<float>(image) - at : len * scale;
}
}  // namespace nxrt::nvn
