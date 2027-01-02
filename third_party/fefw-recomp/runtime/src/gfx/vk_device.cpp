// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkan device layer (declarations in include/nxrt/gfx.h): instance + validation, GPU choice, logical device, VMA, image-format
// checks, buffers, one-shot submits.
// Ideas taken from SuperMarioWonderRecomp (MIT) docs/nvn/DEBUG-2.md #69 (ASTC on NVIDIA desktop) and #70 (iGPU listed first):
// the checks and the GPU rule are written from scratch, see docs/S4b.md.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/gauge.h"
#include "nxrt/memguard.h"
#include "nxrt/gfx.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/log.h"
#include "nxrt/platform.h"
#include "vk_gauges.h"
#include "vk_progress.h"
#include "extras/framegen.h"
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif
#include "extras/framegen_ffx.h"
#include "extras/temporal.h"

#include <vk_mem_alloc.h>

namespace nxrt {

// ---- live-object gauges (declared in vk_gauges.h) -------------------------------------------------------------------------------
nxrt::GaugeCounter& vk_gauge_images() { static nxrt::GaugeCounter g("vk.images"); return g; }
nxrt::GaugeCounter& vk_gauge_image_views() { static nxrt::GaugeCounter g("vk.image_views"); return g; }
nxrt::GaugeCounter& vk_gauge_buffers() { static nxrt::GaugeCounter g("vk.buffers"); return g; }
nxrt::GaugeCounter& vk_gauge_samplers() { static nxrt::GaugeCounter g("vk.samplers"); return g; }
nxrt::GaugeCounter& vk_gauge_shader_modules() { static nxrt::GaugeCounter g("vk.shader_modules"); return g; }
nxrt::GaugeCounter& vk_gauge_pipelines() { static nxrt::GaugeCounter g("vk.pipelines"); return g; }
nxrt::GaugeCounter& vk_gauge_pipeline_layouts() { static nxrt::GaugeCounter g("vk.pipeline_layouts"); return g; }
nxrt::GaugeCounter& vk_gauge_descriptor_set_layouts() { static nxrt::GaugeCounter g("vk.descriptor_set_layouts"); return g; }
nxrt::GaugeCounter& vk_gauge_descriptor_pools() { static nxrt::GaugeCounter g("vk.descriptor_pools"); return g; }
nxrt::GaugeCounter& vk_gauge_descriptor_sets() { static nxrt::GaugeCounter g("vk.descriptor_sets"); return g; }
nxrt::GaugeCounter& vk_gauge_command_pools() { static nxrt::GaugeCounter g("vk.command_pools"); return g; }
nxrt::GaugeCounter& vk_gauge_command_buffers() { static nxrt::GaugeCounter g("vk.command_buffers"); return g; }
nxrt::GaugeCounter& vk_gauge_fences() { static nxrt::GaugeCounter g("vk.fences"); return g; }
nxrt::GaugeCounter& vk_gauge_semaphores() { static nxrt::GaugeCounter g("vk.semaphores"); return g; }
nxrt::GaugeCounter& vk_gauge_query_pools() { static nxrt::GaugeCounter g("vk.query_pools"); return g; }
nxrt::GaugeCounter& vk_gauge_swapchains() { static nxrt::GaugeCounter g("vk.swapchains"); return g; }
nxrt::GaugeCounter& vk_gauge_memory_allocs() { static nxrt::GaugeCounter g("vk.memory_allocs"); return g; }
nxrt::GaugeCounter& vk_gauge_memory_bytes() { static nxrt::GaugeCounter g("vk.memory_bytes"); return g; }

}  // namespace nxrt

namespace nxrt::gfx {

const char* vk_result_text(VkResult r) {
    switch (r) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_EVENT_SET: return "VK_EVENT_SET";
        case VK_EVENT_RESET: return "VK_EVENT_RESET";
        case VK_INCOMPLETE: return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
        case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
        case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
        default: return "VK_ERROR_<unnamed>";
    }
}

namespace {
// view_destroy_generation (nxrt/gfx.h): the three destroy entry points go through a counter. Installed after every volkLoadDevice.
std::atomic<uint64_t> g_view_destroys{0};
PFN_vkDestroyImageView g_real_destroy_image_view = nullptr;
PFN_vkDestroyBufferView g_real_destroy_buffer_view = nullptr;
PFN_vkDestroySampler g_real_destroy_sampler = nullptr;
VKAPI_ATTR void VKAPI_CALL counted_destroy_image_view(VkDevice d, VkImageView v, const VkAllocationCallbacks* a) {
    if (v) g_view_destroys.fetch_add(1, std::memory_order_release);
    g_real_destroy_image_view(d, v, a);
}
VKAPI_ATTR void VKAPI_CALL counted_destroy_buffer_view(VkDevice d, VkBufferView v, const VkAllocationCallbacks* a) {
    if (v) g_view_destroys.fetch_add(1, std::memory_order_release);
    g_real_destroy_buffer_view(d, v, a);
}
VKAPI_ATTR void VKAPI_CALL counted_destroy_sampler(VkDevice d, VkSampler s, const VkAllocationCallbacks* a) {
    if (s) g_view_destroys.fetch_add(1, std::memory_order_release);
    g_real_destroy_sampler(d, s, a);
}
void count_view_destroys() {
    g_view_destroys.fetch_add(1, std::memory_order_release);   // a new device: nothing made for the last one is valid
    if (vkDestroyImageView != counted_destroy_image_view) { g_real_destroy_image_view = vkDestroyImageView; vkDestroyImageView = counted_destroy_image_view; }
    if (vkDestroyBufferView != counted_destroy_buffer_view) { g_real_destroy_buffer_view = vkDestroyBufferView; vkDestroyBufferView = counted_destroy_buffer_view; }
    if (vkDestroySampler != counted_destroy_sampler) { g_real_destroy_sampler = vkDestroySampler; vkDestroySampler = counted_destroy_sampler; }
}
constexpr const char* kTag = "gfx";
constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

const char* type_name(int t) {
    static const char* const names[] = {"other", "integrated", "discrete", "virtual", "cpu"};
    return t >= 0 && t <= 4 ? names[t] : "?";
}

// Higher is better: discrete, integrated, virtual, other, cpu.
int type_rank(int t) {
    switch (t) {
        case 2: return 4;
        case 1: return 3;
        case 3: return 2;
        case 0: return 1;
        default: return 0;
    }
}

size_t best_of_rank(const std::vector<GpuCandidate>& g) {
    size_t best = 0;
    for (size_t i = 1; i < g.size(); ++i) {
        const int ri = type_rank(g[i].type), rb = type_rank(g[best].type);
        if (ri > rb || (ri == rb && g[i].vram_bytes > g[best].vram_bytes)) best = i;
    }
    return best;
}

size_t first_of_type(const std::vector<GpuCandidate>& g, int type) {
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < g.size(); ++i)
        if (g[i].type == type && (best == SIZE_MAX || g[i].vram_bytes > g[best].vram_bytes)) best = i;
    return best;
}

bool is_bc(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }
bool is_etc2(VkFormat f) { return f >= VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK && f <= VK_FORMAT_EAC_R11G11_SNORM_BLOCK; }
bool is_astc(VkFormat f) {
    return (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) ||
           (f >= VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK && f <= VK_FORMAT_ASTC_12x12_SFLOAT_BLOCK);
}

VkImageAspectFlags aspect_of(VkFormat f) {
    switch (f) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
        case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

// ---- [gfx] vma_tex_pool --------------------------------------------------------------------------------------------
// Streamed scenery textures are created and destroyed all through play (every area switch). Sub-allocated from the same
// default pools as the render targets, the gaps they leave fragment the memory the targets need, and on a 6-8 GB card the
// driver starts paging (metrist38/fefw-recomp #304). A dedicated pool of fixed 64 MiB blocks keeps that churn away from
// the default pools. Only sampled-only images qualify: an attachment, storage or transient use makes an image part of a
// frame, not scenery.
bool is_stream_texture(const VkImageCreateInfo& ci) {
    if (ci.samples != VK_SAMPLE_COUNT_1_BIT || ci.tiling != VK_IMAGE_TILING_OPTIMAL) return false;
    if (!(ci.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    // sparse and disjoint images bind their own memory: they are not sub-allocated from any pool
    if (ci.flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT | VK_IMAGE_CREATE_SPARSE_ALIASED_BIT |
                    VK_IMAGE_CREATE_DISJOINT_BIT))
        return false;
    constexpr VkImageUsageFlags kStreamed =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return (ci.usage & ~kStreamed) == 0;
}

constexpr VkDeviceSize kStreamTextureBlock = 64ull << 20;

// The pool's memory type comes from a representative streamed image, with device-local required: a pool allocates every
// block from one type for its whole life. Null when the device has no such type (the caller keeps the default pools).
VmaPool create_stream_tex_pool(VmaAllocator vma, uint32_t* memory_type) {
    VkImageCreateInfo rep = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    rep.imageType = VK_IMAGE_TYPE_2D;
    rep.format = VK_FORMAT_R8G8B8A8_UNORM;
    rep.extent = {1024, 1024, 1};
    rep.mipLevels = 1;
    rep.arrayLayers = 1;
    rep.samples = VK_SAMPLE_COUNT_1_BIT;
    rep.tiling = VK_IMAGE_TILING_OPTIMAL;
    rep.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForImageInfo(vma, &rep, &ai, &type) != VK_SUCCESS) return VK_NULL_HANDLE;
    VmaPoolCreateInfo pci = {};
    pci.memoryTypeIndex = type;
    pci.blockSize = kStreamTextureBlock;
    pci.minBlockCount = 0;   // nothing is reserved until the first texture arrives
    pci.maxBlockCount = 0;   // unlimited: the heap budget is the limit
    VmaPool pool = VK_NULL_HANDLE;
    if (vmaCreatePool(vma, &pci, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (memory_type) *memory_type = type;
    return pool;
}

VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);

// ---- start-up diagnostics ---------------------------------------------------------------------------------------------
// A driver older than Vulkan 1.3 fails at vkCreateInstance with INCOMPATIBLE_DRIVER and nothing else, and that used to be
// the whole message: "vkCreateInstance failed (-9)". Nothing in it says which number is wrong or what to update, so the
// report from a player whose driver is the problem was indistinguishable from a crash. These run only after start-up has
// already failed, so the cost does not matter; the 1.0 instance in vk_driver_report() is the only way to ask a driver
// what it does support, because the 1.3 instance is exactly what it refused.

std::string vk_version_text(uint32_t v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
    return buf;
}

// What the driver would have said. Called from the vkCreateInstance failure path, where a 1.0 instance - the least any
// Vulkan driver has to accept - is still possible: it names the device and the API version the driver actually reports,
// which is the difference between "old driver" and "no driver at all".
std::string vk_driver_report() {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    const VkResult r = vkCreateInstance(&ici, nullptr, &inst);
    if (r != VK_SUCCESS)
        return std::string("no driver accepted even a Vulkan 1.0 instance (") + vk_result_text(r) + ")";
    // Instance-level entry points, taken from this instance: volk's table for them is filled by volkLoadInstance, which
    // has not run for a throwaway instance. vkDestroyInstance is one of them, so it is looked up too instead of called.
    auto enum_devices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(vkGetInstanceProcAddr(inst, "vkEnumeratePhysicalDevices"));
    auto device_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceProperties"));
    auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(vkGetInstanceProcAddr(inst, "vkDestroyInstance"));
    std::string out = "the instance came up but lists no GPU";
    uint32_t n = 0;
    if (enum_devices && device_props && enum_devices(inst, &n, nullptr) == VK_SUCCESS && n > 0) {
        std::vector<VkPhysicalDevice> devs(n);
        enum_devices(inst, &n, devs.data());
        VkPhysicalDeviceProperties p{};
        device_props(devs[0], &p);
        const uint32_t d = p.driverVersion;
        char dv[64];
        if (p.vendorID == 0x10DE)   // NVIDIA packs 10/8/8/6 bits into one number; the others use major.minor.patch
            std::snprintf(dv, sizeof dv, "%u.%u.%u.%u", (d >> 22) & 0x3FFu, (d >> 14) & 0xFFu, (d >> 6) & 0xFFu, d & 0x3Fu);
        else
            std::snprintf(dv, sizeof dv, "%u.%u.%u", VK_VERSION_MAJOR(d), VK_VERSION_MINOR(d), VK_VERSION_PATCH(d));
        out = std::string(p.deviceName) + " reports Vulkan " + vk_version_text(p.apiVersion) + " (driver " + dv + ")";
        if (n > 1) out += ", the first of " + std::to_string(n) + " GPUs";
    }
    if (destroy) destroy(inst, nullptr);
    return out;
}

}  // namespace

// ---- GPU rule ---------------------------------------------------------------------------------------------------------
size_t pick_gpu(const std::vector<GpuCandidate>& gpus, const char* want, bool* matched) {
    if (matched) *matched = true;
    if (gpus.empty()) return 0;
    const size_t fallback = best_of_rank(gpus);
    const std::string w = want ? lower(want) : "";
    if (w.empty()) return fallback;
    size_t k = SIZE_MAX;
    if (w == "discrete") {
        k = first_of_type(gpus, 2);
    } else if (w == "integrated") {
        k = first_of_type(gpus, 1);
    } else if (w.size() <= 2 && std::isdigit(static_cast<unsigned char>(w[0]))) {   // an index; "3080" is a name part
        char* end = nullptr;
        const unsigned long n = std::strtoul(w.c_str(), &end, 10);
        if (end && !*end && n < gpus.size()) k = static_cast<size_t>(n);
    } else {
        for (size_t i = 0; i < gpus.size() && k == SIZE_MAX; ++i)
            if (lower(gpus[i].name).find(w) != std::string::npos) k = i;
    }
    if (k != SIZE_MAX) return k;
    if (matched) *matched = false;
    return fallback;
}

// ---- private state ----------------------------------------------------------------------------------------------------
struct Device::Impl {
    // validation counters (written from any thread by the layer callback)
    std::atomic<uint64_t> errors{0}, warnings{0}, infos{0}, verbose{0};
    std::mutex first_error_mu;
    std::string first_error;

    // sticky device-lost latch + cached VK_EXT_device_fault string + interned NV checkpoint tags
    std::atomic<bool> device_lost{false};
    std::atomic<bool> queue_stopped{false};  // persistent OOM, older submissions have drained
    std::atomic<bool> sample_submit{false};
    std::mutex fault_mu;
    std::string fault_text;
    bool fault_queried = false;
    std::mutex cp_mu;
    std::unordered_map<std::string, std::unique_ptr<char[]>> cp_intern;
    std::unique_ptr<ProgressMarkers> progress;
    bool pretend_loss = false;   // [gfx] test_device_loss: the driver has nothing to say about a healthy device
    std::string driver;          // for the report about a lost device

    // image-format cache
    struct Key {
        VkFormat format; VkImageType type; VkImageTiling tiling; VkImageUsageFlags usage; VkImageCreateFlags flags;
        bool operator<(const Key& o) const {
            return std::tie(format, type, tiling, usage, flags) < std::tie(o.format, o.type, o.tiling, o.usage, o.flags);
        }
    };
    struct Val { VkResult result; VkImageFormatProperties props; };
    std::mutex fmt_mu;
    std::map<Key, Val> fmt_cache;
    std::atomic<uint64_t> fmt_checks{0}, fmt_hits{0}, fmt_rejected{0};

    // one-shot submits
    std::mutex once_mu;
    VkCommandPool once_pool = VK_NULL_HANDLE;
    VkFence once_fence = VK_NULL_HANDLE;
};

namespace {
VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    auto* impl = static_cast<Device::Impl*>(user);
    const char* id = data && data->pMessageIdName ? data->pMessageIdName : "";
    const char* msg = data && data->pMessage ? data->pMessage : "";
    if (std::strncmp(id, "Loader Message", 14) == 0) {   // the loader's own chatter (duplicate layer manifests of overlay tools, ...)
        impl->infos.fetch_add(1);
        NXLOG_D("vulkan", "%s: %s", id, msg);
        return VK_FALSE;
    }
    // A known false positive of the validation layers: for a geometry shader they add the input (gl_in) and the output ClipDistance /
    // CullDistance arrays together, while the limit applies to each separately (KhronosGroup/Vulkan-ValidationLayers#13414). The
    // translated geometry shaders declare 7 + 1 per block, the 8 the device allows.
    if (std::strcmp(id, "VUID-RuntimeSpirv-maxCombinedClipAndCullDistances-00710") == 0 && std::strstr(msg, "VK_SHADER_STAGE_GEOMETRY_BIT")) {
        impl->infos.fetch_add(1);
        NXLOG_D("vulkan", "filtered (validation layers #13414): %s", msg);
        return VK_FALSE;
    }
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (impl->errors.fetch_add(1) == 0) {
            std::lock_guard<std::mutex> lk(impl->first_error_mu);
            impl->first_error = std::string(id) + ": " + msg;
        }
        NXLOG_E("vulkan", "%s: %s", id, msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        impl->warnings.fetch_add(1);
        NXLOG_W("vulkan", "%s: %s", id, msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT) {
        impl->infos.fetch_add(1);
        NXLOG_D("vulkan", "%s: %s", id, msg);
    } else {
        impl->verbose.fetch_add(1);
    }
    return VK_FALSE;
}

// ---- VMA gauges (vma.*): read on the sampler thread every 10 s. Registered after vmaCreateAllocator, unregistered in ~Device before
// the allocator is destroyed. vmaCalculateStatistics walks the whole allocator, so one result is shared for 1 s (the four
// statistics gauges are read back to back in one sampler pass).
struct VmaStatsCache {
    std::mutex m;
    std::chrono::steady_clock::time_point at{};
    bool valid = false;
    VmaTotalStatistics st{};
};

VmaTotalStatistics vma_totals(VmaAllocator a, VmaStatsCache& c) {
    std::lock_guard<std::mutex> lk(c.m);
    const auto now = std::chrono::steady_clock::now();
    if (!c.valid || now - c.at > std::chrono::seconds(1)) {
        vmaCalculateStatistics(a, &c.st);
        c.at = now;
        c.valid = true;
    }
    return c.st;
}

// The device-local heap with the most memory (the one the budget gauges describe).
uint32_t device_local_heap(VmaAllocator a) {
    const VkPhysicalDeviceMemoryProperties* mp = nullptr;
    vmaGetMemoryProperties(a, &mp);
    uint32_t best = 0;
    VkDeviceSize best_size = 0;
    for (uint32_t i = 0; mp && i < mp->memoryHeapCount; ++i) {
        if ((mp->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && mp->memoryHeaps[i].size > best_size) {
            best = i;
            best_size = mp->memoryHeaps[i].size;
        }
    }
    return best;
}

std::mutex g_guard_mu;                 // the memguard thread reads these through gpu_bytes_for_guard; the device destructor clears them
VmaAllocator g_guard_vma = nullptr;
int g_guard_heap = -1;                 // -1: nothing to subtract
uint64_t gpu_bytes_for_guard() {      // the device's dedicated memory in use by this process, for the memory guard (nxrt/memguard.h)
    // Held across the query: unregister_vma_gauges takes the same lock before the allocator is destroyed.
    std::lock_guard<std::mutex> lk(g_guard_mu);
    if (!g_guard_vma || g_guard_heap < 0) return 0;
    VmaBudget b[VK_MAX_MEMORY_HEAPS] = {};
    vmaGetHeapBudgets(g_guard_vma, b);
    return static_cast<uint64_t>(b[g_guard_heap].usage);
}

void register_vma_gauges(VmaAllocator a, VkPhysicalDeviceType type) {
    const uint32_t heap = device_local_heap(a);
    {
        const VkPhysicalDeviceMemoryProperties* mp = nullptr;
        vmaGetMemoryProperties(a, &mp);
        std::lock_guard<std::mutex> lk(g_guard_mu);
        g_guard_heap = mp ? vk_guard_discount_heap(*mp, type) : -1;
        g_guard_vma = a;
    }
    nxrt::memguard_set_discount(&gpu_bytes_for_guard);
    auto cache = std::make_shared<VmaStatsCache>();
    nxrt::gauge_register("vma.device_usage_mb", [a, heap] {
        VmaBudget b[VK_MAX_MEMORY_HEAPS] = {};
        vmaGetHeapBudgets(a, b);
        return static_cast<int64_t>(b[heap].usage >> 20);
    });
    nxrt::gauge_register("vma.device_budget_mb", [a, heap] {
        VmaBudget b[VK_MAX_MEMORY_HEAPS] = {};
        vmaGetHeapBudgets(a, b);
        return static_cast<int64_t>(b[heap].budget >> 20);
    });
    nxrt::gauge_register("vma.alloc_count", [a, cache] { return static_cast<int64_t>(vma_totals(a, *cache).total.statistics.allocationCount); });
    nxrt::gauge_register("vma.alloc_mb", [a, cache] { return static_cast<int64_t>(vma_totals(a, *cache).total.statistics.allocationBytes >> 20); });
    nxrt::gauge_register("vma.block_count", [a, cache] { return static_cast<int64_t>(vma_totals(a, *cache).total.statistics.blockCount); });
    nxrt::gauge_register("vma.block_mb", [a, cache] { return static_cast<int64_t>(vma_totals(a, *cache).total.statistics.blockBytes >> 20); });
}

void unregister_vma_gauges() {
    nxrt::memguard_set_discount(nullptr);
    {
        std::lock_guard<std::mutex> lk(g_guard_mu);   // waits for a guard read in flight; later reads see a null allocator
        g_guard_vma = nullptr;
        g_guard_heap = -1;
    }
    const char* const names[] = {"vma.device_usage_mb", "vma.device_budget_mb", "vma.alloc_count", "vma.alloc_mb", "vma.block_count", "vma.block_mb"};
    for (const char* n : names) nxrt::gauge_unregister(n);
}

}  // namespace

// The heap whose usage the memory guard subtracts from the process commit, or -1. WDDM charges the video memory a process allocates to its
// commit, but only dedicated memory: on a discrete GPU that is the largest device-local heap. On an integrated GPU the device-local heap is
// system RAM (host-visible); subtracting its usage would hide real host memory from the guard, so nothing is subtracted.
int vk_guard_discount_heap(const VkPhysicalDeviceMemoryProperties& mp, VkPhysicalDeviceType type) {
    int best = -1;
    VkDeviceSize best_size = 0;
    for (uint32_t i = 0; i < mp.memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; ++i) {
        if (!(mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        bool host_visible = false;
        for (uint32_t t = 0; t < mp.memoryTypeCount; ++t)
            if (mp.memoryTypes[t].heapIndex == i && (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) host_visible = true;
        if (type != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && host_visible) continue;
        if (mp.memoryHeaps[i].size > best_size) {
            best = static_cast<int>(i);
            best_size = mp.memoryHeaps[i].size;
        }
    }
    return best;
}

uint64_t vk_guard_gpu_bytes() { return gpu_bytes_for_guard(); }

// ---- creation ---------------------------------------------------------------------------------------------------------
// The files of NVIDIA's driver in a store folder and their size: GLCache/<card>/<driver version>/<program>.bin and .toc, all names in hexadecimal.
// Anything else in there is somebody else's: neither counted nor deleted.
uint64_t driver_store_files(const std::filesystem::path& dir, std::vector<std::filesystem::path>* files) {
    namespace fs = std::filesystem;
    auto hex = [](const fs::path& p) {
        const std::wstring n = p.wstring();
        return n.size() >= 16 && n.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos;
    };
    auto folders = [&hex](const fs::path& in) {
        std::vector<fs::path> out;
        std::error_code ec, e2;
        for (fs::directory_iterator it(in, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(e2) && hex(it->path().filename())) out.push_back(it->path());
        return out;
    };
    uint64_t bytes = 0;
    for (const fs::path& card : folders(dir / "GLCache"))
        for (const fs::path& driver : folders(card)) {
            std::error_code ec;
            for (fs::directory_iterator it(driver, ec), end; !ec && it != end; it.increment(ec)) {
                const fs::path& p = it->path();
                std::error_code e2;
                if (!hex(p.stem()) || (p.extension() != ".bin" && p.extension() != ".toc") || !it->is_regular_file(e2)) continue;
                const uintmax_t n = it->file_size(e2);
                if (e2) continue;
                bytes += n;
                if (files) files->push_back(p);
            }
        }
    return bytes;
}

// NVIDIA's driver keeps every pipeline it compiled on disk. Unless told otherwise all OpenGL and Vulkan programs of the PC share one folder for
// that (%LOCALAPPDATA%\NVIDIA\GLCache), one file per program, and when it holds more than 1 GiB the next program to start deletes the files of the
// others, oldest first and each one whole (acted out on 2026-12-24 with driver 610.88). A game of 28,000 shaders fills half of that by itself and
// lost all of it to whatever was played in between: black or missing objects for minutes, and the whole shader preparation again. [gfx] driver_store
// names a folder of this process's own. The driver reads the variable when it is loaded, so this comes before the Vulkan loader; other drivers
// do not know it. A driver update starts a new folder in there and a changed shader a new entry, and nobody else cleans up: from 2 GiB on all of
// it is dropped, and the preparation makes it again. A second call finds the variable set and does nothing.
void use_own_driver_store() {
#ifdef _WIN32
    constexpr const wchar_t* kVariable = L"__GL_SHADER_DISK_CACHE_PATH";
    constexpr uint64_t kMost = 2ull << 30;
    namespace fs = std::filesystem;
    const std::string want = config_get_str("gfx", "driver_store", "");
    size_t set_already = 0;
    if (want.empty() || (_wgetenv_s(&set_already, nullptr, 0, kVariable) == 0 && set_already != 0)) return;
    std::error_code ec;
    const fs::path dir = fs::absolute(fs::path(want), ec);
    if (ec) return;
    std::vector<fs::path> files;
    uint64_t bytes = driver_store_files(dir, &files);
    if (bytes > kMost) {
        NXLOG_I(kTag, "the graphics driver's shader store holds %llu MB, much of it from older versions: it starts empty", static_cast<unsigned long long>(bytes >> 20));
        for (const fs::path& p : files) fs::remove(p, ec);
        bytes = 0;
    }
    ec.clear();
    fs::create_directories(dir, ec);
    if (ec || _wputenv_s(kVariable, dir.wstring().c_str()) != 0) return;         // any letters: tried with Japanese ones
    NXLOG_I(kTag, "shader store for the graphics driver: %s (%llu MB)", want.c_str(), static_cast<unsigned long long>(bytes >> 20));
#endif
}

// The path of a file about a lost device, beside the crash report ("..._crash.txt" -> "..._devicelost<ending>"); empty when no report is kept.
std::string device_lost_path(const char* ending) {
    std::string path = crash_report_path();
    const std::string suf = "_crash.txt";
    if (path.size() < suf.size() || path.compare(path.size() - suf.size(), suf.size(), suf) != 0) return {};
    return path.replace(path.size() - suf.size(), suf.size(), std::string("_devicelost") + ending);
}

void write_device_lost(const char* ending, const void* data, size_t size) {
    const std::string path = device_lost_path(ending);
    if (path.empty()) return;
    if (FILE* fp = std::fopen(path.c_str(), "wb")) {
        std::fwrite(data, 1, size, fp);
        std::fclose(fp);
    }
}

// [gfx] crash_recorder: NVIDIA's Nsight Aftermath, for tests only. The DLL is not part of the port and is loaded from the path given; the
// driver then hands over a dump that names the faulting work. It has to be on before the instance is made. True: the recorder runs.
bool start_crash_recorder() {
#ifdef _WIN32
    const std::string dll = config_get_str("gfx", "crash_recorder", "");
    if (dll.empty()) return false;
    static bool on = false;     // once a process: a second device uses the same one
    if (on) return true;
    using Enable = uint32_t(__cdecl*)(uint32_t version, uint32_t apis, uint32_t flags, void* dump, void* shader, void* describe, void* marker, void* user);
    const HMODULE h = LoadLibraryW(std::filesystem::u8path(dll).c_str());
    const auto enable = h ? reinterpret_cast<Enable>(reinterpret_cast<void*>(GetProcAddress(h, "GFSDK_Aftermath_EnableGpuCrashDumps"))) : nullptr;
    void(__cdecl * got_dump)(const void*, uint32_t, void*) = [](const void* p, uint32_t n, void*) { write_device_lost(".nv-gpudmp", p, n); };
    constexpr uint32_t kVersion = 0x21B, kVulkan = 2, kSuccess = 1;     // the values of the SDK's 2.27 headers
    const uint32_t rc = enable ? enable(kVersion, kVulkan, 0, reinterpret_cast<void*>(got_dump), nullptr, nullptr, nullptr, nullptr) : 0;
    on = rc == kSuccess;
    if (on) NXLOG_I(kTag, "NVIDIA's crash recorder is on ([gfx] crash_recorder)");
    else NXLOG_W(kTag, "[gfx] crash_recorder: %s (code 0x%x)", !h ? "the DLL could not be loaded" : "the recorder did not start", rc);
    return on;
#else
    return false;
#endif
}

std::unique_ptr<Device> Device::create(const DeviceDesc& desc, std::string* error) {
    std::unique_ptr<Device> d(new Device());
    d->impl_ = new Impl();
    std::string err;
    if (!d->init(desc, &err)) {
        NXLOG_E(kTag, "device creation failed: %s", err.c_str());
        if (error) *error = err;
        return nullptr;
    }
    return d;
}

bool Device::init(const DeviceDesc& desc, std::string* error) {
    auto fail = [&](const std::string& m) {
        *error = m;
        return false;
    };
#ifdef NDEBUG
    constexpr bool kDebugBuild = false;
#else
    constexpr bool kDebugBuild = true;
#endif
    const bool want_validation = desc.validation >= 0 ? desc.validation != 0 : config_get_bool("gfx", "validation", kDebugBuild);
    const bool headless = desc.headless >= 0 ? desc.headless != 0 : config_get_bool("gfx", "headless", false);
    std::string gpu_want = !desc.gpu.empty() ? desc.gpu : config_get_str("gfx", "gpu", "");

    use_own_driver_store();
    // DLSS / DLAA: Streamline must see the instance, device and swapchain calls, so the loader functions come from sl.interposer.dll
    const PFN_vkGetInstanceProcAddr sl_gipa = extras::streamline_preinit();
    if (sl_gipa) volkInitializeCustom(sl_gipa);
    else if (volkInitialize() != VK_SUCCESS)
        return fail("no Vulkan loader found (vulkan-1.dll): install the GPU driver - it ships the loader, and there is no "
                    "Vulkan without one");
    uint32_t inst_version = 0;
    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&inst_version);
    else inst_version = VK_API_VERSION_1_0;   // the query arrived with loader 1.1; an older one cannot be this build's runtime
    if (inst_version < VK_API_VERSION_1_3)
        return fail("Vulkan 1.3 is required and this machine's Vulkan runtime offers " + vk_version_text(inst_version) +
                    ": update the GPU driver (it installs a newer vulkan-1.dll too)");

    if (!headless && !platform::has_window()) return fail("no platform window: create one (platform::create_window) or run headless");

    // layers and extensions
    uint32_t n = 0;
    vkEnumerateInstanceLayerProperties(&n, nullptr);
    std::vector<VkLayerProperties> layers(n);
    vkEnumerateInstanceLayerProperties(&n, layers.data());
    auto has_layer = [&](const char* name) {
        for (auto& l : layers) if (!std::strcmp(l.layerName, name)) return true;
        return false;
    };
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> iexts(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, iexts.data());
    auto has_iext = [&](const char* name) {
        for (auto& e : iexts) if (!std::strcmp(e.extensionName, name)) return true;
        return false;
    };

    std::vector<const char*> inst_layers, inst_exts;
    if (want_validation) {
        if (has_layer(kValidationLayer)) {
            inst_layers.push_back(kValidationLayer);
            validation_ = true;
        } else {
            NXLOG_W(kTag, "validation requested but %s is not installed (Vulkan SDK): continuing without", kValidationLayer);
        }
    }
    if (!headless) {
        uint32_t cnt = 0;
        const char* const* pe = platform::vulkan_instance_extensions(&cnt);
        for (uint32_t i = 0; pe && i < cnt; ++i) inst_exts.push_back(pe[i]);
    }
    const bool x_colorspace = !headless && has_iext(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);   // HDR10 / scRGB entries in the surface format list
    if (x_colorspace) inst_exts.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
#ifdef _WIN32
    // needed by VK_EXT_full_screen_exclusive (below), which keeps borderless fullscreen from being turned into exclusive mode
    const bool x_surfcaps2 = !headless && has_iext(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
    if (x_surfcaps2) inst_exts.push_back(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
#endif
    if (has_iext(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        // the extension is on whenever it is there (command buffer labels for the game's debug groups, RenderDoc); the messenger only with validation
        inst_exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        debug_utils_ = validation_;
        features_.debug_labels = true;
    }
    VkValidationFeatureEnableEXT enables[] = {VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT};
    VkValidationFeaturesEXT vfeat = {VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    vfeat.enabledValidationFeatureCount = 1;
    vfeat.pEnabledValidationFeatures = enables;
    const bool vfeat_ok = validation_ && has_iext(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
    if (vfeat_ok) inst_exts.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);

    VkDebugUtilsMessengerCreateInfoEXT dbg = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT;
    dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    dbg.pfnUserCallback = debug_callback;
    dbg.pUserData = impl_;
    if (vfeat_ok) vfeat.pNext = &dbg;   // messages from instance creation and destruction too

#ifndef _WIN32
    {   // Linux NGX DLSS: sl-ngx asks for instance extensions before the instance exists (manual hooking).
        std::vector<const char*> ngx_iexts;
        if (extras::dlss_ngx_instance_extensions(ngx_iexts)) {
            for (const char* e : ngx_iexts) {
                if (!e || !*e) continue;
                bool have = false;
                for (const char* x : inst_exts) if (!std::strcmp(x, e)) { have = true; break; }
                if (have) continue;
                if (has_iext(e)) inst_exts.push_back(e);
                else NXLOG_W(kTag, "DLSS: required Vulkan instance extension %s is not available", e);
            }
        }
    }
#endif

    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = desc.app_name.c_str();
    app.applicationVersion = 1;
    app.pEngineName = "nxrt";
    app.engineVersion = 1;
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledLayerCount = static_cast<uint32_t>(inst_layers.size());
    ici.ppEnabledLayerNames = inst_layers.data();
    ici.enabledExtensionCount = static_cast<uint32_t>(inst_exts.size());
    ici.ppEnabledExtensionNames = inst_exts.data();
    ici.pNext = vfeat_ok ? static_cast<void*>(&vfeat) : (debug_utils_ ? static_cast<void*>(&dbg) : nullptr);
    const bool recorder = start_crash_recorder();
    VkResult r = vkCreateInstance(&ici, nullptr, &instance_);
    if (r != VK_SUCCESS) {
        std::string why = "vkCreateInstance failed (" + std::string(vk_result_text(r)) + ", " +
                          std::to_string(static_cast<int>(r)) + ")";
        // INCOMPATIBLE_DRIVER is the answer an installed-but-older driver gives when the instance asks for 1.3, and it
        // is the one result whose cause is on the player's side: name the device, the version it reports, and the fix.
        if (r == VK_ERROR_INCOMPATIBLE_DRIVER)
            why += ", and " + vk_driver_report() + ": this build needs Vulkan 1.3, so install the newest GPU driver for that device";
        return fail(why);
    }
    volkLoadInstance(instance_);
    features_.swapchain_colorspace = x_colorspace;
    if (debug_utils_) vkCreateDebugUtilsMessengerEXT(instance_, &dbg, nullptr, &messenger_);

    if (!headless) {
#ifdef _WIN32
        if (sl_gipa) {
            // SDL loads vulkan-1.dll independently. DLSS-G must see the HWND/surface association.
            VkWin32SurfaceCreateInfoKHR ci = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            ci.hwnd = static_cast<HWND>(platform::native_hwnd());
            ci.hinstance = static_cast<HINSTANCE>(platform::native_hinstance());
            if (!ci.hwnd || !ci.hinstance || !vkCreateWin32SurfaceKHR)
                return fail("missing Win32 window properties or interposed surface entry point");
            r = vkCreateWin32SurfaceKHR(instance_, &ci, nullptr, &surface_);
            if (r != VK_SUCCESS) return fail("interposed vkCreateWin32SurfaceKHR failed (" + std::to_string(r) + ")");
            NXLOG_I(kTag, "window surface created through Streamline");
        } else
#endif
        {
            uint64_t s = 0;
            if (!platform::create_vulkan_surface(instance_, &s)) return fail("could not create the Vulkan surface for the window");
            surface_ = reinterpret_cast<VkSurfaceKHR>(s);
            owns_platform_surface_ = true;
        }
    }

    // physical devices
    uint32_t ndev = 0;
    vkEnumeratePhysicalDevices(instance_, &ndev, nullptr);
    if (!ndev)
        return fail("no Vulkan physical device: the driver loaded but lists no GPU (a remote desktop session or a VM "
                    "without GPU passthrough reports that)");
    std::vector<VkPhysicalDevice> devs(ndev);
    vkEnumeratePhysicalDevices(instance_, &ndev, devs.data());

    struct Cand { VkPhysicalDevice pd; uint32_t qfam; bool eligible; std::string why; };
    std::vector<Cand> cands;
    for (uint32_t i = 0; i < ndev; ++i) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devs[i], &p);
        GpuInfo gi;
        gi.index = i;
        gi.name = p.deviceName;
        gi.vendor_id = p.vendorID;
        gi.device_id = p.deviceID;
        gi.type = static_cast<int>(p.deviceType);
        gi.api_version = p.apiVersion;
        gi.driver_version = p.driverVersion;
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(devs[i], &mp);
        for (uint32_t h = 0; h < mp.memoryHeapCount; ++h)
            if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) gi.vram_bytes = std::max<uint64_t>(gi.vram_bytes, mp.memoryHeaps[h].size);

        Cand c{devs[i], UINT32_MAX, true, ""};
        if (p.apiVersion < VK_API_VERSION_1_3) { c.eligible = false; c.why = "Vulkan 1.3 not supported"; }
        if (c.eligible) {
            VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
            vkGetPhysicalDeviceFeatures2(devs[i], &f2);
            if (!f13.dynamicRendering || !f13.synchronization2) { c.eligible = false; c.why = "dynamic rendering / synchronization2 missing"; }
        }
        if (c.eligible && !headless) {
            uint32_t ne = 0;
            vkEnumerateDeviceExtensionProperties(devs[i], nullptr, &ne, nullptr);
            std::vector<VkExtensionProperties> ex(ne);
            vkEnumerateDeviceExtensionProperties(devs[i], nullptr, &ne, ex.data());
            bool sw = false;
            for (auto& e : ex) if (!std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) sw = true;
            if (!sw) { c.eligible = false; c.why = "no VK_KHR_swapchain"; }
        }
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, nullptr);
        std::vector<VkQueueFamilyProperties> qf(nq);
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, qf.data());
        for (uint32_t q = 0; q < nq && c.eligible && c.qfam == UINT32_MAX; ++q) {
            if (!(qf[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !(qf[q].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            if (!headless) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(devs[i], q, surface_, &present);
                if (!present) continue;
            }
            c.qfam = q;
        }
        if (c.eligible && c.qfam == UINT32_MAX) { c.eligible = false; c.why = headless ? "no graphics+compute queue" : "no queue family that draws and presents"; }
        gi.can_present = c.eligible;
        gpus_.push_back(gi);
        cands.push_back(c);
        NXLOG_I(kTag, "GPU %u: %s (%s, Vulkan %u.%u.%u, driver 0x%08x, %.1f GiB)%s%s", i, p.deviceName, type_name(gi.type),
                VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
                p.driverVersion, static_cast<double>(gi.vram_bytes) / (1024.0 * 1024.0 * 1024.0),
                c.eligible ? "" : " NOT USABLE: ", c.eligible ? "" : c.why.c_str());
    }

    // The rule runs over the usable devices only; a numeric override is an index into the list logged above.
    std::vector<GpuCandidate> usable;
    std::vector<size_t> usable_to_all;
    for (size_t i = 0; i < gpus_.size(); ++i) {
        if (!cands[i].eligible) continue;
        usable.push_back({gpus_[i].name, gpus_[i].type, gpus_[i].vram_bytes});
        usable_to_all.push_back(i);
    }
    if (usable.empty()) {
        // Name every device and what it fell short of: "no usable GPU" alone cannot tell an old driver from an iGPU
        // that only does 1.2, and both are on the player's side of the fence.
        std::string why;
        for (size_t i = 0; i < cands.size(); ++i) {
            if (!why.empty()) why += "; ";
            why += gpus_[i].name + " (Vulkan " + vk_version_text(gpus_[i].api_version) + "): " + cands[i].why;
        }
        return fail("no usable Vulkan 1.3 GPU - " + why + ". Update the GPU driver; the renderer needs 1.3 with dynamic rendering");
    }
    std::string want = lower(gpu_want);
    bool numeric = !want.empty() && want.size() <= 2 && std::isdigit(static_cast<unsigned char>(want[0]));
    if (numeric) {
        const size_t idx = static_cast<size_t>(std::strtoul(want.c_str(), nullptr, 10));
        auto it = std::find(usable_to_all.begin(), usable_to_all.end(), idx);
        want = it != usable_to_all.end() ? std::to_string(it - usable_to_all.begin()) : std::string("\x01no-such-gpu");
    }
    bool matched = true;
    const size_t pick = usable_to_all[pick_gpu(usable, want.c_str(), &matched)];
    gpu_override_matched_ = matched;
    if (!matched) NXLOG_W(kTag, "gpu override '%s' matches no usable GPU: using the default", gpu_want.c_str());
    gpu_index_ = pick;
    physical_ = cands[pick].pd;
    queue_family_ = cands[pick].qfam;
    VkPhysicalDeviceDriverProperties drv = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 drv2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &drv};
    vkGetPhysicalDeviceProperties2(physical_, &drv2);
    NXLOG_I(kTag, "using GPU %zu: %s%s, driver %s %s", pick, gpus_[pick].name.c_str(), gpu_want.empty() ? " (default rule)" : " (override)",
            drv.driverName, drv.driverInfo);
    impl_->driver = std::string(drv.driverName) + " " + drv.driverInfo + " (raw " + std::to_string(drv2.properties.driverVersion) + ")";
    log_report(ReportField::Adapter, "GPU %s driver %s %s (raw %u)", gpus_[pick].name.c_str(),
               drv.driverName, drv.driverInfo, drv2.properties.driverVersion);
    // Also on the console, which gets warnings and errors only: a player's report often is a copy of that.
    std::fprintf(stderr, "graphics card: %s (%.1f GiB), driver %s %s\n", gpus_[pick].name.c_str(),
                 static_cast<double>(gpus_[pick].vram_bytes) / (1024.0 * 1024.0 * 1024.0), drv.driverName, drv.driverInfo);
    props_ = drv2.properties;
#ifdef __linux__
    integrated_radv_ = props_.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
                       props_.vendorID == 0x1002 && drv.driverID == VK_DRIVER_ID_MESA_RADV;
#endif
    note_render_gpu_info(static_cast<int>(pick), gpus_[pick].vendor_id, gpus_[pick].name.c_str(), gpus_[pick].driver_version);

    extras::streamline_check_framegen(physical_);   // before device/swapchain hooks can allocate FG resources

    // features: the NVN back end wants everything the GPU offers (translated Maxwell shaders use Float64, subgroup operations,
    // DrawParameters, image gather, non-uniform indexing, geometry stages ...), so the device is created with every core 1.0
    // to 1.3 feature that is available (except robustBufferAccess) plus the extension features below.
    uint32_t next = 0;
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &next, nullptr);
    std::vector<VkExtensionProperties> dexts(next);
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &next, dexts.data());
    auto has_dext = [&](const char* name) {
        for (auto& e : dexts) if (!std::strcmp(e.extensionName, name)) return true;
        return false;
    };
    VkPhysicalDeviceVulkan11Features a11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features a12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features a13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT afsi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    VkPhysicalDeviceDepthClipControlFeaturesEXT adcc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceDepthClipEnableFeaturesEXT adce = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
    VkPhysicalDeviceDepthBiasControlFeaturesEXT adbc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_BIAS_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT acbc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT aeds3 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT avids = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT};
    VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT adrua = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT};
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT agpl = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT atfb = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT au8 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT};
    VkPhysicalDevicePresentIdFeaturesKHR apid = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    VkPhysicalDeviceAntiLagFeaturesAMD aal = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD};
    VkPhysicalDevicePipelineRobustnessFeaturesEXT aprb = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT};
    std::vector<const char*> dev_exts;
    void* chain = nullptr;
    auto add_ext = [&](const char* name, void* feat_struct) {
        if (!has_dext(name)) return false;
        dev_exts.push_back(name);
        // every extension feature struct is { sType, pNext, ... }: link it into the chain
        struct Base { VkStructureType s; void* n; };
        static_cast<Base*>(feat_struct)->n = chain;
        chain = feat_struct;
        return true;
    };
    const bool x_fsi = add_ext(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME, &afsi);
    const bool x_dcc = add_ext(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME, &adcc);
    const bool x_dce = add_ext(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME, &adce);
    // Opt-in only ([nvn] depth_bias_force_unorm = 1): enabling FORCE_UNORM globally broke RTX 40/50 shadow passes (#51, #54, #39).
    const bool want_dbc = nxrt::config_get_bool("nvn", "depth_bias_force_unorm", false);
    const bool x_dbc = want_dbc && add_ext(VK_EXT_DEPTH_BIAS_CONTROL_EXTENSION_NAME, &adbc);
    const bool x_cbc = add_ext(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, &acbc);
    const bool x_eds3 = add_ext(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, &aeds3);
    const bool x_vids = add_ext(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, &avids);
    VkPhysicalDeviceMaintenance5FeaturesKHR maintenance5 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    add_ext(VK_KHR_MAINTENANCE_5_EXTENSION_NAME, &maintenance5);
    VkPhysicalDevicePrimitivesGeneratedQueryFeaturesEXT generated = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIMITIVES_GENERATED_QUERY_FEATURES_EXT};
    const bool has_generated = add_ext(VK_EXT_PRIMITIVES_GENERATED_QUERY_EXTENSION_NAME, &generated);
    VkPhysicalDeviceImage2DViewOf3DFeaturesEXT slices = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_2D_VIEW_OF_3D_FEATURES_EXT};
    const bool has_slices = add_ext(VK_EXT_IMAGE_2D_VIEW_OF_3D_EXTENSION_NAME, &slices);
    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR local = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR};
    const bool want_local = nxrt::config_get_bool("nvn", "dynamic_rendering_local_read", false);
    // RADV waits for the whole pass at a barrier inside it. The feature is what allows such a barrier; only [nvn] light_list_pass uses it there.
    const bool has_local = (want_local || integrated_radv()) && add_ext(VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME, &local);
    const bool x_drua = add_ext(VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME, &adrua);
    const bool x_tfb = add_ext(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, &atfb);
    // Compute shader derivatives. Some of the game's compute shaders declare SPV_KHR_compute_shader_derivatives
    // (ComputeDerivativeGroupLinearKHR); without the extension and its feature the module itself is invalid
    // (VUID-VkShaderModuleCreateInfo-pCode-08740 and -08742). Enabled only when the driver advertises it.
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR acsd = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
    add_ext(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME, &acsd);
    // 8-bit index buffers (the EXT and the KHR extension share the feature struct)
    const bool x_u8 = add_ext(VK_EXT_INDEX_TYPE_UINT8_EXTENSION_NAME, &au8) || add_ext("VK_KHR_index_type_uint8", &au8);
    // pipelines linked from separately compiled shader parts (nvn_gpl.cpp): needs VK_KHR_pipeline_library next to the extension itself
    const bool x_gpl = has_dext(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) && has_dext(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME) &&
                       add_ext(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME, &agpl);
    if (x_gpl) dev_exts.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
    // display extras: HDR metadata and the latency extensions (low_latency2 needs present_id; neither is used unless the settings ask)
    const bool x_hdrmd = !headless && has_dext(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (x_hdrmd) dev_exts.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    const bool x_pid = !headless && add_ext(VK_KHR_PRESENT_ID_EXTENSION_NAME, &apid);
    const bool x_ll2 = x_pid && has_dext(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
    if (x_ll2) dev_exts.push_back(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
    const bool x_aal = !headless && add_ext(VK_AMD_ANTI_LAG_EXTENSION_NAME, &aal);
    // FSR 4 (extras/temporal_ffx.cpp) runs its network on 8-bit floats through cooperative matrices where the card has both, the Radeon RX 9000
    // cards; AMD's DLL looks at what the card can do and leaves it to the program to turn them on, as AMD's own sample does. Its other cards use
    // 8-bit integers, which are core Vulkan. Nothing else here uses them, so no other maker's card gets them.
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR acm = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
    VkPhysicalDeviceShaderFloat8FeaturesEXT af8 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT};
    const bool x_f8 = props_.vendorID == 0x1002 && has_dext(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME) && has_dext(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME) &&
                      add_ext(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME, &acm) && add_ext(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME, &af8);
    // FSR 4 frame generation's ML network uses 64-bit image atomics (fsr4fg-vk / AMD's FSR 4 provider).
    VkPhysicalDeviceShaderImageAtomicInt64FeaturesEXT fi64 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_IMAGE_ATOMIC_INT64_FEATURES_EXT};
    const bool x_i64 = add_ext(VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME, &fi64);
    VkPhysicalDeviceShaderEarlyAndLateFragmentTestsFeaturesAMD aeal = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_EARLY_AND_LATE_FRAGMENT_TESTS_FEATURES_AMD};
    const bool x_eal = add_ext(VK_AMD_SHADER_EARLY_AND_LATE_FRAGMENT_TESTS_EXTENSION_NAME, &aeal);
    VkPhysicalDeviceConditionalRenderingFeaturesEXT cond = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT};
    const bool x_cond = integrated_radv() && add_ext(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME, &cond);
    VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT afbl = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT};
    const bool x_fbl = add_ext(VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME, &afbl);
    // VK_EXT_device_fault: when the GPU drops the device, the driver can say what it was executing and at which address,
    // instead of only the -4 the submit returned (nvn_gpu.cpp device_fault_text). The feature struct goes into the
    // availability chain with the others, so nothing is enabled that the physical device does not report (issue 10).
    VkPhysicalDeviceFaultFeaturesEXT adf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    add_ext(VK_EXT_DEVICE_FAULT_EXTENSION_NAME, &adf);
    features_.device_diagnostic_checkpoints = has_dext(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    if (features_.device_diagnostic_checkpoints) dev_exts.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    // [gfx] progress_markers: the card itself writes down how far it got (vk_progress.h). auto: where there are no checkpoints.
    const std::string marks = lower(config_get_str("gfx", "progress_markers", "auto"));
    const bool x_marks = (marks == "auto" ? !features_.device_diagnostic_checkpoints : config_get_bool("gfx", "progress_markers", false)) &&
                         has_dext(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    VkPhysicalDeviceCoherentMemoryFeaturesAMD adcm = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD};
    if (x_marks) {
        dev_exts.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
        add_ext(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME, &adcm);
    }
    features_.external_memory_host = has_dext(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
    if (features_.external_memory_host) dev_exts.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
#ifndef _WIN32
    // Linux/RADV: export a host-visible VkDeviceMemory allocation as a dma-buf so GPU pool chunks can be native BOs
    // instead of userptr BOs (nvn_gpu_pool.cpp). Without this, amdgpu re-pins every userptr page on every submission.
    features_.external_memory_dmabuf = has_dext(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
                                       has_dext(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    if (features_.external_memory_dmabuf) {
        if (has_dext(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME)) dev_exts.push_back(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
        dev_exts.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        dev_exts.push_back(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    }
#endif
    features_.memory_budget = has_dext(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (features_.memory_budget) dev_exts.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    // [gfx] upscaler_memory_first: FSR's own memory is the last Windows moves off the card (extras/ffx_memory.h). auto: AMD's cards, the only
    // ones that run FSR 4; on others the driver keeps all choices of its own.
    VkPhysicalDeviceMemoryPriorityFeaturesEXT amp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PRIORITY_FEATURES_EXT};
    const std::string mem_first = lower(config_get_str("gfx", "upscaler_memory_first", "auto"));
    const bool x_mp = (mem_first == "auto" ? props_.vendorID == 0x1002 : config_get_bool("gfx", "upscaler_memory_first", false)) &&
                      add_ext(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME, &amp);
    if (has_dext(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) { dev_exts.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME); features_.push_descriptor = true; }
    // robust access per pipeline, for the translated shaders' uniform buffers only (nvn_pipeline.cpp ubo_robustness); robustness2 is
    // enabled for its pipeline behaviour, not its device-wide features (left off: they cost speed)
    const bool x_prb = add_ext(VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME, &aprb);
    bool prb = false, rba2 = false;
    if (x_prb) {
        VkPhysicalDevicePipelineRobustnessFeaturesEXT q = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q};
        vkGetPhysicalDeviceFeatures2(physical_, &f2);
        prb = q.pipelineRobustness == VK_TRUE;
    }
    if (has_dext(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME)) {
        VkPhysicalDeviceRobustness2FeaturesEXT r2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &r2};
        vkGetPhysicalDeviceFeatures2(physical_, &f2);
        rba2 = r2.robustBufferAccess2 == VK_TRUE;
        if (rba2) dev_exts.push_back(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
    }
    // [gfx] robust_device: the whole device with robust access, which every driver has. auto: where it cannot be asked for per pipeline (the
    // AMD drivers in the logs of issues #51, #52 and #60).
    const std::string rdev = lower(config_get_str("gfx", "robust_device", "auto"));
    const bool robust_all = rdev == "auto" ? !prb : config_get_bool("gfx", "robust_device", false);
    VkPhysicalDeviceRobustness2FeaturesEXT all2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    if (robust_all && rba2) { all2.pNext = chain; chain = &all2; }
    // availability query: one chain holding all the structs
    a11.pNext = &a12; a12.pNext = &a13; a13.pNext = chain;
    VkPhysicalDeviceFeatures2 avail = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &a11};
    vkGetPhysicalDeviceFeatures2(physical_, &avail);
    // the same chain, as it was filled in, enables everything that is available (minus robustness, which costs speed)
    a13.dynamicRendering = VK_TRUE;
    a13.synchronization2 = VK_TRUE;
    a13.robustImageAccess = VK_FALSE;
    acm.cooperativeMatrixRobustBufferAccess = VK_FALSE;
    if (x_f8)
        NXLOG_I(kTag, "8-bit floats in cooperative matrices, for FSR 4: %d, %d", acm.cooperativeMatrix, af8.shaderFloat8 && af8.shaderFloat8CooperativeMatrix);
    if (x_i64)
        NXLOG_I(kTag, "64-bit image atomics, for FSR 4 frame generation: %d", fi64.shaderImageInt64Atomics);
    avail.features.robustBufferAccess = robust_all ? VK_TRUE : VK_FALSE;
    all2.robustImageAccess2 = all2.nullDescriptor = VK_FALSE;        // buffers only
    // XC3's stream-out geometry shaders emit points without writing PointSize. On pre-maintenance5
    // devices enabling programmable GS sizes would require that write even under discard (08776).
    if (!maintenance5.maintenance5) avail.features.shaderTessellationAndGeometryPointSize = VK_FALSE;
    VkPhysicalDeviceFeatures2& en = avail;
    const VkPhysicalDeviceFeatures& af = avail.features;
    features_.bc = af.textureCompressionBC;
    features_.astc_ldr = af.textureCompressionASTC_LDR;
    features_.etc2 = af.textureCompressionETC2;
    features_.sampler_anisotropy = af.samplerAnisotropy;
    features_.independent_blend = af.independentBlend;
    features_.depth_clamp = af.depthClamp;
    features_.fill_mode_non_solid = af.fillModeNonSolid;
    features_.timeline_semaphore = a12.timelineSemaphore;
    features_.subgroup_size_control = a13.subgroupSizeControl;
    features_.compute_full_subgroups = a13.computeFullSubgroups;
    features_.dynamic_rendering = true;
    features_.synchronization2 = true;
    features_.geometry_shader = af.geometryShader;
    features_.shader_float64 = af.shaderFloat64;
    features_.shader_int64 = af.shaderInt64;
    features_.dual_src_blend = af.dualSrcBlend;
    features_.logic_op = af.logicOp;
    features_.multi_viewport = af.multiViewport;
    features_.depth_bounds = af.depthBounds;
    features_.depth_bias_clamp = af.depthBiasClamp;
    features_.wide_lines = af.wideLines;
    features_.large_points = af.largePoints;
    features_.image_cube_array = af.imageCubeArray;
    features_.occlusion_query = true;   // occlusion queries are core
    features_.occlusion_query_precise = af.occlusionQueryPrecise;
    features_.pipeline_statistics_query = af.pipelineStatisticsQuery;
    features_.sparse_binding = af.sparseBinding;
    features_.sparse_residency_image2d = af.sparseResidencyImage2D;
    features_.sparse_residency_image3d = af.sparseResidencyImage3D;
    features_.sparse_residency_aliased = af.sparseResidencyAliased;
    features_.shader_draw_parameters = a11.shaderDrawParameters;
    features_.sampler_mirror_clamp_to_edge = a12.samplerMirrorClampToEdge;
    features_.descriptor_indexing = a12.descriptorIndexing && a12.shaderSampledImageArrayNonUniformIndexing;
    features_.host_query_reset = a12.hostQueryReset;
    features_.fragment_shader_interlock = x_fsi && afsi.fragmentShaderPixelInterlock;
    features_.conditional_rendering = x_cond && cond.conditionalRendering;
    features_.early_and_late_fragment_tests_amd = x_eal && aeal.shaderEarlyAndLateFragmentTests;
    features_.attachment_feedback_loop_layout = x_fbl && afbl.attachmentFeedbackLoopLayout;
    features_.depth_clip_control = x_dcc && adcc.depthClipControl;
    features_.depth_clip_enable = x_dce && adce.depthClipEnable;
    features_.depth_bias_control_force_unorm = x_dbc && adbc.depthBiasControl && adbc.leastRepresentableValueForceUnormRepresentation;
    features_.custom_border_color = x_cbc && acbc.customBorderColors && acbc.customBorderColorWithoutFormat;
    features_.extended_dynamic_state3 = x_eds3;
    features_.vertex_input_dynamic_state = x_vids && avids.vertexInputDynamicState;
    // XC3's stream-out pipelines discard rasterization. A generated
    // primitives query is only valid there with the discard feature.
    features_.primitives_generated = has_generated && generated.primitivesGeneratedQuery &&
                                     generated.primitivesGeneratedQueryWithRasterizerDiscard;
    features_.image_2d_view_of_3d = has_slices && slices.image2DViewOf3D && slices.sampler2DViewOf3D;
    features_.dynamic_rendering_local_read = want_local && has_local && local.dynamicRenderingLocalRead;
    features_.in_pass_barriers = integrated_radv() && has_local && local.dynamicRenderingLocalRead;
    NXLOG_I("gfx", "2D views of 3D images: %d, dynamic rendering local read: %d (requested %d)",
            features_.image_2d_view_of_3d, features_.dynamic_rendering_local_read, want_local);
    features_.dynamic_rendering_unused_attachments = x_drua && adrua.dynamicRenderingUnusedAttachments;
    features_.transform_feedback = x_tfb && atfb.transformFeedback;
    features_.index_type_uint8 = x_u8 && au8.indexTypeUint8;
    if (features_.transform_feedback) {   // transformFeedbackQueries is a property: the primitive counters of indirect draws under feedback need it
        VkPhysicalDeviceTransformFeedbackPropertiesEXT tfp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 tfpp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &tfp};
        vkGetPhysicalDeviceProperties2(physical_, &tfpp);
        features_.transform_feedback_queries = tfp.transformFeedbackQueries == VK_TRUE;
    }
    features_.graphics_pipeline_library = x_gpl && agpl.graphicsPipelineLibrary;
    if (features_.graphics_pipeline_library) {
        // the libraries are compiled apart from each other, so the vertex shader's outputs and the fragment shader's inputs must not need matching interpolation decorations
        VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT gp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 gpp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &gp};
        vkGetPhysicalDeviceProperties2(physical_, &gpp);
        features_.graphics_pipeline_library = gp.graphicsPipelineLibraryIndependentInterpolationDecoration == VK_TRUE;
        NXLOG_I(kTag, "pipeline libraries: fast linking %d, independent interpolation decoration %d", gp.graphicsPipelineLibraryFastLinking, gp.graphicsPipelineLibraryIndependentInterpolationDecoration);
    }
    features_.hdr_metadata = x_hdrmd;
    features_.present_id = x_pid && apid.presentId;
    features_.low_latency2 = x_ll2 && features_.present_id;
    features_.anti_lag = x_aal && aal.antiLag;
    features_.memory_priority = x_mp && amp.memoryPriority;
    features_.device_fault = adf.deviceFault == VK_TRUE;
    features_.ubo_robustness = prb && !robust_all ? (rba2 ? 2 : 1) : 0;   // robustBufferAccess itself is a required feature
    features_.robust_device = robust_all;
    if (robust_all)
        NXLOG_I(kTag, "robust buffer access for the whole device (robustBufferAccess2 %d; per pipeline: extension %d, feature %d)", rba2, x_prb, prb);
    NXLOG_I(kTag, "texture compression on this GPU: BC %s, ASTC-LDR %s, ETC2 %s", features_.bc ? "yes" : "no",
            features_.astc_ldr ? "yes" : "no", features_.etc2 ? "yes" : "no");
    NXLOG_I(kTag, "features: geometry %d float64 %d int64 %d dualSrc %d logicOp %d multiViewport %d drawParams %d descIndexing %d interlock %d depthClipControl %d depthBiasForceUnorm %d customBorder %d hostMemImport %d pushDesc %d uboRobustness %d deviceFault %d diagCheckpoints %d",
            features_.geometry_shader, features_.shader_float64, features_.shader_int64, features_.dual_src_blend, features_.logic_op,
            features_.multi_viewport, features_.shader_draw_parameters, features_.descriptor_indexing, features_.fragment_shader_interlock,
            features_.depth_clip_control, features_.depth_bias_control_force_unorm, features_.custom_border_color, features_.external_memory_host, features_.push_descriptor,
            features_.ubo_robustness, adf.deviceFault ? 1 : 0, features_.device_diagnostic_checkpoints ? 1 : 0);
    {
        VkPhysicalDeviceExternalMemoryHostPropertiesEXT xh = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
        VkPhysicalDeviceVulkan11Properties p11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES, features_.external_memory_host ? &xh : nullptr};
        VkPhysicalDeviceVulkan13Properties p13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
        p13.pNext = &p11;
        VkPhysicalDeviceProperties2 pp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p13};
        vkGetPhysicalDeviceProperties2(physical_, &pp);
        limits_.min_imported_host_alignment = features_.external_memory_host ? xh.minImportedHostPointerAlignment : 0;
        limits_.max_buffer_size = p13.maxBufferSize;
        limits_.max_memory_allocation_size = p11.maxMemoryAllocationSize;
        NXLOG_I(kTag, "memory limits: buffer %llu bytes allocation %llu bytes count %u host alignment %llu",
                (unsigned long long)p13.maxBufferSize, (unsigned long long)p11.maxMemoryAllocationSize,
                props_.limits.maxMemoryAllocationCount, (unsigned long long)limits_.min_imported_host_alignment);
        log_report(ReportField::Limits, "max buffer %llu B allocation %llu B count %u host alignment %llu B",
                   (unsigned long long)p13.maxBufferSize, (unsigned long long)p11.maxMemoryAllocationSize,
                   props_.limits.maxMemoryAllocationCount, (unsigned long long)limits_.min_imported_host_alignment);
        limits_.min_subgroup_size = p13.minSubgroupSize;
        limits_.max_subgroup_size = p13.maxSubgroupSize;
        limits_.max_compute_workgroup_subgroups = p13.maxComputeWorkgroupSubgroups;
        limits_.required_subgroup_size_stages = p13.requiredSubgroupSizeStages;
        NXLOG_I(kTag, "subgroup: native %u, range %u..%u, required stages 0x%x, size control %u, full compute %u, max workgroup subgroups %u",
                p11.subgroupSize, p13.minSubgroupSize, p13.maxSubgroupSize, p13.requiredSubgroupSizeStages,
                a13.subgroupSizeControl, a13.computeFullSubgroups, p13.maxComputeWorkgroupSubgroups);
        limits_.subgroup_size = p11.subgroupSize;
        limits_.subgroup_ops = p11.subgroupSupportedOperations;
        limits_.max_memory_allocation_count = props_.limits.maxMemoryAllocationCount;
    }
    if (!headless) dev_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
#ifdef _WIN32
    // Without it the driver may take a window covering the monitor (borderless fullscreen) into exclusive mode on its own, and every
    // switch to another window or monitor then blacks the screen out while the display mode changes (vk_renderer.cpp disallows it).
    if (x_surfcaps2 && has_dext(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)) {
        dev_exts.push_back(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME);
        features_.full_screen_exclusive = true;
    }
#endif
    // [dlss] frame_gen = fsr: the FidelityFX swapchain presents and acquires on queues of its own (framegen_ffx.h).
    // Prefer spare queues in the graphics family; when it has only one queue (RADV, some AMD Windows drivers), use a
    // second queue family with three queues and present support (typically the compute/transfer family).
    uint32_t fg_queues = 0, fg_family = queue_family_, fg_first = 0;
    const float prio[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    VkDeviceQueueCreateInfo qcis[2] = {};
    qcis[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qcis[0].queueFamilyIndex = queue_family_;
    qcis[0].queueCount = 1;
    qcis[0].pQueuePriorities = prio;
    uint32_t qci_count = 1;
#ifndef _WIN32
    // Linux DLSS Frame Generation: the sl-ngx presenter owns a second graphics queue of the family that writes the images.
    uint32_t ngx_fg_queue_index = UINT32_MAX;
    if (!headless && extras::framegen_dlss()) {
        uint32_t nfam = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nfam, nullptr);
        std::vector<VkQueueFamilyProperties> fams(nfam);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nfam, fams.data());
        if (queue_family_ < nfam && fams[queue_family_].queueCount >= 2) {
            qcis[0].queueCount = 2;
            ngx_fg_queue_index = 1;
            NXLOG_I(kTag, "DLSS Frame Generation: second graphics queue %u in family %u for the sl-ngx presenter", 1u, queue_family_);
        } else {
            NXLOG_W(kTag, "DLSS Frame Generation needs a second graphics queue in family %u: none; frame generation off", queue_family_);
        }
    }
#endif
    if (!headless && extras::ffx_fg_extra_queues(1)) {
        uint32_t nfam = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nfam, nullptr);
        std::vector<VkQueueFamilyProperties> fams(nfam);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nfam, fams.data());
        if (queue_family_ < nfam && fams[queue_family_].queueCount >= 4) {
            fg_queues = 3;
            fg_family = queue_family_;
            fg_first = 1;
            qcis[0].queueCount = 4;
        } else {
            for (uint32_t i = 0; i < nfam; ++i) {
                if (i == queue_family_ || fams[i].queueCount < 3) continue;
                if (!(fams[i].queueFlags & (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT))) continue;
                VkBool32 present = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(physical_, i, surface_, &present) != VK_SUCCESS || !present) continue;
                fg_queues = 3;
                fg_family = i;
                fg_first = 0;
                qcis[1].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                qcis[1].queueFamilyIndex = i;
                qcis[1].queueCount = 3;
                qcis[1].pQueuePriorities = prio;
                qci_count = 2;
                break;
            }
            if (!fg_queues)
                NXLOG_W(kTag, "FSR frame generation needs 3 spare queues in the graphics family or a second present-capable family: none; frame generation off");
        }
    }
#ifndef _WIN32
    if (extras::dlss_ngx_gpu_supported()) {   // NVIDIA NGX DLSS: device extensions sl-ngx/NGX needs (manual hooking)
        std::vector<const char*> ngx_dexts;
        if (extras::dlss_ngx_device_extensions(instance_, physical_, ngx_dexts)) {
            for (const char* e : ngx_dexts) {
                if (!e || !*e) continue;
                if (!has_dext(e)) {
                    NXLOG_W(kTag, "DLSS: required Vulkan device extension %s is not available on this driver", e);
                    continue;
                }
                bool have = false;
                for (const char* x : dev_exts) if (!std::strcmp(x, e)) { have = true; break; }
                if (!have) dev_exts.push_back(e);
            }
        }
    }
#endif
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &en};
    dci.queueCreateInfoCount = qci_count;
    dci.pQueueCreateInfos = qcis;
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.data();
    VkDeviceDiagnosticsConfigCreateInfoNV recorder_info = {VK_STRUCTURE_TYPE_DEVICE_DIAGNOSTICS_CONFIG_CREATE_INFO_NV};
    if (recorder && has_dext(VK_NV_DEVICE_DIAGNOSTICS_CONFIG_EXTENSION_NAME)) {
        dev_exts.push_back(VK_NV_DEVICE_DIAGNOSTICS_CONFIG_EXTENSION_NAME);
        dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
        dci.ppEnabledExtensionNames = dev_exts.data();
        recorder_info.flags = VK_DEVICE_DIAGNOSTICS_CONFIG_ENABLE_RESOURCE_TRACKING_BIT_NV;   // names the resource at a faulting address
        recorder_info.pNext = dci.pNext;
        dci.pNext = &recorder_info;
    }
    r = vkCreateDevice(physical_, &dci, nullptr, &device_);
    if (r != VK_SUCCESS) return fail("vkCreateDevice failed (" + std::to_string(r) + ")");
    if (sl_gipa) {
        // Resolve the device loader from the interposer itself. Do not let device loading
        // replace the swapchain hooks with driver pointers (including on recreation).
        auto sl_gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(extras::streamline_proc("vkGetDeviceProcAddr"));
        if (!sl_gdpa) return fail("Streamline has no vkGetDeviceProcAddr");
        vkGetDeviceProcAddr = sl_gdpa;
    }
    volkLoadDevice(device_);
    count_view_destroys();
    cmd_thread_install();
    if (x_marks) {
        std::vector<uint32_t> families = {queue_family_};
        if (fg_queues && fg_family != queue_family_) families.push_back(fg_family);
        impl_->progress = ProgressMarkers::create(physical_, device_, families, adcm.deviceCoherentMemory == VK_TRUE);
        progress_ = impl_->progress.get();
        if (!progress_) NXLOG_W(kTag, "progress markers: no buffer for them, off");
    } else if (!features_.device_diagnostic_checkpoints) {
        NXLOG_I(kTag, "progress markers: off (%s)", has_dext(VK_AMD_BUFFER_MARKER_EXTENSION_NAME) ? "[gfx] progress_markers" : "the driver has no VK_AMD_buffer_marker");
    }
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
#ifndef _WIN32
    if (extras::dlss_ngx_gpu_supported()) extras::dlss_ngx_device_created(instance_, physical_, device_, queue_family_, 0, ngx_fg_queue_index);
#endif
    if (fg_queues) extras::ffx_fg_install(*this, fg_queues, fg_family, fg_first);

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(physical_, &nq, qf.data());
    timestamp_valid_bits_ = qf[queue_family_].timestampValidBits;
    if (features_.device_diagnostic_checkpoints && nq > queue_family_) {
        std::vector<VkQueueFamilyCheckpointPropertiesNV> qcp(nq, {VK_STRUCTURE_TYPE_QUEUE_FAMILY_CHECKPOINT_PROPERTIES_NV});
        std::vector<VkQueueFamilyProperties2> qf2(nq, {VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2});
        for (uint32_t i = 0; i < nq; ++i) qf2[i].pNext = &qcp[i];
        vkGetPhysicalDeviceQueueFamilyProperties2(physical_, &nq, qf2.data());
        if (qcp[queue_family_].checkpointExecutionStageMask == 0) features_.device_diagnostic_checkpoints = false;
    }

    VmaVulkanFunctions vf = {};
    vf.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vf.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo aci = {};
    aci.physicalDevice = physical_;
    aci.device = device_;
    aci.instance = instance_;
    aci.vulkanApiVersion = VK_API_VERSION_1_3;
    aci.pVulkanFunctions = &vf;
    r = vmaCreateAllocator(&aci, &vma_);
    if (r != VK_SUCCESS) return fail("vmaCreateAllocator failed (" + std::to_string(r) + ")");
    register_vma_gauges(vma_, props_.deviceType);
    if (config_get_bool("gfx", "vma_tex_pool", true)) {
        uint32_t tex_type = 0;
        stream_tex_pool_ = create_stream_tex_pool(vma_, &tex_type);
        if (stream_tex_pool_)
            NXLOG_I(kTag, "streaming texture pool: %llu MiB blocks in memory type %u for sampled-only images",
                    static_cast<unsigned long long>(kStreamTextureBlock >> 20), tex_type);
        else
            NXLOG_W(kTag, "streaming texture pool: this device has no device-local memory type for a sampled-only image; "
                          "streamed textures keep using the default pools");
    } else {
        NXLOG_I(kTag, "streaming texture pool: off ([gfx] vma_tex_pool)");
    }

    VkCommandPoolCreateInfo cpi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = queue_family_;
    if (vkCreateCommandPool(device_, &cpi, nullptr, &impl_->once_pool) == VK_SUCCESS) vk_gauge_command_pools().add(1);
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(device_, &fci, nullptr, &impl_->once_fence) == VK_SUCCESS) vk_gauge_fences().add(1);

    NXLOG_I(kTag, "device ready: %s, queue family %u, validation %s, %s", props_.deviceName, queue_family_, validation_ ? "on" : "off",
            headless ? "headless" : "window surface");
    // Do NOT call prewarm_hwdec_async() here: creating a second FFmpeg Vulkan device concurrently with
    // initial swapchain / NVN pipeline bring-up deadlocks nvoglv64.dll / amdvlk64.dll on boot (#91, #42).
    // Only the late pipeline-cache worker may request a warm-up after boot. Otherwise the decoder creates it on demand.
    return true;
}

Device::~Device() {
#ifndef _WIN32
    extras::framegen_presenter_pause();
#endif
    if (device_) vkDeviceWaitIdle(device_);
#ifndef _WIN32
    extras::framegen_presenter_resume();
#endif
    if (impl_) {
        progress_ = nullptr;
        impl_->progress.reset();
        if (impl_->once_fence) { vkDestroyFence(device_, impl_->once_fence, nullptr); vk_gauge_fences().sub(1); }
        if (impl_->once_pool) { vkDestroyCommandPool(device_, impl_->once_pool, nullptr); vk_gauge_command_pools().sub(1); }
    }
    unregister_vma_gauges();   // before the allocator goes: the gauges read it (the registry lock makes this wait for a running read)
    extras::framegen_shutdown(this);
    if (vma_ && stream_tex_pool_) {
        vmaDestroyPool(vma_, stream_tex_pool_);   // the blocks go with it; every image has been destroyed by now
        stream_tex_pool_ = nullptr;
    }
    if (vma_) vmaDestroyAllocator(vma_);
    if (long_driver_calls().load(std::memory_order_acquire) > 0) {
        NXLOG_I(kTag, "a shader is still being built: the device is left to the end of the process");
        return;                // impl_ stays too: the driver may still report to the messenger, which uses it
    }
    extras::streamline_shutdown();
    if (device_) vkDestroyDevice(device_, nullptr);
    if (surface_) {
        if (owns_platform_surface_) platform::destroy_vulkan_surface(instance_, reinterpret_cast<uint64_t>(surface_));
        else vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (messenger_) vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
    if (instance_) vkDestroyInstance(instance_, nullptr);
    delete impl_;
}

// ---- validation -------------------------------------------------------------------------------------------------------
ValidationStats Device::validation_stats() const {
    ValidationStats s;
    s.errors = impl_->errors.load();
    s.warnings = impl_->warnings.load();
    s.infos = impl_->infos.load();
    s.verbose = impl_->verbose.load();
    std::lock_guard<std::mutex> lk(impl_->first_error_mu);
    s.first_error = impl_->first_error;
    return s;
}

void Device::validation_reset() {
    impl_->errors = impl_->warnings = impl_->infos = impl_->verbose = 0;
    std::lock_guard<std::mutex> lk(impl_->first_error_mu);
    impl_->first_error.clear();
}

void Device::set_name(VkObjectType type, uint64_t handle, const char* name) {
    if (!debug_utils_ || !name) return;
    VkDebugUtilsObjectNameInfoEXT ni = {VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    ni.objectType = type;
    ni.objectHandle = handle;
    ni.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(device_, &ni);
}

// ---- images -----------------------------------------------------------------------------------------------------------
FormatCheckStats Device::format_check_stats() const {
    return {impl_->fmt_checks.load(), impl_->fmt_hits.load(), impl_->fmt_rejected.load()};
}

bool Device::image_supported(const ImageDesc& d, std::string* why) {
    auto no = [&](const std::string& m) {
        if (why) *why = m;
        return false;
    };
    char fmtbuf[48];
    std::snprintf(fmtbuf, sizeof fmtbuf, "format %d", static_cast<int>(d.format));
    if (d.format == VK_FORMAT_UNDEFINED) return no("VK_FORMAT_UNDEFINED");
    if (!d.width || !d.height || !d.depth || !d.mip_levels || !d.array_layers) return no("a zero image dimension");
    if (is_astc(d.format) && !features_.astc_ldr) return no(std::string(fmtbuf) + ": ASTC, textureCompressionASTC_LDR is not available on " + props_.deviceName);
    if (is_bc(d.format) && !features_.bc) return no(std::string(fmtbuf) + ": BC, textureCompressionBC is not available on " + props_.deviceName);
    if (is_etc2(d.format) && !features_.etc2) return no(std::string(fmtbuf) + ": ETC2, textureCompressionETC2 is not available on " + props_.deviceName);

    const Impl::Key key{d.format, d.type, d.tiling, d.usage, d.flags};
    Impl::Val val;
    {
        std::lock_guard<std::mutex> lk(impl_->fmt_mu);
        auto it = impl_->fmt_cache.find(key);
        if (it != impl_->fmt_cache.end()) {
            val = it->second;
            impl_->fmt_hits++;
        } else {
            VkPhysicalDeviceImageFormatInfo2 info = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
            info.format = d.format;
            info.type = d.type;
            info.tiling = d.tiling;
            info.usage = d.usage;
            info.flags = d.flags;
            VkImageFormatProperties2 out = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
            val.result = vkGetPhysicalDeviceImageFormatProperties2(physical_, &info, &out);
            val.props = out.imageFormatProperties;
            impl_->fmt_checks++;
            impl_->fmt_cache.emplace(key, val);
        }
    }
    if (val.result != VK_SUCCESS) return no(std::string(fmtbuf) + ": vkGetPhysicalDeviceImageFormatProperties2 says " + std::to_string(val.result) + " for this type/tiling/usage/flags");
    if (d.width > val.props.maxExtent.width || d.height > val.props.maxExtent.height || d.depth > val.props.maxExtent.depth)
        return no(std::string(fmtbuf) + ": extent exceeds the device maximum");
    if (d.mip_levels > val.props.maxMipLevels) return no(std::string(fmtbuf) + ": more mip levels than the device allows");
    if (d.array_layers > val.props.maxArrayLayers) return no(std::string(fmtbuf) + ": more array layers than the device allows");
    if (!(val.props.sampleCounts & d.samples)) return no(std::string(fmtbuf) + ": sample count not supported");
    const uint32_t maxdim = std::max({d.width, d.height, d.type == VK_IMAGE_TYPE_3D ? d.depth : 1u});
    if (d.mip_levels > 1 + static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(maxdim))))) return no(std::string(fmtbuf) + ": more mip levels than the image has");
    return true;
}

namespace {
struct ImageTrace {
    std::string name;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent3D extent = {0, 0, 0};
    bool alive = true;
};
std::map<uint64_t, ImageTrace> g_image_trace;
}  // namespace

bool image_trace_enabled() {
    static int mode = -1;
    if (mode < 0) mode = static_cast<int>(config_get_int("upscale", "barrier_check", 0));
    return mode >= 3;
}

void image_trace_note(VkImage image, const char* name, VkFormat format, VkExtent3D extent, bool alive) {
    const uint64_t h = reinterpret_cast<uint64_t>(image);
    if (!h) return;
    ImageTrace& e = g_image_trace[h];
    if (name) e.name = name;
    if (format != VK_FORMAT_UNDEFINED) e.format = format;
    if (extent.width) e.extent = extent;
    e.alive = alive;
}

const char* image_trace_describe(uint64_t handle) {
    auto it = g_image_trace.find(handle);
    if (it == g_image_trace.end()) return nullptr;
    static thread_local char buf[192];
    const ImageTrace& e = it->second;
    snprintf(buf, sizeof buf, "app image '%s' %ux%u fmt %d%s", e.name.c_str(), e.extent.width, e.extent.height, static_cast<int>(e.format),
             e.alive ? "" : " DESTROYED");
    return buf;
}

VkResult Device::create_image(const ImageDesc& d, Image* out, std::string* why) {
    std::string reason;
    if (!image_supported(d, &reason)) {
        impl_->fmt_rejected++;
        NXLOG_W(kTag, "image '%s' refused before creation: %s", d.name ? d.name : "?", reason.c_str());
        if (why) *why = reason;
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = d.flags;
    ci.imageType = d.type;
    ci.format = d.format;
    ci.extent = {d.width, d.height, d.depth};
    ci.mipLevels = d.mip_levels;
    ci.arrayLayers = d.array_layers;
    ci.samples = d.samples;
    ci.tiling = d.tiling;
    ci.usage = d.usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    if (stream_tex_pool_ && is_stream_texture(ci)) ai.pool = stream_tex_pool_;
    Image img;
    VkImage handle = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkResult r = vmaCreateImage(vma_, &ci, &ai, &handle, &alloc, nullptr);
    if (r != VK_SUCCESS && ai.pool) {
        // The dedicated pool is an optimisation and must never be why a texture fails: its memory type need not cover
        // every image's requirements, and an image larger than one 64 MiB block does not fit it at all. Both cases fall
        // back to the default pools instead.
        NXLOG_D(kTag, "image '%s' (%ux%u, format %d) does not fit the streaming texture pool: using the default pools",
                d.name ? d.name : "?", d.width, d.height, static_cast<int>(d.format));
        ai.pool = nullptr;
        r = vmaCreateImage(vma_, &ci, &ai, &handle, &alloc, nullptr);
    }
    if (r != VK_SUCCESS) {
        if (why) *why = "vmaCreateImage failed (" + std::to_string(r) + ")";
        return r;
    }
    vk_gauge_images().add(1);
    {   // very large images are worth a line: they decide the process' memory footprint
        VmaAllocationInfo inf{};
        vmaGetAllocationInfo(vma_, alloc, &inf);
        if (inf.size >= (256ull << 20))
            NXLOG_I(kTag, "large image '%s': %ux%ux%u, %u levels, %u layers, format %d, %llu MB", d.name ? d.name : "?", d.width, d.height, d.depth,
                    d.mip_levels, d.array_layers, static_cast<int>(d.format), static_cast<unsigned long long>(inf.size >> 20));
    }
    img.image = handle;
    img.allocation = alloc;
    img.format = d.format;
    img.extent = ci.extent;
    image_trace_note(handle, d.name, d.format, ci.extent, true);
    if (image_trace_enabled())
        NXLOG_I(kTag, "image '%s' created 0x%llx %ux%u fmt %d", d.name ? d.name : "?", static_cast<unsigned long long>(reinterpret_cast<uint64_t>(handle)),
                d.width, d.height, static_cast<int>(d.format));
    img.mip_levels = d.mip_levels;
    img.array_layers = d.array_layers;
    if (d.create_view) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = handle;
        vi.format = d.format;
        if (d.type == VK_IMAGE_TYPE_3D) vi.viewType = VK_IMAGE_VIEW_TYPE_3D;
        else if (d.type == VK_IMAGE_TYPE_1D) vi.viewType = d.array_layers > 1 ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
        else if (d.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) vi.viewType = d.array_layers > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
        else vi.viewType = d.array_layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        vi.subresourceRange = {aspect_of(d.format), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        r = vkCreateImageView(device_, &vi, nullptr, &img.view);
        if (r != VK_SUCCESS) {
            vmaDestroyImage(vma_, handle, alloc);
            vk_gauge_images().sub(1);
            if (why) *why = "vkCreateImageView failed (" + std::to_string(r) + ")";
            return r;
        }
        vk_gauge_image_views().add(1);
    }
    set_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(handle), d.name);
    *out = img;
    return VK_SUCCESS;
}

void Device::destroy_image(Image& img) {
    if (img.view) { vkDestroyImageView(device_, img.view, nullptr); vk_gauge_image_views().sub(1); }
    if (img.image) {
        if (image_trace_enabled())
            NXLOG_I(kTag, "image '%s' destroyed 0x%llx", image_trace_describe(reinterpret_cast<uint64_t>(img.image)) ? image_trace_describe(
                    reinterpret_cast<uint64_t>(img.image)) : "?", static_cast<unsigned long long>(reinterpret_cast<uint64_t>(img.image)));
        image_trace_note(img.image, nullptr, VK_FORMAT_UNDEFINED, {0, 0, 0}, false);
        vmaDestroyImage(vma_, img.image, img.allocation);
        vk_gauge_images().sub(1);
    }
    img = Image{};
}

// ---- buffers ----------------------------------------------------------------------------------------------------------
VkResult Device::create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use, Buffer* out, const char* name) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    if (use == MemoryUse::Upload) ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    if (use == MemoryUse::Readback) ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    // [gfx] upload_memory = system: upload buffers go to system memory instead of device-local host-visible memory (video
    // memory mapped through the resizable BAR), so the CPU's writes stay off the PCIe link and the GPU fetches the bytes itself.
    static const bool upload_system = config_get_str("gfx", "upload_memory", "auto") == "system";
    if ((upload_system && use == MemoryUse::Upload) || use == MemoryUse::Nonlocal) {
        const VkPhysicalDeviceMemoryProperties* mp = nullptr;
        vmaGetMemoryProperties(vma_, &mp);
        uint32_t bits = 0;
        for (uint32_t i = 0; mp && i < mp->memoryTypeCount; ++i) {
            const VkMemoryPropertyFlags f = mp->memoryTypes[i].propertyFlags;
            if ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && !(f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) bits |= 1u << i;
        }
        // A nonlocal GPU buffer needs no CPU mapping. Never silently place it in BAR memory.
        if (!bits && use == MemoryUse::Nonlocal) return VK_ERROR_FEATURE_NOT_PRESENT;
        if (bits) ai.memoryTypeBits = bits;
    }
    VmaAllocationInfo info = {};
    Buffer b;
    VkResult r = vmaCreateBuffer(vma_, &bi, &ai, &b.buffer, &b.allocation, &info);
    if (r != VK_SUCCESS) return r;
    vk_gauge_buffers().add(1);
    if (use == MemoryUse::Upload || use == MemoryUse::Readback) {      // S34: where host-visible buffers live (device-local host-visible = resizable BAR, else system memory)
        static std::atomic<int> logged{0};
        VkMemoryPropertyFlags mp = 0;
        vmaGetAllocationMemoryProperties(vma_, b.allocation, &mp);
        const bool dl = (mp & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        static std::atomic<uint64_t> n_dl{0}, n_sys{0}, b_dl{0}, b_sys{0};
        (dl ? n_dl : n_sys).fetch_add(1);
        (dl ? b_dl : b_sys).fetch_add(size);
        if (logged.load() < 6 || (size >= (8u << 20) && logged.load() < 40)) {
            logged.fetch_add(1);
            NXLOG_D("vk", "host-visible buffer %s: %llu KiB in %s memory (flags 0x%x); so far %llu in device-local (%llu MiB), %llu in system memory (%llu MiB)", name ? name : "?",
                    static_cast<unsigned long long>(size >> 10), dl ? "device-local" : "system", static_cast<unsigned>(mp), static_cast<unsigned long long>(n_dl.load()),
                    static_cast<unsigned long long>(b_dl.load() >> 20), static_cast<unsigned long long>(n_sys.load()), static_cast<unsigned long long>(b_sys.load() >> 20));
        }
    }
    b.size = size;
    b.mapped = info.pMappedData;
    set_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(b.buffer), name);
    *out = b;
    return VK_SUCCESS;
}

void Device::destroy_buffer(Buffer& b) {
    if (b.buffer) { vmaDestroyBuffer(vma_, b.buffer, b.allocation); vk_gauge_buffers().sub(1); }
    b = Buffer{};
}

void Device::flush_buffer(const Buffer& b) {
    if (b.allocation) vmaFlushAllocation(vma_, b.allocation, 0, VK_WHOLE_SIZE);
}

void Device::invalidate_buffer(const Buffer& b) {
    if (b.allocation) vmaInvalidateAllocation(vma_, b.allocation, 0, VK_WHOLE_SIZE);
}

// ---- one-shot submit, idle, stats -------------------------------------------------------------------------------------
bool Device::submit_once(const std::function<void(VkCommandBuffer)>& fn) {
    if (!device_ || device_lost()) return false;
    std::lock_guard<std::mutex> lk(impl_->once_mu);
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = impl_->once_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_, &ai, &cmd) != VK_SUCCESS) return false;
    vk_gauge_command_buffers().add(1);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    if (progress_) progress_->begin(cmd, ProgressMarkers::kOnce, "single job");
    fn(cmd);
    if (progress_) progress_->end(cmd, ProgressMarkers::kOnce);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VkResult sr = VK_ERROR_UNKNOWN;
    {
        std::lock_guard<std::mutex> ql(queue_mutex_);
        sr = device_lost() ? VK_ERROR_UNKNOWN : vkQueueSubmit(queue_, 1, &si, impl_->once_fence);
    }
    bool ok = (sr == VK_SUCCESS);
    if (!ok) note_device_lost(sr, "Device::submit_once(vkQueueSubmit)");
    if (ok) {
        for (;;) {
            const VkResult wr = vkWaitForFences(device_, 1, &impl_->once_fence, VK_TRUE, 2000000000ull);
            if (wr == VK_SUCCESS) break;
            if (wr == VK_TIMEOUT && !device_lost()) continue;
            note_device_lost(wr, "Device::submit_once(vkWaitForFences)");
            ok = false;
            break;
        }
    }
    if (ok && !device_lost()) vkResetFences(device_, 1, &impl_->once_fence);
    vkFreeCommandBuffers(device_, impl_->once_pool, 1, &cmd);
    vk_gauge_command_buffers().sub(1);
    return ok;
}

void Device::wait_idle() {
    if (!device_ || device_lost()) return;
    VkResult r = VK_SUCCESS;
#ifndef _WIN32
    // The sl-ngx presenter has its own queue and thread; pause it around a whole-device wait.
    extras::framegen_presenter_pause();
#endif
    {
        std::lock_guard<std::mutex> ql(queue_mutex_);
        r = vkDeviceWaitIdle(device_);
    }
#ifndef _WIN32
    extras::framegen_presenter_resume();
#endif
    note_device_lost(r, "Device::wait_idle");
}

// Query the driver budget directly. VMA's fallback budget is an estimate derived from heap size.
void Device::memory_snapshot(const char* where, VkResult result) {
    using U = unsigned long long;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
                                            features_.memory_budget ? &budget : nullptr};
    vkGetPhysicalDeviceMemoryProperties2(physical_, &props);
    VmaBudget heaps[VK_MAX_MEMORY_HEAPS]{};
    if (vma_) vmaGetHeapBudgets(vma_, heaps);
    U commit = 0, limit = 0;
#ifdef _WIN32
    PERFORMANCE_INFORMATION pi{sizeof(pi)};
    if (GetPerformanceInfo(&pi, sizeof(pi))) {
        commit = U(pi.CommitTotal) * pi.PageSize;
        limit = U(pi.CommitLimit) * pi.PageSize;
    }
#endif
    const auto imports = (long long)vk_gauge_memory_allocs().get();
    const auto bytes = (long long)vk_gauge_memory_bytes().get();
    const auto compiling = vk_pipeline_compiles().load(std::memory_order_relaxed);
    const U process = memguard_footprint();
    NXLOG_I(kTag, "memory snapshot %s rc %d: pool imports %lld bytes %lld, compiling %d, process commit %llu, system commit %llu limit %llu (0 unavailable)",
            where, int(result), imports, bytes, compiling, process, commit, limit);
    char usage[384]{};
    size_t used = 0;
    U allocations = 0;
    constexpr U mib = 1u << 20;
    for (uint32_t i = 0; i < props.memoryProperties.memoryHeapCount; ++i) {
        const auto& heap = props.memoryProperties.memoryHeaps[i];
        const auto& stats = heaps[i].statistics;
        allocations += stats.allocationCount;
        if (features_.memory_budget && used < sizeof usage) {
            const int n = std::snprintf(usage + used, sizeof usage - used, " %u=%llu/%llu", i,
                                        U(budget.heapUsage[i]) / mib, U(budget.heapBudget[i]) / mib);
            if (n > 0) used += size_t(n);
        }
        NXLOG_I(kTag, "memory %s heap %u flags %#x size %llu usage %llu budget %llu (%s), VMA blocks %u bytes %llu allocations %u bytes %llu",
                where, i, heap.flags, U(heap.size), U(budget.heapUsage[i]), U(budget.heapBudget[i]),
                features_.memory_budget ? "driver" : "unavailable", stats.blockCount, U(stats.blockBytes),
                stats.allocationCount, U(stats.allocationBytes));
    }
    const bool oom = result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY;
    log_report(oom ? ReportField::FirstOOM : ReportField::Memory,
               "%s %s rc %d, imports %lld MiB (%lld) VMA allocs %llu compiling %d process %llu MiB system %llu/%llu MiB "
               "(0 commit unavailable) heaps usage/budget MiB%s",
               oom ? "first OOM" : "memory sample", where, int(result), bytes / (1ll << 20), imports, allocations,
               compiling, process / mib, commit / mib, limit / mib, features_.memory_budget ? usage : " unavailable");
    if (oom) log_flush();
}

void Device::large_import_finished() {
    memory_snapshot("after import");
    impl_->sample_submit.store(true, std::memory_order_release);
}

VkResult Device::submit_locked(const VkSubmitInfo2& info, VkFence fence, VkSemaphore timeline, const char* where) {
    if (device_lost()) return VK_ERROR_UNKNOWN;   // no driver call, including after a persistent OOM
    if (impl_->sample_submit.load(std::memory_order_acquire) && impl_->sample_submit.exchange(false))
        memory_snapshot(where);
    VkResult r = vkQueueSubmit2(queue_, 1, &info, fence);
    if (r != VK_ERROR_OUT_OF_DEVICE_MEMORY && r != VK_ERROR_OUT_OF_HOST_MEMORY) return r;
    log_report(ReportField::FirstRefusal, "first refused submit %s rc %d", where, int(r));
    NXLOG_W(kTag, "%s: submission refused (%d), checking queue progress", where, int(r));
    memory_snapshot(where, r);
    // Vulkan leaves commands, resources and synchronization untouched on submit OOM.
    // Keep queue order and retry the exact batch once, never after observed device loss.
    if (timeline && !device_lost()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        uint64_t value = 0;
        const VkResult health = vkGetSemaphoreCounterValue(device_, timeline, &value);
        if (health == VK_ERROR_DEVICE_LOST || (health == VK_SUCCESS && value == UINT64_MAX))
            return VK_ERROR_DEVICE_LOST;
        if (health == VK_SUCCESS && !device_lost()) {
            const VkResult refused = r;
            r = vkQueueSubmit2(queue_, 1, &info, fence);
            log_report(ReportField::Retry, "submit retry %s rc %d -> %d prior timeline %llu",
                       where, int(refused), int(r), (unsigned long long)value);
            log_flush();
            NXLOG_W(kTag, "%s: single retry returned %d, prior timeline %llu", where, int(r), (unsigned long long)value);
            if (r != VK_ERROR_OUT_OF_DEVICE_MEMORY && r != VK_ERROR_OUT_OF_HOST_MEMORY) return r;
        }
    }
    // A refused batch cannot signal its serial or frame fence. Only allow retirement
    // after all earlier work has drained. This is not VK_EXT_device_fault evidence.
    if (!device_lost()) {
        const VkResult idle = vkQueueWaitIdle(queue_);
        if (idle == VK_ERROR_DEVICE_LOST) return idle;
        if (idle != VK_SUCCESS)
            NXLOG_E(kTag, "queue drain failed (%d), cannot confirm completion of prior work", int(idle));
        if (idle == VK_SUCCESS) {
            impl_->queue_stopped.store(true, std::memory_order_release);
            log_report(ReportField::QueueStop, "queue stopped %s rc %d", where, int(r));
            log_flush();
            NXLOG_E(kTag, "graphics queue stopped after submission memory exhaustion (%d)", int(r));
        }
    }
    return r;
}

bool Device::device_lost() const {
    return impl_ && (impl_->device_lost.load(std::memory_order_acquire) || impl_->queue_stopped.load(std::memory_order_acquire));
}

bool Device::note_device_lost(VkResult r, const char* where) {
    if (!impl_) return r == VK_ERROR_DEVICE_LOST;
    if (r != VK_ERROR_DEVICE_LOST || impl_->queue_stopped.load()) return device_lost();
    if (!impl_->device_lost.exchange(true, std::memory_order_acq_rel)) {
        // Querying the driver can take seconds. Preserve the first observer even if the query stalls.
        const auto detected = std::chrono::steady_clock::now();
        if (progress_) progress_->freeze();
        NXLOG_E(kTag, "first device loss detected at %s, collecting fault data", where ? where : "(unknown)");
        log_report(ReportField::DeviceLoss, "device loss %s rc %d", where ? where : "(unknown)", int(r));
        const std::string got = progress_ ? progress_->summary() : std::string();
        if (!got.empty()) {
            NXLOG_E(kTag, "how far the card got: %s", got.c_str());
            log_report(ReportField::Progress, "lost at: %s", got.c_str());
        }
        log_flush();
        memory_snapshot(where ? where : "device loss", r);
        const std::string why = impl_->pretend_loss ? std::string() : query_device_fault();
        const std::string cps = impl_->pretend_loss ? std::string() : query_checkpoints();
        const double query_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - detected).count();
        NXLOG_E(kTag, "device fault and checkpoint queries took %.1f ms", query_ms);
        NXLOG_E(kTag, "VK_ERROR_DEVICE_LOST observed at %s%s%s%s%s%s%s", where ? where : "(unknown)",
                why.empty() ? "" : "; device fault: ", why.empty() ? "" : why.c_str(),
                cps.empty() ? "" : "; checkpoints: ", cps.empty() ? "" : cps.c_str(),
                got.empty() ? "" : "; progress: ", got.empty() ? "" : got.c_str());

        std::string snap = std::string("DEVICE LOST at ") + (where ? where : "(unknown)") + "\n";
        snap += std::string("card: ") + props_.deviceName + ", driver " + impl_->driver + "\n";
        if (!why.empty()) snap += "device fault: " + why + "\n";
        if (!cps.empty()) snap += "checkpoints: " + cps + "\n";
        snap += diag_extra_reports();
        snap += "last files opened (oldest first):\n";
        const std::vector<std::string> files = diag_recent_files();
        if (files.empty()) snap += "  (none)\n";
        for (const std::string& f : files) snap += "  " + f + "\n";

        for (size_t pos = 0; pos < snap.size();) {
            size_t eol = snap.find('\n', pos);
            if (eol == std::string::npos) eol = snap.size();
            if (eol > pos) NXLOG_E(kTag, "devicelost: %.*s", static_cast<int>(eol - pos), snap.data() + pos);
            pos = eol + 1;
        }
        log_flush();

        write_device_lost(".txt", snap.data(), snap.size());
    }
    return true;
}

void Device::test_loss_tick() {
    static const int64_t at = config_get_int("gfx", "test_device_loss", 0);
    if (at <= 0) return;
    static std::atomic<int64_t> calls{0};
    if (calls.fetch_add(1, std::memory_order_relaxed) + 1 != at) return;
    impl_->pretend_loss = true;
    note_device_lost(VK_ERROR_DEVICE_LOST, "[gfx] test_device_loss (a test, the card is fine)");
}

std::string Device::query_device_fault() const {
    // The watchdog can ask for a report on a healthy device. VK_EXT_device_fault is
    // only valid after loss, and querying early can cache an empty report.
    if (!impl_ || !impl_->device_lost.load() || impl_->pretend_loss || !features_.device_fault || !device_) return {};
    std::unique_lock<std::mutex> lk(impl_->fault_mu, std::try_to_lock);
    if (!lk.owns_lock()) return {};
    if (impl_->fault_queried && !impl_->fault_text.empty()) return impl_->fault_text;
    auto pfn = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(device_, "vkGetDeviceFaultInfoEXT"));
    if (!pfn) {
        impl_->fault_queried = true;
        return {};
    }
    VkDeviceFaultCountsEXT counts = {VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    VkResult cr = pfn(device_, &counts, nullptr);
    // The driver has its account ready a moment after the loss: asked at once, NVIDIA's had none in about half of the losses. The picture is
    // gone for good by now, so waiting costs nothing.
    for (int i = 0; i < 20 && device_lost() && (cr != VK_SUCCESS || !(counts.addressInfoCount || counts.vendorInfoCount || counts.vendorBinarySize)); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        counts = {VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        cr = pfn(device_, &counts, nullptr);
    }
    if (cr != VK_SUCCESS && cr != VK_INCOMPLETE) return {};
    constexpr VkDeviceSize kMaxVendorBinary = 16ull << 20;
    std::vector<VkDeviceFaultAddressInfoEXT> addrs(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
    std::vector<uint8_t> vendor_bin;
    if (counts.vendorBinarySize > kMaxVendorBinary) {
        counts.vendorBinarySize = 0;
    } else if (counts.vendorBinarySize > 0) {
        vendor_bin.resize(static_cast<size_t>(counts.vendorBinarySize));
    }
    VkDeviceFaultInfoEXT info = {VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    info.pAddressInfos = addrs.empty() ? nullptr : addrs.data();
    info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
    // NVIDIA RTX 40xx drivers crash writing 0x0 inside nvoglv64.dll if counts.vendorBinarySize > 0 and pVendorBinaryData is null (#41).
    info.pVendorBinaryData = vendor_bin.empty() ? nullptr : vendor_bin.data();
    const VkResult ir = pfn(device_, &counts, &info);
    if (ir != VK_SUCCESS && ir != VK_INCOMPLETE) return {};
    impl_->fault_queried = true;
    char buf[400];
    std::string out;
    std::snprintf(buf, sizeof buf, "description '%s'", info.description[0] ? info.description : "(none)");
    out = buf;
    for (size_t i = 0; i < counts.addressInfoCount && i < addrs.size(); ++i) {
        const VkDeviceFaultAddressInfoEXT& a = addrs[i];
        std::snprintf(buf, sizeof buf, "; address 0x%llx (type %d, precision 0x%llx)",
                      static_cast<unsigned long long>(a.reportedAddress), static_cast<int>(a.addressType),
                      static_cast<unsigned long long>(a.addressPrecision));
        out += buf;
    }
    for (size_t i = 0; i < counts.vendorInfoCount && i < vendors.size(); ++i) {
        const VkDeviceFaultVendorInfoEXT& v = vendors[i];
        std::snprintf(buf, sizeof buf, "; vendor '%s' code 0x%llx data 0x%llx", v.description,
                      static_cast<unsigned long long>(v.vendorFaultCode), static_cast<unsigned long long>(v.vendorFaultData));
        out += buf;
    }
    if (!vendor_bin.empty() && counts.vendorBinarySize > 0) {
        std::snprintf(buf, sizeof buf, "; vendorBinary %llu bytes", static_cast<unsigned long long>(counts.vendorBinarySize));
        out += buf;
        write_device_lost(".bin", vendor_bin.data(), static_cast<size_t>(counts.vendorBinarySize));
    }
    impl_->fault_text = std::move(out);
    return impl_->fault_text;
}

const char* Device::checkpoint_tag(const char* tag) const {
    if (!impl_ || !features_.device_diagnostic_checkpoints || !vkCmdSetCheckpointNV || !tag || !*tag) return nullptr;
    const char* stable = nullptr;
    {
        std::lock_guard<std::mutex> lk(impl_->cp_mu);
        auto it = impl_->cp_intern.find(tag);
        if (it != impl_->cp_intern.end()) {
            stable = it->second.get();
        } else if (impl_->cp_intern.size() < 4096) {
            const size_t n = std::strlen(tag) + 1;
            auto buf = std::make_unique<char[]>(n);
            std::memcpy(buf.get(), tag, n);
            stable = buf.get();
            impl_->cp_intern.emplace(tag, std::move(buf));
        } else {
            stable = "<checkpoint-cap>";
        }
    }
    return stable;
}

void Device::cmd_checkpoint_tag(VkCommandBuffer cb, const char* stable) const {
    if (!stable || !cb || device_lost()) return;
    vkCmdSetCheckpointNV(cb, stable);
}

void Device::cmd_checkpoint(VkCommandBuffer cb, const char* tag) const {
    if (!cb || device_lost()) return;
    if (const char* stable = checkpoint_tag(tag)) vkCmdSetCheckpointNV(cb, stable);
}

std::string Device::query_checkpoints() const {
    if (!impl_ || !features_.device_diagnostic_checkpoints || !vkGetQueueCheckpointDataNV || !queue_) return {};
    std::unique_lock<std::mutex> ql(queue_mutex_, std::try_to_lock);
    if (!ql.owns_lock()) return {};
    uint32_t n = 0;
    vkGetQueueCheckpointDataNV(queue_, &n, nullptr);
    if (!n) return {};
    std::vector<VkCheckpointDataNV> cp(n, VkCheckpointDataNV{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
    vkGetQueueCheckpointDataNV(queue_, &n, cp.data());
    std::string out;
    for (uint32_t i = 0; i < n; ++i) {
        const char* m = static_cast<const char*>(cp[i].pCheckpointMarker);
        char buf[256];
        std::snprintf(buf, sizeof buf, "%sstage 0x%x: %s", out.empty() ? "" : "; ",
                      static_cast<unsigned>(cp[i].stage), m ? m : "(null)");
        out += buf;
    }
    return out;
}

Device::MemoryStats Device::memory_stats() {
    VmaTotalStatistics st;
    vmaCalculateStatistics(vma_, &st);
    MemoryStats m;
    m.allocations = st.total.statistics.allocationCount;
    m.blocks = st.total.statistics.blockCount;
    m.bytes = st.total.statistics.allocationBytes;
    return m;
}

Device::MemoryStats Device::stream_texture_pool_stats() {
    MemoryStats m;
    if (!vma_ || !stream_tex_pool_) return m;
    VmaStatistics st = {};
    vmaGetPoolStatistics(vma_, stream_tex_pool_, &st);
    m.allocations = st.allocationCount;
    m.blocks = st.blockCount;
    m.bytes = st.allocationBytes;
    return m;
}

uint64_t view_destroy_generation() { return g_view_destroys.load(std::memory_order_acquire); }

}  // namespace nxrt::gfx
