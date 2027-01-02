// SPDX-License-Identifier: GPL-3.0-or-later
// Which distant characters get a new pose in every step of the game (xc3_far_animation.cpp).
#pragma once
#include <cstdint>

namespace xc3::far_animation {
constexpr uint16_t kHeld = 1 << 1;      // flag: the last pose stays for this step
constexpr uint16_t kBlended = 1 << 2;   // flag: a new pose every fifth step, mixed in over the steps between

// `level` is the game's own level of detail (0 near, 3 far, 4 not drawn), `outside` is set when the character is out of the
// camera's view, `seen` is the share of the picture it covered when last drawn, 0 behind something else.
// Only someone who can be seen: the rest stay as cheap as the game makes them.
inline bool every_step(int level, bool outside, float seen) { return level >= 2 && !outside && seen > 0.0f; }

inline uint16_t without_waiting(uint16_t flags) { return static_cast<uint16_t>(flags & ~(kHeld | kBlended)); }
}  // namespace xc3::far_animation
