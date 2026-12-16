// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace nxrt::nvn::be::gpu {
constexpr uint32_t mip_size(uint32_t size, uint32_t level) {
    return level >= 32 ? 1u : std::max(1u, size >> level);
}
constexpr uint32_t target_layers(bool volume, uint32_t depth, uint32_t array_layers, uint32_t level) {
    return volume ? mip_size(depth, level) : std::max(1u, array_layers);
}
constexpr bool valid_layer_range(uint32_t total, uint32_t first, uint32_t count) {
    return first < total && count && count <= total - first;
}
}  // namespace nxrt::nvn::be::gpu
