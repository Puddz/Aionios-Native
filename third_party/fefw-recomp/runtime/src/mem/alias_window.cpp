// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps the alias window ours for the whole session.
//
// The game picks the addresses it maps inside the window itself and stops when one of them is refused. Up to v0.1.103 the window was
// reserved at start and given up whole at the game's first map call: from then on any large allocation of the process could land in the
// part the game had not used yet. A player's game stopped that way with DLSS on (2026-12-23): 24.6 MiB of a driver's write-combined
// memory lay where the game wanted its next 64 KiB.
//
// Windows placeholders (Windows 10 1803) hold address space and let a piece of it be swapped for memory or for a view without a moment in
// which it is free. The pieces nobody uses are in g_free; what is not in there belongs to the caller that took it. A piece that comes back
// stays apart from its neighbours until a caller wants a range across them: then they are joined first.
#include "alias_window.h"

#include "nxrt/log.h"
#include "nxrt/memory.h"

#include <atomic>
#include <iterator>
#include <map>
#include <mutex>

namespace nxrt::mem {
namespace {

constexpr const char* kTag = "mem";

// Values and prototypes of Windows 10 1803, looked up at run time: an older system lacks the entry points.
constexpr DWORD kReservePlaceholder = 0x00040000, kReplacePlaceholder = 0x00004000;   // VirtualAlloc2, MapViewOfFile3
constexpr DWORD kCoalescePlaceholders = 0x00000001, kPreservePlaceholder = 0x00000002;   // VirtualFree with MEM_RELEASE, UnmapViewOfFile2
struct Api {
    PVOID(WINAPI* alloc)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void*, ULONG) = nullptr;
    PVOID(WINAPI* map)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void*, ULONG) = nullptr;
    BOOL(WINAPI* unmap)(HANDLE, PVOID, ULONG) = nullptr;
    bool ok() const { return alloc && map && unmap; }
};
const Api& api() {
    static const Api a = [] {
        Api r;
        if (const HMODULE m = GetModuleHandleW(L"kernelbase.dll")) {
            r.alloc = reinterpret_cast<decltype(r.alloc)>(reinterpret_cast<void*>(GetProcAddress(m, "VirtualAlloc2")));
            r.map = reinterpret_cast<decltype(r.map)>(reinterpret_cast<void*>(GetProcAddress(m, "MapViewOfFile3")));
            r.unmap = reinterpret_cast<decltype(r.unmap)>(reinterpret_cast<void*>(GetProcAddress(m, "UnmapViewOfFile2")));
        }
        return r;
    }();
    return a;
}

inline unsigned long long U(uint64_t v) { return v; }
inline void* P(uint64_t v) { return reinterpret_cast<void*>(v); }

std::atomic<uint64_t> g_base{0};         // start of the held window; 0: not held
std::mutex g_mu;
std::map<uint64_t, uint64_t> g_free;     // start -> size of every placeholder nobody uses

bool inside(uint64_t base, uint64_t addr, uint64_t size) {
    return base && size <= kAliasSize && addr >= base && addr - base <= kAliasSize - size;
}
bool touches(uint64_t base, uint64_t addr, uint64_t size) { return base && addr < base + kAliasSize && addr + size > base; }

// The free placeholders that cover [addr, addr + size) without a gap: [*first, *last) in g_free. g_mu held.
using It = std::map<uint64_t, uint64_t>::iterator;
bool covering(uint64_t addr, uint64_t size, It* first, It* last) {
    It it = g_free.upper_bound(addr);
    if (it == g_free.begin()) return false;
    --it;
    uint64_t hi = it->first + it->second;
    if (hi <= addr) return false;
    *first = it++;
    while (hi < addr + size) {
        if (it == g_free.end() || it->first != hi) return false;
        hi += it->second;
        ++it;
    }
    *last = it;
    return true;
}

// Makes [addr, addr + size) one placeholder of its own and takes it off the books. g_mu held.
bool carve(uint64_t addr, uint64_t size) {
    It first, last;
    if (!covering(addr, size, &first, &last)) return false;
    const uint64_t lo = first->first, hi = std::prev(last)->first + std::prev(last)->second;
    if (std::next(first) != last) {
        if (!VirtualFree(P(lo), static_cast<SIZE_T>(hi - lo), MEM_RELEASE | kCoalescePlaceholders)) {
            NXLOG_E(kTag, "alias window: joining %llx+%llx failed, error %lu", U(lo), U(hi - lo), static_cast<unsigned long>(GetLastError()));
            return false;
        }
        g_free.erase(std::next(first), last);
        first->second = hi - lo;
    }
    if (lo != addr || hi != addr + size) {
        if (!VirtualFree(P(addr), static_cast<SIZE_T>(size), MEM_RELEASE | kPreservePlaceholder)) {
            NXLOG_E(kTag, "alias window: cutting %llx+%llx out of %llx+%llx failed, error %lu", U(addr), U(size), U(lo), U(hi - lo),
                    static_cast<unsigned long>(GetLastError()));
            return false;
        }
    }
    g_free.erase(first);
    if (lo < addr) g_free[lo] = addr - lo;
    if (addr + size < hi) g_free[addr + size] = hi - (addr + size);
    return true;
}

// [addr, addr + size) is a placeholder again: back on the books, or to the system when the window was let go meanwhile.
void put_back(uint64_t addr, uint64_t size) {
    std::lock_guard lk(g_mu);
    if (inside(g_base.load(std::memory_order_relaxed), addr, size)) g_free[addr] = size;
    else VirtualFree(P(addr), 0, MEM_RELEASE);
}

bool take(uint64_t addr, uint64_t size) {
    std::lock_guard lk(g_mu);
    return carve(addr, size);
}

bool replace(uint64_t addr, uint64_t size, bool write_watch) {
    return api().alloc(GetCurrentProcess(), P(addr), static_cast<SIZE_T>(size),
                       MEM_RESERVE | kReplacePlaceholder | (write_watch ? MEM_WRITE_WATCH : 0u), PAGE_READWRITE, nullptr, 0) == P(addr);
}
bool restore(uint64_t addr, uint64_t size) {
    return VirtualFree(P(addr), static_cast<SIZE_T>(size), MEM_RELEASE | kPreservePlaceholder) != 0;
}

// What the game will need of the window, once: a write-watched piece cut out of it, a page of it committed, written and reported, the
// piece given back, and a range across the cuts. Names the step that failed; nullptr when all of them work.
const char* try_out(uint64_t base) {
    constexpr uint64_t G = kAllocGranularity;
    if (!take(base + G, 2 * G)) return "cutting a piece out";
    if (!replace(base + G, 2 * G, true)) {
        put_back(base + G, 2 * G);
        return "a write-watched piece";
    }
    const bool committed = VirtualAlloc(P(base + G), kPage, MEM_COMMIT, PAGE_READWRITE) != nullptr;
    PVOID hit[4];
    ULONG_PTR n = std::size(hit);
    DWORD gran = 0;
    if (committed) *reinterpret_cast<volatile uint32_t*>(base + G) = 1;
    const bool watched = committed && GetWriteWatch(WRITE_WATCH_FLAG_RESET, P(base + G), kPage, hit, &n, &gran) == 0 && n == 1;
    if (!restore(base + G, 2 * G)) {
        VirtualFree(P(base + G), 0, MEM_RELEASE);
        return "giving a piece back";
    }
    put_back(base + G, 2 * G);
    if (!watched) return "the write watch of a piece";
    if (!take(base, 4 * G)) return "joining pieces";
    put_back(base, 4 * G);
    return nullptr;
}

}  // namespace

bool window_hold(uint64_t base) {
    if (g_base.load(std::memory_order_acquire)) return g_base.load(std::memory_order_acquire) == base;
    if (!api().ok()) {
        NXLOG_W(kTag, "alias window: this system has no placeholders (VirtualAlloc2, MapViewOfFile3)");
        return false;
    }
    if (api().alloc(GetCurrentProcess(), P(base), static_cast<SIZE_T>(kAliasSize), MEM_RESERVE | kReservePlaceholder, PAGE_NOACCESS, nullptr, 0) != P(base)) {
        NXLOG_W(kTag, "alias window: holding %llx+%llx failed, error %lu", U(base), U(kAliasSize), static_cast<unsigned long>(GetLastError()));
        return false;
    }
    {
        std::lock_guard lk(g_mu);
        g_free.clear();
        g_free[base] = kAliasSize;
        g_base.store(base, std::memory_order_release);
    }
    if (const char* step = try_out(base)) {
        NXLOG_W(kTag, "alias window: placeholders do not work here (%s, error %lu)", step, static_cast<unsigned long>(GetLastError()));
        window_let_go();
        return false;
    }
    return true;
}

void window_let_go() {
    std::lock_guard lk(g_mu);
    if (!g_base.load(std::memory_order_relaxed)) return;
    for (const auto& [addr, size] : g_free)
        if (!VirtualFree(P(addr), 0, MEM_RELEASE))
            NXLOG_E(kTag, "alias window: releasing %llx+%llx failed, error %lu", U(addr), U(size), static_cast<unsigned long>(GetLastError()));
    g_free.clear();
    g_base.store(0, std::memory_order_release);
}

bool window_owns(uint64_t addr, uint64_t size) { return inside(g_base.load(std::memory_order_acquire), addr, size); }

bool window_map_view(HANDLE section, uint64_t offset, uint64_t size, uint64_t at, bool writable) {
    if (!window_owns(at, size) || !take(at, size)) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return false;
    }
    if (api().map(section, GetCurrentProcess(), P(at), offset, static_cast<SIZE_T>(size), kReplacePlaceholder,
                  writable ? PAGE_READWRITE : PAGE_READONLY, nullptr, 0) == P(at)) return true;
    const DWORD e = GetLastError();
    put_back(at, size);
    SetLastError(e);
    return false;
}

bool window_unmap_view(uint64_t at, uint64_t size) {
    if (!api().unmap(GetCurrentProcess(), P(at), kPreservePlaceholder)) return false;
    put_back(at, size);
    return true;
}

// ---- include/nxrt/memory.h ---------------------------------------------------------------------------------------------

bool window_held() { return g_base.load(std::memory_order_acquire) != 0; }

bool host_range_is_free(uint64_t addr, uint64_t size) {
    const uint64_t base = g_base.load(std::memory_order_acquire);
    if (inside(base, addr, size)) {
        std::lock_guard lk(g_mu);
        It first, last;
        return covering(addr, size, &first, &last);
    }
    if (touches(base, addr, size)) return false;
    for (uint64_t cur = addr, end = addr + size; cur < end;) {
        MEMORY_BASIC_INFORMATION mi{};
        if (!VirtualQuery(P(cur), &mi, sizeof mi) || mi.State != MEM_FREE) return false;
        cur = reinterpret_cast<uint64_t>(mi.BaseAddress) + mi.RegionSize;
    }
    return true;
}

bool host_reserve_at(uint64_t addr, uint64_t size, bool write_watch) {
    const uint64_t base = g_base.load(std::memory_order_acquire);
    if (inside(base, addr, size)) {
        if (!take(addr, size)) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        if (replace(addr, size, write_watch)) return true;
        const DWORD e = GetLastError();
        put_back(addr, size);
        SetLastError(e);
        return false;
    }
    if (touches(base, addr, size)) {   // across an edge of the window: no single reservation can be there
        SetLastError(ERROR_INVALID_ADDRESS);
        return false;
    }
    void* p = VirtualAlloc(P(addr), static_cast<SIZE_T>(size), MEM_RESERVE | (write_watch ? MEM_WRITE_WATCH : 0u), PAGE_READWRITE);
    if (p == P(addr)) return true;
    if (p) VirtualFree(p, 0, MEM_RELEASE);
    return false;
}

bool host_release_at(uint64_t addr, uint64_t size) {
    if (!window_owns(addr, size)) return VirtualFree(P(addr), 0, MEM_RELEASE) != 0;
    if (!restore(addr, size)) return false;
    put_back(addr, size);
    return true;
}

}  // namespace nxrt::mem
