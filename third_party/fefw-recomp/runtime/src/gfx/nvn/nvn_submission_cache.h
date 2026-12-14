// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <unordered_map>
#include <vector>
#include <volk.h>

namespace nxrt::nvn::be::gpu {
// First-use mirror uploads have already captured the CPU bytes. Batch only
// consecutive, disjoint transfers and preserve the order of every other
// prologue operation, including a split into a new command buffer.
struct GeometryBatch {
    VkBuffer src = VK_NULL_HANDLE, dst = VK_NULL_HANDLE;
    VkBufferCopy regions[32];
    unsigned count = 0;

    template<class Emit> void flush(Emit emit) {
        if (!count) return;
        emit(src, dst, count, regions);
        count = 0;
    }

    template<class Emit> void append(Emit emit, VkBuffer from, VkBuffer to, const VkBufferCopy& r) {
        if (count) {
            auto& prev = regions[count - 1];
            const auto end = prev.dstOffset + prev.size;
            if (src != from || dst != to || r.dstOffset < end) {
                flush(emit);
            } else if (r.dstOffset == end && r.srcOffset == prev.srcOffset + prev.size) {
                prev.size += r.size;
                return;
            } else if (count == std::size(regions)) {
                flush(emit);
            }
        }
        src = from;
        dst = to;
        regions[count++] = r;
    }
};

struct ReusableSets {
    // These are allocations, not cached bindings. A set is handed out at
    // most once per slot cycle, even when a submission splits command buffers.
    struct SetList {
        std::vector<VkDescriptorSet> sets;
        size_t next = 0;
    };
    std::unordered_map<VkDescriptorSetLayout, SetList> reusable;
    uint64_t reusable_count = 0, layout_gen = 0;

    // False means the caller must reset the Vulkan pools as well.
    bool rewind(uint64_t gen, size_t pool_index, uint64_t live) {
        if (layout_gen != gen || pool_index || live > 8192 || live - reusable_count > 256) {
            reusable.clear();
            layout_gen = gen;
            reusable_count = 0;
            return false;
        }
        for (auto& entry : reusable) entry.second.next = 0;
        return true;
    }

    template<class Allocate> VkDescriptorSet take(VkDescriptorSetLayout layout, Allocate allocate) {
        auto& list = reusable[layout];
        if (list.next < list.sets.size()) return list.sets[list.next++];
        const VkDescriptorSet ds = allocate();
        if (ds) {
            list.sets.push_back(ds);
            ++list.next;
            ++reusable_count;
        }
        return ds;
    }
};
}  // namespace nxrt::nvn::be::gpu
