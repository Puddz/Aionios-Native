// SPDX-License-Identifier: GPL-3.0-or-later
// Page write tracking by page protection (include/nxrt/write_watch.h). Four bitmaps per region, one bit per 4 KiB page:
//   prot    the page is read-only because of us (set by arm, cleared by whoever makes it writable again)
//   valid   armed and not written since (the owner's copy of the page is current)
//   written the CPU wrote it since the owner last asked (take_written)
//   ban     never arm (another view of the page exists)
// The fault handler and before_os_write may run on any thread at any time; they only use atomics, VirtualProtect and the region's
// slim reader/writer lock: whoever makes pages writable holds it shared, arm() and region_destroy() hold it exclusive, so a page's bit
// and its protection change together as seen by everybody else (no page ends up read-only without its bit, or armed and writable). Regions are
// published in a fixed table; a reader counts itself in g_busy while it looks at a region, and region_destroy waits for that count to
// drop after taking the region out of the table.
#include "nxrt/write_watch.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <execution>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include <unordered_map>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/ftrace.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::mem::ww {

struct Region {
    uint64_t base = 0;          // address of page 0
    uint64_t npages = 0;
    uint64_t nwords = 0;
    std::unique_ptr<std::atomic<uint64_t>[]> prot, valid, written, ban;
    std::unique_ptr<std::atomic<uint64_t>[]> guard;     // PAGE_NOACCESS because of guard() (a subset of prot)
    int slot = -1;
    SRWLOCK lock = SRWLOCK_INIT;
    std::unique_ptr<std::atomic<uint16_t>[]> releasing;   // per page: releasers that saw it armed and have not finished its VirtualProtect (release_page)
    uint64_t armed_lo = UINT64_MAX;   // conservative word range [armed_lo, armed_hi] containing all armed bits (protected by ExclusiveLock)
    uint64_t armed_hi = 0;
    bool vamm = false;
    bool protect = false;   // VAMM pages mapped onto a dma-buf: track by page protection instead of the shadow snapshot
    // Protected VAMM only: written-word summary (one bit per word of the written bitmap) so capture_poll
    // only visits words that received writes.
    std::unique_ptr<std::atomic<uint64_t>[]> wdirty;
    uint64_t nwdirty = 0;
    // Protected VAMM only, [memory] busy_pages (protected by ExclusiveLock): in which poll a page was last found written, or how long it stays
    // writable, and in how many polls in a row that happened (kBusy: it stays writable).
    std::unique_ptr<uint32_t[]> seen;
    std::unique_ptr<uint8_t[]> row;
    uint32_t polls = 0;
    std::atomic<uint64_t> losses{0};      // valid_losses(): raised after valid bits went, never before
    void lost() { losses.fetch_add(1, std::memory_order_acq_rel); }
};

struct SharedLock {
    explicit SharedLock(Region* r) : r_(r) { AcquireSRWLockShared(&r_->lock); }
    ~SharedLock() { ReleaseSRWLockShared(&r_->lock); }
    Region* r_;
};
struct ExclusiveLock {
    explicit ExclusiveLock(Region* r) : r_(r) { AcquireSRWLockExclusive(&r_->lock); }
    ~ExclusiveLock() { ReleaseSRWLockExclusive(&r_->lock); }
    Region* r_;
};

namespace {

constexpr const char* kTag = "mem.ww";
constexpr int kSlots = 512;
std::atomic<Region*> g_slots[kSlots];
std::atomic<int> g_hi{0};              // slots [0, g_hi) may be in use
std::atomic<int> g_busy{0};            // fault handlers and os-write calls looking at the table
std::atomic<int> g_live{0};
std::atomic<uint64_t> g_faults{0};
std::atomic<uint64_t> g_waits{0};      // rounds a fault waited for another releaser (statistics, tests)
std::atomic<uint64_t> g_guard_faults{0};   // accesses that hit a guarded page
std::atomic<GuardHandler> g_guard_fn{nullptr};
std::mutex g_mu;                       // create / destroy
PVOID g_veh = nullptr;

// Operating-system writes in progress (OsWriteScope): arm() leaves these ranges alone, so a page cannot become read-only between the
// release in before_os_write and the end of the ReadFile that fills it. When every slot is taken, g_os_overflow stops all arming.
constexpr int kOsSlots = 32;
struct OsRange { std::atomic<uint64_t> lo{0}, hi{0}; };
OsRange g_os[kOsSlots];
std::atomic<int> g_os_overflow{0};

bool os_write_overlaps(uint64_t lo, uint64_t hi) {
    if (g_os_overflow.load(std::memory_order_seq_cst)) return true;
    for (OsRange& o : g_os) {
        const uint64_t h = o.hi.load(std::memory_order_seq_cst);
        if (h && o.lo.load(std::memory_order_seq_cst) < hi && lo < h) return true;
    }
    return false;
}

uint64_t bit(uint64_t page) { return uint64_t{1} << (page & 63); }

bool test(const std::atomic<uint64_t>* bm, uint64_t page) { return (bm[page >> 6].load(std::memory_order_acquire) & bit(page)) != 0; }

// Sets or clears the bits of pages [first, first + count) word by word.
void set_bits(std::atomic<uint64_t>* bm, uint64_t first, uint64_t count, bool on) {
    uint64_t p = first;
    const uint64_t end = first + count;
    while (p < end) {
        const uint64_t w = p >> 6;
        const uint64_t lo = p & 63;
        const uint64_t hi = std::min<uint64_t>(64, lo + (end - p));
        const uint64_t mask = (hi - lo == 64) ? ~uint64_t{0} : (((uint64_t{1} << (hi - lo)) - 1) << lo);
        if (on) bm[w].fetch_or(mask, std::memory_order_acq_rel);
        else bm[w].fetch_and(~mask, std::memory_order_acq_rel);
        p += hi - lo;
    }
}

bool all_set(const std::atomic<uint64_t>* bm, uint64_t first, uint64_t count) {
    if (!count) return true;
    const uint64_t end = first + count;
    const uint64_t w0 = first >> 6, w1 = (end - 1) >> 6;
    if (w0 == w1) {
        const uint64_t lo = first & 63;
        const uint64_t mask = (count == 64) ? ~uint64_t{0} : (((uint64_t{1} << count) - 1) << lo);
        return (bm[w0].load(std::memory_order_acquire) & mask) == mask;
    }
    uint64_t p = first;
    while (p < end) {
        const uint64_t w = p >> 6;
        const uint64_t lo = p & 63;
        const uint64_t hi = std::min<uint64_t>(64, lo + (end - p));
        const uint64_t mask = (hi - lo == 64) ? ~uint64_t{0} : (((uint64_t{1} << (hi - lo)) - 1) << lo);
        if ((bm[w].load(std::memory_order_acquire) & mask) != mask) return false;
        p += hi - lo;
    }
    return true;
}

bool any_set(const std::atomic<uint64_t>* bm, uint64_t first, uint64_t count) {
    uint64_t p = first;
    const uint64_t end = first + count;
    while (p < end) {
        const uint64_t w = p >> 6;
        const uint64_t lo = p & 63;
        const uint64_t hi = std::min<uint64_t>(64, lo + (end - p));
        const uint64_t mask = (hi - lo == 64) ? ~uint64_t{0} : (((uint64_t{1} << (hi - lo)) - 1) << lo);
        if (bm[w].load(std::memory_order_acquire) & mask) return true;
        p += hi - lo;
    }
    return false;
}

DWORD page_protect(uint64_t addr) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof mbi) != sizeof mbi) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    return mbi.Protect;
}

// Records a CPU write of page pg. Caller holds the region lock (shared or exclusive). Protected VAMM regions also mark
// the word in wdirty so capture_poll only looks at words that received writes.
void mark_written(Region* r, uint64_t pg) {
    const uint64_t b = bit(pg), w = pg >> 6;
    const uint64_t old = r->written[w].fetch_or(b, std::memory_order_acq_rel);
    if (r->wdirty && !(old & b)) r->wdirty[w >> 6].fetch_or(uint64_t{1} << (w & 63), std::memory_order_acq_rel);
}

// One page of a region becomes writable and counts as written. True when the page is ours to handle (the faulting write may retry).
// The caller holds the region's lock shared.
bool release_page(Region* r, uint64_t page) {
    const uint64_t b = bit(page);
    const uint64_t w = page >> 6;
    // Announce the release before the bit goes: whoever finds the bit already clear can then tell "somebody is making this page writable"
    // (the count is up from before the bit went until after the VirtualProtect) from "nobody is": a foreign read-only page.
    std::atomic<uint16_t>& rel = r->releasing[page];
    const bool armed = (r->prot[w].load(std::memory_order_acquire) & b) != 0;
    if (armed) rel.fetch_add(1, std::memory_order_seq_cst);
    const uint64_t old = r->prot[w].fetch_and(~b, std::memory_order_acq_rel);
    if (!r->vamm || !r->protect) {
        // A protected VAMM page stays valid: its copy still holds the bytes of the last submit capture and is updated by the
        // next capture_poll that reports this write (the same contract as GetWriteWatch pages). Bindings of the frame already
        // in flight must keep reading the older copy, not be re-filled from the pool while the CPU writes the next frame.
        r->valid[w].fetch_and(~b, std::memory_order_acq_rel);
        r->lost();
    }
    mark_written(r, page);
    const uint64_t addr = r->base + page * kPage;
    if (r->vamm && !r->protect) {   // write-watched pages are never read-only: nothing to undo
        if (armed) rel.fetch_sub(1, std::memory_order_seq_cst);
        return (old & b) != 0;
    }
    if (old & b) {
        bool ok = true;
        DWORD was = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(addr), kPage, PAGE_READWRITE, &was)) {
            ok = false;
        } else if ((was & 0xff) != PAGE_READONLY) {    // somebody else set this protection: give it back and let the fault through
            DWORD tmp = 0;
            VirtualProtect(reinterpret_cast<void*>(addr), kPage, was, &tmp);
            ok = false;
        }
        rel.fetch_sub(1, std::memory_order_seq_cst);
        return ok;
    }
    if (armed) rel.fetch_sub(1, std::memory_order_seq_cst);   // lost the race for the bit: not a releaser (and must not make others wait for it)
    // Not armed (any more): another releaser (also holding the lock shared) may be making it writable right now. Wait for it only while
    // such a release is in progress; with none, a read-only page is somebody else's and the fault goes on at once. The count is read before
    // the protection: a releaser that cleared the bit before our fetch_and has counted itself in before that, so a zero count means every
    // such release has finished and its effect is visible in the protection we read next.
    // The wait has no round limit: a releaser that is counted in will finish (it only has its VirtualProtect left), but it may be descheduled
    // for a long time on a busy machine, and giving up early would pass a fault on that is ours (seen as an unhandled access violation).
    for (int i = 0;; ++i) {
        const uint16_t busy = rel.load(std::memory_order_seq_cst);
        const DWORD pr = page_protect(addr) & 0xff;
        if (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE) return true;
        if (pr != PAGE_READONLY || busy == 0) return false;
        g_waits.fetch_add(1, std::memory_order_relaxed);
        if (i < 50) YieldProcessor();
        else if (i < 1000) Sleep(0);
        else Sleep(1);
    }
}

// [diag] ww_stats (env NXRT_DIAG_WW_STATS=1): faults per region and per 64 KiB block, the 10 busiest blocks logged every 10 s.
std::mutex g_fs_lock;
std::map<std::pair<uint64_t, uint64_t>, uint64_t> g_fs_blocks;   // (region base, 64 KiB block address) -> faults
std::unordered_map<uint64_t, uint64_t> g_fs_regions;     // region base -> faults
ULONGLONG g_fs_since = 0;
void fault_stat(const Region* r, uint64_t addr) {
    static const bool on = config_get_bool("diag", "ww_stats", false);
    if (!on) return;
    std::lock_guard<std::mutex> lk(g_fs_lock);
    g_fs_blocks[{r->base, addr & ~0xffffull}]++;
    g_fs_regions[r->base]++;
    const ULONGLONG now = GetTickCount64();
    if (!g_fs_since) g_fs_since = now;
    if (now - g_fs_since < 10000) return;
    const double secs = static_cast<double>(now - g_fs_since) / 1000.0;
    std::vector<std::pair<std::pair<uint64_t, uint64_t>, uint64_t>> v(g_fs_blocks.begin(), g_fs_blocks.end());
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& [base, n] : g_fs_regions) NXLOG_I("ww", "faults over %.1f s: region %llx: %.0f/s", secs, static_cast<unsigned long long>(base), n / secs);
    for (size_t i = 0; i < v.size() && i < 10; ++i)
        NXLOG_I("ww", "  region %llx block %llx: %.0f faults/s", static_cast<unsigned long long>(v[i].first.first), static_cast<unsigned long long>(v[i].first.second),
                v[i].second / secs);
    g_fs_blocks.clear();
    g_fs_regions.clear();
    g_fs_since = now;
}

// The guarded pages among [first, first + count) become read-only (armed) again. The caller holds the region's lock exclusive.
void unguard_locked(Region* r, uint64_t first, uint64_t count) {
    for (uint64_t p = first; p < first + count;) {
        if (!test(r->guard.get(), p)) { ++p; continue; }
        uint64_t q = p;
        while (q < first + count && test(r->guard.get(), q)) ++q;
        // protection first, then the bit: a fault that finds the bit clear must find the page accessible (the read path takes no lock)
        DWORD was = 0;
        VirtualProtect(reinterpret_cast<void*>(r->base + p * kPage), static_cast<SIZE_T>((q - p) * kPage), PAGE_READONLY, &was);
        set_bits(r->guard.get(), p, q - p, false);
        p = q;
    }
}

bool guarded_at(uint64_t addr) {
    bool any = false;
    g_busy.fetch_add(1, std::memory_order_seq_cst);
    const int hi = g_hi.load(std::memory_order_seq_cst);
    for (int i = 0; i < hi && !any; ++i) {
        Region* r = g_slots[i].load(std::memory_order_seq_cst);
        if (!r || addr < r->base || addr >= r->base + r->npages * kPage) continue;
        any = test(r->guard.get(), (addr - r->base) / kPage);
    }
    g_busy.fetch_sub(1, std::memory_order_seq_cst);
    return any;
}

void drop_guard(uint64_t addr, uint64_t size);   // below

#ifndef _WIN32
// [nvn] small_cpu_assist (off unless the player asks for it). A thread whose writes faulted on four pages in a row is most likely filling a
// buffer: the rest of that 64 KiB block becomes writable at once, as written pages, so its next up to 15 faults do not happen. Pages
// the thread then does not write are copied for nothing, which is the price. Called after the fault itself was handled, with no lock
// held. prepare_vamm_write changes the block's rest as a whole or not at all, so no page can be writable and still count as watched.
// The idea is Cobesz's (https://github.com/Cobesz, #92); this way of releasing the pages is our own.
void release_ahead(uint64_t addr) {
    static const bool on = nxrt::config_get_bool("nvn", "small_cpu_assist", false);
    if (!on) return;
    static thread_local uint64_t last = 0;
    static thread_local unsigned row = 0;
    const uint64_t page = addr & ~(kPage - 1);
    row = page == last + kPage ? row + 1 : 1;
    last = page;
    if (row < 4) return;
    const uint64_t next = page + kPage, end = (page | 0xffff) + 1;
    if (next >= end) return;
    prepare_vamm_write(next, end - next);
    last = end - kPage;      // the next block's first page goes on with the row
}
#endif

LONG CALLBACK on_fault(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD* rec = ep->ExceptionRecord;
    if (rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    const ULONG_PTR kind = rec->ExceptionInformation[0];     // 0 read, 1 write, 8 execute
    if (kind != 0 && kind != 1) return EXCEPTION_CONTINUE_SEARCH;
    if (g_live.load(std::memory_order_acquire) == 0) return EXCEPTION_CONTINUE_SEARCH;
    const uint64_t addr = static_cast<uint64_t>(rec->ExceptionInformation[1]);
    nxrt::HitchTimer ht(nxrt::kHpFaults);      // the hitch line: time in this handler (a wait for arm's exclusive lock included)
    // A guarded page (read or write): the owner makes it current first (outside every lock: it may wait for the GPU). A write then faults
    // again on the read-only page and is tracked as usual.
    if (guarded_at(addr)) {
        g_guard_faults.fetch_add(1, std::memory_order_relaxed);
        if (GuardHandler fn = g_guard_fn.load(std::memory_order_acquire)) fn(addr & ~(kPage - 1));
        drop_guard(addr & ~(kPage - 1), kPage);   // still guarded (no handler, or it found nothing): read-only again, as it is
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (kind != 1) {
        // a guard dropped by another thread since the access: the page is readable again, let the read retry
        const DWORD pr = page_protect(addr) & 0xff;
        if (pr == PAGE_READONLY || pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READ || pr == PAGE_EXECUTE_READWRITE) {
            bool in_region = false;
            const int hi0 = g_hi.load(std::memory_order_seq_cst);
            for (int i = 0; i < hi0 && !in_region; ++i) {
                Region* r = g_slots[i].load(std::memory_order_seq_cst);
                in_region = r && addr >= r->base && addr < r->base + r->npages * kPage;
            }
            if (in_region) return EXCEPTION_CONTINUE_EXECUTION;
        }
        if (pr == PAGE_NOACCESS && guarded_at(addr)) {    // dropped and guarded again since the check above
            g_guard_faults.fetch_add(1, std::memory_order_relaxed);
            if (GuardHandler fn = g_guard_fn.load(std::memory_order_acquire)) fn(addr & ~(kPage - 1));
            drop_guard(addr & ~(kPage - 1), kPage);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    bool ours = false, guarded_now = false;
    g_busy.fetch_add(1, std::memory_order_seq_cst);
    const int hi = g_hi.load(std::memory_order_seq_cst);
    // Pass 0 releases the page in the regions that armed it (usually one). Only when none did (another thread released it meanwhile) does
    // pass 1 ask release_page's slow path in every region: a VirtualQuery over the heap view (milliseconds), which the whole-heap texture
    // region paid for every fault on a pool copy's page, under its shared lock (notes/pacing.md).
    for (int pass = 0; pass < 2 && !ours && !guarded_now; ++pass) {
        for (int i = 0; i < hi; ++i) {
            Region* r = g_slots[i].load(std::memory_order_seq_cst);
            if (!r || addr < r->base || addr >= r->base + r->npages * kPage) continue;
            SharedLock lk(r);
            const uint64_t pg = (addr - r->base) / kPage;
            // guard() (exclusive lock) may have guarded the page since guarded_at above: under the shared lock the bit is final. Releasing a
            // guarded page cleared its armed bit and left it no-access with nobody to claim the fault (a crash in Dagsion, notes/pacing.md).
            if (test(r->guard.get(), pg)) { guarded_now = true; continue; }
            if (pass == 0 && !test(r->prot.get(), pg)) continue;
            const bool mine = release_page(r, pg);
            if (mine) fault_stat(r, addr);
            ours |= mine;
        }
    }
    if (guarded_now) {     // the guard fault as above; the write then faults again on the armed page and is released as usual
        g_busy.fetch_sub(1, std::memory_order_seq_cst);
        g_guard_faults.fetch_add(1, std::memory_order_relaxed);
        if (GuardHandler fn = g_guard_fn.load(std::memory_order_acquire)) fn(addr & ~(kPage - 1));
        drop_guard(addr & ~(kPage - 1), kPage);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (!ours) {   // a write fault in a tracked region that no region claims: what each one holds for the page (the crash report follows)
        const DWORD pr = page_protect(addr);
        for (int i = 0; i < hi; ++i) {
            Region* r = g_slots[i].load(std::memory_order_seq_cst);
            if (!r || addr < r->base || addr >= r->base + r->npages * kPage) continue;
            const uint64_t pg = (addr - r->base) / kPage;
            NXLOG_E(kTag, "unclaimed write fault at %llx (protection %lx): region %llx (+%llu pages) prot %d valid %d guard %d ban %d releasing %d",
                    static_cast<unsigned long long>(addr), static_cast<unsigned long>(pr), static_cast<unsigned long long>(r->base),
                    static_cast<unsigned long long>(r->npages), test(r->prot.get(), pg), test(r->valid.get(), pg), test(r->guard.get(), pg),
                    test(r->ban.get(), pg), static_cast<int>(r->releasing[pg].load()));
        }
    }
    g_busy.fetch_sub(1, std::memory_order_seq_cst);
    if (!ours) return EXCEPTION_CONTINUE_SEARCH;
    g_faults.fetch_add(1, std::memory_order_relaxed);
#ifndef _WIN32
    release_ahead(addr);
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Calls fn(region, first page, count) for the part of [addr, addr + size) inside every published region.
template <class Fn>
void for_regions(uint64_t addr, uint64_t size, Fn&& fn) {
    if (g_live.load(std::memory_order_acquire) == 0 || size == 0) return;
    g_busy.fetch_add(1, std::memory_order_seq_cst);
    const int hi = g_hi.load(std::memory_order_seq_cst);
    for (int i = 0; i < hi; ++i) {
        Region* r = g_slots[i].load(std::memory_order_seq_cst);
        if (!r) continue;
        const uint64_t lo = std::max(addr, r->base), end = std::min(addr + size, r->base + r->npages * kPage);
        if (lo >= end) continue;
        const uint64_t first = (lo - r->base) / kPage, last = (end - 1 - r->base) / kPage;
        SharedLock lk(r);
        fn(r, first, last - first + 1);
    }
    g_busy.fetch_sub(1, std::memory_order_seq_cst);
}

void drop_guard(uint64_t addr, uint64_t size) {
    if (g_live.load(std::memory_order_acquire) == 0 || size == 0) return;
    g_busy.fetch_add(1, std::memory_order_seq_cst);
    const int hi = g_hi.load(std::memory_order_seq_cst);
    for (int i = 0; i < hi; ++i) {
        Region* r = g_slots[i].load(std::memory_order_seq_cst);
        if (!r) continue;
        const uint64_t lo = std::max(addr, r->base), end = std::min(addr + size, r->base + r->npages * kPage);
        if (lo >= end) continue;
        const uint64_t first = (lo - r->base) / kPage, last = (end - 1 - r->base) / kPage;
        if (!any_set(r->guard.get(), first, last - first + 1)) continue;
        ExclusiveLock lk(r);
        unguard_locked(r, first, last - first + 1);
    }
    g_busy.fetch_sub(1, std::memory_order_seq_cst);
}

struct Gauges {
    Gauges() {
        nxrt::gauge_register("mem.ww.faults", [] { return static_cast<int64_t>(g_faults.load(std::memory_order_relaxed)); });
        nxrt::gauge_register("mem.ww.regions", [] { return static_cast<int64_t>(g_live.load(std::memory_order_relaxed)); });
    }
    ~Gauges() {
        nxrt::gauge_unregister("mem.ww.faults");
        nxrt::gauge_unregister("mem.ww.regions");
    }
};
Gauges g_gauges;

constexpr uint64_t kGranuleBytes = 64ull << 10;
// Per granule of the alias window: how many granules from here to the end of its host reservation (0: not recorded). 4 MiB of zero pages.
std::atomic<uint16_t> g_run_left[kAliasSize / kGranuleBytes];
std::atomic<uint16_t>* run_slot(uint64_t addr) {
    const uint64_t i = (addr - alias_base()) / kGranuleBytes;
    return addr >= alias_base() && i < std::size(g_run_left) ? &g_run_left[i] : nullptr;
}

// The same granules: bit n = page n is mapped by MapPhysicalMemory, so private, read-write and write-watched.
std::atomic<uint16_t> g_mapped[std::size(g_run_left)];
uint16_t granule_pages(uint64_t g, uint64_t lo, uint64_t hi) {   // the pages of granule g inside [lo, hi)
    const uint64_t a = std::max(g, lo), e = std::min(g + kGranuleBytes, hi);
    return a < e ? static_cast<uint16_t>(((1u << ((e - a) / kPage)) - 1u) << ((a - g) / kPage)) : uint16_t{0};
}
bool all_mapped(uint64_t lo, uint64_t hi) {
    for (uint64_t g = lo & ~(kGranuleBytes - 1); g < hi; g += kGranuleBytes) {
        const uint16_t want = granule_pages(g, lo, hi);
        const auto* e = run_slot(g);
        if (!e || (g_mapped[e - g_run_left].load(std::memory_order_acquire) & want) != want) return false;
    }
    return true;
}

// Asks Windows which armed pages of words [w_first, w_last] were written since the last query, and resets their record. hit(page) for each
// of them; lost(first, end) for a page range whose reservation cannot be queried (unmapped, or not write-watched). Holder of the region lock.
// One call per host reservation, or per stretch of armed pages inside it: a call costs about a microsecond, the same as scanning
// 1 MiB. Results come in small batches because Windows allocates a kernel buffer for more than 256.
// [memory] ww_span = 0 asks per 64 KiB granule. The longer query's RESET also clears the watch bits of the unarmed pages it skips, and a
// caller that then relies on those pages being reported can miss writes (2026-11-26: a movie whose frames are written on the host and
// sampled on the GPU kept showing an old frame). Kept as a switch so it can be bisected from a player's install.
template <class Hit, class Lost>
uint64_t query_written(Region* r, uint64_t w_first, uint64_t w_last, Hit hit, Lost lost) {
    static const bool span = nxrt::config_get_bool("memory", "ww_span", true);
    constexpr uint64_t kMaxGapWords = 16;   // 4 MiB
    uint64_t calls = 0;
    const uint64_t end = std::min(r->npages, (w_last + 1) * 64);
    for (uint64_t p = w_first * 64; p < end;) {
        const uint64_t head = r->prot[p >> 6].load(std::memory_order_acquire) & (~uint64_t{0} << (p & 63));
        if (!head) { p = (p | 63) + 1; continue; }
        p = (p & ~uint64_t{63}) + static_cast<uint64_t>(std::countr_zero(head));
        if (p >= end) break;
        const uint64_t addr = r->base + p * kPage;
        const uint64_t run_end = span ? reservation_end(addr) : (addr | (kGranuleBytes - 1)) + 1;
        const uint64_t stop = std::min(end, (run_end - r->base) / kPage);
        uint64_t last = p;
        for (uint64_t w = p >> 6, gap = 0; w * 64 < stop && gap <= kMaxGapWords; ++w) {
            uint64_t bits = r->prot[w].load(std::memory_order_acquire);
            if (w == p >> 6) bits &= ~uint64_t{0} << (p & 63);
            if (stop - w * 64 < 64) bits &= (uint64_t{1} << (stop - w * 64)) - 1;
            if (bits) { last = w * 64 + 63 - static_cast<uint64_t>(std::countl_zero(bits)); gap = 0; }
            else ++gap;
        }
        uint64_t lo = addr;
        const uint64_t hi = r->base + (last + 1) * kPage;
        while (lo < hi) {
            PVOID addrs[256];
            ULONG_PTR count = std::size(addrs);
            DWORD gran = 0;
            ++calls;
            if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, reinterpret_cast<void*>(lo), static_cast<SIZE_T>(hi - lo), addrs, &count, &gran) != 0) {
                lost((lo - r->base) / kPage, last + 1);
                break;
            }
            for (ULONG_PTR i = 0; i < count; ++i) {
                const uint64_t pg = (reinterpret_cast<uint64_t>(addrs[i]) - r->base) / kPage;
                if (pg < r->npages && test(r->prot.get(), pg)) hit(pg);
            }
            if (count < std::size(addrs)) break;   // else: the pages after the last one returned keep their record
            lo = reinterpret_cast<uint64_t>(addrs[count - 1]) + kPage;
        }
        p = last + 1;
    }
    return calls;
}
// VAMM regions (r->vamm): the pages the CPU wrote since their arm, from the write-watch record of each 64 KiB reservation that holds an
// armed page (GetWriteWatch with reset). They lose their armed and valid bits and count as written, like a write fault elsewhere. Owner.
std::atomic<uint64_t> g_ww_polls{0}, g_ww_poll_us{0}, g_ww_poll_hits{0};
void poll_write_watch(Region* r) {
    if (!r || !r->vamm || r->protect) return;
    NXFT_MIN("ww.poll", 1000000);
    const auto t0 = std::chrono::steady_clock::now();
    ExclusiveLock lk(r);
    uint64_t local_polls = 0, local_hits = 0;
    auto drop = [&](uint64_t pg) {
        if (pg >= r->npages || !test(r->prot.get(), pg)) return;
        const uint64_t b = bit(pg);
        r->prot[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
        r->valid[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
        r->lost();
        mark_written(r, pg);
        ++local_hits;
    };
    if (r->armed_lo > r->armed_hi || r->nwords == 0) return;
    uint64_t w_first = r->armed_lo;
    const uint64_t w_cap = std::min(r->armed_hi, r->nwords - 1);
    while (w_first <= w_cap && !r->prot[w_first].load(std::memory_order_relaxed)) ++w_first;
    if (w_first > w_cap) {
        r->armed_lo = UINT64_MAX;
        r->armed_hi = 0;
        return;
    }
    uint64_t w_last = w_cap;
    while (w_last > w_first && !r->prot[w_last].load(std::memory_order_relaxed)) --w_last;
    r->armed_lo = w_first;
    r->armed_hi = w_last;

    local_polls = query_written(r, w_first, w_last, drop, [&](uint64_t first, uint64_t end) {
        for (uint64_t pg = first; pg < end; ++pg) drop(pg);   // every armed page counts as written
    });
    if (local_polls) g_ww_polls.fetch_add(local_polls, std::memory_order_relaxed);
    if (local_hits) g_ww_poll_hits.fetch_add(local_hits, std::memory_order_relaxed);
    g_ww_poll_us.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()),
                           std::memory_order_relaxed);
    static std::atomic<uint64_t> last_ms{0};
    const uint64_t now = GetTickCount64();
    uint64_t l = last_ms.load();
    if (now - l >= 10000 && last_ms.compare_exchange_strong(l, now))
        NXLOG_I(kTag, "vamm write watch, last 10 s: %llu reservations polled in %.1f ms, %llu written pages found",
                (unsigned long long)g_ww_polls.exchange(0), g_ww_poll_us.exchange(0) / 1000.0, (unsigned long long)g_ww_poll_hits.exchange(0));
}

// [memory] vamm_write_watch (default on): regions may also lie in the alias window [kAliasBase, +kAliasSize), where MapPhysicalMemory
// commits private pages (the nn::os VAMM: XC2 NS2's big vertex/index pools). arm() takes only private pages there (MEM_PRIVATE: a
// MapSharedMemory / MapTransferMemory view of the heap section in the same window is another view of heap pages and never armed), and
// svc_memory.cpp forgets the pages of every Map/UnmapPhysicalMemory before it changes them.
bool vamm_watch_on() {
    // Linux: dma-buf backed alias pages are tracked by page protection (their GPU BO is separate from the guest mapping,
    // so mprotect cannot break an import); other alias pages use the portable shadow-snapshot tracker only when the key
    // is set explicitly. Default on both platforms.
    static const bool on = config_get_bool("memory", "vamm_write_watch", true);
    return on;
}
bool in_alias_window(uint64_t start, uint64_t end) {
    const uint64_t ab = alias_base();
    return start >= ab && end <= ab + kAliasSize && start < end;
}

}  // namespace

void set_reservation(uint64_t addr, uint64_t size) {
    for (uint64_t left = size / kGranuleBytes; left; --left, addr += kGranuleBytes)
        if (auto* e = run_slot(addr)) e->store(static_cast<uint16_t>(std::min<uint64_t>(left, 0xffff)), std::memory_order_release);
}
void clear_reservation(uint64_t addr, uint64_t size) {
    for (uint64_t g = addr; g < addr + size; g += kGranuleBytes)
        if (auto* e = run_slot(g)) e->store(0, std::memory_order_release);
}
void set_mapped(uint64_t addr, uint64_t size, bool on) {
    for (uint64_t g = addr & ~(kGranuleBytes - 1); g < addr + size; g += kGranuleBytes) {
        const auto* e = run_slot(g);
        if (!e) continue;
        const uint16_t m = granule_pages(g, addr, addr + size);
        auto& v = g_mapped[e - g_run_left];
        if (on) v.fetch_or(m, std::memory_order_acq_rel);
        else v.fetch_and(static_cast<uint16_t>(~m), std::memory_order_acq_rel);
    }
}
uint64_t reservation_end(uint64_t addr) {
    const auto* e = run_slot(addr);
    const uint64_t left = e ? e->load(std::memory_order_acquire) : 0;
    return (addr & ~(kGranuleBytes - 1)) + std::max<uint64_t>(left, 1) * kGranuleBytes;
}

Region* region_create(uint64_t addr, uint64_t size) {
    if (!size) return nullptr;
    const uint64_t start = addr & ~(kPage - 1), end = (addr + size + kPage - 1) & ~(kPage - 1);
    const bool alias = in_alias_window(start, end);
    if (!vamm_watch_on() || !alias) {
        if (!heap_exists() || start < kHeapBase || end > kHeapBase + heap_reserved()) return nullptr;
    }
    const bool vamm = alias && vamm_watch_on();
    bool protect = false;
#ifndef _WIN32
    if (vamm) {
        // Page protection is only safe while the GPU reaches these pages through its own BO (dma-buf), not a userptr
        // import of the guest pages (amdgpu's userptr pin then fails with EFAULT on a read-only page). The protected
        // path feeds mirror_capture's submit-time poll (set_capture_owns_vamm); without capture, keep the old
        // shadow-only behaviour (only when the key was set explicitly).
        if (mem::host_dmabuf_covers(start, end - start) && capture_owns_vamm()) protect = true;
        else if (!config_has("memory", "vamm_write_watch")) return nullptr;
    }
#endif
    auto r = std::make_unique<Region>();
    r->vamm = vamm;
    r->protect = protect;
    r->base = start;
    r->npages = (end - start) / kPage;
    r->nwords = (r->npages + 63) / 64;
    for (auto* bm : {&r->prot, &r->valid, &r->written, &r->ban, &r->guard}) {
        bm->reset(new std::atomic<uint64_t>[r->nwords]);
        for (uint64_t i = 0; i < r->nwords; ++i) (*bm)[i].store(0, std::memory_order_relaxed);
    }
    r->releasing.reset(new std::atomic<uint16_t>[r->npages]);
    for (uint64_t i = 0; i < r->npages; ++i) r->releasing[i].store(0, std::memory_order_relaxed);
    if (protect) {
        r->nwdirty = (r->nwords + 63) / 64;
        r->wdirty.reset(new std::atomic<uint64_t>[r->nwdirty]);
        for (uint64_t i = 0; i < r->nwdirty; ++i) r->wdirty[i].store(0, std::memory_order_relaxed);
        r->seen = std::make_unique<uint32_t[]>(r->npages);
        r->row = std::make_unique<uint8_t[]>(r->npages);
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_veh) g_veh = AddVectoredExceptionHandler(1, on_fault);
        if (!g_veh) {
            NXLOG_W(kTag, "AddVectoredExceptionHandler failed: no write tracking");
            return nullptr;
        }
        int slot = -1;
        for (int i = 0; i < kSlots; ++i)
            if (!g_slots[i].load()) { slot = i; break; }
        if (slot < 0) {
            NXLOG_W(kTag, "region table full (%d): no write tracking for %llx", kSlots, static_cast<unsigned long long>(start));
            return nullptr;
        }
        r->slot = slot;
        g_slots[slot].store(r.get(), std::memory_order_seq_cst);
        if (slot >= g_hi.load()) g_hi.store(slot + 1, std::memory_order_seq_cst);
        g_live.fetch_add(1, std::memory_order_seq_cst);
    }
    // Pages that another view shows can never be tracked. Published first, so an alias made from now on bans them through ban_section.
    std::vector<std::pair<uint64_t, uint64_t>> views;
    heap_alias_ranges(views);
    for (const auto& v : views) {
        const uint64_t lo = std::max(start, kHeapBase + v.first), hi = std::min(end, kHeapBase + v.first + v.second);
        if (lo < hi) set_bits(r->ban.get(), (lo - start) / kPage, (hi - lo) / kPage, true);
    }
    return r.release();
}

void region_destroy(Region* r) {
    if (!r) return;
    // Writable again first (faults on armed pages wait for the lock and then find the page writable), then out of the table.
    {
    ExclusiveLock lk(r);
    for (uint64_t p = 0; p < r->npages && (!r->vamm || r->protect);) {
        if (!test(r->prot.get(), p)) { ++p; continue; }
        uint64_t q = p;
        while (q < r->npages && test(r->prot.get(), q)) ++q;
        if (r->vamm && r->protect) {   // one host reservation at a time: mprotect/VirtualProtect does not cross them
            const uint64_t lim = (reservation_end(r->base + p * kPage) - r->base) / kPage;
            if (lim > p && lim < q) q = lim;
        }
        set_bits(r->prot.get(), p, q - p, false);
        set_bits(r->guard.get(), p, q - p, false);
        DWORD was = 0;
        VirtualProtect(reinterpret_cast<void*>(r->base + p * kPage), static_cast<SIZE_T>((q - p) * kPage), PAGE_READWRITE, &was);
        p = q;
    }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_slots[r->slot].store(nullptr, std::memory_order_seq_cst);
        g_live.fetch_sub(1, std::memory_order_seq_cst);
    }
    while (g_busy.load(std::memory_order_seq_cst) != 0) std::this_thread::yield();
    delete r;
}

uint64_t region_base(const Region* r) { return r ? r->base : 0; }
uint64_t region_pages(const Region* r) { return r ? r->npages : 0; }

bool arm(Region* r, uint64_t first, uint64_t count) {
    if (!r || !count || first >= r->npages || count > r->npages - first) return false;
    nxrt::HitchTimer ht(nxrt::kHpWwArm);
    const uint64_t a = r->base + first * kPage, n = count * kPage;
    // The heap's page table says whether every page is committed read-write (memory.h heap_rw_pages). A VirtualQuery walk over the heap
    // view costs a walk of every page of the run of identical pages after the address (5 to 85 ms on a 10 GiB heap), under the exclusive
    // lock that the game's write faults wait for: the 70 ms frames of the hitch line's "write-watch arming" (notes/pacing.md). The table
    // is read before the lock (memory.cpp takes its lock first and region locks inside it); a change since shows in the epoch.
    const uint64_t epoch = heap_epoch();
    const int table = heap_rw_pages(a, n);
    ExclusiveLock lk(r);
    if (any_set(r->ban.get(), first, count)) return false;
    // A file read (or a mapping change in memory.cpp) into these pages is in progress: leave them alone. Its scope is published before it
    // releases pages under the shared lock, so either this sees it, or its release waits for this arm and undoes it.
    if (os_write_overlaps(a, a + n)) return false;
    if (table == 1 && heap_epoch() == epoch) {
        if (!r->vamm || r->protect) {
            // what the walk below checks besides the table: no page read-guarded here, or read-only because another region armed it
            if (any_set(r->guard.get(), first, count)) return false;
            bool other = false;
            g_busy.fetch_add(1, std::memory_order_seq_cst);
            const int hi = g_hi.load(std::memory_order_seq_cst);
            for (int i = 0; i < hi && !other; ++i) {
                Region* o = g_slots[i].load(std::memory_order_seq_cst);
                if (!o || o == r) continue;
                const uint64_t lo = std::max(a, o->base), end = std::min(a + n, o->base + o->npages * kPage);
                if (lo < end) other = any_set(o->prot.get(), (lo - o->base) / kPage, (end - lo) / kPage);
            }
            g_busy.fetch_sub(1, std::memory_order_seq_cst);
            if (other) return false;
        }
    } else if (table == 0) {
        return false;
    } else if (r->vamm) {
        // Not a VirtualQuery walk: it costs about 2 us per MiB of the reservation, under the lock the submitting thread polls with. An
        // unmap clears the pages here before its forget takes the lock, so they stay mapped until then. A view of the heap section in
        // the alias window is not in the table: not trackable.
        if (!all_mapped(a, a + n)) return false;
    } else {
        // every page committed read-write (the guest may have changed a protection; a page it made read-only is not ours to take)
        for (uint64_t cur = a; cur < a + n;) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(cur), &mbi, sizeof mbi) != sizeof mbi || mbi.State != MEM_COMMIT) return false;
            const DWORD pr = mbi.Protect & 0xff;
            const bool already = pr == PAGE_READONLY && all_set(r->prot.get(), (cur - r->base) / kPage,
                                                                (std::min<uint64_t>(a + n, reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize) - cur) / kPage);
            if ((pr != PAGE_READWRITE && !already) || (mbi.Protect & PAGE_GUARD)) return false;
            cur = std::min<uint64_t>(a + n, reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize);
        }
    }
    if (r->vamm && !r->protect) {   // the pages' write-watch record from now on; the owner polls it (take_written / capture_poll)
        if (ResetWriteWatch(reinterpret_cast<void*>(a), static_cast<SIZE_T>(n)) != 0) {
            for (uint64_t lo = a; lo < a + n;) {
                const uint64_t hi = std::min(reservation_end(lo), a + n);
                if (ResetWriteWatch(reinterpret_cast<void*>(lo), static_cast<SIZE_T>(hi - lo)) != 0) return false;
                lo = hi;
            }
        }
        set_bits(r->prot.get(), first, count, true);
        set_bits(r->valid.get(), first, count, true);
        const uint64_t aw0 = first >> 6, aw1 = (first + count - 1) >> 6;
        if (aw0 < r->armed_lo) r->armed_lo = aw0;
        if (aw1 > r->armed_hi) r->armed_hi = aw1;
        return true;
    }
    // Under the exclusive lock no fault is handled until both bits and protection are in place; a write that faults meanwhile waits and
    // then releases the page. A write that lands before the protection does not fault, and the owner's copy (made later) still sees it.
    set_bits(r->prot.get(), first, count, true);
    set_bits(r->valid.get(), first, count, true);
    if (r->vamm && r->protect) {
        // Host reservations are separate mappings: VirtualProtect must not cross one. If a later piece fails, undo the
        // earlier ones (they must not stay read-only without their bits, or a write would be an unclaimed fault).
        uint64_t done = first;
        bool ok = true;
        for (uint64_t p = first; p < first + count;) {
            const uint64_t lim = (reservation_end(r->base + p * kPage) - r->base) / kPage;
            const uint64_t q = std::min<uint64_t>(first + count, std::max<uint64_t>(p + 1, lim));
            DWORD was = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(r->base + p * kPage), static_cast<SIZE_T>((q - p) * kPage), PAGE_READONLY, &was)) {
                ok = false;
                break;
            }
            done = q;
            p = q;
        }
        if (!ok) {
            for (uint64_t p = first; p < done;) {
                const uint64_t lim = (reservation_end(r->base + p * kPage) - r->base) / kPage;
                const uint64_t q = std::min<uint64_t>(done, std::max<uint64_t>(p + 1, lim));
                DWORD was = 0;
                VirtualProtect(reinterpret_cast<void*>(r->base + p * kPage), static_cast<SIZE_T>((q - p) * kPage), PAGE_READWRITE, &was);
                p = q;
            }
            set_bits(r->valid.get(), first, count, false);
            r->lost();
            set_bits(r->prot.get(), first, count, false);
            return false;
        }
    } else {
        DWORD was = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(a), static_cast<SIZE_T>(n), PAGE_READONLY, &was)) {
            set_bits(r->valid.get(), first, count, false);
            r->lost();
            set_bits(r->prot.get(), first, count, false);
            return false;
        }
    }
    if (r->vamm && r->protect) set_bits(r->written.get(), first, count, false);   // fresh copy will reflect any earlier write
    const uint64_t aw0 = first >> 6, aw1 = (first + count - 1) >> 6;
    if (aw0 < r->armed_lo) r->armed_lo = aw0;
    if (aw1 > r->armed_hi) r->armed_hi = aw1;
    return true;
}

bool all_valid(const Region* r, uint64_t first, uint64_t count) {
    if (!r || !count || first >= r->npages || count > r->npages - first) return false;
    return all_set(r->valid.get(), first, count);
}

uint64_t valid_losses(const Region* r) { return r ? r->losses.load(std::memory_order_acquire) : 0; }
bool page_valid(const Region* r, uint64_t page) { return r && page < r->npages && test(r->valid.get(), page); }
bool any_valid(const Region* r, uint64_t first, uint64_t count) {
    if (!r || !count || first >= r->npages) return false;
    const uint64_t end = first + std::min(count, r->npages - first);
    for (uint64_t p = first; p < end;) {
        const uint64_t lo = p & 63;
        const uint64_t hi = std::min<uint64_t>(64, lo + (end - p));
        const uint64_t mask = (hi - lo == 64) ? ~uint64_t{0} : (((uint64_t{1} << (hi - lo)) - 1) << lo);
        if (r->valid[p >> 6].load(std::memory_order_acquire) & mask) return true;
        p += hi - lo;
    }
    return false;
}
bool page_banned(const Region* r, uint64_t page) { return !r || page >= r->npages || test(r->ban.get(), page); }

void invalidate(Region* r, uint64_t first, uint64_t count) {
    if (!r || first >= r->npages) return;
    count = std::min(count, r->npages - first);
    if (!count) return;
    if (r->vamm && r->protect) {
        ExclusiveLock lk(r);
        set_bits(r->valid.get(), first, count, false);
        r->lost();
        return;
    }
    set_bits(r->valid.get(), first, count, false);
    r->lost();
}

void set_guard_handler(GuardHandler fn) { g_guard_fn.store(fn, std::memory_order_release); }

bool guard(Region* r, uint64_t first, uint64_t count) {
    if (!r || !count || first >= r->npages || count > r->npages - first) return false;
    if (r->vamm) return false;   // no protection changes on write-watched pages
    ExclusiveLock lk(r);
    if (!all_set(r->prot.get(), first, count) || any_set(r->ban.get(), first, count)) return false;
    const uint64_t a = r->base + first * kPage, n = count * kPage;
    if (os_write_overlaps(a, a + n)) return false;
    set_bits(r->guard.get(), first, count, true);
    DWORD was = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(a), static_cast<SIZE_T>(n), PAGE_NOACCESS, &was)) {
        VirtualProtect(reinterpret_cast<void*>(a), static_cast<SIZE_T>(n), PAGE_READONLY, &was);
        set_bits(r->guard.get(), first, count, false);
        return false;
    }
    return true;
}

void unguard(Region* r, uint64_t first, uint64_t count) {
    if (!r || first >= r->npages) return;
    count = std::min(count, r->npages - first);
    if (!count || !any_set(r->guard.get(), first, count)) return;
    ExclusiveLock lk(r);
    unguard_locked(r, first, count);
}

bool all_armed(const Region* r, uint64_t first, uint64_t count) {
    if (!r || !count || first >= r->npages || count > r->npages - first) return false;
    return all_set(r->prot.get(), first, count);
}

bool all_valid_or_armed(const Region* r, uint64_t first, uint64_t count, const std::atomic<uint64_t>* alt) {
    if (!r || !alt || !count || first >= r->npages || count > r->npages - first) return false;
    uint64_t p = first;
    const uint64_t end = first + count;
    while (p < end) {
        const uint64_t w = p >> 6;
        const uint64_t lo = p & 63;
        const uint64_t hi = std::min<uint64_t>(64, lo + (end - p));
        const uint64_t mask = (hi - lo == 64) ? ~uint64_t{0} : (((uint64_t{1} << (hi - lo)) - 1) << lo);
        const uint64_t ok = r->valid[w].load(std::memory_order_acquire) |
                            (r->prot[w].load(std::memory_order_acquire) & alt[w].load(std::memory_order_acquire));
        if ((ok & mask) != mask) return false;
        p += hi - lo;
    }
    return true;
}

uint64_t guard_faults() { return g_guard_faults.load(std::memory_order_relaxed); }

std::atomic<bool> g_capture_owns_vamm{false};
std::atomic<uint64_t> g_cap_forgot{0}, g_cap_pollfail{0};
void capture_stats(uint64_t* f, uint64_t* p) { *f = g_cap_forgot.exchange(0); *p = g_cap_pollfail.exchange(0); }
void set_capture_owns_vamm(bool on) { g_capture_owns_vamm.store(on); }
bool capture_owns_vamm() { return g_capture_owns_vamm.load(std::memory_order_relaxed); }
bool region_is_vamm(const Region* r) { return r && r->vamm; }

bool try_capture_parallel(const std::vector<CapturePoll>& polls) {
    // Large geometry pools need hundreds of 64 KiB queries apiece. Bound the work submitted to the
    // host thread pool, and keep small captures on the submitter. No worker takes the mirror mutex.
    constexpr uint64_t large = (64ull << 20) / kPage;
    const CapturePoll* jobs[4];
    size_t n = 0;
    for (const auto& poll : polls) {
        if (poll.region->npages >= large && n < 4) jobs[n++] = &poll;
    }
    if (n < 2) return false;
    // GetWriteWatch resets the OS record. Two mirrors covering the same page must retain their
    // original poll/copy order, even if only one of them would have gone to a worker.
    for (size_t i = 0; i < polls.size(); ++i) {
        const Region* a = polls[i].region;
        for (size_t j = 0; j < i; ++j) {
            const Region* b = polls[j].region;
            if (a->base < b->base + b->npages * kPage && b->base < a->base + a->npages * kPage) return false;
        }
    }
    auto run = [](const CapturePoll* p) {
        p->pages->clear();
        capture_poll(p->region, *p->pages);
    };
    std::for_each(std::execution::par, jobs, jobs + n, run);
    for (const auto& poll : polls)
        if (std::find(jobs, jobs + n, &poll) == jobs + n) run(&poll);
    return true;
}

namespace {
// [memory] busy_pages = N (0 = off): a page the game wrote again within N polls, kRow times in a row, stays writable and every poll reports it
// as written, as if the game had stored the same bytes once more right after the last one. That saves the fault and the two protection changes
// of each write and costs a copy of 4 KiB. After kStay polls or a few more it is made read-only again, to see whether the game still writes it.
constexpr uint8_t kRow = 12, kBusy = 255;
constexpr uint32_t kStay = 192;
uint32_t busy_gap() {
    static const uint32_t v = static_cast<uint32_t>(std::clamp<int64_t>(nxrt::config_get_int("memory", "busy_pages", 2), 0, 8));
    return v;
}
// Holder of the region's lock: page pg was found written by poll r->polls. True: it is to stay writable.
bool stays_writable(Region* r, uint64_t pg, uint32_t gap) {
    uint8_t& row = r->row[pg];
    uint32_t& seen = r->seen[pg];
    if (row == kBusy) {
        if (gap && static_cast<int32_t>(seen - r->polls) > 0) return true;
        row = kRow - 3;
    } else {
        row = r->polls - seen <= gap ? static_cast<uint8_t>(row + 1) : uint8_t{0};
    }
    seen = r->polls;
    if (!gap || row < kRow) return false;
    row = kBusy;
    seen += kStay + static_cast<uint32_t>(pg & 63);   // not all of them in the same poll
    return true;
}
}  // namespace

void capture_poll(Region* r, std::vector<uint64_t>& out) {
    if (!r || !r->vamm) return;
    if (r->protect) {
        // dma-buf backed VAMM pages. CPU writes to armed pages faulted (release_page) and recorded the page in the
        // written bitmap; the caller now copies every page capture_poll reports and keeps the mirror current (the
        // same contract as the shadow-snapshot path below). Dirty pages are re-armed read-only, a contiguous run per
        // host reservation in one VirtualProtect where possible.
        ExclusiveLock lk(r);
        std::vector<uint64_t> dirty;
        for (uint64_t dw = 0; dw < r->nwdirty; ++dw) {
            uint64_t wb = r->wdirty[dw].exchange(0, std::memory_order_acq_rel);
            while (wb) {
                const unsigned wi = static_cast<unsigned>(std::countr_zero(wb));
                wb &= wb - 1;
                const uint64_t w = dw * 64 + wi;
                if (w >= r->nwords) continue;
                uint64_t bits = r->written[w].exchange(0, std::memory_order_acq_rel);
                while (bits) {
                    const unsigned bp = static_cast<unsigned>(std::countr_zero(bits));
                    bits &= bits - 1;
                    const uint64_t pg = w * 64 + bp;
                    if (pg < r->npages && !test(r->ban.get(), pg)) dirty.push_back(pg);
                }
            }
        }
        const auto mapped = [r](uint64_t page) {
            const uint64_t addr = r->base + page * kPage;
            return all_mapped(addr, addr + kPage);
        };
        ++r->polls;
        const uint32_t gap = busy_gap();
        std::vector<uint8_t> busy(dirty.size());
        for (size_t i = 0; i < dirty.size(); ++i) busy[i] = stays_writable(r, dirty[i], gap);
        for (size_t i = 0; i < dirty.size();) {
            const uint64_t p0 = dirty[i];
            const uint64_t a0 = r->base + p0 * kPage;
            // Only mapped pages can be armed again: a page forgotten by MapPhysicalMemory/UnmapPhysicalMemory (written
            // set, no longer mapped) shares a run with real dirty pages otherwise, and one hole fails the whole run.
            if (!mapped(p0)) {
                r->valid[p0 >> 6].fetch_and(~bit(p0), std::memory_order_acq_rel);
                r->lost();
                r->row[p0] = 0;
                ++i;
                continue;
            }
            if (busy[i]) {
                if (test(r->valid.get(), p0)) {
                    mark_written(r, p0);
                    out.push_back(p0);
                } else {
                    r->row[p0] = 0;   // the owner gave its copy up (the GPU wrote the page itself): the next arm() starts anew, with a fresh copy
                }
                ++i;
                continue;
            }
            const uint64_t lim = (reservation_end(a0) - r->base) / kPage;
            size_t j = i + 1;
            while (j < dirty.size() && !busy[j] && dirty[j] == dirty[j - 1] + 1 && dirty[j] < lim && mapped(dirty[j])) ++j;
            const uint64_t count = dirty[j - 1] + 1 - p0;
            DWORD was = 0;
            if (VirtualProtect(reinterpret_cast<void*>(a0), static_cast<SIZE_T>(count * kPage), PAGE_READONLY, &was)) {
                set_bits(r->prot.get(), p0, count, true);
                set_bits(r->valid.get(), p0, count, true);
                for (size_t k = i; k < j; ++k) out.push_back(dirty[k]);
            } else {
                for (size_t k = i; k < j; ++k) {
                    const uint64_t pg = dirty[k];
                    if (VirtualProtect(reinterpret_cast<void*>(r->base + pg * kPage), kPage, PAGE_READONLY, &was)) {
                        r->prot[pg >> 6].fetch_or(bit(pg), std::memory_order_acq_rel);
                        r->valid[pg >> 6].fetch_or(bit(pg), std::memory_order_acq_rel);
                        out.push_back(pg);
                    } else {   // not current in the copy: the next bind copies it from the pool
                        r->valid[pg >> 6].fetch_and(~bit(pg), std::memory_order_acq_rel);
                        r->lost();
                    }
                }
            }
            i = j;
        }
        return;
    }
    ExclusiveLock lk(r);
    if (r->armed_lo > r->armed_hi || r->nwords == 0) return;
    uint64_t w_first = r->armed_lo;
    const uint64_t w_cap = std::min(r->armed_hi, r->nwords - 1);
    while (w_first <= w_cap && !r->prot[w_first].load(std::memory_order_relaxed)) ++w_first;
    if (w_first > w_cap) {
        r->armed_lo = UINT64_MAX;
        r->armed_hi = 0;
        return;
    }
    uint64_t w_last = w_cap;
    while (w_last > w_first && !r->prot[w_last].load(std::memory_order_relaxed)) --w_last;
    r->armed_lo = w_first;
    r->armed_hi = w_last;

    query_written(r, w_first, w_last, [&](uint64_t pg) { out.push_back(pg); }, [&](uint64_t first, uint64_t end) {
        g_cap_pollfail.fetch_add(1, std::memory_order_relaxed);
        for (uint64_t pg = first; pg < end; ++pg) {   // the reservation is gone: every armed page of it counts as written, the old way
            if (!test(r->prot.get(), pg)) continue;
            const uint64_t b = bit(pg);
            r->prot[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
            r->valid[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
            r->lost();
            mark_written(r, pg);
        }
    });
}

void release_written(Region* r, uint64_t pg) {
    if (!r || pg >= r->npages) return;
    ExclusiveLock lk(r);
    const uint64_t b = bit(pg);
    if (r->vamm && r->protect) {
        if (test(r->prot.get(), pg)) release_page(r, pg);   // armed: undo the read-only protection and mark it written
        r->valid[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
        r->lost();
        mark_written(r, pg);
        return;
    }
    if (!r->vamm) {
        if (test(r->prot.get(), pg)) {
            release_page(r, pg);   // armed: undo the read-only protection and mark it written
            return;
        }
    }
    r->prot[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
    r->valid[pg >> 6].fetch_and(~b, std::memory_order_acq_rel);
    r->lost();
    r->written[pg >> 6].fetch_or(b, std::memory_order_acq_rel);
}

void take_written(Region* r, std::vector<uint64_t>& out) {
    if (!r) return;
    if (r->vamm && !r->protect && !g_capture_owns_vamm.load(std::memory_order_relaxed)) poll_write_watch(r);
    for (uint64_t w = 0; w < r->nwords; ++w) {
        if (!r->written[w].load(std::memory_order_relaxed)) continue;
        uint64_t v = r->written[w].exchange(0, std::memory_order_acq_rel);
        while (v) {
            const unsigned long b = static_cast<unsigned long>(std::countr_zero(v));
            v &= v - 1;
            const uint64_t page = w * 64 + b;
            if (page < r->npages) out.push_back(page);
        }
    }
}

namespace {
// An OS-call slot over [p, p + n) (OsWriteScope, OsReadScope): arm() and guard() leave the range alone while it is held.
int os_slot_acquire(const void* p, uint64_t n) {
    const uint64_t lo = reinterpret_cast<uint64_t>(p) & ~(kPage - 1), hi = (reinterpret_cast<uint64_t>(p) + n + kPage - 1) & ~(kPage - 1);
    for (int i = 0; i < kOsSlots; ++i) {
        uint64_t expect = 0;
        if (g_os[i].hi.load(std::memory_order_relaxed) == 0 && g_os[i].lo.compare_exchange_strong(expect, lo | 1, std::memory_order_seq_cst)) {
            g_os[i].lo.store(lo, std::memory_order_seq_cst);
            g_os[i].hi.store(hi, std::memory_order_seq_cst);
            return i;
        }
    }
    g_os_overflow.fetch_add(1, std::memory_order_seq_cst);
    return kOsSlots;
}

void os_slot_release(int slot) {
    if (slot < 0) return;
    if (slot == kOsSlots) {
        g_os_overflow.fetch_sub(1, std::memory_order_seq_cst);
        return;
    }
    g_os[slot].hi.store(0, std::memory_order_seq_cst);
    g_os[slot].lo.store(0, std::memory_order_seq_cst);
}
}  // namespace

OsWriteScope::OsWriteScope(const void* p, uint64_t n) {
    if (!n) return;
    slot_ = os_slot_acquire(p, n);
    before_os_write(p, n);
}

OsWriteScope::~OsWriteScope() { os_slot_release(slot_); }

OsReadScope::OsReadScope(const void* p, uint64_t n) {
    if (!n) return;
    slot_ = os_slot_acquire(p, n);   // first: guard() cannot take a page of the range back between the fetch and the OS call
    before_os_read(p, n);
}

OsReadScope::~OsReadScope() { os_slot_release(slot_); }

void before_os_read(const void* p, uint64_t n) {
    // guarded pages only: their owner makes them current and they become read-only (armed) again, which the OS can read. Armed pages
    // stay armed: a read does not change them.
    if (!n || g_live.load(std::memory_order_acquire) == 0) return;
    const uint64_t lo = reinterpret_cast<uint64_t>(p) & ~(kPage - 1), hi = reinterpret_cast<uint64_t>(p) + n;
    for (uint64_t a = lo; a < hi; a += kPage)
        if (guarded_at(a)) {
            if (GuardHandler fn = g_guard_fn.load(std::memory_order_acquire)) fn(a);
            drop_guard(a, kPage);
        }
}

void before_os_write(const void* p, uint64_t n) {
    // guarded pages first: their owner makes them current (the write may cover only part of a page), outside the region locks
    if (n && g_live.load(std::memory_order_acquire) != 0) {
        const uint64_t lo = reinterpret_cast<uint64_t>(p) & ~(kPage - 1), hi = reinterpret_cast<uint64_t>(p) + n;
        for (uint64_t a = lo; a < hi; a += kPage)
            if (guarded_at(a)) {
                if (GuardHandler fn = g_guard_fn.load(std::memory_order_acquire)) fn(a);
                drop_guard(a, kPage);
            }
    }
    for_regions(reinterpret_cast<uint64_t>(p), n, [](Region* r, uint64_t first, uint64_t count) {
        for (uint64_t q = first; q < first + count; ++q)
            if (test(r->prot.get(), q)) release_page(r, q);
    });
}

template <class Fn>
void for_regions_exclusive(uint64_t addr, uint64_t size, Fn&& fn) {
    if (g_live.load(std::memory_order_acquire) == 0 || size == 0) return;
    g_busy.fetch_add(1, std::memory_order_seq_cst);
    const int hi = g_hi.load(std::memory_order_seq_cst);
    for (int i = 0; i < hi; ++i) {
        Region* r = g_slots[i].load(std::memory_order_seq_cst);
        if (!r) continue;
        const uint64_t lo = std::max(addr, r->base), end = std::min(addr + size, r->base + r->npages * kPage);
        if (lo >= end) continue;
        const uint64_t first = (lo - r->base) / kPage, last = (end - 1 - r->base) / kPage;
        ExclusiveLock lk(r);
        fn(r, first, last - first + 1);
    }
    g_busy.fetch_sub(1, std::memory_order_seq_cst);
}

#ifndef _WIN32
void hint_vamm_store(uint64_t addr, uint64_t size) {
    if (!size || size > kGranuleBytes || addr > UINT64_MAX - size || !capture_owns_vamm()) return;
    // Small buffer updates often write just a few words at a time. Avoid entering the
    // signal handler on the first store. Use its normal release path under the same lock,
    // so a submit can re-arm the page at any time and the real store will still be seen.
    for_regions(addr, size, [](Region* r, uint64_t first, uint64_t count) {
        if (!r->vamm || !r->protect) return;
        for (uint64_t p = first; p < first + count; ++p) {
            if (!test(r->prot.get(), p) || test(r->guard.get(), p) || test(r->ban.get(), p)) continue;
            const uint64_t a = r->base + p * kPage;
            if (all_mapped(a, a + kPage)) release_page(r, p);
        }
    });
}

void prepare_vamm_write(uint64_t addr, uint64_t size) {
    if (size < kPage || addr > UINT64_MAX - size || !capture_owns_vamm()) return;
    const uint64_t lo = (addr + kPage - 1) & ~(kPage - 1);
    const uint64_t hi = (addr + size) & ~(kPage - 1);
    if (hi <= lo) return;
    for_regions_exclusive(lo, hi - lo, [](Region* r, uint64_t first, uint64_t count) {
        if (!r->vamm || !r->protect) return;
        // Never change a guard, a foreign protection or an unmapped page. Split at
        // reservation boundaries just as capture_poll does when it re-arms them.
        for (uint64_t start = first, end; start < first + count; start = end) {
            const uint64_t a = r->base + start * kPage;
            end = std::min(first + count, (reservation_end(a) - r->base) / kPage);
            const uint64_t n = end - start;
            if (!all_set(r->prot.get(), start, n) || any_set(r->guard.get(), start, n) ||
                any_set(r->ban.get(), start, n) || !all_mapped(a, a + n * kPage)) continue;
            void* ptr = reinterpret_cast<void*>(a);
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(ptr, &mbi, sizeof mbi) || mbi.Protect != PAGE_READONLY ||
                mbi.BaseAddress != ptr || mbi.RegionSize < n * kPage) continue;
            DWORD old = 0;
            if (!VirtualProtect(ptr, n * kPage, PAGE_READWRITE, &old)) continue;
            if (old != PAGE_READONLY) {
                DWORD tmp = 0;
                VirtualProtect(ptr, n * kPage, old, &tmp);
                continue;
            }
            // Keep the previous capture valid for readers in flight, as in release_page.
            // If a submit re-arms the range before the copy ends, later stores fault again.
            set_bits(r->prot.get(), start, n, false);
            set_bits(r->written.get(), start, n, true);
            set_bits(r->wdirty.get(), start >> 6, ((end - 1) >> 6) - (start >> 6) + 1, true);
        }
    });
}
#endif

void forget(uint64_t addr, uint64_t size, bool ban) {
    for_regions_exclusive(addr, size, [ban](Region* r, uint64_t first, uint64_t count) {
        if (ban) set_bits(r->ban.get(), first, count, true);
        if (!any_set(r->prot.get(), first, count) && !any_set(r->valid.get(), first, count)) return;
        for (uint64_t q = first; q < first + count; ++q)
            if (test(r->valid.get(), q)) g_cap_forgot.fetch_add(1, std::memory_order_relaxed);
        for (uint64_t q = first; q < first + count; ++q)           // guarded pages: read-only first (the owner's newer copy is dropped)
            if (test(r->guard.get(), q)) {              // protection first, then the bit (see unguard_locked)
                DWORD was = 0;
                VirtualProtect(reinterpret_cast<void*>(r->base + q * kPage), kPage, PAGE_READONLY, &was);
                r->guard[q >> 6].fetch_and(~bit(q), std::memory_order_acq_rel);
            }
        for (uint64_t q = first; q < first + count; ++q)           // armed pages go back to read-write (the caller may then set its own)
            if (test(r->prot.get(), q)) release_page(r, q);
        set_bits(r->valid.get(), first, count, false);
        r->lost();
        set_bits(r->written.get(), first, count, true);
        if (r->wdirty) {
            const uint64_t w0 = first >> 6, w1 = (first + count - 1) >> 6;
            for (uint64_t w = w0; w <= w1; ++w) r->wdirty[w >> 6].fetch_or(uint64_t{1} << (w & 63), std::memory_order_acq_rel);
        }
    });
}

void ban_section(uint64_t offset, uint64_t size) { forget(kHeapBase + offset, size, true); }

uint64_t faults() { return g_faults.load(std::memory_order_relaxed); }
uint64_t fault_waits() { return g_waits.load(std::memory_order_relaxed); }

}  // namespace nxrt::mem::ww

