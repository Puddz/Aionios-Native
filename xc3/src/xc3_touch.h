// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace xc3 {
// Invert the centred HUD viewport from nvn_replay for the current client size.
// The padding is outside the touch screen and must not trigger edge controls.
inline bool map_touch(int x, int y, int width, int height, float scale, int& tx, int& ty) {
    if (width <= 0 || height <= 0) return false;
    const int w = scale > 1.01f ? (std::max)(1, int(std::lround(width / scale))) : width;
    const int h = scale > 0 && scale < 0.99f ? (std::max)(1, int(std::lround(height * scale))) : height;
    x -= (width - w) / 2;
    y -= (height - h) / 2;
    if (x < 0 || x >= w || y < 0 || y >= h) return false;
    tx = int(int64_t(x) * 1280 / w);
    ty = int(int64_t(y) * 720 / h);
    return true;
}
}  // namespace xc3
