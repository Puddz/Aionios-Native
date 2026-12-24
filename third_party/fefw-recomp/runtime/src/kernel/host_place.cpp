// SPDX-License-Identifier: GPL-3.0-or-later
// Placement of the runtime's own busy host threads next to the console core model (notes/threads.md).
//
// The guest threads get ideal processors on the first hardware thread of six physical cores (sched.cpp: console core 0 = main on the
// highest, the job workers next, core 5 on the lowest), with the whole pool as affinity. The render thread (nvn-render, the busiest
// thread of the process) is a plain host thread: Windows gives it an ideal processor of its own choosing, which can be the SMT sibling
// of main's. [sched] render_place moves it:
//   off (default)  leave it to Windows;
//   core5          ideal processor = console core 5's processor (the system-side core: audio and other light threads), affinity the pool;
//   apart          as core5, and its affinity leaves out the physical core of console core 0 (main's), so the two busiest threads never
//                  share a core; main's own affinity is unchanged;
//   spare          affinity = the fastest physical cores (the highest EfficiencyClass) that hold no console core, when there are two or
//                  more of them; otherwise nothing is changed. Xenoblade 3 NS2's default (xc3_boot.cpp): Windows gave the render thread
//                  the ideal processor of console core 0 and at times ran it on a slower core, 64 to 99 fps for the same frame; on the
//                  two spare performance cores of a Core Ultra 9 285HX it was 81 to 97 fps. When the console core model kept a core
//                  for it (sched.cpp, reserve_render_core: SMT CPUs), that core alone;
//   <hex mask>     affinity = that mask (ideal = its lowest processor).
// The second render thread (vk-cmd, [gfx] cmd_thread) is placed with it under `spare`: affinity = the guest threads' pool without the core
// kept for the render thread and the one kept by [sched] solo_core, ideal processor = a hardware thread in there that no console core has as
// its own, on a physical core without one if there is such a core. It is never confined to the render thread's cores: on two shared cores
// the two threads at times met on one processor, and single frames then took 19 to 47 ms.
// [sched] place_log = 1 logs every registered host thread's ideal processor once the game runs (diagnostic).
// A placer thread waits for the console core model to be decided (the game's main thread asks for it once the title's boot code has set its
// defaults), then looks for the named threads in the diag registry every 2 s for 120 s, applies the setting once to each, and exits. It must
// not ask first: with a window the start takes longer than 2 s, and the placer then fixed the model without the title's render_place.
#include <windows.h>

#include <cctype>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_set>

#include "kernel_internal.h"
#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"

namespace nxrt::kernel {

// The physical-core mask (all SMT siblings) holding processor `p` of group 0; just that bit when the call fails.
uint64_t phys_core_of(int p) {
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len) {
        std::string buf(len, '\0');
        auto* base = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data());
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, base, &len))
            for (DWORD off = 0; off < len;) {
                auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
                if (e->Relationship == RelationProcessorCore && e->Processor.GroupMask[0].Group == 0 && (e->Processor.GroupMask[0].Mask >> p & 1))
                    return static_cast<uint64_t>(e->Processor.GroupMask[0].Mask);
                off += e->Size;
            }
    }
    return 1ull << p;
}

namespace {

// The physical cores (all their hardware threads) of processor group 0 in the highest EfficiencyClass, inside the process affinity.
uint64_t fast_cores() {
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) return 0;
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (!len) return 0;
    std::string buf(len, '\0');
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &len)) return 0;
    int best = -1;
    uint64_t mask = 0;
    for (DWORD off = 0; off < len;) {
        auto* e = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
        off += e->Size;
        if (e->Relationship != RelationProcessorCore || e->Processor.GroupMask[0].Group != 0) continue;
        const uint64_t m = static_cast<uint64_t>(e->Processor.GroupMask[0].Mask) & static_cast<uint64_t>(proc);
        if (!m) continue;
        const int eff = e->Processor.EfficiencyClass;
        if (eff > best) { best = eff; mask = 0; }
        if (eff == best) mask |= m;
    }
    return mask;
}

int low_bit(uint64_t m) {
    for (int b = 0; b < 64; b++)
        if (m >> b & 1) return b;
    return 0;
}

int ideal_of(HANDLE h) {
    PROCESSOR_NUMBER pn{};
    return GetThreadIdealProcessorEx(h, &pn) ? pn.Number : -1;
}

void place(const ThreadRecord& r, const std::string& how, const SchedInfo& si) {
    HANDLE h = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, r.host_tid);
    if (!h) {
        NXLOG_W("sched", "render_place: cannot open %s (tid %u): error %lu", r.name.c_str(), r.host_tid, GetLastError());
        return;
    }
    const int before = ideal_of(h);
    uint64_t aff = si.pool;
    int ideal = -1;
    bool dedicated = false;
    if (how == "core5" || how == "apart") {
        const int last = si.cores >= 6 ? 5 : si.cores - 1;
        ideal = low_bit(si.host_masks[last]);
        if (how == "apart") {
            aff &= ~phys_core_of(low_bit(si.host_masks[0]));
            uint64_t used_phys = 0;
            for (int i = 0; i < si.cores; ++i) used_phys |= phys_core_of(low_bit(si.host_masks[i]));
            const uint64_t spare = aff & ~used_phys;
            if (spare) {
                ideal = low_bit(spare);
                dedicated = true;
            }
        }
    } else if (how == "spare" && si.render_core) {     // kept for it alone by the console core model (sched.cpp, reserve_render_core)
        aff = core_watch_mask(r.host_tid, si.render_core, si.pool | si.render_core, r.name);
        ideal = low_bit(si.render_core);
        dedicated = true;
    } else if (how == "spare") {
        uint64_t spare = fast_cores();
        int n = 0;
        for (int i = 0; i < si.cores; ++i) spare &= ~phys_core_of(low_bit(si.host_masks[i]));
        for (uint64_t m = spare; m; m &= ~phys_core_of(low_bit(m))) ++n;
        if (n < 2) {
            NXLOG_I("sched", "render_place = spare: %d fast core(s) hold no console core, %s is left to Windows", n, r.name.c_str());
            CloseHandle(h);
            return;
        }
        aff = spare;
        ideal = low_bit(spare);
    } else {
        const uint64_t m = _strtoui64(how.c_str(), nullptr, 16);
        if (m) aff = m, ideal = low_bit(m);
    }
    if (!aff || ideal < 0) {
        NXLOG_W("sched", "render_place = %s: nothing to apply", how.c_str());
        CloseHandle(h);
        return;
    }
    SetThreadAffinityMask(h, static_cast<DWORD_PTR>(aff));
    PROCESSOR_NUMBER pn{};
    pn.Number = static_cast<BYTE>(ideal);
    SetThreadIdealProcessorEx(h, &pn, nullptr);
    if (how == "apart") {
        SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL);
        SetThreadPriorityBoost(h, TRUE);
    }
    NXLOG_I("sched", "render_place = %s: %s (tid %u) ideal processor %d -> %d, affinity %llx%s", how.c_str(), r.name.c_str(), r.host_tid, before, ideal_of(h),
            (unsigned long long)aff, !dedicated ? "" : how == "apart" ? " (dedicated core, above_normal)" : " (a core of its own)");
    CloseHandle(h);
}

// The hardware thread vk-cmd starts from, out of `aff`: see the head of the file. -1: every processor there is a console core's.
int cmd_ideal(uint64_t aff, const SchedInfo& si) {
    uint64_t taken = 0;
    for (int i = 0; i < si.cores; ++i) taken |= si.host_masks[i];
    const uint64_t left = aff & ~taken;
    int found = -1;
    for (int b = 63; b >= 0; --b)
        if ((left >> b & 1) && !(phys_core_of(b) & taken)) { found = b; break; }
    for (int i = si.cores - 1; i >= 0 && found < 0; --i)      // the second hardware thread of the least busy console core: 5, then 4, ...
        for (int b = 63; b >= 0; --b)
            if ((left & phys_core_of(low_bit(si.host_masks[i]))) >> b & 1) { found = b; break; }
    return found;
}

void place_cmd(const ThreadRecord& r, const SchedInfo& si) {
    const uint64_t aff = si.pool & ~si.render_core & ~solo_core_of(si);
    HANDLE h = aff ? OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, r.host_tid) : nullptr;
    if (!h) return;
    const int before = ideal_of(h), ideal = cmd_ideal(aff, si);
    SetThreadAffinityMask(h, static_cast<DWORD_PTR>(aff));
    if (ideal >= 0) {
        PROCESSOR_NUMBER pn{};
        pn.Number = static_cast<BYTE>(ideal);
        SetThreadIdealProcessorEx(h, &pn, nullptr);
    }
    NXLOG_I("sched", "render_place = spare: %s (tid %u) ideal processor %d -> %d, affinity %llx", r.name.c_str(), r.host_tid, before, ideal_of(h),
            (unsigned long long)aff);
    CloseHandle(h);
}

std::string read_how() {
    std::string how = config_get_str("sched", "render_place", "off");
    for (char& ch : how) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return how;
}

void placer(bool log) {
    std::unordered_set<uint32_t> done;
    bool cmd_done = false;
    bool logged = false;
    while (!sched_decided()) Sleep(250);
    for (int i = 0; i < 60; i++) {
        Sleep(2000);
        // read here and not at install time: a title's boot code sets its default after the kernel is up (xc3_boot.cpp)
        const std::string how = read_how();
        const SchedInfo si = sched_info();
        if (!si.active) return;
        const std::vector<ThreadRecord> recs = diag_threads();
        if (how != "off")
            for (const ThreadRecord& r : recs)
                if (r.name == "nvn-render" && done.insert(r.host_tid).second) place(r, how, si);
        // the thread starts with the render thread's first command, a little after the render thread
        if (how != "spare" || !si.soft || !config_get_bool("gfx", "cmd_thread", false)) cmd_done = true;
        for (const ThreadRecord& r : recs)
            if (!cmd_done && r.name == "vk-cmd") {
                place_cmd(r, si);
                cmd_done = true;
            }
        if (log && !logged && i >= 14) {        // ~30 s in: the game's threads and the runtime's pools exist
            logged = true;
            std::string line;
            for (const ThreadRecord& r : recs) {
                HANDLE h = OpenThread(THREAD_QUERY_INFORMATION, FALSE, r.host_tid);
                if (!h) continue;
                char b[96];
                snprintf(b, sizeof b, " %s=%d/%s", r.name.c_str(), ideal_of(h), GetThreadPriority(h) == THREAD_PRIORITY_NORMAL ? "n" : std::to_string(GetThreadPriority(h)).c_str());
                line += b;
                CloseHandle(h);
            }
            NXLOG_I("sched", "host threads (name=ideal processor/priority):%s", line.c_str());
        }
        if ((how == "off" || (!done.empty() && cmd_done)) && (!log || logged)) return;
    }
}

}  // namespace

void install_host_placement() {
    std::thread(placer, config_get_bool("sched", "place_log", false)).detach();
}

}  // namespace nxrt::kernel
