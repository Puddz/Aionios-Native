// SPDX-License-Identifier: GPL-3.0-or-later
// FSR's own memory (extras/ffx_memory.h): which allocations get the priority, and the count of what is held.
#include <cstring>

#include "extras/ffx_memory.h"
#include "test_framework.h"

NXTEST_GROUP(ffx_memory)

using nxrt::extras::FfxMemory;

namespace {
VkPhysicalDeviceMemoryProperties two_types() {
    VkPhysicalDeviceMemoryProperties p = {};
    p.memoryTypeCount = 2;
    p.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    p.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    return p;
}
}  // namespace

NXTEST(only_memory_on_the_card_gets_the_priority) {
    const VkPhysicalDeviceMemoryProperties p = two_types();
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    CHECK(FfxMemory::wants_priority(ai, p, true));
    CHECK(!FfxMemory::wants_priority(ai, p, false));   // the device has no VK_EXT_memory_priority on
    ai.memoryTypeIndex = 1;                            // an upload buffer
    CHECK(!FfxMemory::wants_priority(ai, p, true));
    ai.memoryTypeIndex = 7;                            // no such type
    CHECK(!FfxMemory::wants_priority(ai, p, true));
}

NXTEST(a_priority_the_dll_asks_for_itself_stays) {
    const VkPhysicalDeviceMemoryProperties p = two_types();
    VkMemoryPriorityAllocateInfoEXT own = {VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT, nullptr, 0.25f};
    VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &own};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ded};
    CHECK(!FfxMemory::wants_priority(ai, p, true));
    ded.pNext = nullptr;
    CHECK(FfxMemory::wants_priority(ai, p, true));
}

NXTEST(only_the_two_memory_functions_are_replaced) {
    const auto real = reinterpret_cast<PFN_vkVoidFunction>(&two_types);   // any address: it is never called
    FfxMemory m;
    CHECK(m.proc("vkAllocateMemory", real) != nullptr);
    CHECK(m.proc("vkAllocateMemory", real) != real);
    CHECK(m.proc("vkFreeMemory", real) != nullptr);
    CHECK(m.proc("vkAllocateMemory", nullptr) == nullptr);   // the driver has none
    CHECK(m.proc("vkAllocateMemoryX", real) == nullptr);
    CHECK(m.proc("vkAllocate", real) == nullptr);
    CHECK(m.proc("vkFreeCommandBuffers", real) == nullptr);
    CHECK(m.proc(nullptr, real) == nullptr);
}
