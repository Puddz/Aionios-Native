// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <volk.h>

namespace nxrt::nvn::be::gpu {
// Set zero is walked in reflection order, but Vulkan consumes dynamic
// offsets by increasing binding number. Compute the permutation once.
struct DynamicUniforms {
    static constexpr unsigned capacity = 16;
    uint8_t count = 0;
    uint8_t rank[capacity]{};

    void configure(std::vector<VkDescriptorSetLayoutBinding>& bindings, uint32_t limit) {
        if (bindings.size() > capacity) return;
        unsigned n = 0;
        for (const auto& b : bindings) {
            if (b.descriptorCount != 1) return;
            if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) ++n;
            else if (b.descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) return;
        }
        if (!n || n > limit) return;
        for (unsigned i = 0; i < bindings.size(); ++i) {
            const auto& b = bindings[i];
            if (b.descriptorType != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) continue;
            for (const auto& other : bindings)
                if (other.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && other.binding < b.binding)
                    ++rank[i];
        }
        for (auto& b : bindings)
            if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
                b.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        count = static_cast<uint8_t>(n);
    }

    // Only the low 32 bits move to the bind command. Keep the aligned
    // high part and the exact range in the descriptor and its cache key.
    static uint32_t split(VkDescriptorBufferInfo& info) {
        if (info.range == VK_WHOLE_SIZE) return 0;
        const auto offset = static_cast<uint32_t>(info.offset);
        info.offset -= offset;
        return offset;
    }
};

struct BoundUniformOffsets {
    uint32_t offsets[DynamicUniforms::capacity]{};
    bool update(const uint32_t* values, unsigned count) {
        const auto bytes = count * sizeof(uint32_t);
        if (!count || std::memcmp(offsets, values, bytes) == 0) return false;
        std::memcpy(offsets, values, bytes);
        return true;
    }
};
}  // namespace nxrt::nvn::be::gpu
