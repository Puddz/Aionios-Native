// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace combat {
// Input and draw run on the same UI thread. Position is in canvas pixels.
enum class Command : std::uint32_t {
    query, toggle, visibility, close, previous, next, up, down, select, back, scope, metric, click, motion, release
};
struct InputV1 {
    std::uint32_t version=1,size=sizeof(InputV1);
    Command command{};
    float x{},y{};
};
using InputFnV1 = int (*)(void*,const InputV1*) noexcept;
}
