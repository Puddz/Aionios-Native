// SPDX-License-Identifier: GPL-3.0-or-later
// The video memory AMD's FSR DLLs take for themselves: asked for with the highest priority, and counted.
//
// When the card's memory runs short (other programs want some too), Windows moves some of the game's allocations to system memory, the ones
// with the lowest priority first. AMD's driver raises the priority of images that are drawn to, but not of buffers, and FSR 4's network works
// in one buffer it reads and writes many times a frame. That is the likely cause of GitHub issue #52 (not reproduced here): on an RX 6600 with
// 8 GB, FSR 4 suddenly cost 40 ms a frame more, in new contexts too, until some memory came free again, and FSR 3.1, which works in images,
// was as fast as ever meanwhile.
// VK_EXT_memory_priority goes from 0 to 1; what says nothing has 0.5.
#pragma once
#include <volk.h>

#include <cstdint>
#include <mutex>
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
        std::lock_guard<std::mutex> lk(mu_);
        first_ = first;
        vkGetPhysicalDeviceMemoryProperties(physical, &props_);
    }

    // The function to give the DLL for `name` instead of the driver's `real`, or null when it is none of ours.
    PFN_vkVoidFunction proc(const char* name, PFN_vkVoidFunction real);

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
    static VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out);
    static VKAPI_ATTR void VKAPI_CALL release(VkDevice dev, VkDeviceMemory mem, const VkAllocationCallbacks* cb);

    struct Held {
        uint64_t bytes = 0;
        bool card = false;
    };
    std::mutex mu_;
    bool first_ = false;
    VkPhysicalDeviceMemoryProperties props_ = {};
    PFN_vkAllocateMemory allocate_ = nullptr;
    PFN_vkFreeMemory free_ = nullptr;
    std::unordered_map<uint64_t, Held> held_;
    Totals totals_;
};

inline VKAPI_ATTR VkResult VKAPI_CALL FfxMemory::allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out) {
    FfxMemory& m = get();
    VkMemoryAllocateInfo mine = *ai;
    VkMemoryPriorityAllocateInfoEXT prio = {VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT, ai->pNext, 1.0f};
    if (wants_priority(*ai, m.props_, m.first_)) mine.pNext = &prio;
    const VkResult r = m.allocate_(dev, &mine, cb, out);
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
    m.free_(dev, mem, cb);
}

inline PFN_vkVoidFunction FfxMemory::proc(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return nullptr;
    const auto is = [name](const char* want) {
        const char* a = name;
        while (*a && *a == *want) ++a, ++want;
        return *a == *want;
    };
    if (is("vkAllocateMemory")) {
        allocate_ = reinterpret_cast<PFN_vkAllocateMemory>(real);
        return reinterpret_cast<PFN_vkVoidFunction>(&allocate);
    }
    if (is("vkFreeMemory")) {
        free_ = reinterpret_cast<PFN_vkFreeMemory>(real);
        return reinterpret_cast<PFN_vkVoidFunction>(&release);
    }
    return nullptr;
}

}  // namespace nxrt::extras
