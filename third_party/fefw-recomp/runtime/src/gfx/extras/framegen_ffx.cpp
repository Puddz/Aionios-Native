// SPDX-License-Identifier: GPL-3.0-or-later
// AMD FSR 3 / FSR 4 frame generation through the FidelityFX API 2.4.0 (framegen_ffx.h).
//
// Windows loads AMD's signed amd_fidelityfx_framegeneration_vk.dll (SDK v2.4.0: FSR 3 3.1.6, and FSR 4 4.0.2 on Radeon RX 9000).
// Linux cannot load the Windows DLL: FSR 3 and the 3.1.7 replacement swapchain are built from the MIT SDK sources and linked
// into the runtime; FSR 4 uses the native provider built from that same AMD DLL on the player's PC (third_party/fsr4fg-vk).
// The FSR 4 effect has no swapchain notifications of its own, so a 3.x effect context from the same swapchain provider is
// kept as the configure router (the three-context topology documented for FSR 4 on Linux). Frame generation is paced by the
// FidelityFX replacement swapchain; the renderer's swapchain calls are redirected to it after device creation.
#include "extras/framegen_ffx.h"
#include "extras/framegen_swapchain_info.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "extras/ffx_memory.h"
#include "extras/fsr1_spatial.h"
#include "extras/framegen.h"
#include "nxrt/config.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"
#include "vk_progress.h"

#include "../../../third_party/amd_ffx_framegen_sdk/Kits/FidelityFX/api/include/ffx_api.h"
#include "../../../third_party/amd_ffx_framegen_sdk/Kits/FidelityFX/api/include/vk/ffx_api_vk.h"
#include "../../../third_party/amd_ffx_framegen_sdk/Kits/FidelityFX/framegeneration/include/ffx_framegeneration.h"
#include "../../../third_party/amd_ffx_framegen_sdk/Kits/FidelityFX/framegeneration/include/vk/ffx_api_framegeneration_vk.h"

namespace nxrt::extras {
namespace {

constexpr const char* kTag = "framegen";

#ifdef _WIN32
using Path = std::wstring;
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
Path from_utf8(const std::string& s) { return widen(s); }
std::string path_text(const Path& p) { return narrow(p); }
bool exists(const Path& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
Path exe_dir() {
    wchar_t buf[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf, n);
    const size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s + 1);
}
bool load_module(const Path& p, void** out, std::string* err) {
    *out = reinterpret_cast<void*>(LoadLibraryW(p.c_str()));
    if (*out) return true;
    if (err) *err = "LoadLibrary of " + path_text(p) + " failed (error " + std::to_string(GetLastError()) + ")";
    return false;
}
void* module_symbol(void* mod, const char* name) { return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(mod), name)); }
void unload_module(void* mod) { if (mod) FreeLibrary(static_cast<HMODULE>(mod)); }
#else
using Path = std::string;
Path from_utf8(const std::string& s) { return s; }
std::string path_text(const Path& p) { return p; }
bool exists(const Path& p) { return access(p.c_str(), R_OK) == 0; }
Path exe_dir() {
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return {};
    std::string p(buf, static_cast<size_t>(n));
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? std::string() : p.substr(0, s + 1);
}
bool load_module(const Path& p, void** out, std::string* err) {
    *out = dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (*out) return true;
    if (err) {
        const char* e = dlerror();
        *err = "dlopen of " + p + " failed: " + (e ? e : "unknown error");
    }
    return false;
}
void* module_symbol(void* mod, const char* name) { return dlsym(mod, name); }
void unload_module(void* mod) { if (mod) dlclose(mod); }
#endif

Path provider_path() {
    const std::string cfg = config_get_str("dlss", "frame_gen_dll", "");
    if (!cfg.empty()) {
        const Path p = from_utf8(cfg);
        return exists(p) ? p : Path();
    }
    const Path exe = exe_dir();
#ifdef _WIN32
    for (const Path& p : {exe + L"upscalers\\fsr3\\amd_fidelityfx_framegeneration_vk.dll",
                          exe + L"upscalers\\fsr3\\amd_fidelityfx_vk.dll", exe + L"amd_fidelityfx_framegeneration_vk.dll"})
        if (exists(p)) return p;
#else
    for (const Path& p : {exe + "upscalers/fsr3/amd_fidelityfx_framegeneration_vk.so",
                          exe + "upscalers/fsr3/libamd_fidelityfx_framegeneration_vk.so",
                          exe + "amd_fidelityfx_framegeneration_vk.so"})
        if (exists(p)) return p;
#endif
    return {};
}

struct Provider {
    void* mod = nullptr;
    bool linked = false;
    PfnFfxCreateContext create = nullptr;
    PfnFfxDestroyContext destroy = nullptr;
    PfnFfxConfigure configure = nullptr;
    PfnFfxQuery query = nullptr;
    PfnFfxDispatch dispatch = nullptr;
    bool ok() const { return create && destroy && configure && query && dispatch; }
};
struct Version {
    uint64_t id = 0;
    std::string name;
};
uint32_t low32(uint64_t v) { return static_cast<uint32_t>(v & 0xFFFFFFFFull); }
uint32_t major_of(uint64_t id) { return (low32(id) >> 22) & 0x3FFu; }
uint32_t minor_of(uint64_t id) { return (low32(id) >> 12) & 0x3FFu; }
uint32_t patch_of(uint64_t id) { return low32(id) & 0xFFFu; }
std::string version_text(uint64_t id) {
    return std::to_string(major_of(id)) + "." + std::to_string(minor_of(id)) + "." + std::to_string(patch_of(id));
}

struct Ffx {
    gfx::Device* dev = nullptr;
    int mode = 0;                         // 3 FSR (FSR 4 when offered, else FSR 3)
    Provider primary, external;           // primary: Windows DLL + Linux linked SDK; external: Linux fsr4fg-vk .so
    Provider* effect = &primary;
    bool primary_loaded = false;
    bool external_tried = false;
    bool failed = false;
    bool effect_failed = false;
    bool fsr4 = false;
    uint64_t swap_ver = 0, fg_ver = 0, notify_ver = 0;
    ffxContext sc_ctx = nullptr, notify_ctx = nullptr, fg_ctx = nullptr;
    VkSwapchainKHR sc = VK_NULL_HANDLE, dead = VK_NULL_HANDLE;
    bool recreated = false;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent = {}, fg_display = {}, fg_max = {};
    bool fg_inverted = true;
    uint64_t frame_id = 1;
    bool logged_configure = false;
    bool logged_dispatch = false;
    bool logged_prepare = false;
    bool gen_last = false;                // previous configure had generation on (force a reset on the first frame back)
    VkQueue game_q = VK_NULL_HANDLE, present_q = VK_NULL_HANDLE, acquire_q = VK_NULL_HANDLE, compute_q = VK_NULL_HANDLE;
    uint32_t family = 0;
    uint32_t game_family = 0;
    PFN_vkCreateSwapchainKHR orig_create = nullptr;
    PFN_vkDestroySwapchainKHR orig_destroy = nullptr;
    PFN_vkGetSwapchainImagesKHR orig_images = nullptr;
    PFN_vkAcquireNextImageKHR orig_acquire = nullptr;
    PFN_vkQueuePresentKHR orig_present = nullptr;
    PFN_vkSetHdrMetadataEXT orig_hdr = nullptr;
    PFN_vkCreateSwapchainFFXAPI create_sc = nullptr;
    PFN_vkDestroySwapchainFFXAPI destroy_sc = nullptr;
    PFN_vkGetSwapchainImagesKHR get_images = nullptr;
    PFN_vkAcquireNextImageKHR acquire = nullptr;
    PFN_vkQueuePresentKHR present = nullptr;
    PFN_vkSetHdrMetadataEXT set_hdr = nullptr;
    PFN_getLastPresentCountFFXAPI last_count = nullptr;
    // [dlss] frame_gen_dump_every: a real frame, the generated one after it and the next real one, read back from the present callback
    struct Slot {
        gfx::Buffer buf;
        uint32_t w = 0, h = 0;
        uint64_t frame = 0;
        bool generated = false;
    };
    Slot slot[3];
    int next = -1;
    uint64_t armed_at = 0;
    int dumps = 0;
    // Generated frames lose high-frequency detail to the optical-flow interpolation; an RCAS pass on generated frames only
    // restores it so they match the real frames (instead of alternating sharp/soft at twice the game's frame rate).
    Fsr1Spatial* sharpen = nullptr;
    bool sharpen_tried = false;
    std::vector<std::pair<VkImage, VkImageView>> sharpen_views;
};
Ffx& g() {
    static Ffx f;
    return f;
}

// While a FidelityFX call is running, its own Vulkan swapchain operations must reach the real driver, not our hooks
// (the provider creates its real swapchain with vkCreateSwapchainKHR while the hook is already active).
thread_local int g_in_ffx = 0;
struct ScopedFfxCall {
    ScopedFfxCall() { ++g_in_ffx; }
    ~ScopedFfxCall() { --g_in_ffx; }
};

void clear_sharpen_views(Ffx& f) {
    if (f.dev) {
        for (auto& v : f.sharpen_views)
            if (v.second) vkDestroyImageView(f.dev->device(), v.second, nullptr);
    }
    f.sharpen_views.clear();
}

void reset_ffx(Ffx& f) {
    clear_sharpen_views(f);
    if (f.sharpen) {
        f.sharpen->shutdown();
        delete f.sharpen;
    }
    f = Ffx();
    f.effect = &f.primary;
}

bool sdr8_frame_format(VkFormat fmt) {
    return fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_A8B8G8R8_UNORM_PACK32;
}

bool hdr_frame_format(VkFormat fmt) {
    return fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || fmt == VK_FORMAT_R16G16B16A16_SFLOAT;
}

float frame_gen_sharpen_amount() {
    static const float v = std::clamp(static_cast<float>(config_get_double("dlss", "frame_gen_sharpen", 0.18)), 0.0f, 1.0f);
    return v;
}

VkImageView sharpen_view(Ffx& f, VkImage img) {
    for (auto& v : f.sharpen_views)
        if (v.first == img) return v.second;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = f.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(f.dev->device(), &vi, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    f.sharpen_views.push_back({img, view});
    return view;
}

void ensure_sharpen(Ffx& f) {
    if (f.sharpen_tried) return;
    f.sharpen_tried = true;
    const float amount = frame_gen_sharpen_amount();
    if (amount <= 0.001f || !f.dev || !sdr8_frame_format(f.format)) return;
    VkFormatProperties src_fp{}, dst_fp{};
    vkGetPhysicalDeviceFormatProperties(f.dev->physical(), VK_FORMAT_R16G16B16A16_SFLOAT, &src_fp);
    vkGetPhysicalDeviceFormatProperties(f.dev->physical(), f.format, &dst_fp);
    if (!(src_fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || !(dst_fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
        NXLOG_W(kTag, "frame generation sharpening off: this device cannot blit the RGBA16F RCAS result to swapchain format %d", static_cast<int>(f.format));
        return;
    }
    f.sharpen = new Fsr1Spatial();
    if (!f.sharpen->init(*f.dev)) {
        delete f.sharpen;
        f.sharpen = nullptr;
        NXLOG_W(kTag, "frame generation sharpening off: the RCAS pipeline did not initialise");
        return;
    }
    NXLOG_I(kTag, "frame generation sharpening: RCAS %.2f on generated frames (SDR 8-bit swapchain)", static_cast<double>(amount));
}

bool load_provider(Provider& p, const Path& path, std::string* err) {
    void* mod = nullptr;
    if (!load_module(path, &mod, err)) return false;
    p.mod = mod;
    p.create = reinterpret_cast<PfnFfxCreateContext>(module_symbol(mod, "ffxCreateContext"));
    p.destroy = reinterpret_cast<PfnFfxDestroyContext>(module_symbol(mod, "ffxDestroyContext"));
    p.configure = reinterpret_cast<PfnFfxConfigure>(module_symbol(mod, "ffxConfigure"));
    p.query = reinterpret_cast<PfnFfxQuery>(module_symbol(mod, "ffxQuery"));
    p.dispatch = reinterpret_cast<PfnFfxDispatch>(module_symbol(mod, "ffxDispatch"));
    if (!p.ok()) {
        if (err) *err = path_text(path) + " lacks the FidelityFX API entry points";
        unload_module(mod);
        p = Provider();
        return false;
    }
    return true;
}

#ifndef _WIN32
bool load_linked(Provider& p) {
    p.linked = true;
    p.create = &ffxCreateContext;
    p.destroy = &ffxDestroyContext;
    p.configure = &ffxConfigure;
    p.query = &ffxQuery;
    p.dispatch = &ffxDispatch;
    return p.ok();
}
#endif

void on_message(uint32_t type, const wchar_t* msg) {
#ifdef _WIN32
    char buf[512];
    WideCharToMultiByte(CP_UTF8, 0, msg ? msg : L"", -1, buf, sizeof buf, nullptr, nullptr);
    const char* text = buf;
#else
    char buf[512];
    size_t n = 0;
    if (msg) {
        for (; msg[n] && n + 1 < sizeof buf; ++n) buf[n] = msg[n] < 128 ? static_cast<char>(msg[n]) : '?';
    }
    buf[n] = 0;
    const char* text = buf;
#endif
    if (type == FFX_API_MESSAGE_TYPE_ERROR) NXLOG_E(kTag, "FidelityFX: %s", text);
    else NXLOG_W(kTag, "FidelityFX: %s", text);
}

void set_global_debug(Provider& p) {
    ffxConfigureDescGlobalDebug dbg = {};
    dbg.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
    dbg.effectId = 0;
    dbg.fpMessage = &on_message;
    dbg.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
    p.configure(nullptr, &dbg.header);
}

bool query_versions(const Ffx& f, Provider& p, uint64_t desc_type, std::vector<Version>& out) {
    if (!p.query) return false;
    VkDeviceContext dc = {f.dev->device(), f.dev->physical(), vkGetDeviceProcAddr};
    ffxQueryDescGetVersions q = {};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = desc_type;
    q.device = &dc;
    q.outputCount = nullptr;
    uint64_t count = 0;
    q.outputCount = &count;
    {
        ScopedFfxCall in_ffx;
        if (p.query(nullptr, &q.header) != FFX_API_RETURN_OK) {
            q.outputCount = nullptr;
            return false;
        }
        count = 0;
        q.outputCount = &count;
        if (p.query(nullptr, &q.header) != FFX_API_RETURN_OK) return false;
    }
    if (count == 0) return true;
    if (count > 64) count = 64;
    std::vector<uint64_t> ids(static_cast<size_t>(count));
    std::vector<const char*> names(static_cast<size_t>(count), nullptr);
    q.outputCount = &count;
    q.versionIds = ids.data();
    q.versionNames = names.data();
    {
        ScopedFfxCall in_ffx;
        if (p.query(nullptr, &q.header) != FFX_API_RETURN_OK) return false;
    }
    out.clear();
    for (uint64_t i = 0; i < count; ++i) out.push_back({ids[static_cast<size_t>(i)], names[static_cast<size_t>(i)] ? names[static_cast<size_t>(i)] : ""});
    return true;
}

bool pick_version(const std::vector<Version>& list, bool want4, Version* out, Version* any3 = nullptr) {
    Version best3, best4;
    for (const Version& v : list) {
        const uint32_t major = major_of(v.id);
        if (major >= 4) {
            if (!best4.id || low32(v.id) > low32(best4.id)) best4 = v;
        } else if (major == 3) {
            if (!best3.id || low32(v.id) > low32(best3.id)) best3 = v;
        }
    }
    if (any3) *any3 = best3;
    if (want4 && best4.id) {
        *out = best4;
        return true;
    }
    if (best3.id) {
        *out = best3;
        return true;
    }
    if (best4.id) {
        *out = best4;
        return true;
    }
    return false;
}

bool select_versions(Ffx& f) {
    std::vector<Version> sc;
    if (!query_versions(f, f.primary, FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK, sc) || sc.empty()) {
        NXLOG_W(kTag, "FSR frame generation: the swapchain provider offers no Vulkan swapchain version");
        return false;
    }
    Version best_sc;
    for (const Version& v : sc) {
        if (!best_sc.id || low32(v.id) > low32(best_sc.id)) best_sc = v;
    }
    f.swap_ver = low32(best_sc.id);
    NXLOG_I(kTag, "FSR frame generation: swapchain provider %s (version 0x%x)", best_sc.name.c_str(), static_cast<unsigned>(f.swap_ver));

    Provider* effect = &f.primary;
    // One FSR frame-generation choice: ask for the 4.x effect when this device/provider offers it; pick_version falls
    // back to the newest 3.x automatically (and to the linked Linux 3.x provider when the fsr4fg .so is absent).
    const bool want4 = true;
    const bool selected = f.mode == 3;
#ifndef _WIN32
    const Path path = provider_path();
    if (!path.empty() && !f.external_tried) {
        f.external_tried = true;
        std::string err;
        if (load_provider(f.external, path, &err)) {
            set_global_debug(f.external);
            std::vector<Version> ext;
            if (query_versions(f, f.external, FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, ext)) {
                Version v4;
                for (const Version& v : ext)
                    if (major_of(v.id) >= 4 && (!v4.id || low32(v.id) > low32(v4.id))) v4 = v;
                if (v4.id) {
                    effect = &f.external;
                    NXLOG_I(kTag, "FSR 4 frame generation: native provider %s offers %s", path.c_str(), v4.name.c_str());
                } else {
                    if (selected)
                        NXLOG_W(kTag, "FSR 4 frame generation: %s offers no 4.x effect on this GPU (%zu version(s)); using FSR 3", path.c_str(), ext.size());
                    unload_module(f.external.mod);
                    f.external = Provider();
                }
            } else {
                if (selected) NXLOG_W(kTag, "FSR 4 frame generation: %s could not list effect versions; using FSR 3", path.c_str());
                unload_module(f.external.mod);
                f.external = Provider();
            }
        } else if (selected) {
            NXLOG_W(kTag, "FSR 4 frame generation: %s; using FSR 3", err.c_str());
        }
    } else if (path.empty() && selected) {
        NXLOG_W(kTag, "FSR 4 frame generation: amd_fidelityfx_framegeneration_vk.so not found (upscalers/fsr3 next to the executable, "
                      "or [dlss] frame_gen_dll); using FSR 3");
    }
#else
    (void)selected;
#endif
    std::vector<Version> eff_versions;
    if (!query_versions(f, *effect, FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, eff_versions) || eff_versions.empty()) {
        NXLOG_W(kTag, "FSR frame generation: the effect provider offers no frame-generation version on this GPU");
        if (effect == &f.external) {
            unload_module(f.external.mod);
            f.external = Provider();
            effect = &f.primary;
            if (!query_versions(f, *effect, FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, eff_versions) || eff_versions.empty()) return false;
        } else {
            return false;
        }
    }
    Version chosen, best3;
    if (!pick_version(eff_versions, want4, &chosen, &best3)) return false;
    f.fsr4 = major_of(chosen.id) >= 4;
    if (want4 && !f.fsr4) {
        if (f.mode == 3) NXLOG_W(kTag, "FSR 4 frame generation is not offered on this GPU: using FSR %s", chosen.name.c_str());
        else NXLOG_I(kTag, "FSR 4 frame generation is not offered on this GPU: FSR %s is ready for live use", chosen.name.c_str());
    }
    if (f.fsr4) {
        if (!best3.id && effect != &f.primary) {
            std::vector<Version> pv;
            if (query_versions(f, f.primary, FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, pv)) pick_version(pv, false, &best3, &best3);
        }
        if (!best3.id && effect == &f.primary) {
            for (const Version& v : eff_versions)
                if (major_of(v.id) == 3 && (!best3.id || low32(v.id) > low32(best3.id))) best3 = v;
        }
        if (!best3.id) {
            NXLOG_W(kTag, "FSR 4 frame generation needs a 3.x configure router context, which this provider lacks; using FSR 3");
            if (!pick_version(eff_versions, false, &chosen, &best3)) return false;
            f.fsr4 = false;
        } else {
            f.notify_ver = best3.id;
        }
    }
    f.effect = effect;
    f.fg_ver = chosen.id;
    NXLOG_I(kTag, "FSR frame generation: effect provider %s (%s, version id 0x%llx)%s", path_text(effect == &f.external ? provider_path() : Path()).c_str(),
            chosen.name.c_str(), static_cast<unsigned long long>(chosen.id), f.fsr4 ? " with a 3.x configure router" : "");
    return true;
}

// ---- Vulkan queues: every submission goes through the device's queue lock so FFX's presenter thread and the renderer never
// enter the driver together. The callbacks carry no user pointer: the SDK keeps one wrapper per queue.
VkResult submit_locked(VkQueue q, uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
    Ffx& f = g();
    if (!f.dev) return VK_ERROR_DEVICE_LOST;
    std::lock_guard<std::mutex> lk(f.dev->queue_mutex());
    return vkQueueSubmit(q, count, submits, fence);
}
VkResult submit_game(uint32_t count, const VkSubmitInfo* s, VkFence fence) { return submit_locked(g().game_q, count, s, fence); }
VkResult submit_present(uint32_t count, const VkSubmitInfo* s, VkFence fence) { return submit_locked(g().present_q, count, s, fence); }
VkResult submit_acquire(uint32_t count, const VkSubmitInfo* s, VkFence fence) { return submit_locked(g().acquire_q, count, s, fence); }
VkResult submit_compute(uint32_t count, const VkSubmitInfo* s, VkFence fence) { return submit_locked(g().compute_q, count, s, fence); }

VkQueueInfoFFXAPI queue_info(VkQueue q, uint32_t family, PFN_vkQueueSubmitFFXAPI fn) {
    VkQueueInfoFFXAPI i = {};
    i.queue = q;
    i.familyIndex = family;
    i.submitFunc = fn;
    return i;
}

VkImageLayout layout_of(uint32_t state) {
    switch (state) {
        case FFX_API_RESOURCE_STATE_COMPUTE_READ:
        case FFX_API_RESOURCE_STATE_PIXEL_READ:
        case FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case FFX_API_RESOURCE_STATE_COPY_SRC: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case FFX_API_RESOURCE_STATE_COPY_DEST: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case FFX_API_RESOURCE_STATE_PRESENT: return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        case FFX_API_RESOURCE_STATE_RENDER_TARGET: return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        default: return VK_IMAGE_LAYOUT_GENERAL;
    }
}

void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

ffxReturnCode_t compose(ffxCallbackDescFrameGenerationPresent* d, void*) {
    Ffx& f = g();
    auto cb = static_cast<VkCommandBuffer>(d->commandList);
    auto src = static_cast<VkImage>(d->currentBackBuffer.resource);
    auto dst = static_cast<VkImage>(d->outputSwapChainBuffer.resource);
    const VkImageLayout sl = layout_of(d->currentBackBuffer.state), dl = layout_of(d->outputSwapChainBuffer.state);
    const uint32_t w = d->currentBackBuffer.description.width, h = d->currentBackBuffer.description.height;
    bool sharpened = false;
    if (d->isGeneratedFrame) ensure_sharpen(f);
    if (d->isGeneratedFrame && f.sharpen && w >= 32 && h >= 32) {
        VkImageView view = sharpen_view(f, src);
        if (view) {
            img_barrier(cb, src, sl, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            img_barrier(cb, dst, dl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            sharpened = f.sharpen->sharpen_to(cb, view, {w, h}, frame_gen_sharpen_amount(), dst);
            img_barrier(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, sl);
            if (!sharpened) img_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, dl);
        }
    }
    if (!sharpened) {
        img_barrier(cb, src, sl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        img_barrier(cb, dst, dl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy r = {};
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.extent = {std::min(w, d->outputSwapChainBuffer.description.width), std::min(h, d->outputSwapChainBuffer.description.height), 1};
        vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        img_barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sl);
    }
    // The presented picture is in dst now (TRANSFER_DST_OPTIMAL): the optional debug dump reads it from there.
    const int k = f.next;
    const bool want_generated = k == 1;
    if (k >= 0 && k < 3 && d->isGeneratedFrame == want_generated && f.slot[k].buf.buffer &&
        static_cast<VkDeviceSize>(w) * h * 4 <= f.slot[k].buf.size) {
        img_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy bc = {};
        bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bc.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f.slot[k].buf.buffer, 1, &bc);
        img_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dl);
        f.slot[k].w = w;
        f.slot[k].h = h;
        f.slot[k].frame = d->frameID;
        f.slot[k].generated = d->isGeneratedFrame;
        f.next = k + 1;
    } else {
        img_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, dl);
    }
    return FFX_API_RETURN_OK;
}

int64_t dump_every() {
    static const int64_t v = config_get_int("dlss", "frame_gen_dump_every", 0);
    return v;
}

void dump_tick(Ffx& f, VkExtent2D bb, VkFormat fmt) {
    if (dump_every() <= 0) return;
    const int k = f.next;
    if (k == 3 && f.frame_id - f.armed_at > 12) {
        for (int i = 0; i < 3; ++i) {
            Ffx::Slot& sl = f.slot[i];
            f.dev->invalidate_buffer(sl.buf);
            std::vector<uint8_t> px(static_cast<size_t>(sl.w) * sl.h * 4);
            std::memcpy(px.data(), sl.buf.mapped, px.size());
            if (fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
                auto pq10_to_srgb8 = [](uint32_t v10) -> uint8_t {
                    const double e = static_cast<double>(v10) / 1023.0;
                    const double p = std::pow(std::max(0.0, e), 1.0 / 78.84375);
                    const double num = std::max(0.0, p - 0.8359375);
                    const double den = 18.8515625 - 18.6875 * p;
                    const double lin = (den > 1e-6) ? std::pow(num / den, 1.0 / 0.1593017578125) * (10000.0 / 203.0) : 1.0;
                    const double c = std::clamp(lin, 0.0, 1.0);
                    const double s = (c <= 0.0031308) ? (12.92 * c) : (1.055 * std::pow(c, 1.0 / 2.4) - 0.055);
                    return static_cast<uint8_t>(std::lround(std::clamp(s, 0.0, 1.0) * 255.0));
                };
                for (size_t p = 0; p < px.size(); p += 4) {
                    uint32_t w;
                    std::memcpy(&w, px.data() + p, 4);
                    px[p + 0] = pq10_to_srgb8(w & 0x3ffu);
                    px[p + 1] = pq10_to_srgb8((w >> 10) & 0x3ffu);
                    px[p + 2] = pq10_to_srgb8((w >> 20) & 0x3ffu);
                    px[p + 3] = 255;
                }
            } else {
                const bool bgr = fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
                for (size_t p = 0; p < px.size(); p += 4) {
                    if (bgr) std::swap(px[p], px[p + 2]);
                    px[p + 3] = 255;
                }
            }
            char name[96];
            std::snprintf(name, sizeof name, "fg_%06llu_%d_%s.png", static_cast<unsigned long long>(f.armed_at), i, sl.generated ? "generated" : "real");
            gfx::save_png_rgba(name, px.data(), sl.w, sl.h);
            NXLOG_I(kTag, "FSR frame generation: wrote %s (frame %llu)", name, static_cast<unsigned long long>(sl.frame));
        }
        f.next = -1;
        ++f.dumps;
    }
    if (k == -1 && f.dumps < 4 && f.frame_id % static_cast<uint64_t>(dump_every()) == 0) {
        const VkDeviceSize size = static_cast<VkDeviceSize>(bb.width) * bb.height * 4;
        for (Ffx::Slot& sl : f.slot) {
            if (sl.buf.buffer && sl.buf.size >= size) continue;
            if (sl.buf.buffer) f.dev->destroy_buffer(sl.buf);
            if (f.dev->create_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &sl.buf, "framegen dump") != VK_SUCCESS) return;
        }
        f.armed_at = f.frame_id;
        f.next = 0;
    }
}

ffxReturnCode_t fg_dispatch(ffxDispatchDescFrameGeneration* params, void* ctx) {
    Ffx& f = g();
    if (!f.logged_dispatch) {
        f.logged_dispatch = true;
        NXLOG_I(kTag, "first interpolated frame recorded (frameID %llu, %ux%u, %s)", static_cast<unsigned long long>(params->frameID),
                params->presentColor.description.width, params->presentColor.description.height, f.fsr4 ? "FSR 4" : "FSR 3");
    }
    gfx::ProgressMarkers* const marks = f.dev ? f.dev->progress() : nullptr;
    const VkCommandBuffer cb = reinterpret_cast<VkCommandBuffer>(params->commandList);
    if (marks) marks->begin(cb, gfx::ProgressMarkers::kFrameGen, f.fsr4 ? "generated frame, FSR 4" : "generated frame, FSR 3");
    if (marks) nxrt::gfx::cmd_thread_sync();   // the command buffer is FSR's: nothing of it may wait in the ring
    const ffxReturnCode_t r = f.effect->dispatch(static_cast<ffxContext*>(ctx), &params->header);
    if (marks) {
        marks->end(cb, gfx::ProgressMarkers::kFrameGen);
        nxrt::gfx::cmd_thread_sync();
    }
    return r;
}

// FFX's backend asks for KHR aliases of core functions (vkGetBufferMemoryRequirements2KHR) and calls them unchecked; on a 1.3 device
// without the old extensions those names give null: fall back to the core name.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice d, const char* name) {
    if (PFN_vkVoidFunction fn = vkGetDeviceProcAddr(d, name)) {
        const PFN_vkVoidFunction mine = FfxMemory::get().framegen_proc(name, fn);
        return mine ? mine : fn;
    }
    const size_t n = name ? std::strlen(name) : 0;
    if (n > 3 && std::strcmp(name + n - 3, "KHR") == 0) return vkGetDeviceProcAddr(d, std::string(name, n - 3).c_str());
    return nullptr;
}

FfxApiResource res(VkImage img, uint32_t fmt, VkExtent2D e, uint32_t usage) {
    FfxApiResource r = {};
    r.resource = reinterpret_cast<void*>(img);
    r.state = FFX_API_RESOURCE_STATE_UNORDERED_ACCESS;   // GENERAL
    r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = fmt;
    r.description.width = e.width;
    r.description.height = e.height;
    r.description.depth = 1;
    r.description.mipCount = 1;
    r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
    r.description.usage = usage;
    return r;
}

void wait_for_presents(Ffx& f) {
    if (!f.sc_ctx || !f.primary.dispatch) return;
    ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK w = {};
    w.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
    ScopedFfxCall in_ffx;
    f.primary.dispatch(&f.sc_ctx, &w.header);
}

void configure_off(Ffx& f) {
    if (!f.sc_ctx) return;
    ffxConfigureDescFrameGeneration c = {};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = reinterpret_cast<void*>(f.sc);
    c.frameGenerationEnabled = false;
    c.allowAsyncWorkloads = false;
    c.frameID = f.frame_id;
    ScopedFfxCall in_ffx;
    if (f.notify_ctx && f.primary.configure) f.primary.configure(&f.notify_ctx, &c.header);
    if (f.fg_ctx && f.effect && f.effect->configure) f.effect->configure(&f.fg_ctx, &c.header);
}

void destroy_effect_contexts(Ffx& f) {
    if (f.sc_ctx && (f.fg_ctx || f.notify_ctx)) {
        configure_off(f);
        wait_for_presents(f);
    }
    ScopedFfxCall in_ffx;
    if (f.fg_ctx && f.effect && f.effect->destroy) f.effect->destroy(&f.fg_ctx, nullptr);
    f.fg_ctx = nullptr;
    if (f.notify_ctx && f.primary.destroy) f.primary.destroy(&f.notify_ctx, nullptr);
    f.notify_ctx = nullptr;
    f.fg_display = {};
    f.fg_max = {};
    f.gen_last = false;
}

void destroy_swapchain_all(Ffx& f, VkDevice device, const VkAllocationCallbacks* alloc) {
    destroy_effect_contexts(f);
    wait_for_presents(f);
    clear_sharpen_views(f);
    {
        ScopedFfxCall in_ffx;
        if (f.sc_ctx && f.primary.destroy) f.primary.destroy(&f.sc_ctx, nullptr);
        if (f.sc && f.destroy_sc) f.destroy_sc(device, f.sc, alloc, reinterpret_cast<void*>(f.sc));
    }
    f.sc_ctx = nullptr;
    f.sc = VK_NULL_HANDLE;
    f.create_sc = nullptr;
    f.destroy_sc = nullptr;
    f.get_images = nullptr;
    f.acquire = nullptr;
    f.present = nullptr;
    f.set_hdr = nullptr;
    f.last_count = nullptr;
    f.effect_failed = false;
}

void fail(Ffx& f, const std::string& why) {
    f.failed = true;
    f.effect_failed = true;
    NXLOG_E(kTag, "FSR frame generation disabled: %s", why.c_str());
}

bool create_effect_contexts(Ffx& f, const FfxFgFrame& fr) {
    if (f.effect_failed) return false;
    const VkExtent2D display = fr.bb;
    const VkExtent2D limit = (fr.max_render.width && fr.max_render.height) ? fr.max_render : fr.bb;
    const VkExtent2D mx{std::max(fr.render.width, limit.width), std::max(fr.render.height, limit.height)};
    const bool fits = f.fg_ctx && f.fg_display.width == display.width && f.fg_display.height == display.height && fr.render.width <= f.fg_max.width &&
                      fr.render.height <= f.fg_max.height && f.fg_inverted == fr.depth_inverted;
    if (fits) return true;
    destroy_effect_contexts(f);
    f.effect_failed = false;

    ffxCreateBackendVKDesc be = {};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.deviceContext.vkDevice = f.dev->device();
    be.deviceContext.vkPhysicalDevice = f.dev->physical();
    be.deviceContext.vkDeviceProcAddr = &device_proc;
    ffxCreateContextDescFrameGenerationHudless hd = {};
    hd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
    hd.hudlessBackBufferFormat = ffxApiGetSurfaceFormatVK(f.format);
    ffxCreateContextDescFrameGenerationVersion ver = {};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    ver.version = FFX_FRAMEGENERATION_VERSION;
    ffxCreateContextDescFrameGeneration cd = {};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    cd.flags = (fr.depth_inverted ? FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED : 0u) |
               (hdr_frame_format(f.format) ? FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE : 0u) | FFX_FRAMEGENERATION_ENABLE_DEBUG_CHECKING;
    cd.displaySize = {display.width, display.height};
    cd.maxRenderSize = {mx.width, mx.height};
    cd.backBufferFormat = ffxApiGetSurfaceFormatVK(f.format);

    auto build_chain = [&](ffxOverrideVersion& ov) {
        cd.header.pNext = &ver.header;
        ver.header.pNext = &be.header;
        be.header.pNext = &hd.header;
        hd.header.pNext = &ov.header;
        ov.header.pNext = nullptr;
        ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    };

    if (f.fsr4) {
        // 3.x configure router (its Configure forwards to the replacement swapchain); it never dispatches.
        ffxOverrideVersion nov = {};
        build_chain(nov);
        nov.versionId = f.notify_ver;
        ffxReturnCode_t r;
        {
            ScopedFfxCall in_ffx;
            r = f.primary.create(&f.notify_ctx, &cd.header, nullptr);
        }
        if (r != FFX_API_RETURN_OK || !f.notify_ctx) {
            NXLOG_E(kTag, "FSR 4 frame generation: 3.x router context was not made (%u)", r);
            f.notify_ctx = nullptr;
            f.effect_failed = true;
            return false;
        }
    }
    ffxOverrideVersion ov = {};
    build_chain(ov);
    ov.versionId = f.fg_ver;
    ffxReturnCode_t r;
    {
        ScopedFfxCall in_ffx;
        r = f.effect->create(&f.fg_ctx, &cd.header, nullptr);
    }
    if (r != FFX_API_RETURN_OK || !f.fg_ctx) {
        NXLOG_E(kTag, "FSR %d frame generation context %ux%u was not made (%u)", f.fsr4 ? 4 : 3, display.width, display.height, r);
        {
            ScopedFfxCall in_ffx;
            if (f.fg_ctx) f.effect->destroy(&f.fg_ctx, nullptr);
            f.fg_ctx = nullptr;
            if (f.notify_ctx) f.primary.destroy(&f.notify_ctx, nullptr);
        }
        f.notify_ctx = nullptr;
        f.effect_failed = true;
        return false;
    }
    f.fg_display = display;
    f.fg_max = mx;
    f.fg_inverted = fr.depth_inverted;
    ffxQueryGetProviderVersion pv = {};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    std::string pname;
    {
        ScopedFfxCall in_ffx;
        if (f.effect->query(&f.fg_ctx, &pv.header) == FFX_API_RETURN_OK && pv.versionName) pname = pv.versionName;
    }
    NXLOG_I(kTag, "FSR %d frame generation context: display %ux%u, render up to %ux%u, provider %s", f.fsr4 ? 4 : 3, display.width, display.height,
            mx.width, mx.height, pname.empty() ? "(unknown)" : pname.c_str());
    return true;
}

VKAPI_ATTR VkResult VKAPI_CALL hook_create(VkDevice d, const VkSwapchainCreateInfoKHR* ci, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    Ffx& f = g();
    if (g_in_ffx) return f.orig_create(d, ci, a, out);
    if (f.failed) return f.orig_create(d, ci, a, out);
    VkSwapchainCreateInfoKHR c2 = *ci;
    c2.oldSwapchain = VK_NULL_HANDLE;
    if (c2.presentMode != VK_PRESENT_MODE_FIFO_KHR) {
#ifndef _WIN32
        // On Linux keep the renderer's immediate/mailbox choice: a Wayland FIFO swapchain can be throttled to
        // ~20 fps by the compositor (and the renderer's own fallback switches a throttled FIFO to mailbox).
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "FSR frame generation: keeping present mode %d on Linux (the renderer's present mode decides pacing)",
                    static_cast<int>(c2.presentMode));
        }
#else
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "FSR frame generation: present mode %d replaced by FIFO so the frame-interpolation swapchain paces itself",
                    static_cast<int>(c2.presentMode));
        }
        c2.presentMode = VK_PRESENT_MODE_FIFO_KHR;
#endif
    }

    if (f.sc_ctx && f.create_sc && f.destroy_sc) {
        // In-place swapchain recreation (resize / present mode). The renderer only owns the proxy handle; the FFX swapchain
        // context stays, the effects cache views of the swapchain images and are recreated on the next frame.
        destroy_effect_contexts(f);
        wait_for_presents(f);
        clear_sharpen_views(f);
        VkSwapchainKHR same = f.sc;
        VkResult r;
        {
            ScopedFfxCall in_ffx;
            r = f.create_sc(d, &c2, a, &same, reinterpret_cast<void*>(f.sc));
        }
        if (r != VK_SUCCESS) {
            NXLOG_E(kTag, "FSR frame generation: the swapchain was not remade (%d); plain swapchain", static_cast<int>(r));
            const VkSwapchainKHR old_proxy = f.sc;
            destroy_swapchain_all(f, d, nullptr);
            f.dead = old_proxy;
            f.failed = true;
            // The old FFX proxy handle was just destroyed; ci->oldSwapchain may still name it. Never hand a dead handle
            // to the driver: recreate the plain swapchain with oldSwapchain cleared.
            const VkSwapchainCreateInfoKHR fallback = framegen_plain_swapchain_info(*ci);
            return f.orig_create(d, &fallback, a, out);
        }
        f.sc = same;
        f.format = ci->imageFormat;
        f.extent = ci->imageExtent;
        f.recreated = true;
        *out = f.sc;
        NXLOG_I(kTag, "FSR %d frame generation swapchain remade %ux%u", f.fsr4 ? 4 : 3, ci->imageExtent.width, ci->imageExtent.height);
        return VK_SUCCESS;
    }

    ffxCreateContextDescFrameGenerationSwapChainVersionVK sv = {};
    sv.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
    sv.version = f.swap_ver;
    ffxCreateContextDescFrameGenerationSwapChainVK desc = {};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
    desc.header.pNext = &sv.header;
    desc.physicalDevice = f.dev->physical();
    desc.device = d;
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    desc.swapchain = &sc;
    desc.allocator = nullptr;
    desc.createInfo = c2;
    desc.gameQueue = queue_info(f.game_q, f.game_family, &submit_game);
    desc.asyncComputeQueue = queue_info(f.compute_q, f.family, &submit_compute);
    desc.presentQueue = queue_info(f.present_q, f.family, &submit_present);
    desc.imageAcquireQueue = queue_info(f.acquire_q, f.family, &submit_acquire);
    ffxReturnCode_t r;
    {
        ScopedFfxCall in_ffx;
        r = f.primary.create(&f.sc_ctx, &desc.header, nullptr);
    }
    if (r != FFX_API_RETURN_OK || !sc) {
        NXLOG_E(kTag, "FSR frame generation: the swapchain context was not made (%u): plain swapchain", r);
        f.sc_ctx = nullptr;
        f.failed = true;
        return f.orig_create(d, ci, a, out);
    }
    ffxQueryDescSwapchainReplacementFunctionsVK fns = {};
    fns.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
    {
        ScopedFfxCall in_ffx;
        r = f.primary.query(&f.sc_ctx, &fns.header);
    }
    if (r != FFX_API_RETURN_OK || !fns.pOutCreateSwapchainFFXAPI || !fns.pOutDestroySwapchainFFXAPI ||
        !fns.pOutGetSwapchainImagesKHR || !fns.pOutAcquireNextImageKHR || !fns.pOutQueuePresentKHR) {
        NXLOG_E(kTag, "FSR frame generation: no replacement swapchain functions: plain swapchain");
        {
            ScopedFfxCall in_ffx;
            f.primary.destroy(&f.sc_ctx, nullptr);
        }
        f.sc_ctx = nullptr;
        if (f.destroy_sc) {
            // no handle to destroy yet; the failed context's swapchain was not installed
        }
        f.failed = true;
        return f.orig_create(d, ci, a, out);
    }
    f.create_sc = fns.pOutCreateSwapchainFFXAPI;
    f.destroy_sc = fns.pOutDestroySwapchainFFXAPI;
    f.get_images = fns.pOutGetSwapchainImagesKHR;
    f.acquire = fns.pOutAcquireNextImageKHR;
    f.present = fns.pOutQueuePresentKHR;
    f.set_hdr = fns.pOutSetHdrMetadataEXT;
    f.last_count = fns.pOutGetLastPresentCountFFXAPI;
    f.sc = sc;
    f.format = ci->imageFormat;
    f.extent = ci->imageExtent;
    *out = sc;
    NXLOG_I(kTag, "FSR %d frame generation swapchain %ux%u, format %d", f.fsr4 ? 4 : 3, ci->imageExtent.width, ci->imageExtent.height,
            static_cast<int>(ci->imageFormat));
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL hook_destroy(VkDevice d, VkSwapchainKHR sc, const VkAllocationCallbacks* a) {
    Ffx& f = g();
    if (g_in_ffx) {
        if (f.orig_destroy) f.orig_destroy(d, sc, a);
        return;
    }
    if (sc && sc == f.dead) {
        f.dead = VK_NULL_HANDLE;
        return;
    }
    if (sc && sc == f.sc && f.sc_ctx) {
        if (f.recreated) {   // the renderer frees the old handle after an in-place recreate; it is the live proxy
            f.recreated = false;
            return;
        }
        destroy_swapchain_all(f, d, a);
        return;
    }
    if (f.orig_destroy) f.orig_destroy(d, sc, a);
}

VKAPI_ATTR VkResult VKAPI_CALL hook_images(VkDevice d, VkSwapchainKHR sc, uint32_t* n, VkImage* imgs) {
    Ffx& f = g();
    return (!g_in_ffx && sc == f.sc && f.sc_ctx) ? f.get_images(d, sc, n, imgs) : f.orig_images(d, sc, n, imgs);
}
VKAPI_ATTR VkResult VKAPI_CALL hook_acquire(VkDevice d, VkSwapchainKHR sc, uint64_t t, VkSemaphore s, VkFence fe, uint32_t* i) {
    Ffx& f = g();
    return (!g_in_ffx && sc == f.sc && f.sc_ctx) ? f.acquire(d, sc, t, s, fe, i) : f.orig_acquire(d, sc, t, s, fe, i);
}
VKAPI_ATTR VkResult VKAPI_CALL hook_present(VkQueue q, const VkPresentInfoKHR* pi) {
    Ffx& f = g();
    if (!g_in_ffx && f.sc_ctx && pi && pi->swapchainCount >= 1 && pi->pSwapchains[0] == f.sc) return f.present(q, pi);
    return f.orig_present(q, pi);
}
VKAPI_ATTR void VKAPI_CALL hook_hdr(VkDevice d, uint32_t n, const VkSwapchainKHR* scs, const VkHdrMetadataEXT* md) {
    Ffx& f = g();
    if (!g_in_ffx && f.sc_ctx && n == 1 && scs[0] == f.sc && f.set_hdr) f.set_hdr(d, n, scs, md);
    else if (f.orig_hdr) f.orig_hdr(d, n, scs, md);
}

}  // namespace

bool ffx_fg_wanted() {
    static const bool v = [] {
        const int mode = framegen_mode();
#ifdef _WIN32
        // Streamline/DLSS-G owns the swapchain when it is the selected backend; do not wrap it with the FidelityFX
        // swapchain then. With FSR selected (or off, so FSR can be enabled live from the F1 menu), the FidelityFX
        // swapchain is installed when AMD's provider DLL is present.
        const bool fsr_or_off = mode == 0 || mode == 3;
        if (!fsr_or_off) return false;
        if (provider_path().empty()) {
            if (mode == 3)
                NXLOG_W(kTag, "FSR frame generation: amd_fidelityfx_framegeneration_vk.dll not found (FidelityFX SDK v2.4.0 signedbin); "
                              "put it in upscalers\\fsr3 next to the executable or name it in [dlss] frame_gen_dll");
            return false;
        }
        return true;
#else
        // On Linux FSR frame generation is built into the runtime (linked provider). Install the replacement swapchain
        // even while frame_gen is off so the F1 menu can turn generation on and off live without a restart. When DLSS
        // Frame Generation is selected in nxrt.ini, sl-ngx owns presentation instead, so do not wrap the swapchain.
        if (framegen_dlss()) return false;
        (void)mode;
        return true;
#endif
    }();
    return v;
}

uint32_t ffx_fg_extra_queues(uint32_t) {
    return ffx_fg_wanted() ? 3u : 0u;
}

void ffx_fg_install(gfx::Device& dev, uint32_t extra_queues, uint32_t family, uint32_t first_queue) {
    if (extra_queues < 3 || !ffx_fg_wanted()) return;
    Ffx& f = g();
    reset_ffx(f);
    f.dev = &dev;
    f.mode = framegen_mode();
    f.family = family;
    f.game_family = dev.queue_family();
    FfxMemory::get().set_up(dev.physical(), dev.features().memory_priority);

#ifdef _WIN32
    {
        const Path path = provider_path();
        std::string err;
        if (!load_provider(f.primary, path, &err)) {
            NXLOG_E(kTag, "FSR frame generation: %s", err.c_str());
            return;
        }
        set_global_debug(f.primary);
    }
#else
    if (!load_linked(f.primary)) {
        NXLOG_E(kTag, "FSR frame generation: the linked FidelityFX provider is not in this build");
        return;
    }
    set_global_debug(f.primary);
#endif
    f.primary_loaded = true;
    if (!select_versions(f)) {
        NXLOG_W(kTag, "FSR frame generation: no usable provider; frame generation off");
        return;
    }
    f.game_q = dev.queue();
    VkQueue q[3] = {};
    for (uint32_t i = 0; i < 3; ++i) vkGetDeviceQueue(dev.device(), f.family, first_queue + i, &q[i]);
    f.present_q = q[0];
    f.acquire_q = q[1];
    f.compute_q = q[2];
    f.orig_create = vkCreateSwapchainKHR;
    f.orig_destroy = vkDestroySwapchainKHR;
    f.orig_images = vkGetSwapchainImagesKHR;
    f.orig_acquire = vkAcquireNextImageKHR;
    f.orig_present = vkQueuePresentKHR;
    f.orig_hdr = vkSetHdrMetadataEXT;
    vkCreateSwapchainKHR = &hook_create;
    vkDestroySwapchainKHR = &hook_destroy;
    vkGetSwapchainImagesKHR = &hook_images;
    vkAcquireNextImageKHR = &hook_acquire;
    vkQueuePresentKHR = &hook_present;
    if (f.orig_hdr) vkSetHdrMetadataEXT = &hook_hdr;
    NXLOG_I(kTag, "FSR %d frame generation ready: %s, queues family %u (game family %u)", f.fsr4 ? 4 : 3,
            f.fsr4 ? "FSR 4 ML effect + FSR 3.x swapchain/router" : "FSR 3 swapchain + effect", f.family, f.game_family);
}

bool ffx_fg_frame(VkCommandBuffer cb, const FfxFgFrame& fr) {
    Ffx& f = g();
    if (!f.sc_ctx || f.failed || f.effect_failed) return false;
    const bool gen = fr.enable && fr.inputs && fr.depth && fr.motion;
    if (gen) {
        if (!create_effect_contexts(f, fr)) return false;
    } else if (!f.fg_ctx) {
        // Keep the (expensive, especially ML) effect context uncreated until there are real inputs to generate from.
        f.gen_last = false;
        ++f.frame_id;
        return true;
    }
    // Generation resuming after being off (F1 switch, loading screen, menu) must reset the interpolation history, or
    // the first generated frames blend against stale state and flash black (bbhost framegen note; FSR 4 especially).
    const bool resumed = gen && !f.gen_last;
    ffxConfigureDescFrameGeneration c = {};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = reinterpret_cast<void*>(f.sc);
    c.frameGenerationCallback = gen ? &fg_dispatch : nullptr;
    c.frameGenerationCallbackUserContext = &f.fg_ctx;
    // The custom callback is only needed for generated-frame sharpening (SDR 8-bit swapchains) or debug dumps.
    // HDR and all other paths keep FidelityFX's own UI-composition callback, which restores every layout itself.
    if (dump_every() > 0 || (frame_gen_sharpen_amount() > 0.001f && sdr8_frame_format(f.format))) {
        c.presentCallback = &compose;
        c.presentCallbackUserContext = nullptr;
    }
    c.frameGenerationEnabled = gen;
    c.allowAsyncWorkloads = false;
    c.HUDLessColor = (gen && fr.hudless) ? res(fr.hudless, ffxApiGetSurfaceFormatVK(f.format), fr.bb,
                                               FFX_API_RESOURCE_USAGE_READ_ONLY | FFX_API_RESOURCE_USAGE_RENDERTARGET)
                                         : FfxApiResource{};
    c.flags = 0;
    c.onlyPresentGenerated = false;
    c.generationRect = {fr.rect[0], fr.rect[1], fr.rect[2], fr.rect[3]};
    c.frameID = f.frame_id;
    if (!f.logged_configure) {
        f.logged_configure = true;
        NXLOG_I(kTag, "FSR %d frame generation configure: swapchain %p, backbuffer %ux%u, %s", f.fsr4 ? 4 : 3,
                reinterpret_cast<void*>(f.sc), fr.bb.width, fr.bb.height, gen ? "generation on" : "generation off");
    }
    if (f.notify_ctx && f.primary.configure) {
        ffxReturnCode_t r;
        {
            ScopedFfxCall in_ffx;
            r = f.primary.configure(&f.notify_ctx, &c.header);
        }
        if (r != FFX_API_RETURN_OK && !f.logged_configure) NXLOG_E(kTag, "FSR 4 frame generation: router configure failed (%u)", r);
    }
    ffxReturnCode_t r;
    {
        ScopedFfxCall in_ffx;
        r = f.effect->configure(&f.fg_ctx, &c.header);
    }
    if (r != FFX_API_RETURN_OK) {
        if (!f.logged_configure) NXLOG_E(kTag, "FSR %d frame generation: configure failed (%u)", f.fsr4 ? 4 : 3, r);
        f.effect_failed = true;
        f.gen_last = false;
        return false;
    }
    f.gen_last = gen;
    if (gen) {
        ffxDispatchDescFrameGenerationPrepareV2 p = {};
        p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
        p.frameID = f.frame_id;
        p.flags = 0;
        p.commandList = cb;
        p.renderSize = {fr.render.width, fr.render.height};
        p.jitterOffset = {fr.jitter[0], fr.jitter[1]};
        p.motionVectorScale = {fr.mv_scale[0], fr.mv_scale[1]};
        p.frameTimeDelta = fr.frame_ms;
        p.reset = fr.reset || resumed;
        p.cameraNear = fr.camera_near > 0.0f ? fr.camera_near : 0.1f;
        p.cameraFar = fr.camera_far > p.cameraNear ? fr.camera_far : 1000.0f;
        p.cameraFovAngleVertical = fr.camera_fov_y > 0.0f ? fr.camera_fov_y : 1.0f;
        p.viewSpaceToMetersFactor = 1.0f;
        p.depth = res(fr.depth, FFX_API_SURFACE_FORMAT_R32_FLOAT, fr.render, FFX_API_RESOURCE_USAGE_READ_ONLY | FFX_API_RESOURCE_USAGE_UAV);
        p.motionVectors = res(fr.motion, FFX_API_SURFACE_FORMAT_R16G16_FLOAT, fr.render, FFX_API_RESOURCE_USAGE_READ_ONLY | FFX_API_RESOURCE_USAGE_UAV);
        for (int i = 0; i < 3; ++i) {
            p.cameraPosition[i] = fr.camera_pos[i];
            p.cameraUp[i] = fr.camera_up[i];
            p.cameraRight[i] = fr.camera_right[i];
            p.cameraForward[i] = fr.camera_fwd[i];
        }
        if (gfx::ProgressMarkers* m = f.dev ? f.dev->progress() : nullptr)
            m->begin(cb, gfx::ProgressMarkers::kPresent, "frame generation: inputs");   // the present's next piece of work ends this one
        nxrt::gfx::cmd_thread_sync();   // FSR records into the command buffer itself
        ffxReturnCode_t dr;
        {
            ScopedFfxCall in_ffx;
            dr = f.effect->dispatch(&f.fg_ctx, &p.header);
        }
        if (dr != FFX_API_RETURN_OK) {
            if (!f.logged_prepare) NXLOG_E(kTag, "FSR %d frame generation: prepare failed (%u)", f.fsr4 ? 4 : 3, dr);
            f.logged_prepare = true;
            f.effect_failed = true;
            f.gen_last = false;
            configure_off(f);
            return false;
        }
        if (!f.logged_prepare) {
            f.logged_prepare = true;
            NXLOG_I(kTag, "FSR %d frame generation prepare: render %ux%u, display %ux%u, camera %s", f.fsr4 ? 4 : 3, fr.render.width,
                    fr.render.height, fr.bb.width, fr.bb.height, fr.camera_valid ? "from the G-buffer" : "stand-in");
        }
    }
    dump_tick(f, fr.bb, f.format);
    ++f.frame_id;
    return true;
}

uint64_t ffx_fg_present_count() {
    Ffx& f = g();
    return f.sc_ctx && f.last_count && f.sc ? f.last_count(f.sc) : 0;
}

bool ffx_fg_swapchain_active() {
    Ffx& f = g();
    return f.sc_ctx && f.sc && !f.failed;
}

bool ffx_fg_takes_swapchain() {
    Ffx& f = g();
    return f.orig_create && !f.failed && f.mode == 3;
}

bool ffx_fg_is_fsr4() {
    return g().fsr4;
}

void ffx_fg_swapchain_reset() {
    Ffx& f = g();
    if (f.sc_ctx && (f.fg_ctx || f.notify_ctx)) configure_off(f);
    f.recreated = false;
}

void ffx_fg_shutdown(void* gfx_device) {
    Ffx& f = g();
    if (!f.dev) return;
    if (gfx_device && f.dev != gfx_device) return;
    if (f.sc_ctx || f.sc) {
        if (f.sc_ctx && (f.fg_ctx || f.notify_ctx)) configure_off(f);
        destroy_swapchain_all(f, f.dev->device(), nullptr);
    }
    if (f.external.mod) {
        unload_module(f.external.mod);
        f.external = Provider();
    }
    if (f.primary.mod) {
        unload_module(f.primary.mod);
        f.primary = Provider();
    }
    reset_ffx(f);
}

}  // namespace nxrt::extras
