// SPDX-License-Identifier: GPL-3.0-or-later
// FSR memory priority, type selection, allocation failures and context lifetime.
#include <cstring>
#include <string>
#include <type_traits>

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

NXTEST(shared_callbacks_only_wrap_allocation_and_free) {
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

namespace {
VkPhysicalDeviceMemoryProperties amd_types() {
    auto p = two_types();
    p.memoryTypeCount = 32;
    p.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD;
    p.memoryTypes[7].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT;
    p.memoryTypes[31].propertyFlags = p.memoryTypes[2].propertyFlags | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;
    return p;
}

template<class Arg, class Out>
void check_query(const char* name) {
    using Fn = void (VKAPI_PTR *)(VkDevice, Arg, Out*);
    const Fn driver = [](VkDevice, Arg, Out* out) {
        VkMemoryRequirements req{4096, 256, 0x80000087u};
        if constexpr (std::is_same_v<Out, VkMemoryRequirements>) *out = req;
        else out->memoryRequirements = req;
    };
    auto& m = FfxMemory::get();
    const auto real = reinterpret_cast<PFN_vkVoidFunction>(driver);
    CHECK(m.proc(name, real) == nullptr);
    const auto wrapped = reinterpret_cast<Fn>(m.upscale_proc(name, real));
    REQUIRE(wrapped);
    Out out{};
    void* chain = &out;
    if constexpr (std::is_same_v<Out, VkMemoryRequirements2>) out.pNext = chain;
    wrapped(nullptr, nullptr, &out);
    VkMemoryRequirements got{};
    if constexpr (std::is_same_v<Out, VkMemoryRequirements>) got = out;
    else {
        got = out.memoryRequirements;
        CHECK(out.pNext == chain);
    }
    CHECK(got.memoryTypeBits == 3 && got.size == 4096 && got.alignment == 256);
}

int calls;
VKAPI_ATTR VkResult VKAPI_CALL allocate_test(VkDevice, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks*, VkDeviceMemory* out) {
    ++calls;
    if (ai->allocationSize == 64) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *out = reinterpret_cast<VkDeviceMemory>(&calls);
    return VK_SUCCESS;
}
}  // namespace

NXTEST(upscaler_filters_all_memory_queries_and_preserves_extension_chain) {
    auto& m = FfxMemory::get();
    m.set_up(amd_types(), true);
    check_query<VkImage, VkMemoryRequirements>("vkGetImageMemoryRequirements");
    check_query<VkBuffer, VkMemoryRequirements>("vkGetBufferMemoryRequirements");
    for (const char* alias : {"", "KHR"}) {
        check_query<const VkImageMemoryRequirementsInfo2*, VkMemoryRequirements2>((std::string("vkGetImageMemoryRequirements2") + alias).c_str());
        check_query<const VkBufferMemoryRequirementsInfo2*, VkMemoryRequirements2>((std::string("vkGetBufferMemoryRequirements2") + alias).c_str());
        check_query<const VkDeviceImageMemoryRequirements*, VkMemoryRequirements2>((std::string("vkGetDeviceImageMemoryRequirements") + alias).c_str());
        check_query<const VkDeviceBufferMemoryRequirements*, VkMemoryRequirements2>((std::string("vkGetDeviceBufferMemoryRequirements") + alias).c_str());
    }
    m.set_up(two_types(), false);
    CHECK(!m.upscale_proc("vkGetImageMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(&two_types)));
}

NXTEST(frame_generation_is_not_offered_those_types_either) {
    auto& m = FfxMemory::get();
    m.set_up(amd_types(), true);
    const PFN_vkGetImageMemoryRequirements driver = [](VkDevice, VkImage, VkMemoryRequirements* out) { out->memoryTypeBits = 0xff; };
    auto query = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
        m.framegen_proc("vkGetImageMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(driver)));
    REQUIRE(query);
    VkMemoryRequirements req{};
    query(nullptr, nullptr, &req);
    CHECK(req.memoryTypeBits == 0x7b);
    const auto alloc = reinterpret_cast<PFN_vkVoidFunction>(&allocate_test);
    CHECK(m.framegen_proc("vkAllocateMemory", alloc) == m.proc("vkAllocateMemory", alloc));
    CHECK(!m.framegen_proc("vkCreateImage", alloc));
    m.set_up(two_types(), false);
}

NXTEST(upscaler_excludes_protected_memory_without_amd_coherent_types) {
    // Radeon 780M on RADV: the last two non-host-visible device-local choices are protected.
    auto& m = FfxMemory::get();
    VkPhysicalDeviceMemoryProperties p{};
    p.memoryTypeCount = 12;
    p.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    p.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    p.memoryTypes[3].propertyFlags = p.memoryTypes[2].propertyFlags | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    p.memoryTypes[5].propertyFlags = p.memoryTypes[2].propertyFlags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    p.memoryTypes[7].propertyFlags = p.memoryTypes[9].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT;
    p.memoryTypes[11].propertyFlags = VK_MEMORY_PROPERTY_PROTECTED_BIT;
    m.set_up(p, false);
    const PFN_vkGetImageMemoryRequirements driver = [](VkDevice, VkImage, VkMemoryRequirements* out) { out->memoryTypeBits = 0xaad; };
    auto query = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
        m.upscale_proc("vkGetImageMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(driver)));
    REQUIRE(query);
    VkMemoryRequirements req{};
    query(nullptr, nullptr, &req);
    CHECK(req.memoryTypeBits == 0x2d);
    m.set_up(two_types(), false);
}

NXTEST(no_legal_type_does_not_invent_one_or_forward_an_invalid_allocation) {
    auto& m = FfxMemory::get();
    m.set_up(amd_types(), false);
    const PFN_vkGetBufferMemoryRequirements driver = [](VkDevice, VkBuffer, VkMemoryRequirements* out) { out->memoryTypeBits = 0x84; };
    auto query = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(
        m.upscale_proc("vkGetBufferMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(driver)));
    REQUIRE(query);
    VkMemoryRequirements req{};
    query(nullptr, nullptr, &req);
    CHECK(req.memoryTypeBits == 0x84);
    auto alloc = reinterpret_cast<PFN_vkAllocateMemory>(m.upscale_proc("vkAllocateMemory", reinterpret_cast<PFN_vkVoidFunction>(&allocate_test)));
    REQUIRE(alloc);
    calls = 0;
    auto before = m.failures();
    for (uint32_t type : {2u, 7u, 31u, 32u}) {
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, 256, type};
        VkDeviceMemory mem{};
        CHECK(alloc(nullptr, &ai, nullptr, &mem) != VK_SUCCESS);
        CHECK(!mem);
    }
    CHECK(calls == 0 && m.failures() == before + 4);
    m.set_up(two_types(), false);
}

NXTEST(success_after_a_failed_allocation_is_rejected_once_and_the_next_context_can_work) {
    auto& m = FfxMemory::get();
    m.set_up(two_types(), false);
    const auto real = reinterpret_cast<PFN_vkVoidFunction>(&allocate_test);
    auto alloc = reinterpret_cast<PFN_vkAllocateMemory>(m.upscale_proc("vkAllocateMemory", real));
    auto other = reinterpret_cast<PFN_vkAllocateMemory>(m.proc("vkAllocateMemory", real));
    REQUIRE(alloc && other);
    int destroyed = 0;
    auto destroy = [&](void** ctx, const void*) { CHECK(*ctx == &calls); ++destroyed; };
    void* ctx = &calls;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, 64, 1};
    VkDeviceMemory mem{};
    auto before = m.failures();
    const auto held = m.totals();
    CHECK(alloc(nullptr, &ai, nullptr, &mem) == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(!mem && m.totals().system == held.system);
    CHECK(!m.accept_context(ctx, before, destroy));
    CHECK(!ctx && destroyed == 1);
    before = m.failures();
    CHECK(!m.accept_context(ctx, before, destroy));
    CHECK(destroyed == 1);
    CHECK(other(nullptr, &ai, nullptr, &mem) == VK_ERROR_OUT_OF_HOST_MEMORY);
    ai.allocationSize = 128;
    CHECK(alloc(nullptr, &ai, nullptr, &mem) == VK_SUCCESS);
    CHECK(m.totals().system == held.system + 128);
    ctx = &calls;
    CHECK(m.accept_context(ctx, before, destroy));
    CHECK(ctx && destroyed == 1);
    const PFN_vkFreeMemory release = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    auto free_mem = reinterpret_cast<PFN_vkFreeMemory>(m.upscale_proc("vkFreeMemory", reinterpret_cast<PFN_vkVoidFunction>(release)));
    REQUIRE(free_mem);
    free_mem(nullptr, mem, nullptr);
    CHECK(m.totals().system == held.system);
}
