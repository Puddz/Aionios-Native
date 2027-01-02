// SPDX-License-Identifier: GPL-3.0-or-later
// Track FSR memory and priority. The upscaler also needs legal memory types and a complete context.
//
// When the card's memory runs short (other programs want some too), Windows moves some of the game's allocations to system memory, the ones
// with the lowest priority first. AMD's driver raises the priority of images that are drawn to, but not of buffers, and FSR 4's network works
// in one buffer it reads and writes many times a frame. That is the likely cause of GitHub issue #52 (not reproduced here): on an RX 6600 with
// 8 GB, FSR 4 suddenly cost 40 ms a frame more, in new contexts too, until some memory came free again, and FSR 3.1, which works in images,
// was as fast as ever meanwhile.
// VK_EXT_memory_priority goes from 0 to 1; what says nothing has 0.5.
#pragma once
#include <volk.h>
#include "nxrt/log.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace nxrt::extras {

class FfxMemory {
public:
    struct Totals {
        uint64_t card = 0, system = 0;   // bytes held now, by where they were asked for
    };

    static FfxMemory& get() {
        static FfxMemory m;
        return m;
    }

    // `first`: the device has VK_EXT_memory_priority on. Before the device procs are handed to AMD's DLL.
    void set_up(VkPhysicalDevice physical, bool first) {
        VkPhysicalDeviceMemoryProperties props = {};
        vkGetPhysicalDeviceMemoryProperties(physical, &props);
        set_up(props, first);
    }

    void set_up(const VkPhysicalDeviceMemoryProperties& props, bool first) {
        // FSR creates ordinary images and buffers. They cannot bind protected memory.
        // AMD's device-coherent types need the feature deviceCoherentMemory (VUID-vkAllocateMemory-deviceCoherentMemory-02790), which is only on
        // with [gfx] progress_markers, and they bypass the card's caches: nothing for a network to work in.
        uint32_t protected_types = 0, coherent_types = 0;
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
            const auto flags = props.memoryTypes[i].propertyFlags;
            if (flags & VK_MEMORY_PROPERTY_PROTECTED_BIT) protected_types |= 1u << i;
            if (flags & VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD) coherent_types |= 1u << i;
        }
        NXLOG_I("fsr3", "upscaler memory exclusions: protected=0x%x AMD device-coherent=0x%x", protected_types, coherent_types);
        std::lock_guard<std::mutex> lk(mu_);
        first_ = first;
        props_ = props;
        reported_filter_ = false;
        excluded_ = protected_types | coherent_types;
    }

    // The function to give the DLL for `name` instead of the driver's `real`, or null when it is none of ours.
    PFN_vkVoidFunction proc(const char* name, PFN_vkVoidFunction real);
    PFN_vkVoidFunction upscale_proc(const char* name, PFN_vkVoidFunction real);
    // Frame generation: the same, and the memory types no upscaler gets are left out of what the driver offers it too. AMD's code takes the last
    // type that fits, which would be the uncached one as soon as the device has deviceCoherentMemory on.
    PFN_vkVoidFunction framegen_proc(const char* name, PFN_vkVoidFunction real);

    // The render thread creates one upscaler context at a time. Include calls from DLL workers,
    // but not frame generation, other Vulkan clients or a previous attempt with a different descriptor.
    uint32_t failures() const { return failures_.load(std::memory_order_relaxed); }
    template<class Destroy>
    bool accept_context(void*& ctx, uint32_t before, Destroy destroy) const {
        const uint32_t errors = failures() - before;
        if (ctx && !errors) return true;
        NXLOG_E("fsr3", "rejecting %s context after %u failed allocation(s)", ctx ? "incomplete" : "null", errors);
        if (ctx) destroy(&ctx, nullptr);
        ctx = nullptr;
        return false;
    }

    Totals totals() {
        std::lock_guard<std::mutex> lk(mu_);
        return totals_;
    }

    // What allocate() hands to the driver: `ai` with the priority in front of its chain, where it belongs there. Apart for the unit test.
    static bool wants_priority(const VkMemoryAllocateInfo& ai, const VkPhysicalDeviceMemoryProperties& props, bool first) {
        if (!first || ai.memoryTypeIndex >= props.memoryTypeCount) return false;
        if (!(props.memoryTypes[ai.memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return false;
        for (auto* p = static_cast<const VkBaseInStructure*>(ai.pNext); p; p = p->pNext)
            if (p->sType == VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT) return false;   // it has asked for one itself
        return true;
    }

private:
    static VKAPI_ATTR VkResult VKAPI_CALL upscale_allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out);

    // Each of the six queries has a distinct argument type. Keep the driver's entry point
    // and ABI for each one. The KHR aliases have the same signature as the core commands.
    template<class Arg, class Out>
    struct Requirements {
        using Fn = void (VKAPI_PTR *)(VkDevice, Arg, Out*);
        inline static std::atomic<Fn> driver{nullptr};
        static VKAPI_ATTR void VKAPI_CALL query(VkDevice dev, Arg arg, Out* out) {
            driver.load()(dev, arg, out);
            filter(*out);
        }
        static void filter(VkMemoryRequirements2& out) { filter(out.memoryRequirements); }
        static void filter(VkMemoryRequirements& out) { get().filter_types(out); }
    };
    PFN_vkVoidFunction filter_proc(std::string_view key, PFN_vkVoidFunction real);
    void filter_types(VkMemoryRequirements& out) {
        const uint32_t allowed = out.memoryTypeBits & ~excluded_;
        // Never manufacture a compatible type. The allocation guard handles an unusable choice.
        if (!allowed || allowed == out.memoryTypeBits) return;
        if (!reported_filter_.exchange(true))
            NXLOG_I("fsr3", "filtered memory types for AMD's libraries: 0x%x -> 0x%x", out.memoryTypeBits, allowed);
        out.memoryTypeBits = allowed;
    }
    template<class Arg, class Out>
    static PFN_vkVoidFunction wrap(void (VKAPI_PTR *fn)(VkDevice, Arg, Out*)) {
        Requirements<Arg, Out>::driver = fn;
        return reinterpret_cast<PFN_vkVoidFunction>(&Requirements<Arg, Out>::query);
    }
    uint32_t excluded_ = 0;
    std::atomic<bool> reported_filter_{false};
    std::atomic<uint32_t> failures_{0};
    static VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out);
    static VKAPI_ATTR void VKAPI_CALL release(VkDevice dev, VkDeviceMemory mem, const VkAllocationCallbacks* cb);

    struct Held {
        uint64_t bytes = 0;
        bool card = false;
    };
    std::mutex mu_;
    bool first_ = false;
    VkPhysicalDeviceMemoryProperties props_ = {};
    std::atomic<PFN_vkAllocateMemory> allocate_{nullptr};
    std::atomic<PFN_vkFreeMemory> free_{nullptr};
    std::unordered_map<uint64_t, Held> held_;
    Totals totals_;
};

inline VKAPI_ATTR VkResult VKAPI_CALL FfxMemory::allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out) {
    FfxMemory& m = get();
    VkMemoryAllocateInfo mine = *ai;
    VkMemoryPriorityAllocateInfoEXT prio = {VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT, ai->pNext, 1.0f};
    if (wants_priority(*ai, m.props_, m.first_)) mine.pNext = &prio;
    const VkResult r = m.allocate_.load()(dev, &mine, cb, out);
    if (r != VK_SUCCESS) return r;
    const bool card = ai->memoryTypeIndex < m.props_.memoryTypeCount &&
                      (m.props_.memoryTypes[ai->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
    std::lock_guard<std::mutex> lk(m.mu_);
    m.held_[reinterpret_cast<uint64_t>(*out)] = {ai->allocationSize, card};
    (card ? m.totals_.card : m.totals_.system) += ai->allocationSize;
    return r;
}

inline VKAPI_ATTR void VKAPI_CALL FfxMemory::release(VkDevice dev, VkDeviceMemory mem, const VkAllocationCallbacks* cb) {
    FfxMemory& m = get();
    {
        std::lock_guard<std::mutex> lk(m.mu_);
        if (auto it = m.held_.find(reinterpret_cast<uint64_t>(mem)); it != m.held_.end()) {
            (it->second.card ? m.totals_.card : m.totals_.system) -= it->second.bytes;
            m.held_.erase(it);
        }
    }
    m.free_.load()(dev, mem, cb);
}

inline VKAPI_ATTR VkResult VKAPI_CALL FfxMemory::upscale_allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out) {
    auto& m = get();
    const uint32_t type = ai->memoryTypeIndex;
    const bool unsupported = type >= m.props_.memoryTypeCount || (m.excluded_ & (1u << type));
    const VkResult r = unsupported ? VK_ERROR_FEATURE_NOT_PRESENT : allocate(dev, ai, cb, out);
    if (r != VK_SUCCESS) {
        *out = VK_NULL_HANDLE;
        m.failures_.fetch_add(1, std::memory_order_relaxed);
        const auto flags = type < m.props_.memoryTypeCount ? m.props_.memoryTypes[type].propertyFlags : 0u;
        NXLOG_E("fsr3", "%s: %llu bytes, memory type %u, flags 0x%x, result %d", unsupported ? "unsupported memory type" : "vkAllocateMemory failed",
                static_cast<unsigned long long>(ai->allocationSize), type, flags, static_cast<int>(r));
    }
    return r;
}

inline PFN_vkVoidFunction FfxMemory::upscale_proc(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return nullptr;
    const std::string_view key(name);
    if (auto fn = proc(name, real))
        return key == "vkAllocateMemory" ? reinterpret_cast<PFN_vkVoidFunction>(&upscale_allocate) : fn;
    return filter_proc(key, real);
}

inline PFN_vkVoidFunction FfxMemory::framegen_proc(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return nullptr;
    const PFN_vkVoidFunction fn = proc(name, real);
    return fn ? fn : filter_proc(name, real);
}

inline PFN_vkVoidFunction FfxMemory::filter_proc(std::string_view key, PFN_vkVoidFunction real) {
    if (!excluded_) return nullptr;
    if (key == "vkGetImageMemoryRequirements") return wrap(reinterpret_cast<PFN_vkGetImageMemoryRequirements>(real));
    if (key == "vkGetBufferMemoryRequirements") return wrap(reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(real));
    if (key == "vkGetImageMemoryRequirements2" || key == "vkGetImageMemoryRequirements2KHR")
        return wrap(reinterpret_cast<PFN_vkGetImageMemoryRequirements2>(real));
    if (key == "vkGetBufferMemoryRequirements2" || key == "vkGetBufferMemoryRequirements2KHR")
        return wrap(reinterpret_cast<PFN_vkGetBufferMemoryRequirements2>(real));
    if (key == "vkGetDeviceImageMemoryRequirements" || key == "vkGetDeviceImageMemoryRequirementsKHR")
        return wrap(reinterpret_cast<PFN_vkGetDeviceImageMemoryRequirements>(real));
    if (key == "vkGetDeviceBufferMemoryRequirements" || key == "vkGetDeviceBufferMemoryRequirementsKHR")
        return wrap(reinterpret_cast<PFN_vkGetDeviceBufferMemoryRequirements>(real));
    return nullptr;
}

inline PFN_vkVoidFunction FfxMemory::proc(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return nullptr;
    const std::string_view key(name);
    if (key == "vkAllocateMemory") {
        allocate_ = reinterpret_cast<PFN_vkAllocateMemory>(real);
        return reinterpret_cast<PFN_vkVoidFunction>(&allocate);
    }
    if (key == "vkFreeMemory") {
        free_ = reinterpret_cast<PFN_vkFreeMemory>(real);
        return reinterpret_cast<PFN_vkVoidFunction>(&release);
    }
    return nullptr;
}

}  // namespace nxrt::extras
