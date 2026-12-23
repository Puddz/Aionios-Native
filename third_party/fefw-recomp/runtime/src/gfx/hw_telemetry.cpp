// SPDX-License-Identifier: GPL-3.0-or-later
// See hw_telemetry.h.
#include "hw_telemetry.h"

#include "nxrt/frame_limiter.h"
#include "nxrt/log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace nxrt::gfx {

namespace {

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
constexpr uint64_t kNobodyLooksNs = 1000000000ull;

uint64_t ft_to_u64(const FILETIME& ft) { return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime); }

void* __cdecl adl_alloc_cb(int sz) { return std::malloc(static_cast<size_t>(sz > 0 ? sz : 1)); }

struct AdlSingleSensor { int supported; int value; };
struct AdlPmLogOutput { int size; AdlSingleSensor sensors[256]; };
struct NvmlUtil { unsigned int gpu; unsigned int memory; };

// The vendor's own library, loaded when the first readings are taken: AMD ADL2 or NVIDIA NVML. Used by one thread.
struct Vendor {
    HMODULE adl_dll = nullptr;
    void* adl_ctx = nullptr;
    int adl_adapter = -1;
    int(__cdecl* adl_destroy)(void*) = nullptr;
    int(__cdecl* adl_pmlog)(void*, int, void*) = nullptr;
    HMODULE nvml_dll = nullptr;
    void* nvml_dev = nullptr;
    bool nvml_up = false;
    int(__cdecl* nvml_shutdown)() = nullptr;
    int(__cdecl* nvml_util)(void*, void*) = nullptr;
    int(__cdecl* nvml_temp)(void*, unsigned int, unsigned int*) = nullptr;
    int(__cdecl* nvml_power)(void*, unsigned int*) = nullptr;
    int(__cdecl* nvml_clock)(void*, unsigned int, unsigned int*) = nullptr;

    template <class T> static void get(HMODULE m, const char* name, T& fn) { fn = reinterpret_cast<T>(GetProcAddress(m, name)); }

    void open(uint32_t vendor_id) {
        if (vendor_id == 0x1002) {
            adl_dll = LoadLibraryA("atiadlxx.dll");
            if (!adl_dll) return;
            int(__cdecl* create)(void*(__cdecl*)(int), int, void**) = nullptr;
            int(__cdecl* number)(void*, int*) = nullptr;
            get(adl_dll, "ADL2_Main_Control_Create", create);
            get(adl_dll, "ADL2_Adapter_NumberOfAdapters_Get", number);
            get(adl_dll, "ADL2_Main_Control_Destroy", adl_destroy);
            get(adl_dll, "ADL2_New_QueryPMLogData_Get", adl_pmlog);
            if (!create || !number || !adl_destroy || !adl_pmlog || create(&adl_alloc_cb, 1, &adl_ctx) != 0 || !adl_ctx) return;
            int n = 0;
            if (number(adl_ctx, &n) != 0) return;
            for (int i = 0; i < std::min(n, 16); ++i) {
                AdlPmLogOutput out{};
                out.size = sizeof(out);
                if (adl_pmlog(adl_ctx, i, &out) == 0 && (out.sensors[1].supported || out.sensors[8].supported || out.sensors[19].supported)) {
                    adl_adapter = i;
                    break;
                }
            }
        } else if (vendor_id == 0x10DE) {
            nvml_dll = LoadLibraryA("nvml.dll");
            if (!nvml_dll) return;
            int(__cdecl* init)() = nullptr;
            int(__cdecl* handle)(unsigned int, void**) = nullptr;
            get(nvml_dll, "nvmlInit_v2", init);
            get(nvml_dll, "nvmlDeviceGetHandleByIndex_v2", handle);
            get(nvml_dll, "nvmlShutdown", nvml_shutdown);
            get(nvml_dll, "nvmlDeviceGetUtilizationRates", nvml_util);
            get(nvml_dll, "nvmlDeviceGetTemperature", nvml_temp);
            get(nvml_dll, "nvmlDeviceGetPowerUsage", nvml_power);
            get(nvml_dll, "nvmlDeviceGetClockInfo", nvml_clock);
            if (!init || !handle || init() != 0) return;
            nvml_up = true;
            if (handle(0, &nvml_dev) != 0) nvml_dev = nullptr;
        }
    }
    void close() {
        if (adl_ctx && adl_destroy) adl_destroy(adl_ctx);
        if (adl_dll) FreeLibrary(adl_dll);
        if (nvml_up && nvml_shutdown) nvml_shutdown();
        if (nvml_dll) FreeLibrary(nvml_dll);
        *this = Vendor{};
    }
    void read(HwReadings& r) const {
        if (adl_ctx && adl_pmlog && adl_adapter >= 0) {
            AdlPmLogOutput out{};
            out.size = sizeof(out);
            if (adl_pmlog(adl_ctx, adl_adapter, &out) != 0) return;
            const auto& s = out.sensors;
            if (s[19].supported) r.gpu_util_pct = std::clamp(s[19].value, 0, 100);
            if (s[8].supported) r.gpu_temp_c = s[8].value;
            else if (s[27].supported) r.gpu_temp_c = s[27].value;
            if (s[42].supported && s[42].value > 0) r.gpu_power_w = s[42].value;
            else if (s[23].supported && s[23].value > 0) r.gpu_power_w = s[23].value;
            if (s[1].supported && s[1].value > 0) r.gpu_clock_mhz = s[1].value;
        } else if (nvml_dev) {
            NvmlUtil u{};
            unsigned int t = 0, mw = 0, clk = 0;
            if (nvml_util && nvml_util(nvml_dev, &u) == 0) r.gpu_util_pct = std::clamp(static_cast<int>(u.gpu), 0, 100);
            if (nvml_temp && nvml_temp(nvml_dev, 0, &t) == 0) r.gpu_temp_c = static_cast<int>(t);
            if (nvml_power && nvml_power(nvml_dev, &mw) == 0) r.gpu_power_w = static_cast<int>((mw + 500) / 1000);
            if (nvml_clock && nvml_clock(nvml_dev, 0, &clk) == 0) r.gpu_clock_mhz = static_cast<int>(clk);
        }
    }
};

struct CpuTimes {
    uint64_t idle = 0, kernel = 0, user = 0, own = 0;
    bool have = false;
};

void read_cpu(HwReadings& r, CpuTimes& prev) {
    FILETIME idle{}, kern{}, user{}, created{}, ended{}, pk{}, pu{};
    if (!GetSystemTimes(&idle, &kern, &user) || !GetProcessTimes(GetCurrentProcess(), &created, &ended, &pk, &pu)) return;
    const CpuTimes now{ft_to_u64(idle), ft_to_u64(kern), ft_to_u64(user), ft_to_u64(pk) + ft_to_u64(pu), true};
    if (prev.have) {
        const uint64_t all = (now.kernel - prev.kernel) + (now.user - prev.user), rest = now.idle - prev.idle;   // the kernel time holds the idle time
        if (all > 0) {
            const auto pct = [all](uint64_t part) { return std::clamp(static_cast<int>(std::lround(100.0 * static_cast<double>(part) / static_cast<double>(all))), 0, 100); };
            r.cpu_total_pct = pct(all > rest ? all - rest : 0);
            r.cpu_game_pct = pct(now.own - prev.own);
        }
    }
    prev = now;
}

void read_ram(HwReadings& r) {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        r.ram_total_gb = static_cast<double>(ms.ullTotalPhys) / kGiB;
        r.ram_used_gb = static_cast<double>(ms.ullTotalPhys - ms.ullAvailPhys) / kGiB;
    }
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) r.ram_game_gb = static_cast<double>(pmc.WorkingSetSize) / kGiB;
}

void read_vram(HwReadings& r, const HwTelemetry::Card& card) {
    if (card.physical == VK_NULL_HANDLE) return;
    if (card.memory_budget) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
        props.pNext = &budget;
        vkGetPhysicalDeviceMemoryProperties2(card.physical, &props);
        uint64_t total = 0, used = 0;
        for (uint32_t i = 0; i < props.memoryProperties.memoryHeapCount; ++i) {
            if (!(props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
            total += props.memoryProperties.memoryHeaps[i].size;
            used += budget.heapUsage[i];
        }
        if (total > 0) {
            r.vram_total_gb = static_cast<double>(total) / kGiB;
            r.vram_used_gb = static_cast<double>(used) / kGiB;
        }
    }
    if (r.vram_total_gb <= 0.0) r.vram_total_gb = static_cast<double>(card.vram_bytes) / kGiB;
}

}  // namespace

struct HwTelemetry::Impl {
    std::thread th;
    std::mutex mu;                       // guards the three below; held for a copy only
    std::condition_variable cv;
    bool quit = false;
    HwReadings newest;
    std::atomic<uint64_t> asked_ns{0};   // the last read()
    std::atomic<bool> asleep{false};
    HwReadings shown;                    // the reader's own copy

    void run(Card card) {
        log_set_thread_name("hw-telemetry");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Vendor vendor;
        vendor.open(card.vendor_id);
        CpuTimes cpu;
        double sum[3] = {}, worst = 0.0;
        int rounds = 0;
        for (;;) {
            HwReadings r;
            const uint64_t t0 = FrameLimiter::now_ns();
            read_cpu(r, cpu);
            read_ram(r);
            const uint64_t t1 = FrameLimiter::now_ns();
            read_vram(r, card);
            const uint64_t t2 = FrameLimiter::now_ns();
            vendor.read(r);
            const uint64_t t3 = FrameLimiter::now_ns();
            const double cost = static_cast<double>(t3 - t0) * 1e-6;
            if (rounds < 10) {           // once, so that a player's log says what this costs on their PC
                sum[0] += static_cast<double>(t1 - t0) * 1e-6;
                sum[1] += static_cast<double>(t2 - t1) * 1e-6;
                sum[2] += static_cast<double>(t3 - t2) * 1e-6;
                worst = std::max(worst, cost);
                if (++rounds == 10)
                    NXLOG_I("overlay", "the detailed overlay's readings take %.2f ms here (processor and memory %.2f, video memory %.2f, card %.2f; worst round %.2f), on a thread of their own",
                            (sum[0] + sum[1] + sum[2]) / 10.0, sum[0] / 10.0, sum[1] / 10.0, sum[2] / 10.0, worst);
            }
            std::unique_lock<std::mutex> lk(mu);
            newest = r;
            cv.wait_for(lk, std::chrono::duration<double, std::milli>(hw_pause_ms(cost)), [&] { return quit; });
            if (!quit && FrameLimiter::now_ns() - asked_ns.load() > kNobodyLooksNs) {
                asleep.store(true);
                cv.wait(lk, [&] { return quit || FrameLimiter::now_ns() - asked_ns.load() <= kNobodyLooksNs; });
                asleep.store(false);
                cpu.have = false;        // the load since the overlay was hidden is not the load now
            }
            if (quit) break;
        }
        vendor.close();
    }
};

HwTelemetry::HwTelemetry() : impl_(new Impl) {}
HwTelemetry::~HwTelemetry() { stop(); }

const HwReadings& HwTelemetry::read(const Card& card) {
    Impl& s = *impl_;
    s.asked_ns.store(FrameLimiter::now_ns());
    if (!s.th.joinable()) s.th = std::thread([&s, card] { s.run(card); });
    else if (s.asleep.load()) {
        { std::lock_guard<std::mutex> lk(s.mu); }   // it is either before its check of asked_ns or already waiting: no wake-up is lost
        s.cv.notify_one();
    }
    std::unique_lock<std::mutex> lk(s.mu, std::try_to_lock);
    if (lk.owns_lock()) s.shown = s.newest;
    return s.shown;
}

void HwTelemetry::stop() {
    Impl& s = *impl_;
    if (!s.th.joinable()) return;
    { std::lock_guard<std::mutex> lk(s.mu); s.quit = true; }
    s.cv.notify_one();
    s.th.join();
    s.quit = false;
    s.newest = s.shown = HwReadings{};
}

}  // namespace nxrt::gfx
