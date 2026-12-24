// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>

namespace xc3 {
// [xc3] zoom_near_plane: the near plane of a camera that is zoomed in.
//
// The game keeps the near plane at 10 cm for every field of view. Its depth buffer (32-bit float, 1 at the horizon) can
// then tell two surfaces 1,200 m away apart only when they are most of a metre from each other, and story scenes look at
// such rock through a field of view of 16 degrees: where two rocks meet, now one and now the other is in front, and the
// depth of field, which compares the depth with the last picture's, drops what it had smoothed (GitHub issue #32).
//
// The near plane is moved out by as much as the picture is enlarged against the field camera's 40 degrees, and by up to
// half as much again: 39 cm at 16 degrees. What the camera sees there is 11 cm high (7 cm at the field camera's near
// plane), so only something held right against the lens would be cut. 40 degrees or more: the game's value to the bit.
constexpr float kFieldCot = 2.7474774f;   // 1 / tan(40 degrees / 2)
constexpr float kNearExtra = 1.5f;

// cot: 1 / tan(half the vertical field of view).
inline float zoomed_near_plane(float near_plane, float cot) {
    const float enlarged = cot / kFieldCot;
    if (!(enlarged > 1.001f && enlarged < 1000.0f && near_plane > 0.0f)) return near_plane;
    return near_plane * enlarged * std::fmin(enlarged, kNearExtra);
}
}  // namespace xc3
