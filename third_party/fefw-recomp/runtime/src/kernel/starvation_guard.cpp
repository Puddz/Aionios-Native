// SPDX-License-Identifier: GPL-3.0-or-later
// Aging for guest threads that the host scheduler leaves ready but never runs (S20, debug note 422).
//
// The console core model pins every guest thread to one host processor and maps the HOS priorities onto six Windows bands with the wake-up
// boost off (kernel/sched.cpp, debug notes 180 and 221). That keeps the console's strict priority order, and it has a price on a shared PC:
// the lowest bands rank at or below ordinary programs, so while a build or another program keeps the pinned processor busy, a thread in
// those bands stays ready and gets no time. The resource loader sits in the lowest band: with a normal-priority load on its processor the
// game's load never finishes (the frames keep coming, the loader sits in its decompress loop) and a scripted run reports a "hang".
// Windows' own remedy, a boost to 15 for two time slices once a thread has waited four seconds, is too slow for that.
//
// This guard asks the system which of our threads are in the Ready state (NtQuerySystemInformation: thread state and context-switch count).
// A guest thread that was ready at several polls in a row without a single context switch in between gets Windows' top normal priority for
// 450 ms (and its yields stop handing the processor over, which cost it most of a boost: a yield gives a time slice to any ready thread, a lower
// priority one included), then goes back to its band. Healthy runs never starve for that long, so nothing changes for them: it is an escape from
// starvation, not a second scheduler. Under [sched] affinity = strict the boost also widens the thread's affinity to the whole processor pool
// for its length: a higher priority alone does not help a thread pinned to a processor that another thread at the top normal priority (the
// highest band is 15 in the high priority class, the same as the boost) or DPC work holds; any idle processor does. Config: [sched] starvation_guard (default on), [sched] starvation_ms (default 100, time a thread must
// have been ready and unscheduled before it is boosted), [sched] starvation_poll_ms (default 50).
//
// The second half of the file is the core watch, for the threads with a physical core of their own ([sched] solo_core, render_place = spare).
// That core is their only affinity, which keeps them evenly fast, and it was a trap: whatever else took it (a driver's kernel thread) stopped
// the game for as long, with the rest of the CPU idle (GitHub issue #10: freezes of 50 to 185 ms). The watch asks for the state of those few
// threads every 4 ms; one that is ready at two polls without having run gets the rest of the pool until its core is free again.
// Linux has a loop of its own for this (watch_loop): it goes by the time the kernel says the thread waited.
#include <windows.h>

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <algorithm>
#include <bit>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "kernel_internal.h"
#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/gauge.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"

namespace nxrt::kernel {
namespace {

// The parts of the NtQuerySystemInformation(SystemProcessInformation) records that are used (stable since Windows Vista, x64 layout).
struct ThreadRec {
    LARGE_INTEGER kernel_time, user_time, create_time;
    ULONG wait_time;
    PVOID start_address;
    PVOID unique_process, unique_thread;
    LONG priority, base_priority;
    ULONG context_switches, thread_state, wait_reason;
};
static_assert(sizeof(ThreadRec) == 0x50, "SYSTEM_THREAD_INFORMATION");
struct ProcRec {
    ULONG next_entry_offset, number_of_threads;
    uint8_t body[0x100 - 8];       // the rest of SYSTEM_PROCESS_INFORMATION up to the thread array
};
static_assert(sizeof(ProcRec) == 0x100, "SYSTEM_PROCESS_INFORMATION");
constexpr ULONG kStateReady = 1;
constexpr ULONG kStateStandby = 3;
constexpr ULONG kStateDeferredReady = 7;
constexpr int kSystemProcessInformation = 5;
// One record per processor of the group; kernel_time includes the idle, DPC and interrupt times.
struct ProcessorRec {
    LARGE_INTEGER idle_time, kernel_time, user_time, dpc_time, interrupt_time;
    ULONG interrupt_count;
};
static_assert(sizeof(ProcessorRec) == 0x30, "SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION");
constexpr int kSystemProcessorPerformanceInformation = 8;

using NtQuery = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

struct Guard {
    std::mutex m;
    std::condition_variable cv;
    std::thread th;
    bool stop = false;
    std::atomic<uint64_t> boosts{0};
};

Guard& guard() {
    static Guard* g = new Guard;     // never destroyed: a joinable thread must not die with the static
    return *g;
}

struct Seen {
    ULONG switches = 0;
    int ready_polls = 0;
    int boost_polls = 0;
    bool boosted = false;
};
constexpr int kBoostMs = 450;      // a boost lasts this long (rounded up to whole polls)

// CPU time (100 ns units) of every thread of this process and of every other process at one poll: the starvation diagnosis compares the
// poll at which the starved thread was first seen ready with the poll that boosts it, which names who had the processor meanwhile.
struct CpuSnap {
    std::unordered_map<uint32_t, uint64_t> mine;              // host tid -> kernel + user time
    std::unordered_map<uint64_t, uint64_t> procs;             // pid -> kernel + user time (other processes)
    std::unordered_map<uint64_t, std::wstring> names;         // pid -> image name
    std::vector<ProcessorRec> processors;
};

// What the processors of the starved thread's preferred core did meanwhile: time in a DPC or an interrupt is a driver's, and no thread can
// take the processor back from it.
std::string core_use(uint64_t core, const CpuSnap& a, const CpuSnap& b) {
    std::string s;
    char buf[160];
    for (size_t p = 0; p < 64 && p < a.processors.size() && p < b.processors.size(); p++) {
        if (!(core >> p & 1)) continue;
        const ProcessorRec &x = a.processors[p], &y = b.processors[p];
        auto ms = [](const LARGE_INTEGER& u, const LARGE_INTEGER& v) { return static_cast<double>(v.QuadPart - u.QuadPart) / 10000.0; };
        std::snprintf(buf, sizeof buf, "%sprocessor %zu: idle %.0f, programs %.0f, kernel %.0f, of that DPC %.0f and interrupts %.0f", s.empty() ? "" : "; ", p,
                      ms(x.idle_time, y.idle_time), ms(x.user_time, y.user_time), ms(x.kernel_time, y.kernel_time) - ms(x.idle_time, y.idle_time),
                      ms(x.dpc_time, y.dpc_time), ms(x.interrupt_time, y.interrupt_time));
        s += buf;
    }
    return s;
}

// One poll: the CPU times of everything, and this process's own thread records (inside `buf`, valid until its next use).
bool take_snap(NtQuery nt_query, std::vector<uint8_t>& buf, uint32_t pid, CpuSnap& snap, const ThreadRec*& mine, ULONG& nthreads) {
    ULONG need = 0;
    const LONG st = nt_query(kSystemProcessInformation, buf.data(), static_cast<ULONG>(buf.size()), &need);
    if (st < 0) {
        if (need > buf.size()) buf.resize(need + (need >> 3));
        return false;
    }
    mine = nullptr;
    nthreads = 0;
    for (size_t off = 0;;) {
        const ProcRec* p = reinterpret_cast<const ProcRec*>(buf.data() + off);
        // UniqueProcessId sits at offset 0x50 of SYSTEM_PROCESS_INFORMATION on x64; UserTime 0x28, KernelTime 0x30, ImageName 0x38 (buffer at 0x40)
        const uint8_t* rec = buf.data() + off;
        const uint64_t ppid = *reinterpret_cast<const uint64_t*>(rec + 0x50);
        if (ppid == pid) {
            mine = reinterpret_cast<const ThreadRec*>(rec + sizeof(ProcRec));
            nthreads = p->number_of_threads;
        } else {
            snap.procs[ppid] = *reinterpret_cast<const uint64_t*>(rec + 0x28) + *reinterpret_cast<const uint64_t*>(rec + 0x30);
            const USHORT len = *reinterpret_cast<const USHORT*>(rec + 0x38);
            const wchar_t* nm = *reinterpret_cast<const wchar_t* const*>(rec + 0x40);
            if (nm && len) snap.names[ppid].assign(nm, len / sizeof(wchar_t));
        }
        if (!p->next_entry_offset) break;
        off += p->next_entry_offset;
    }
    if (!mine) return false;
    for (ULONG i = 0; i < nthreads; i++)
        snap.mine[static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mine[i].unique_thread))] =
            static_cast<uint64_t>(mine[i].kernel_time.QuadPart) + static_cast<uint64_t>(mine[i].user_time.QuadPart);
    return true;
}

void take_processors(NtQuery nt_query, std::vector<ProcessorRec>& out) {
    out.resize(64);
    ULONG got = 0;
    if (nt_query(kSystemProcessorPerformanceInformation, out.data(), static_cast<ULONG>(out.size() * sizeof(ProcessorRec)), &got) < 0) got = 0;
    out.resize(got / sizeof(ProcessorRec));
}

// The three other processes with the most CPU time between two polls ("System 118, chrome.exe 12").
std::string busiest_processes(const CpuSnap& a, const CpuSnap& b) {
    std::vector<std::pair<uint64_t, uint64_t>> procs;
    for (const auto& [pid, v] : b.procs) {
        auto it = a.procs.find(pid);
        if (it == a.procs.end() || it->second > v) continue;
        if (v - it->second) procs.emplace_back(v - it->second, pid);
    }
    std::sort(procs.begin(), procs.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    std::string other;
    char buf[160];
    for (size_t i = 0; i < procs.size() && i < 3; i++) {
        std::string n;
        auto it = b.names.find(procs[i].second);
        if (it != b.names.end())
            for (wchar_t c : it->second) n += c < 128 ? static_cast<char>(c) : '?';
        if (n.empty()) n = procs[i].second == 0 ? "idle" : "pid " + std::to_string(procs[i].second);
        std::snprintf(buf, sizeof buf, "%s%s %.0f", other.empty() ? "" : ", ", n.c_str(), static_cast<double>(procs[i].first) / 10000.0);
        other += buf;
    }
    return other.empty() ? "none" : other;
}

const char* band_name(int host_prio) {
    switch (host_prio) {
        case THREAD_PRIORITY_TIME_CRITICAL: return "time critical";
        case THREAD_PRIORITY_HIGHEST: return "highest";
        case THREAD_PRIORITY_ABOVE_NORMAL: return "above normal";
        case THREAD_PRIORITY_NORMAL: return "normal";
        case THREAD_PRIORITY_BELOW_NORMAL: return "below normal";
        case THREAD_PRIORITY_LOWEST: return "lowest";
        default: return "?";
    }
}

// One line: the starved thread, its band and console cores, and the busiest threads of this process and the busiest other programs between
// the two snapshots (ms of CPU). A starver of ours shows as a thread with about the whole window; none: another program or the system.
// The thread's host placement when it was found starved (before the boost changed it): affinity, ideal processor, the processor of its last SVC.
std::string placement(const KThread& t) {
    PROCESSOR_NUMBER pn{};
    char ideal[24] = "?";
    if (GetThreadIdealProcessorEx(static_cast<HANDLE>(t.host_handle), &pn)) std::snprintf(ideal, sizeof ideal, "%u:%u", pn.Group, pn.Number);
    char buf[128];
    std::snprintf(buf, sizeof buf, "host affinity 0x%llx, ideal processor %s, last ran on processor %d (at its last SVC)",
                  static_cast<unsigned long long>(t.host_affinity.load(std::memory_order_relaxed)), ideal, t.last_proc.load(std::memory_order_relaxed));
    return buf;
}

void log_starvation(const KThread& t, const std::string& where, uint64_t core, int ready_ms, const CpuSnap& a, const CpuSnap& b, uint64_t boost_no) {
    std::unordered_map<uint32_t, std::string> names;
    for (const ThreadRecord& r : diag_threads()) names[r.host_tid] = r.name;
    std::vector<std::pair<uint64_t, uint32_t>> mine;
    for (const auto& [tid, v] : b.mine) {
        auto it = a.mine.find(tid);
        const uint64_t d = (it != a.mine.end() && it->second <= v) ? v - it->second : 0;
        if (d) mine.emplace_back(d, tid);
    }
    std::sort(mine.begin(), mine.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    std::string busy;
    char buf[160];
    for (size_t i = 0; i < mine.size() && i < 5; i++) {
        auto it = names.find(mine[i].second);
        const std::string n = it != names.end() ? it->second : "host thread " + std::to_string(mine[i].second);
        std::snprintf(buf, sizeof buf, "%s%s %.0f", busy.empty() ? "" : ", ", n.c_str(), static_cast<double>(mine[i].first) / 10000.0);
        busy += buf;
    }
    NXLOG_W("sched", "starved: %s (console cores 0x%llx, band %s; %s) was ready for %d ms without running: boosted for %d ms (boost %llu). CPU ms in that window: "
            "busiest threads of this process: %s; busiest other processes: %s; its core: %s",
            t.name.c_str(), static_cast<unsigned long long>(t.core_mask), band_name(sched_host_priority(t.prio)), where.c_str(), ready_ms, kBoostMs,
            static_cast<unsigned long long>(boost_no), busy.empty() ? "none" : busy.c_str(), busiest_processes(a, b).c_str(),
            core_use(core, a, b).c_str());
}

void loop(Guard* g, int poll_ms, int need_polls) {
    log_set_thread_name("starve-guard");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);        // it must run when everything else is starved
    NtQuery nt_query = reinterpret_cast<NtQuery>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation"));
    if (!nt_query) return;
    std::vector<uint8_t> buf(1 << 20);
    std::unordered_map<uint32_t, Seen> seen;       // by host thread id
    const uint32_t pid = GetCurrentProcessId();
    const int boost_polls = std::max(1, (kBoostMs + poll_ms - 1) / poll_ms);
    std::deque<CpuSnap> hist;                      // the last need_polls snapshots, oldest first
    ULONGLONG last_line = 0;
    uint64_t quiet = 0;                            // boosts not logged since the last line (at most one line per second)
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g->m);
            if (g->cv.wait_for(lk, std::chrono::milliseconds(poll_ms), [g] { return g->stop; })) return;
        }
        const ThreadRec* mine = nullptr;
        ULONG nthreads = 0;
        CpuSnap snap;
        if (!take_snap(nt_query, buf, pid, snap, mine, nthreads)) continue;
        take_processors(nt_query, snap.processors);
        hist.push_back(std::move(snap));
        while (hist.size() > static_cast<size_t>(need_polls)) hist.pop_front();
        std::unordered_map<uint32_t, const ThreadRec*> by_tid;
        for (ULONG i = 0; i < nthreads; i++) by_tid[static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mine[i].unique_thread))] = &mine[i];
        for (const std::shared_ptr<KThread>& t : threads()) {
            if (!t->started || t->exited || !t->host_handle || !t->host_tid) continue;
            auto it = by_tid.find(t->host_tid);
            Seen& s = seen[t->host_tid];
            if (it == by_tid.end()) {
                s = Seen{};
                continue;
            }
            const ThreadRec& r = *it->second;
            const bool ready = r.thread_state == kStateReady || r.thread_state == kStateStandby;
            if (ready && r.context_switches == s.switches) s.ready_polls++;
            else s.ready_polls = ready ? 1 : 0;
            s.switches = r.context_switches;
            HANDLE h = static_cast<HANDLE>(t->host_handle);
            if (s.boosted) {                                    // boosted: keep it for boost_polls polls, then back to its band
                if (++s.boost_polls >= boost_polls) {
                    sched_apply(*t);                            // its band, and under strict its own processor again
                    t->aged = false;
                    s.boosted = false;
                    s.ready_polls = 0;
                }
            } else if (s.ready_polls >= need_polls) {
                const std::string where = placement(*t);
                const SchedInfo si = sched_info();
                PROCESSOR_NUMBER pn{};
                const uint64_t core = GetThreadIdealProcessorEx(h, &pn) && pn.Group == 0 ? phys_core_of(pn.Number) : 0;
                if (si.active && si.pool) {
                    // The pool without the core it waits for: a thread Windows has already assigned to a processor stays there until
                    // that processor lets go, however long a driver holds it, unless its affinity no longer has it.
                    const uint64_t away = (si.pool & ~core) ? (si.pool & ~core) : si.pool;
                    SetThreadAffinityMask(h, static_cast<DWORD_PTR>(away));
                    t->host_affinity.store(away, std::memory_order_relaxed);
                }
                SetThreadPriority(h, THREAD_PRIORITY_TIME_CRITICAL);
                t->aged = true;                                 // its yields keep the processor while it is aged
                s.boosted = true;
                s.boost_polls = 0;
                const uint64_t n = ++g->boosts;
                const ULONGLONG now = GetTickCount64();
                if (now - last_line >= 1000) {          // every boost names its starver, at most one line per second
                    last_line = now;
                    if (quiet) NXLOG_W("sched", "(%llu more starvation boosts since the last line)", static_cast<unsigned long long>(quiet));
                    quiet = 0;
                    log_starvation(*t, where, core, (s.ready_polls - 1) * poll_ms, hist.front(), hist.back(), n);
                } else {
                    ++quiet;
                }
            }
        }
    }
}

// ---- the core watch -----------------------------------------------------------------------------------------------------------------------
constexpr int kThreadSystemThreadInformation = 40;   // NtQueryInformationThread: one ThreadRec
constexpr int kWatchPollMs = 4;
constexpr int kAwayMinMs = 100;                      // away at least this long, then back once the core has been mostly idle for kCalmMs
constexpr int kCalmMs = 50;
constexpr uint64_t kRanShare = 10;                   // under a tenth of the time between two looks counts as not having run

struct Watched {
    HANDLE h = nullptr;            // its own handle: keeps the thread id from being used again
    uint32_t tid = 0;
    uint64_t own = 0, pool = 0;
    std::string name;
    ULONG switches = 0;
    ULONG64 cycles = 0, clock = 0;    // what it had run at the last look, and that look's time, both in the processor's clock
    int ready_polls = 0;
    bool away = false;
    uint64_t away_mask = 0;
    ULONGLONG since = 0, calm_from = 0;
    std::vector<ProcessorRec> calm;   // the processors' times at calm_from
    CpuSnap before;                   // taken when it left, empty: this one is not logged
#ifndef _WIN32
    int fd = -1;                      // its /proc/self/task/<tid>/schedstat: ns it ran, ns it waited for a processor
    uint64_t ran = 0, waited = 0;     // both at the last look
    uint64_t counted = 0;             // of a wait that is still going on, what was counted already
    bool stood = false;               // at the last look it was ready and had not run since the one before
    int64_t score = 0;                // ns of waiting beyond a quarter of the time
    uint64_t idle_from = 0;           // its core's idle time at calm_from
#endif
};

struct Watch {
    std::mutex m;                  // guards `list` and everything in it
    std::vector<Watched> list;
    std::condition_variable cv;
    std::thread th;
    bool stop = false;
    std::atomic<uint64_t> escapes{0};
};

Watch& watch() {
    static Watch* w = new Watch;     // never destroyed, as guard()
    return *w;
}

#ifndef _WIN32
// Linux has no ready state to ask for, and its scheduler hands a processor round in slices of a few ms instead of leaving it to the higher
// priority: a thread whose core is taken goes on at half its speed or less. So the waiting itself is added up (the kernel's own count), and a
// thread that waited for more than a quarter of the time, 4 ms in all, gets the other cores.
// The loop also looks after something Windows does not have: a new thread inherits its creator's affinity. What the render thread or the
// game's own render thread starts (shader builders, the texture workers, a driver's threads) would stay on the core kept for its creator
// alone: two shader builders there took the speed at Ribbi Flats from 90 to 53 fps. Once a second such threads get the processors that
// are not kept.
bool read_schedstat(int fd, uint64_t* ran, uint64_t* waited) {
    char b[96];
    const ssize_t n = ::pread(fd, b, sizeof b - 1, 0);
    if (n <= 0) return false;      // the thread ended
    b[n] = 0;
    unsigned long long x = 0, y = 0;
    if (std::sscanf(b, "%llu %llu", &x, &y) != 2) return false;
    *ran = x;
    *waited = y;
    return true;
}

// The time a thread has run, in ns, to the moment. The first number in schedstat is brought up to date only at the kernel's timer tick on many
// kernels: at 100 ticks a second a thread that runs all the time would seem to stand still at most looks.
uint64_t thread_ran(uint32_t tid, uint64_t otherwise) {
    timespec ts{};
    const clockid_t id = static_cast<clockid_t>((~static_cast<unsigned>(tid) << 3) | 6u);      // the kernel's number for a thread's own CPU clock
    if (::clock_gettime(id, &ts) != 0) return otherwise;
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ull + static_cast<uint64_t>(ts.tv_nsec);
}

bool runnable(uint32_t tid) {
    char b[256];
    std::snprintf(b, sizeof b, "/proc/self/task/%u/stat", tid);
    const int fd = ::open(b, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = ::read(fd, b, sizeof b - 1);
    ::close(fd);
    if (n <= 0) return false;
    b[n] = 0;
    const char* p = std::strrchr(b, ')');
    return p && p[1] == ' ' && p[2] == 'R';
}

// Idle time of the processors in `mask` since the start, in clock ticks.
uint64_t idle_ticks(uint64_t mask) {
    uint64_t sum = 0;
    FILE* f = std::fopen("/proc/stat", "re");
    if (!f) return 0;
    char line[512];
    while (std::fgets(line, sizeof line, f) && !std::strncmp(line, "cpu", 3)) {
        int cpu = -1;
        unsigned long long user = 0, nice = 0, system = 0, idle = 0, io = 0;
        if (std::sscanf(line, "cpu%d %llu %llu %llu %llu %llu", &cpu, &user, &nice, &system, &idle, &io) == 6 && cpu >= 0 && cpu < 64 && (mask >> cpu & 1)) sum += idle + io;
    }
    std::fclose(f);
    return sum;
}

void free_inherited(const std::vector<Watched>& list) {
    uint64_t kept = 0;
    for (const Watched& t : list) kept |= t.own;
    DWORD_PTR proc = 0, sys = 0;
    if (!kept || !GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) return;
    const uint64_t rest = static_cast<uint64_t>(proc) & ~kept & ~sched_info().render_core;     // the render thread gets its core a little later
    if (std::popcount(rest) < 2) return;
    cpu_set_t to;
    CPU_ZERO(&to);
    for (int c = 0; c < 64; ++c)
        if (rest >> c & 1) CPU_SET(c, &to);
    DIR* d = ::opendir("/proc/self/task");
    if (!d) return;
    while (const dirent* e = ::readdir(d)) {
        const int tid = std::atoi(e->d_name);
        cpu_set_t is;
        CPU_ZERO(&is);
        if (tid <= 0 || ::sched_getaffinity(tid, sizeof is, &is) != 0) continue;
        uint64_t m = 0;
        for (int c = 0; c < 64; ++c)
            if (CPU_ISSET(c, &is)) m |= 1ull << c;
        if (!m || (m & ~kept)) continue;
        bool its_own = false;
        for (const Watched& t : list) its_own |= t.tid == static_cast<uint32_t>(tid);
        if (!its_own) ::sched_setaffinity(tid, sizeof to, &to);
    }
    ::closedir(d);
}

void watch_loop(Watch* w, bool escape) {
    log_set_thread_name("core-watch");
    const long hz = std::max(1L, ::sysconf(_SC_CLK_TCK));
    ULONGLONG last_line = 0, last_sweep = 0;
    int lines = 0;
    auto before = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(w->m);
    for (;;) {
        if (w->cv.wait_for(lk, std::chrono::milliseconds(escape ? kWatchPollMs : 250), [w] { return w->stop; })) return;
        const ULONGLONG now = GetTickCount64();
        const auto at = std::chrono::steady_clock::now();
        const int64_t passed = std::chrono::duration_cast<std::chrono::nanoseconds>(at - before).count();
        before = at;
        for (size_t i = 0; i < w->list.size();) {
            Watched& t = w->list[i];
            uint64_t ran = 0, waited = 0;
            if (t.fd < 0 || !read_schedstat(t.fd, &ran, &waited)) {
                if (t.fd >= 0 || ::access(("/proc/self/task/" + std::to_string(t.tid)).c_str(), F_OK) != 0) {     // it ended
                    CloseHandle(t.h);
                    if (t.fd >= 0) ::close(t.fd);
                    w->list.erase(w->list.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                ++i;       // a kernel without these counters: no escapes
                continue;
            }
            ++i;
            if (!escape) continue;
            ran = thread_ran(t.tid, ran);
            uint64_t wait = waited - t.waited;
            const uint64_t known = std::min(wait, t.counted);
            wait -= known;
            t.counted = wait || known ? 0 : t.counted;
            const bool stood = !wait && ran == t.ran && t.ran && runnable(t.tid);
            if (stood && t.stood) {      // still waiting: the kernel adds it up only when it runs again. At one look alone it may have slept until now
                wait = static_cast<uint64_t>(passed);
                t.counted += wait;
            }
            t.stood = stood;
            const bool first = !t.ran;
            t.ran = ran;
            t.waited = waited;
            if (!t.away) {
                t.score = first ? 0 : std::max<int64_t>(0, t.score + static_cast<int64_t>(wait) - passed / 4);
                if (t.score < 4'000'000) continue;
                uint64_t others = 0;
                for (const Watched& o : w->list) others |= o.own;
                t.away_mask = (t.pool & ~others) ? (t.pool & ~others) : (t.pool & ~t.own);
                if (!t.away_mask) continue;
                SetThreadAffinityMask(t.h, static_cast<DWORD_PTR>(t.away_mask));
                t.away = true;
                t.score = 0;
                t.since = t.calm_from = now;
                t.idle_from = idle_ticks(t.own);
                ++w->escapes;
                continue;
            }
            if (now - t.calm_from < static_cast<ULONGLONG>(kAwayMinMs)) continue;
            const uint64_t idle = idle_ticks(t.own);
            const double idle_ms = static_cast<double>(idle - t.idle_from) * 1000.0 / static_cast<double>(hz);
            const bool calm = idle_ms >= 0.6 * std::popcount(t.own) * static_cast<double>(now - t.calm_from);
            t.idle_from = idle;
            t.calm_from = now;
            if (!calm) continue;
            SetThreadAffinityMask(t.h, static_cast<DWORD_PTR>(t.own));
            t.away = false;
            if (now - last_line < (lines < 60 ? 1000u : 60000u)) continue;
            last_line = now;
            ++lines;
            NXLOG_W("sched", "%s waited for its own core, which something else held: it ran on the other cores for %llu ms (%llu times so far)", t.name.c_str(),
                    static_cast<unsigned long long>(now - t.since), static_cast<unsigned long long>(w->escapes.load()));
        }
        if (now - last_sweep >= 1000) {
            last_sweep = now;
            free_inherited(w->list);
        }
    }
}
#else
void watch_loop(Watch* w) {
    log_set_thread_name("core-watch");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    const auto nt_query = reinterpret_cast<NtQuery>(GetProcAddress(ntdll, "NtQuerySystemInformation"));
    using NtQueryThread = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    const auto nt_thread = reinterpret_cast<NtQueryThread>(GetProcAddress(ntdll, "NtQueryInformationThread"));
    if (!nt_query || !nt_thread) return;
    std::vector<uint8_t> buf(1 << 20);
    const uint32_t pid = GetCurrentProcessId();
    ULONGLONG last_line = 0;
    int lines = 0;                 // a line a second at most, after 60 of them one a minute
    const ThreadRec* recs = nullptr;
    ULONG nrecs = 0;
    std::unique_lock<std::mutex> lk(w->m);
    for (;;) {
        if (w->cv.wait_for(lk, std::chrono::milliseconds(kWatchPollMs), [w] { return w->stop; })) return;
        const ULONGLONG now = GetTickCount64();
        for (size_t i = 0; i < w->list.size();) {
            Watched& t = w->list[i];
            ThreadRec r{};
            if (nt_thread(t.h, kThreadSystemThreadInformation, &r, sizeof r, nullptr) < 0 || WaitForSingleObject(t.h, 0) == WAIT_OBJECT_0) {
                CloseHandle(t.h);     // it ended
                w->list.erase(w->list.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
            if (!t.away) {
                const bool ready = r.thread_state == kStateReady || r.thread_state == kStateStandby || r.thread_state == kStateDeferredReady;
                // Whether it ran since the last look. The count of context switches alone does not say so: on some PCs it goes up every 2 ms
                // for a thread that waits and gets no work done (seen on Windows 11 26300 with a core held for 400 ms).
                ULONG64 cycles = 0;
                const bool have = QueryThreadCycleTime(t.h, &cycles) && cycles && t.cycles;
                const ULONG64 clock = __rdtsc();
                const bool stood = r.context_switches == t.switches || (have && (cycles - t.cycles) * kRanShare < clock - t.clock);
                t.ready_polls = !ready ? 0 : stood ? t.ready_polls + 1 : 1;
                t.switches = r.context_switches;
                t.cycles = cycles;
                t.clock = clock;
                if (t.ready_polls < 2) continue;
                uint64_t others = 0;
                for (const Watched& o : w->list) others |= o.own;
                t.away_mask = (t.pool & ~others) ? (t.pool & ~others) : (t.pool & ~t.own);
                if (!t.away_mask) continue;
                SetThreadAffinityMask(t.h, static_cast<DWORD_PTR>(t.away_mask));
                t.away = true;
                t.ready_polls = 0;
                t.since = t.calm_from = now;
                take_processors(nt_query, t.calm);
                ++w->escapes;
                t.before = CpuSnap{};
                if (now - last_line >= (lines < 60 ? 1000u : 60000u) && take_snap(nt_query, buf, pid, t.before, recs, nrecs)) t.before.processors = t.calm;
                continue;
            }
            if (now - t.calm_from < static_cast<ULONGLONG>(kCalmMs)) continue;
            std::vector<ProcessorRec> p;
            take_processors(nt_query, p);
            double idle = 0;
            int n = 0;
            for (size_t c = 0; c < 64 && c < p.size() && c < t.calm.size(); c++)
                if (t.own >> c & 1) idle += static_cast<double>(p[c].idle_time.QuadPart - t.calm[c].idle_time.QuadPart) / 10000.0, n++;
            const bool calm = n && idle >= 0.6 * n * static_cast<double>(now - t.calm_from);
            t.calm = p;
            t.calm_from = now;
            if (!calm || now - t.since < static_cast<ULONGLONG>(kAwayMinMs)) continue;
            SetThreadAffinityMask(t.h, static_cast<DWORD_PTR>(t.own));
            t.away = false;
            if (t.before.processors.empty()) continue;
            CpuSnap after;
            if (!take_snap(nt_query, buf, pid, after, recs, nrecs)) continue;
            after.processors = std::move(p);
            last_line = now;
            ++lines;
            NXLOG_W("sched", "%s waited for its own core, which something else held: it ran on the other cores for %llu ms (%llu times so far). CPU ms meanwhile: %s; "
                    "busiest other processes: %s", t.name.c_str(), static_cast<unsigned long long>(now - t.since), static_cast<unsigned long long>(w->escapes.load()),
                    core_use(t.own, t.before, after).c_str(), busiest_processes(t.before, after).c_str());
        }
    }
}
#endif

void watch_stop() {
    Watch& w = watch();
    {
        std::lock_guard<std::mutex> lk(w.m);
        if (!w.th.joinable()) return;
        w.stop = true;
    }
    w.cv.notify_all();
    w.th.join();
    for (Watched& t : w.list) {
        CloseHandle(t.h);
#ifndef _WIN32
        if (t.fd >= 0) ::close(t.fd);
#endif
    }
    w.list.clear();
}

}  // namespace

uint64_t core_watch_mask(uint32_t host_tid, uint64_t own, uint64_t pool, const std::string& name) {
    static const bool on = config_get_bool("sched", "core_escape", true);
#ifdef _WIN32
    if (!on || !own || !(pool & ~own)) return own;
#else
    if (!own || !(pool & ~own)) return own;      // switched off, the loop still frees the threads that inherited the core
#endif
    Watch& w = watch();
    std::lock_guard<std::mutex> lk(w.m);
    for (const Watched& t : w.list)
        if (t.tid == host_tid) return t.away ? t.away_mask : t.own;
    Watched t;
    t.h = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION | SYNCHRONIZE, FALSE, host_tid);
    if (!t.h) return own;
    t.tid = host_tid;
    t.own = own;
    t.pool = pool;
    t.name = name;
#ifndef _WIN32
    t.fd = ::open(("/proc/self/task/" + std::to_string(host_tid) + "/schedstat").c_str(), O_RDONLY | O_CLOEXEC);
#endif
    w.list.push_back(std::move(t));
    if (!w.th.joinable()) {
        w.stop = false;
#ifdef _WIN32
        w.th = std::thread(watch_loop, &w);
#else
        w.th = std::thread(watch_loop, &w, on);
#endif
    }
    uint64_t others = 0;                       // the watch itself stays off the cores it watches
    for (const Watched& o : w.list) others |= o.own;
#ifdef _WIN32
    if (pool & ~others) SetThreadAffinityMask(w.th.native_handle(), static_cast<DWORD_PTR>(pool & ~others));
#else
    if (pool & ~others) {
        cpu_set_t set;
        CPU_ZERO(&set);
        for (int c = 0; c < 64 && c < CPU_SETSIZE; ++c)
            if ((pool & ~others) & (1ull << c)) CPU_SET(c, &set);
        pthread_setaffinity_np(w.th.native_handle(), sizeof set, &set);
    }
#endif
    return own;
}

void core_watch_drop(uint32_t host_tid) {
    Watch& w = watch();
    std::lock_guard<std::mutex> lk(w.m);
    for (size_t i = 0; i < w.list.size(); i++)
        if (w.list[i].tid == host_tid) {
            CloseHandle(w.list[i].h);
#ifndef _WIN32
            if (w.list[i].fd >= 0) ::close(w.list[i].fd);
#endif
            w.list.erase(w.list.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
}

uint64_t core_escapes() { return watch().escapes.load(); }

void starvation_guard_start() {
    if (!config_get_bool("sched", "starvation_guard", true)) {
        NXLOG_I("sched", "[sched] starvation_guard = 0: guest threads the host leaves ready are not aged");
        return;
    }
    Guard& g = guard();
    std::lock_guard<std::mutex> lk(g.m);
    if (g.th.joinable()) return;
    // A thread counts as starved when it was ready at `need` polls in a row with no context switch in between: proven ready for (need - 1)
    // polls. The old 150 ms poll with two polls let a starved game thread sit 150..300 ms (the ~230 ms hitches of the p1 soak line up with
    // boosts of main and guest-89); a 50 ms poll and 100 ms catch it after 100..150 ms.
    const int ms = static_cast<int>(std::max<int64_t>(1, config_get_int("sched", "starvation_ms", 100)));
    const int poll = static_cast<int>(std::clamp<int64_t>(config_get_int("sched", "starvation_poll_ms", 50), 10, 1000));
    const int need = (ms + poll - 1) / poll + 1;
    g.stop = false;
    g.th = std::thread(loop, &g, poll, need);
    NXLOG_I("sched", "starvation guard on: a guest thread ready for %d ms without running (polled every %d ms) is boosted to top priority on the whole processor pool for %d ms (debug note 422)",
            (need - 1) * poll, poll, kBoostMs);
}

void starvation_guard_stop() {
    watch_stop();
    Guard& g = guard();
    {
        std::lock_guard<std::mutex> lk(g.m);
        if (!g.th.joinable()) return;
        g.stop = true;
    }
    g.cv.notify_all();
    g.th.join();
}

uint64_t starvation_boosts() { return guard().boosts.load(); }

namespace {
// Gauge (include/nxrt/gauge.h). The guard object is never destroyed (see guard()), so the callback stays valid through exit.
const bool g_gauge_boosts_registered = [] {
    nxrt::gauge_register("kernel.starvation_boosts", [] { return static_cast<int64_t>(starvation_boosts()); });
    nxrt::hitch_add_counter("starvation_boosts", []() -> uint64_t { return starvation_boosts(); });   // the hitch line: a slow frame that ended with a boost
    nxrt::hitch_add_counter("core_escapes", []() -> uint64_t { return core_escapes(); });
    return true;
}();
}  // namespace

}  // namespace nxrt::kernel
