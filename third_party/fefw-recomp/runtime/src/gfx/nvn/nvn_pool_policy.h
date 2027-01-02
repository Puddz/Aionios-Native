// SPDX-License-Identifier: GPL-3.0-or-later
// Pure pool import/destruction policy helpers shared between nvn_gpu_pool.cpp and unit tests.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace nxrt::nvn::be::gpu {

// Preserve the original contiguous prefix, even when the device cannot address the whole pool.
inline uint64_t pool_import_limit(uint64_t buffer, uint64_t allocation, uint64_t align) {
    const uint64_t limit = buffer && allocation ? std::min(buffer, allocation) : (buffer ? buffer : allocation);
    return limit ? limit & ~(align - 1) : UINT64_MAX;
}

// A budget is advisory. Only postpone speculative pinning, never reject a real binding.
inline bool pool_defer_prefetch(uint32_t vendor, VkPhysicalDeviceType type, uint64_t size, uint64_t used, uint64_t budget) {
    return vendor == 0x1002 && type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU && budget &&
           (used >= budget || size > budget - used);
}

inline uint32_t pool_host_type(const VkPhysicalDeviceMemoryProperties& props, uint32_t host, uint32_t buffer) {
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if (!(host & buffer & (1u << i))) continue;
        // The pools use no protected resources, and not the types that go past the card's caches ([gfx] progress_markers turns deviceCoherentMemory on).
        const auto flags = props.memoryTypes[i].propertyFlags;
        if (!(flags & (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD))) return i;
    }
    return UINT32_MAX;
}

constexpr uint32_t kVendorNvidia = 0x10DE;

// Capture uploads come from snapshots and write-back splits at both boundaries.
// Large skinning buffers can keep their 128 MiB mirrors without pinning 128 MiB
// of host memory for a small write. Only use this on the tested NVIDIA path.
inline uint64_t pool_host_stride(uint64_t stride, bool viewed, bool capture, uint32_t vendor_id, bool explicit_chunk) {
    if (!viewed && capture && vendor_id == kVendorNvidia && stride == (128ull << 20) && !explicit_chunk)
        return 32ull << 20;
    return stride;
}

// Auto decision for unviewed (VAMM / MapPhysicalMemory) chunking when [nvn] pool_chunk_unviewed is unset.
// NVIDIA always chunks; non-NVIDIA (AMD/Intel) chunks under mirror_capture using disjoint 32 MiB host slices. Combined
// with 12 MiB mirror overlap (covering 4K NV12 0xBDD800 SSBOs with 0 escapes) and cross-chunk transfer/SSBO handling,
// this eliminates the RX 6800 XT 4K DLC film flicker (verified 2026-12-02: 60.0 fps, 0 escapes, 0 errors) while fixing
// #162/#163 by default without whole-pool VAMM pinning.
inline bool pool_chunk_unviewed_auto(uint32_t vendor_id, bool mirror_capture) {
    return vendor_id == kVendorNvidia || mirror_capture;
}

// True when a non-NVIDIA disjoint unviewed span [s0, s1) would overlap at least one already-imported chunk.
template <class ChunkImportedFn>
inline bool pool_span_overlaps_disjoint_chunk(bool viewed, uint64_t clen, uint64_t stride, uint32_t vendor_id,
                                              uint64_t s0, uint64_t s1, size_t chunk_count,
                                              ChunkImportedFn&& chunk_imported) {
    if (viewed || !stride || clen != stride || vendor_id == kVendorNvidia || s1 <= s0 || chunk_count == 0) {
        return false;
    }
    const uint64_t k0 = s0 / stride;
    const uint64_t k1 = std::min<uint64_t>((s1 - 1) / stride + 1, static_cast<uint64_t>(chunk_count));
    for (uint64_t k = k0; k < k1; ++k) {
        if (chunk_imported(static_cast<size_t>(k))) return true;
    }
    return false;
}

// True when [off, off + size) lies inside the pool but crosses past the end of its starting chunk.
inline bool pool_range_crosses_chunk(uint64_t off, uint64_t size, uint64_t stride, uint64_t clen, uint64_t pool_size) {
    if (!size || !stride || off >= pool_size || size > pool_size - off) return false;
    const uint64_t k = off / stride;
    const uint64_t k_off = k * stride;
    const uint64_t k_end = clen >= pool_size - k_off ? pool_size : k_off + clen;
    return off + size > k_end;
}

// Only spread chunk frees when a pool actually has multiple chunks/spans; single-chunk pools are already deferred by destroy_pool_gpu.
inline bool pool_destroy_should_spread(bool shutting_down, bool backend_active, size_t chunk_count, size_t span_count) {
    return !shutting_down && backend_active && (chunk_count + span_count > 1);
}

struct DmabufExportSupport {
    bool supported = false;
    bool dedicated_only = false;
};

// Exact Vulkan external-buffer query result for the pool buffer usage/handle type: export requires both the
// EXPORTABLE feature and a compatible dma-buf handle; dedicated-only allocations must chain VkMemoryDedicatedAllocateInfo.
inline DmabufExportSupport dmabuf_export_support(bool exportable, bool dedicated_only, bool compatible_handle) {
    return {exportable && compatible_handle, dedicated_only};
}

}  // namespace nxrt::nvn::be::gpu
