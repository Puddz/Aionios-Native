// SPDX-License-Identifier: GPL-3.0-or-later
// The starvation guard (src/kernel/starvation_guard.cpp, debug note 422): a guest thread in the lowest priority band that the host leaves
// ready on its pinned processor, because ordinary programs keep that processor busy, gets a time slice at top priority now and then.
// Guest threads never run CHECK: results go through atomics and the test thread checks after the join.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "../src/kernel/kernel_internal.h"
#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/kernel.h"
#include "nxrt/memory.h"
#include "nxrt/svc.h"
#include "test_framework.h"

NXTEST_GROUP(kernel_starvation)

namespace k = nxrt::kernel;

namespace {

std::atomic<bool> g_stop{false};
std::atomic<uint64_t> g_work{0};

void spinning_guest(::Ctx*) {
    while (!g_stop.load(std::memory_order_relaxed)) g_work.fetch_add(1, std::memory_order_relaxed);
}

uint64_t cpu_ms(HANDLE h) {
    FILETIME c, e, kt, ut;
    if (!GetThreadTimes(h, &c, &e, &kt, &ut)) return 0;
    auto to_ms = [](const FILETIME& f) { return ((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 10000; };
    return to_ms(kt) + to_ms(ut);
}

void begin() {
    k::kernel_reset();
    nxrt::fn_clear();
    nxrt::svc_init();
    nxrt::mem::shutdown();
    nxrt::mem::init();
    nxrt::config_clear();
    g_stop = false;
    g_work = 0;
}

}  // namespace

NXTEST(boosts_a_lowest_band_thread_that_other_programs_starve) {
#ifdef _WIN32
    begin();
    nxrt::config_set("sched", "affinity", "strict");   // the pinned placement of [sched] affinity = strict
    k::sched_reset_for_tests();
    const k::SchedInfo si = k::sched_info();
    if (!si.active) {
        nxtest::skip("the console core model is off on this machine");
        return;
    }
    const DWORD_PTR mask = static_cast<DWORD_PTR>(si.host_masks[0]);
    k::ThreadParams p;
    p.entry = 0x7100010000ull;
    nxrt::fn_register(p.entry, spinning_guest);
    p.stack_top = 0x7C00100000ull;
    p.prio = 59;                                   // nn::os 31: the lowest band
    p.core = 0;
    p.name = "starved";
    const uint32_t h = k::thread_create(p);
    REQUIRE(h != 0);
    // Six ordinary-priority spinners on the thread's processor, as a build or another program would be.
    std::vector<std::thread> hogs;
    std::atomic<bool> hogs_stop{false};
    for (int i = 0; i < 6; i++)
        hogs.emplace_back([&] {
            SetThreadAffinityMask(GetCurrentThread(), mask);
            volatile uint64_t x = 0;
            while (!hogs_stop.load(std::memory_order_relaxed)) x += 1;
        });
    Sleep(200);
    REQUIRE(k::thread_start(h) == k::kOk);
    auto t = k::handle_as<k::KThread>(h);
    HANDLE host = static_cast<HANDLE>(t->host_handle);
    Sleep(3000);
    const uint64_t without = cpu_ms(host);               // no guard yet: the hogs outrank the lowest band
    const uint64_t boosts0 = k::starvation_boosts();
    k::starvation_guard_start();
    Sleep(4000);
    const uint64_t with = cpu_ms(host) - without;
    const uint64_t boosts = k::starvation_boosts() - boosts0;
    g_stop = true;
    hogs_stop = true;
    for (auto& th : hogs) th.join();
    k::starvation_guard_stop();
    k::kernel_reset();
    std::printf("    the starved thread used %llu ms of CPU in 3 s without the guard and %llu ms in 4 s with it (%llu boosts)\n", static_cast<unsigned long long>(without),
                static_cast<unsigned long long>(with), static_cast<unsigned long long>(boosts));
    CHECK_MSG(without < 500, "the hogs did not starve the thread: the test setup does not show the problem");
    CHECK_MSG(boosts > 0, "the guard never boosted the starved thread");
    CHECK_MSG(with >= 800, "the starved thread got under 800 ms of CPU in 4 s with the guard: it does not keep the thread moving");
#else
    nxtest::skip("the Windows scheduler guard reads NtQuerySystemInformation; Linux uses the CFS scheduler");
#endif
}

// The core watch: a thread whose only affinity is a physical core of its own goes on running while something else holds that core, and
// is back on it afterwards.
NXTEST(core_watch_moves_a_thread_off_a_core_that_is_taken) {
    begin();
    DWORD_PTR pool = 0, sys = 0;
    REQUIRE(GetProcessAffinityMask(GetCurrentProcess(), &pool, &sys));
    int last = -1;
    for (int i = 0; i < 64; i++)
        if (pool >> i & 1) last = i;
    const uint64_t own = k::phys_core_of(last) & pool;
    if (!own || !(pool & ~own)) {
        nxtest::skip("needs two physical cores");
        return;
    }
    std::atomic<bool> stop{false};
    std::atomic<int64_t> worst{0};
    std::atomic<DWORD> tid{0};
    std::thread worker([&] {
        tid = GetCurrentThreadId();
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        while (!stop.load(std::memory_order_relaxed)) {
            QueryPerformanceCounter(&b);
            if (b.QuadPart - a.QuadPart > worst.load(std::memory_order_relaxed)) worst = b.QuadPart - a.QuadPart;
            a = b;
        }
    });
    while (!tid.load()) Sleep(1);
    const HANDLE h = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, tid.load());
    const uint64_t before = k::core_escapes();
    SetThreadAffinityMask(h, static_cast<DWORD_PTR>(k::core_watch_mask(tid, own, pool, "worker")));
    Sleep(200);
    worst = 0;
    std::vector<std::thread> hogs;
    for (int i = 0; i < 64; i++)
        if (own >> i & 1)
            hogs.emplace_back([i] {
                SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << i);
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
                const ULONGLONG end = GetTickCount64() + 400;
                while (GetTickCount64() < end) YieldProcessor();
            });
    for (auto& t : hogs) t.join();
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const double worst_ms = 1000.0 * static_cast<double>(worst.load()) / static_cast<double>(f.QuadPart);
    const uint64_t escapes = k::core_escapes() - before;
    Sleep(600);
    GROUP_AFFINITY ga{};
    GetThreadGroupAffinity(h, &ga);
    stop = true;
    worker.join();
    if (h) CloseHandle(h);
    k::core_watch_drop(tid);
    k::starvation_guard_stop();
    std::printf("    longest stop %.1f ms while the core was held for 400 ms (%llu escapes)\n", worst_ms, static_cast<unsigned long long>(escapes));
    CHECK_MSG(escapes > 0, "the thread never left its core");
    CHECK_MSG(worst_ms < 200.0, "the thread stood still while its core was held");
    CHECK_MSG(ga.Mask == own, "the thread is not back on its own core");
}

#ifndef _WIN32
// A new thread has its creator's affinity on Linux. What a thread with a core of its own starts is not left on that core.
NXTEST(threads_started_from_a_kept_core_leave_it) {
    begin();
    DWORD_PTR pool = 0, sys = 0;
    REQUIRE(GetProcessAffinityMask(GetCurrentProcess(), &pool, &sys));
    const uint64_t own = k::phys_core_of(63 - __builtin_clzll(pool)) & pool;
    if (__builtin_popcountll(pool & ~own) < 2) {
        nxtest::skip("needs two physical cores");
        return;
    }
    uint64_t at_first = 0, later = 0, creator = 0;
    std::thread([&] {
        const DWORD tid = GetCurrentThreadId();
        SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(k::core_watch_mask(tid, own, pool, "creator")));
        std::thread([&] {
            GROUP_AFFINITY ga{};
            GetThreadGroupAffinity(GetCurrentThread(), &ga);
            at_first = ga.Mask;
            for (int i = 0; i < 30 && later != (pool & ~own); ++i) {
                Sleep(100);
                GetThreadGroupAffinity(GetCurrentThread(), &ga);
                later = ga.Mask;
            }
        }).join();
        GROUP_AFFINITY ga{};
        GetThreadGroupAffinity(GetCurrentThread(), &ga);
        creator = ga.Mask;
        k::core_watch_drop(tid);
    }).join();
    k::starvation_guard_stop();
    CHECK_EQ(at_first, own);
    CHECK_EQ(later, static_cast<uint64_t>(pool & ~own));
    CHECK_EQ(creator, own);
}
#endif
