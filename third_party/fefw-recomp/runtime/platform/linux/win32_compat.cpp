#define _GNU_SOURCE
// SPDX-License-Identifier: GPL-3.0-or-later
// Linux implementation of the Win32 API subset declared in win32_compat.h (ADR 0002).
//
// Design notes:
//  - Handles are unique heap pointers to an Obj; a global table maps them to shared ownership so a wait or a thread
//    can keep an object alive after another handle was closed. A closed handle's pointer compares unequal to every
//    table key, so a stale handle fails cleanly instead of dereferencing freed memory.
//  - Virtual memory is real mmap/mprotect: reservations are PROT_NONE mappings, private commits are mprotect,
//    sections are memfd-backed shared mappings (so aliases of the same bytes work like the pagefile section did on
//    Windows), and lazy commit faults are handled by a SIGSEGV handler that dispatches Win32 vectored handlers.
//  - Synchronisation objects carry an ordinary std::mutex/condition_variable; the Win32 functions translate.
#include "win32_compat.h"

#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <link.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <cwctype>
#include <cctype>
#include <sys/sysinfo.h>
#include <sys/random.h>
#include <setjmp.h>
#include <random>
#include <sys/types.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// ---- errors -----------------------------------------------------------------------------------------------------
thread_local DWORD t_last_error = 0;

void set_error_from_errno(int e = errno) {
    switch (e) {
        case 0: t_last_error = ERROR_SUCCESS; break;
        case ENOENT: t_last_error = ERROR_FILE_NOT_FOUND; break;
        case EACCES: case EPERM: t_last_error = ERROR_ACCESS_DENIED; break;
        case EEXIST: t_last_error = ERROR_ALREADY_EXISTS; break;
        case ENOTEMPTY: t_last_error = ERROR_DIR_NOT_EMPTY; break;
        case EISDIR: t_last_error = ERROR_DIRECTORY; break;
        case ENOTDIR: t_last_error = ERROR_PATH_NOT_FOUND; break;
        case ENOMEM: t_last_error = ERROR_NOT_ENOUGH_MEMORY; break;
        case EINVAL: t_last_error = ERROR_INVALID_PARAMETER; break;
        case EBADF: t_last_error = ERROR_INVALID_HANDLE; break;
        case EMFILE: case ENFILE: t_last_error = ERROR_TOO_MANY_OPEN_FILES; break;
        case EXDEV: t_last_error = ERROR_NOT_SAME_DEVICE; break;
        case ENOSPC: t_last_error = ERROR_DISK_FULL; break;
        case EROFS: t_last_error = ERROR_WRITE_PROTECT; break;
        case EBUSY: case ETXTBSY: t_last_error = ERROR_SHARING_VIOLATION; break;
        case ENAMETOOLONG: t_last_error = ERROR_BUFFER_OVERFLOW; break;
        case EINTR: t_last_error = ERROR_OPERATION_ABORTED; break;
        case ENOSYS: case EOPNOTSUPP: t_last_error = ERROR_NOT_SUPPORTED; break;
        case EOVERFLOW: t_last_error = ERROR_BUFFER_OVERFLOW; break;
        case ETIMEDOUT: t_last_error = ERROR_TIMEOUT; break;
        case ESRCH: t_last_error = ERROR_NOT_FOUND; break;
        case EADDRINUSE: case EADDRNOTAVAIL: t_last_error = ERROR_INVALID_ADDRESS; break;
        default: t_last_error = static_cast<DWORD>(e); break;
    }
}

// ---- wide / narrow string helpers -------------------------------------------------------------------------------
std::string narrow(const wchar_t* s, size_t n = static_cast<size_t>(-1)) {
    if (!s) return {};
    if (n == static_cast<size_t>(-1)) n = std::wcslen(s);
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t c = static_cast<uint32_t>(s[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back('?');
        }
    }
    return out;
}

std::wstring widen(const char* s, size_t n = static_cast<size_t>(-1)) {
    if (!s) return {};
    if (n == static_cast<size_t>(-1)) n = std::strlen(s);
    std::wstring out;
    out.reserve(n);
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i++]);
        uint32_t cp = c;
        if (c < 0x80) {
            cp = c;
        } else if ((c >> 5) == 0x6 && i < n) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
        } else if ((c >> 4) == 0xE && i + 1 < n) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i++]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i++]) & 0x3F);
        } else if ((c >> 3) == 0x1E && i + 2 < n) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i++]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i++]) & 0x3F) << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
        } else {
            cp = 0xFFFD;
        }
        out.push_back(static_cast<wchar_t>(cp));
    }
    return out;
}

std::string narrow(const std::wstring& s) { return narrow(s.c_str(), s.size()); }
std::wstring widen(const std::string& s) { return widen(s.c_str(), s.size()); }

// Paths in the Windows API accept both separators; the filesystem here needs '/'.
std::string path_of(const std::wstring& w) {
    std::string s = narrow(w);
    for (char& c : s)
        if (c == '\\') c = '/';
    // Strip a leading drive letter when it is just a drive root (the code writes relative paths anyway).
    return s;
}
std::string path_of(const std::string& s) {
    std::string r = s;
    for (char& c : r)
        if (c == '\\') c = '/';
    return r;
}

// ---- handles and objects ----------------------------------------------------------------------------------------
enum class Kind { File, Event, Mutex, Semaphore, Timer, Thread, Process, Section, Snapshot, FiberHandle, Find };

struct Obj {
    explicit Obj(Kind k) : kind(k) {}
    virtual ~Obj() = default;
    const Kind kind;
};

// Each open handle is its own box keyed by its address, so duplicating or closing one handle never invalidates
// another handle to the same object (DuplicateHandle creates a new box sharing the Obj; CloseHandle erases only its own).
struct HandleBox { std::shared_ptr<Obj> obj; };
std::mutex g_handles_mu;
std::unordered_map<void*, HandleBox*> g_handles;

struct ThreadObj;
std::shared_ptr<ThreadObj> self_thread();

template <typename T>
std::shared_ptr<T> lookup(HANDLE h, Kind kind) {
    if (h == (HANDLE)(intptr_t)-1 || h == (HANDLE)(intptr_t)-2) {
        if (kind == Kind::Thread && h == (HANDLE)(intptr_t)-2) return std::dynamic_pointer_cast<T>(self_thread());
        return nullptr;
    }
    std::lock_guard lk(g_handles_mu);
    auto it = g_handles.find(h);
    if (it == g_handles.end()) return nullptr;
    auto p = std::dynamic_pointer_cast<T>(it->second->obj);
    if (!p || p->kind != kind) return nullptr;
    return p;
}

HANDLE add_obj(std::shared_ptr<Obj> o) {
    HandleBox* box = new HandleBox{std::move(o)};
    std::lock_guard lk(g_handles_mu);
    g_handles[box] = box;
    return box;
}

struct FileObj : Obj {
    explicit FileObj(int f) : Obj(Kind::File), fd(f) {}
    ~FileObj() override { if (fd >= 0) ::close(fd); }
    int fd;
};

struct SectionObj : Obj {
    SectionObj() : Obj(Kind::Section) {}
    ~SectionObj() override { if (fd >= 0) ::close(fd); }
    struct View { uint64_t addr = 0, offset = 0, size = 0; int access_prot = 0; };
    int fd = -1;
    uint64_t size = 0;
    bool reserve_only = false;
    std::string name;
    std::vector<View> views;        // mapped views of this section, so commit/protect reaches every view
    std::vector<uint8_t> page_prot; // reserve_only sections: per 4 KiB page, 0 uncommitted, else PAGE_* value
};

struct SnapshotObj : Obj {
    SnapshotObj() : Obj(Kind::Snapshot) {}
    std::vector<uint32_t> tids;
    std::vector<uint32_t> pids;
    size_t index = 0;
};

struct FindObj : Obj {
    FindObj() : Obj(Kind::Find) {}
    std::vector<WIN32_FIND_DATAW> entries;
    size_t index = 0;
};

// ---- memory registry --------------------------------------------------------------------------------------------
struct MemRegion {
    uint64_t base = 0;
    uint64_t size = 0;
    uint64_t alloc_base = 0;
    uint64_t alloc_size = 0;
    bool view = false;            // a MapViewOfFile mapping (committed pages can be PAGE_NOACCESS without being reserved)
    bool write_watch = false;
    DWORD type = MEM_PRIVATE;
    std::vector<uint8_t> prot;    // per page: 0 = reserved / uncommitted, else PAGE_* value
    std::shared_ptr<SectionObj> section;   // section and offset when this region is a section view
    uint64_t section_offset = 0;
    uint64_t page() const { return 4096; }
};

std::recursive_mutex g_mem_mu;
std::map<uint64_t, MemRegion> g_mem;   // keyed by base, non-overlapping

DWORD prot_from_posix(int p) {
    if (p & PROT_EXEC) return (p & PROT_WRITE) ? PAGE_EXECUTE_READWRITE : ((p & PROT_READ) ? PAGE_EXECUTE_READ : PAGE_EXECUTE);
    if (p & PROT_WRITE) return PAGE_READWRITE;
    if (p & PROT_READ) return PAGE_READONLY;
    return PAGE_NOACCESS;
}
int posix_from_prot(DWORD p) {
    int r = 0;
    if (p & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) r |= PROT_READ;
    if (p & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) r |= PROT_WRITE;
    if (p & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) r |= PROT_EXEC;
    return r;
}

struct MapEntry { uint64_t start, end; char perms[5]; std::string path; };
// /proc/self/maps is parsed once and reused: VirtualQuery over a free range used to re-read and re-parse the whole file
// per call, which turned the runtime's 60 GiB VAMM granule scan (about a million VirtualQuery calls) into a hang.
std::recursive_mutex g_maps_mu;
std::vector<MapEntry> g_maps_entries;
uint64_t g_maps_loaded_gen = 0;
std::chrono::steady_clock::time_point g_maps_loaded_at{};
std::atomic<uint64_t> g_maps_gen{1};

void invalidate_maps() { g_maps_gen.fetch_add(1, std::memory_order_acq_rel); }

void load_maps_locked() {
    // Capture the generation before reading the snapshot. Another thread can create or release a direct mapping (and
    // bump g_maps_gen) while /proc/self/maps is read; storing the generation observed at the end would stamp the older
    // snapshot as current and hide that mapping until the 500 ms refresh. For example the audio pacing thread probes a
    // sample buffer through is_mapped() while another thread stages IPC buffers with _aligned_malloc(), which made
    // guest_readable() intermittently reject valid buffers.
    const uint64_t gen = g_maps_gen.load(std::memory_order_acquire);
    g_maps_entries.clear();
    const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        // Read the file in one go and parse the lines by hand: this runs again for external mappings and on the
        // periodic refresh, and per-line fopen/sscanf cost milliseconds with a fragmented address map.
        std::string data;
        char buf[65536];
        for (;;) {
            const ssize_t n = ::read(fd, buf, sizeof buf);
            if (n <= 0) break;
            data.append(buf, static_cast<size_t>(n));
        }
        ::close(fd);
        const auto hexval = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const char* p = data.data();
        const char* const end = p + data.size();
        while (p < end) {
            const char* line = p;
            const char* nl = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
            const char* le = nl ? nl : end;
            p = nl ? nl + 1 : end;
            const char* q = line;
            uint64_t s = 0, e = 0;
            bool any = false;
            while (q < le) {
                const int h = hexval(*q);
                if (h < 0) break;
                s = (s << 4) | static_cast<uint64_t>(h);
                any = true;
                ++q;
            }
            if (!any || q >= le || *q != '-') continue;
            ++q;
            any = false;
            while (q < le) {
                const int h = hexval(*q);
                if (h < 0) break;
                e = (e << 4) | static_cast<uint64_t>(h);
                any = true;
                ++q;
            }
            if (!any || q >= le || *q != ' ' || q + 5 > le) continue;
            ++q;
            MapEntry m{s, e, {q[0], q[1], q[2], q[3], 0}, {}};
            q += 4;
            for (int tok = 0; tok < 3; ++tok) {   // offset, dev, inode
                while (q < le && *q == ' ') ++q;
                while (q < le && *q != ' ') ++q;
            }
            if (q < le) {
                while (q < le && *q == ' ') ++q;
                const char* pe = le;
                while (pe > q && (pe[-1] == '\r' || pe[-1] == ' ')) --pe;
                if (pe > q) m.path.assign(q, static_cast<size_t>(pe - q));
            }
            g_maps_entries.push_back(std::move(m));
        }
    }
    g_maps_loaded_gen = gen;
    g_maps_loaded_at = std::chrono::steady_clock::now();
}

// Caller holds g_maps_mu.
const std::vector<MapEntry>& maps_locked_refresh() {
    const uint64_t gen = g_maps_gen.load(std::memory_order_acquire);
    const auto now = std::chrono::steady_clock::now();
    if (g_maps_loaded_gen != gen || g_maps_loaded_at.time_since_epoch().count() == 0 ||
        now - g_maps_loaded_at > std::chrono::milliseconds(500)) {
        load_maps_locked();
    }
    return g_maps_entries;
}

// The kernel's own lookup of one mapping (PROCMAP_QUERY on /proc/self/maps, Linux 6.11). Reading the whole list takes
// longer the more mappings there are, and write protection splits the guest's memory into tens of thousands of them on a
// card that keeps pool copies: 20 to 40 ms and more a read, on the game's own thread each time it maps memory while the
// world streams in. Declared here because the build's kernel headers may be older than the kernel the game runs on.
struct ProcmapQuery {
    uint64_t size, query_flags, query_addr;
    uint64_t vma_start, vma_end, vma_flags, vma_page_size, vma_offset, inode;
    uint32_t dev_major, dev_minor, vma_name_size, build_id_size;
    uint64_t vma_name_addr, build_id_addr;
};
static_assert(sizeof(ProcmapQuery) == 104, "the kernel's struct procmap_query");
constexpr unsigned long kProcmapQuery = _IOWR('f', 17, ProcmapQuery);
constexpr uint64_t kVmaRead = 1, kVmaWrite = 2, kVmaExec = 4, kVmaShared = 8, kCoveringOrNext = 0x10;

struct MapInfo {
    uint64_t start = 0, end = 0;
    int prot = 0;          // PROT_* bits
    bool mapped = false;   // shared or backed by a file
};

// The mapping that holds addr. False when there is none; next is then where the following one starts (UINT64_MAX: none).
bool map_at(uint64_t addr, MapInfo& out, uint64_t* next = nullptr) {
    if (next) *next = UINT64_MAX;
    static const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    static std::atomic<bool> have_query{fd >= 0};
    if (have_query.load(std::memory_order_relaxed)) {
        ProcmapQuery q{};
        q.size = sizeof q;
        q.query_flags = kCoveringOrNext;
        q.query_addr = addr;
        int r;
        do r = ::ioctl(fd, kProcmapQuery, &q); while (r != 0 && errno == EINTR);
        if (r == 0) {
            if (q.vma_start > addr) {
                if (next) *next = q.vma_start;
                return false;
            }
            out.start = q.vma_start;
            out.end = q.vma_end;
            out.prot = (q.vma_flags & kVmaRead ? PROT_READ : 0) | (q.vma_flags & kVmaWrite ? PROT_WRITE : 0) |
                       (q.vma_flags & kVmaExec ? PROT_EXEC : 0);
            out.mapped = (q.vma_flags & kVmaShared) != 0 || q.inode != 0;
            return true;
        }
        if (errno == ENOENT) return false;
        have_query.store(false, std::memory_order_relaxed);   // an older kernel, or a sandbox that refuses it
    }
    std::lock_guard<std::recursive_mutex> lk(g_maps_mu);
    const std::vector<MapEntry>& maps = maps_locked_refresh();
    const auto it = std::upper_bound(maps.begin(), maps.end(), addr, [](uint64_t a, const MapEntry& m) { return a < m.end; });
    if (it == maps.end()) return false;
    if (addr < it->start) {
        if (next) *next = it->start;
        return false;
    }
    out.start = it->start;
    out.end = it->end;
    out.prot = (it->perms[0] == 'r' ? PROT_READ : 0) | (it->perms[1] == 'w' ? PROT_WRITE : 0) | (it->perms[2] == 'x' ? PROT_EXEC : 0);
    out.mapped = it->perms[3] == 's' || !it->path.empty();
    return true;
}

// Removes [base, base + size) from the cached maps snapshot after a registered mapping is released. Avoiding a full
// /proc/self/maps reload for every UnmapPhysicalMemory keeps VirtualQuery cheap while many small mappings come and go.
void maps_remove_range(uint64_t base, uint64_t size) {
    std::lock_guard<std::recursive_mutex> lk(g_maps_mu);
    if (g_maps_loaded_at.time_since_epoch().count() == 0) return;
    const uint64_t end = base + size;
    if (end < base) return;
    std::vector<MapEntry> out;
    out.reserve(g_maps_entries.size() + 1);
    for (MapEntry e : g_maps_entries) {
        if (e.end <= base || e.start >= end) {
            out.push_back(std::move(e));
            continue;
        }
        if (e.start < base) {
            MapEntry l = e;
            l.end = base;
            out.push_back(std::move(l));
        }
        if (e.end > end) {
            MapEntry r = e;
            r.start = end;
            out.push_back(std::move(r));
        }
    }
    g_maps_entries.swap(out);
}

MemRegion* find_region_locked(uint64_t addr, uint64_t* page_index = nullptr) {
    auto it = g_mem.upper_bound(addr);
    if (it == g_mem.begin()) return nullptr;
    --it;
    MemRegion& r = it->second;
    if (addr < r.base || addr >= r.base + r.size) return nullptr;
    if (page_index) *page_index = (addr - r.base) / 4096;
    return &r;
}

void record_region(uint64_t base, uint64_t size, bool view, DWORD type, bool write_watch, uint64_t alloc_base, uint64_t alloc_size, DWORD initial_prot,
                   std::shared_ptr<SectionObj> section = nullptr, uint64_t section_offset = 0, bool add_view = false, int view_access = -1) {
    MemRegion r;
    r.base = base;
    r.size = size;
    r.alloc_base = alloc_base;
    r.alloc_size = alloc_size;
    r.view = view;
    r.type = type;
    r.write_watch = write_watch;
    r.prot.assign((size + 4095) / 4096, initial_prot == PAGE_NOACCESS ? 0 : static_cast<uint8_t>(initial_prot));
    r.section = section;
    r.section_offset = section_offset;
    if (section) {
        const size_t pages = static_cast<size_t>((section->size + 4095) / 4096);
        if (section->page_prot.size() < pages) section->page_prot.resize(pages, 0);
        if (add_view) section->views.push_back(SectionObj::View{base, section_offset, size, view_access >= 0 ? view_access : posix_from_prot(initial_prot)});
    }
    g_mem[base] = std::move(r);
}

void section_remove_view_locked(const MemRegion& r) {
    if (!r.section) return;
    auto& vs = r.section->views;
    for (size_t i = 0; i < vs.size(); ++i)
        if (vs[i].addr == r.base) { vs.erase(vs.begin() + static_cast<std::ptrdiff_t>(i)); break; }
}

// Windows commits and protects section pages for every view of the section. Apply a protection change made through
// one view (commit, VirtualProtect, decommit) to the section page table and to every mapped view's pages.
bool section_apply_locked(const MemRegion& region, uint64_t start, uint64_t end, DWORD prot, bool commit) {
    SectionObj& s = *region.section;
    const uint64_t so = region.section_offset + (start - region.base);
    const uint64_t len = end - start;
    if (so > s.size || len > s.size - so) { SetLastError(ERROR_INVALID_ADDRESS); return false; }
    const size_t pages = static_cast<size_t>((s.size + 4095) / 4096);
    if (s.page_prot.size() < pages) s.page_prot.resize(pages, 0);
    const uint64_t p0 = so / 4096, p1 = (so + len + 4095) / 4096;
    if (!commit) {
        // VirtualProtect and MEM_DECOMMIT need already-committed section pages (a commit through
        // VirtualAlloc(MEM_COMMIT) is what creates them).
        for (uint64_t p = p0; p < p1 && p < s.page_prot.size(); ++p) {
            if (s.page_prot[p] == 0) { SetLastError(ERROR_INVALID_ADDRESS); return false; }
        }
    }
    const uint8_t recorded = prot == 0 ? 0 : static_cast<uint8_t>(prot);
    for (uint64_t p = p0; p < p1 && p < s.page_prot.size(); ++p) s.page_prot[p] = recorded;
    for (const auto& v : s.views) {
        const uint64_t lo = std::max(so, v.offset), hi = std::min(so + len, v.offset + v.size);
        if (lo >= hi) continue;
        const uint64_t addr = v.addr + (lo - v.offset);
        int p = prot == 0 ? 0 : posix_from_prot(prot);
        if (!(v.access_prot & PROT_WRITE)) p &= ~PROT_WRITE;
        if (!(v.access_prot & PROT_READ)) p &= ~(PROT_READ | PROT_EXEC);
        if (::mprotect(reinterpret_cast<void*>(addr), hi - lo, p) != 0) { set_error_from_errno(); return false; }
        auto it = g_mem.find(v.addr);
        if (it != g_mem.end()) {
            const uint64_t q0 = (lo - v.offset) / 4096, q1 = (hi - v.offset + 4095) / 4096;
            for (uint64_t q = q0; q < q1 && q < it->second.prot.size(); ++q) it->second.prot[q] = recorded;
        }
    }
    return true;
}

bool page_protect_range(uint64_t start, uint64_t size, DWORD prot) {
    const int p = posix_from_prot(prot);
    return ::mprotect(reinterpret_cast<void*>(start), size, p) == 0;
}

// ---- dma-buf-backed guest pages ---------------------------------------------------------------------------------
// A GPU pool chunk can be backed by a Vulkan GTT allocation exported as a dma-buf (nvn_gpu_pool.cpp): the VkBuffer
// then refers to a native amdgpu BO instead of a userptr BO, whose pages RADV/amdgpu re-pins on every submission
// (about 8 us per MiB of BO list in the kernel, tens of ms per frame on a multi-GiB pool). The guest address range
// is remapped MAP_FIXED onto the dma-buf, keeping the reservation's per-page protection; the bytes the guest wrote
// before the import are copied into the BO. VirtualFree(MEM_DECOMMIT) zeroes dma-buf pages explicitly (MADV_DONTNEED
// is not supported on a dma-buf mapping) and mprotects them no-access; VirtualAlloc(MEM_COMMIT) re-enables them on
// the same BO pages. On chunk destruction the range is replaced by anonymous private pages again.
std::map<uint64_t, uint64_t> g_dmabuf_ranges;   // base -> size, under g_mem_mu; disjoint

bool dmabuf_overlaps_locked(uint64_t b, uint64_t e) {
    auto it = g_dmabuf_ranges.upper_bound(b);
    if (it != g_dmabuf_ranges.begin()) {
        auto p = std::prev(it);
        if (p->first + p->second > b) return true;
    }
    return it != g_dmabuf_ranges.end() && it->first < e;
}

// A transition that replaces the guest mapping of a dma-buf range is serialized by g_mem_mu, but ordinary guest CPU
// writes do not take that lock. While a transition is active the range's writable pages are made read-only first;
// a write fault on any address in the active range parks in the signal handler until the new mapping and its final
// permissions are in place, then retries the instruction against the new mapping. That closes the copy/MAP_FIXED
// window in which a concurrent guest write could otherwise be lost (background pool imports race with the game's CPU
// writes as well as render-thread imports).
std::atomic<uint64_t> g_dmabuf_transition_lo{0};
std::atomic<uint64_t> g_dmabuf_transition_hi{0};
std::atomic<uint32_t> g_dmabuf_transition_gen{0};
// Recent transition ranges (ring, single writer under g_mem_mu): a signal handler can run just after the transition
// cleared the active flag. A fault from that window is retried when the page's current VMA permissions allow it.
constexpr int kDmabufRecent = 8;
std::atomic<uint64_t> g_dmabuf_recent_lo[kDmabufRecent];
std::atomic<uint64_t> g_dmabuf_recent_hi[kDmabufRecent];
std::atomic<uint32_t> g_dmabuf_recent_next{0};
std::atomic<uint64_t> g_dmabuf_ref_cache_lo{0};
std::atomic<uint64_t> g_dmabuf_ref_cache_hi{0};

void dmabuf_transition_begin(uint64_t base, uint64_t size) {
    g_dmabuf_transition_lo.store(base, std::memory_order_relaxed);
    g_dmabuf_transition_hi.store(base + size, std::memory_order_release);
    const uint32_t i = g_dmabuf_recent_next.fetch_add(1, std::memory_order_relaxed) % kDmabufRecent;
    g_dmabuf_recent_lo[i].store(base, std::memory_order_relaxed);
    g_dmabuf_recent_hi[i].store(base + size, std::memory_order_release);
}

void dmabuf_transition_end() {
    g_dmabuf_transition_hi.store(0, std::memory_order_release);
    g_dmabuf_transition_gen.fetch_add(1, std::memory_order_acq_rel);
    ::syscall(SYS_futex, reinterpret_cast<uint32_t*>(&g_dmabuf_transition_gen), FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
}

// Called from fault_signal_handler before any vectored handler: wait until the active mapping replacement is finished.
// Returns true when addr was inside an active transition range (the caller retries the faulting instruction).
bool dmabuf_transition_wait(uint64_t addr) {
    uint64_t hi = g_dmabuf_transition_hi.load(std::memory_order_acquire);
    if (!hi) return false;
    const uint64_t lo = g_dmabuf_transition_lo.load(std::memory_order_relaxed);
    if (addr < lo || addr >= hi) return false;
    while (g_dmabuf_transition_hi.load(std::memory_order_acquire) != 0) {
        const uint32_t gen = g_dmabuf_transition_gen.load(std::memory_order_acquire);
        if (g_dmabuf_transition_hi.load(std::memory_order_acquire) == 0) break;
        ::syscall(SYS_futex, reinterpret_cast<uint32_t*>(&g_dmabuf_transition_gen), FUTEX_WAIT_PRIVATE, gen, nullptr, nullptr, nullptr);
    }
    return true;   // the retry runs against the new mapping
}

bool dmabuf_recent_has(uint64_t addr) {
    for (int i = 0; i < kDmabufRecent; ++i) {
        const uint64_t hi = g_dmabuf_recent_hi[i].load(std::memory_order_acquire);
        if (hi && addr >= g_dmabuf_recent_lo[i].load(std::memory_order_relaxed) && addr < hi) return true;
    }
    return false;
}

// Slow, async-signal-safe check used only for an unhandled fault in a recently transitioned dma-buf range: read the
// current perms for the faulting page straight from /proc/self/maps. True when the access may now succeed (a stale
// fault from a mapping transition lets the instruction retry), false when it is genuinely still inaccessible.
bool dmabuf_page_accessible_now(uint64_t addr, bool write) {
    const int fd = static_cast<int>(::syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) return false;
    char buf[4096];
    char line[512];
    size_t line_len = 0;
    bool found = false, allowed = false;
    for (;;) {
        const ssize_t n = static_cast<ssize_t>(::syscall(SYS_read, fd, buf, sizeof buf));
        if (n <= 0) break;
        for (ssize_t i = 0; i < n && !found; ++i) {
            const char c = buf[i];
            if (c == '\n') {
                if (line_len) {
                    line[line_len < sizeof line ? line_len : sizeof line - 1] = '\0';
                    const char* p = line;
                    uint64_t s = 0, e = 0;
                    bool any = false;
                    while (*p) {
                        const int h = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;
                        if (h < 0) break;
                        s = (s << 4) | static_cast<uint64_t>(h);
                        any = true;
                        ++p;
                    }
                    if (any && *p == '-') {
                        ++p;
                        any = false;
                        while (*p) {
                            const int h = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;
                            if (h < 0) break;
                            e = (e << 4) | static_cast<uint64_t>(h);
                            any = true;
                            ++p;
                        }
                        if (any && *p == ' ' && p[1] == 'r') {
                            p += 1;
                            if (addr >= s && addr < e) {
                                found = true;
                                allowed = (p[0] == 'r') && (!write || p[1] == 'w');
                            }
                        }
                    }
                }
                line_len = 0;
            } else if (line_len < sizeof line - 1) {
                line[line_len++] = c;
            }
        }
        if (found) break;
    }
    ::syscall(SYS_close, fd);
    return found && allowed;
}

bool dmabuf_apply_perms_to_locked(uint64_t map_base, uint64_t table_base, uint64_t size) {
    for (uint64_t pos = 0; pos < size;) {
        const uint64_t a = table_base + pos;
        int prot = PROT_NONE;
        uint64_t next = size;
        if (MemRegion* r = find_region_locked(a)) {
            const size_t p = static_cast<size_t>((a - r->base) / 4096);
            const uint8_t pr = p < r->prot.size() ? r->prot[p] : 0;
            prot = pr ? posix_from_prot(pr) : PROT_NONE;
            size_t q = p + 1;
            while (q < r->prot.size()) {
                const uint8_t pr2 = r->prot[q];
                const int prot2 = pr2 ? posix_from_prot(pr2) : PROT_NONE;
                if (prot2 != prot) break;
                ++q;
            }
            const uint64_t end_addr = r->base + static_cast<uint64_t>(q) * 4096;
            if (end_addr > table_base) next = std::min(size, end_addr - table_base);
        }
        if (::mprotect(reinterpret_cast<void*>(map_base + pos), next - pos, prot) != 0) return false;
        pos = next;
    }
    return true;
}

bool dmabuf_apply_perms_locked(uint64_t base, uint64_t size) { return dmabuf_apply_perms_to_locked(base, base, size); }

// Take write permission away from the range's writable pages before copying; a guest store from another thread then
// faults and waits in dmabuf_transition_wait until the replacement mapping is complete and final perms are restored.
bool dmabuf_stop_writes_locked(uint64_t base, uint64_t size) {
    for (uint64_t pos = 0; pos < size;) {
        const uint64_t a = base + pos;
        MemRegion* r = find_region_locked(a);
        if (!r) return false;
        const size_t p = static_cast<size_t>((a - r->base) / 4096);
        const uint8_t pr = p < r->prot.size() ? r->prot[p] : 0;
        const int prot = pr ? posix_from_prot(pr) : 0;
        size_t q = p + 1;
        while (q < r->prot.size()) {
            const uint8_t pr2 = r->prot[q];
            const int prot2 = pr2 ? posix_from_prot(pr2) : 0;
            if (prot2 != prot) break;
            ++q;
        }
        const uint64_t end_addr = r->base + static_cast<uint64_t>(q) * 4096;
        const uint64_t len = std::min(end_addr, base + size) - a;
        if (prot & PROT_WRITE) {
            if (::mprotect(reinterpret_cast<void*>(a), len, (prot & ~PROT_WRITE) | PROT_READ) != 0) return false;
        }
        pos = a + len - base;
    }
    return true;
}

// Move a prepared mapping [src, src+size) onto [dst, dst+size) one final-protection run at a time. mremap of a
// single VMA is supported by old kernels; moving several VMAs in one call required Linux 6.17, so mixed pfn/page
// protections (split VMAs) are moved independently on the destination to keep 6.12 and older working.
bool dmabuf_move_mapping_locked(uint64_t src, uint64_t dst, uint64_t size) {
    for (uint64_t pos = 0; pos < size;) {
        const uint64_t a = dst + pos;
        int prot = PROT_NONE;
        uint64_t next = size;
        if (MemRegion* r = find_region_locked(a)) {
            const size_t p = static_cast<size_t>((a - r->base) / 4096);
            const uint8_t pr = p < r->prot.size() ? r->prot[p] : 0;
            prot = pr ? posix_from_prot(pr) : PROT_NONE;
            size_t q = p + 1;
            while (q < r->prot.size()) {
                const uint8_t pr2 = r->prot[q];
                const int prot2 = pr2 ? posix_from_prot(pr2) : PROT_NONE;
                if (prot2 != prot) break;
                ++q;
            }
            const uint64_t end_addr = r->base + static_cast<uint64_t>(q) * 4096;
            if (end_addr > dst) next = std::min(size, end_addr - dst);
        }
        const uint64_t len = next - pos;
        void* got = ::mremap(reinterpret_cast<void*>(src + pos), static_cast<size_t>(len), static_cast<size_t>(len),
                             MREMAP_MAYMOVE | MREMAP_FIXED, reinterpret_cast<void*>(dst + pos));
        if (got != reinterpret_cast<void*>(dst + pos)) {
            if (got != MAP_FAILED) ::munmap(got, static_cast<size_t>(len));
            // Only the still-unmoved suffix belongs to this temporary mapping. Never unmap from src over
            // [src, src+pos): those holes were freed by earlier mremap calls and another thread or library
            // may already have allocated there.
            ::munmap(reinterpret_cast<void*>(src + pos), static_cast<size_t>(size - pos));
            return false;
        }
        pos = next;
    }
    return true;
}

int dmabuf_bind_locked(uint64_t base, uint64_t size, int fd) {
    if (!size || (base & 0xFFF) || (size & 0xFFF) || fd < 0) return 0;
    const uint64_t end = base + size;
    if (end < base || dmabuf_overlaps_locked(base, end)) return 0;
    // Every page must already be in one of our private reservations: the reservation's prot table stays the source
    // of truth for VirtualQuery/VirtualProtect/VirtualAlloc.
    for (uint64_t a = base; a < end;) {
        MemRegion* r = find_region_locked(a);
        if (!r || r->view || r->section) return 0;
        a = std::min(end, r->base + r->size);
    }
    void* tmp = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (tmp == MAP_FAILED) return 0;
    dmabuf_transition_begin(base, size);
    bool ok = false;
    bool failed_mapped = false;
    bool stopped = dmabuf_stop_writes_locked(base, size);
    if (stopped) {
        for (uint64_t a = base; a < end; a += 4096) {
            MemRegion* r = find_region_locked(a);
            const size_t p = r ? static_cast<size_t>((a - r->base) / 4096) : 0;
            const uint8_t pr = r && p < r->prot.size() ? r->prot[p] : 0;
            if (pr && (posix_from_prot(pr) & PROT_READ))
                std::memcpy(static_cast<uint8_t*>(tmp) + (a - base), reinterpret_cast<const void*>(a), 4096);
            else
                std::memset(static_cast<uint8_t*>(tmp) + (a - base), 0, 4096);
        }
        // Map the dma-buf writable like the original path: mapping it PROT_NONE and mprotecting it up later left
        // pages unreadable on amdgpu. The old pages are read-only while copying and write faults park until the
        // final per-page protections are applied below.
        void* got = ::mmap(reinterpret_cast<void*>(base), size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
        if (got == reinterpret_cast<void*>(base)) {
            if (dmabuf_apply_perms_locked(base, size)) {
                g_dmabuf_ranges[base] = size;
                ok = true;
            } else {
                // mprotect failed after the mapping was replaced: rebuild the old anonymous mapping from the copy
                // before returning, so the caller may safely free the dma-buf BO.
                bool restored = false;
                void* rb = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (rb != MAP_FAILED) {
                    std::memcpy(rb, tmp, size);
                    if (dmabuf_apply_perms_to_locked(reinterpret_cast<uint64_t>(rb), base, size)) {
                        // The move helper unmaps only the source suffix on failure, or has moved every
                        // run on success; never munmap the source range (its earlier runs are already holes).
                        restored = dmabuf_move_mapping_locked(reinterpret_cast<uint64_t>(rb), base, size);
                    } else {
                        ::munmap(rb, size);   // no run was moved, so the whole temporary mapping is still ours
                    }
                }
                if (!restored) {
                    // The dma-buf mapping (or part of it) is still installed. Keep it recorded and report an explicit
                    // failed state: the import fails and the caller keeps the BO alive instead of freeing it.
                    g_dmabuf_ranges[base] = size;
                    if (!dmabuf_apply_perms_locked(base, size))
                        ::dprintf(2, "nxrt: dma-buf bind %llx+%llx failed and its permissions remain inconsistent\n",
                                  (unsigned long long)base, (unsigned long long)size);
                    failed_mapped = true;
                }
            }
        } else {
            if (got != MAP_FAILED) ::munmap(got, size);
            if (!dmabuf_apply_perms_locked(base, size)) {
                failed_mapped = true;
                ::dprintf(2, "nxrt: dma-buf bind %llx+%llx could not restore old page permissions\n",
                          (unsigned long long)base, (unsigned long long)size);
            }
        }
    } else {
        if (!dmabuf_apply_perms_locked(base, size)) {
            failed_mapped = true;
            ::dprintf(2, "nxrt: dma-buf bind %llx+%llx could not restore page permissions after stopping writes\n",
                      (unsigned long long)base, (unsigned long long)size);
        }
    }
    ::munmap(tmp, size);
    dmabuf_transition_end();
    if (ok) return 1;
    return failed_mapped ? 2 : 0;
}

bool dmabuf_unbind_locked(uint64_t base, uint64_t size) {
    auto it = g_dmabuf_ranges.find(base);
    if (it == g_dmabuf_ranges.end() || it->second != size) return false;
    void* tmp = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tmp == MAP_FAILED) return false;
    dmabuf_transition_begin(base, size);
    bool ok = false;
    bool tmp_owned = true;
    bool stopped = dmabuf_stop_writes_locked(base, size);
    if (stopped) {
        for (uint64_t a = base; a < base + size; a += 4096) {
            MemRegion* r = find_region_locked(a);
            if (!r) continue;
            const size_t p = static_cast<size_t>((a - r->base) / 4096);
            const uint8_t pr = p < r->prot.size() ? r->prot[p] : 0;
            if (pr && (posix_from_prot(pr) & PROT_READ))
                std::memcpy(static_cast<uint8_t*>(tmp) + (a - base), reinterpret_cast<const void*>(a), 4096);
        }
        if (dmabuf_apply_perms_to_locked(reinterpret_cast<uint64_t>(tmp), base, size)) {
            // Ownership of the temporary mapping passes to the move helper: it unmaps only the suffix on
            // failure (moved runs are already freed holes) and leaves nothing to unmap on success.
            tmp_owned = false;
            if (dmabuf_move_mapping_locked(reinterpret_cast<uint64_t>(tmp), base, size)) {
                g_dmabuf_ranges.erase(it);
                ok = true;
            } else if (!dmabuf_apply_perms_locked(base, size)) {
                ::dprintf(2, "nxrt: dma-buf unbind %llx+%llx failed and its permissions remain inconsistent\n",
                          (unsigned long long)base, (unsigned long long)size);
            }
        } else if (!dmabuf_apply_perms_locked(base, size)) {
            ::dprintf(2, "nxrt: dma-buf unbind %llx+%llx could not restore old page permissions\n",
                      (unsigned long long)base, (unsigned long long)size);
        }
    } else if (!dmabuf_apply_perms_locked(base, size)) {
        ::dprintf(2, "nxrt: dma-buf unbind %llx+%llx could not restore page permissions after stopping writes\n",
                  (unsigned long long)base, (unsigned long long)size);
    }
    if (tmp_owned) ::munmap(tmp, size);
    dmabuf_transition_end();
    return ok;
}

// ---- signals / vectored exception handlers ---------------------------------------------------------------------
struct VectoredHandler {
    PVECTORED_EXCEPTION_HANDLER fn;
    PVOID handle;
    bool active;
};
std::mutex g_veh_mu;
std::vector<VectoredHandler> g_veh;
std::atomic<uint64_t> g_veh_next{1};
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_top_filter{nullptr};

void context_from_ucontext(CONTEXT* c, const ucontext_t* uc) {
    std::memset(c, 0, sizeof *c);
    c->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const auto& g = uc->uc_mcontext.gregs;
    c->Rax = static_cast<DWORD64>(g[REG_RAX]);
    c->Rcx = static_cast<DWORD64>(g[REG_RCX]);
    c->Rdx = static_cast<DWORD64>(g[REG_RDX]);
    c->Rbx = static_cast<DWORD64>(g[REG_RBX]);
    c->Rsp = static_cast<DWORD64>(g[REG_RSP]);
    c->Rbp = static_cast<DWORD64>(g[REG_RBP]);
    c->Rsi = static_cast<DWORD64>(g[REG_RSI]);
    c->Rdi = static_cast<DWORD64>(g[REG_RDI]);
    c->R8 = static_cast<DWORD64>(g[REG_R8]);
    c->R9 = static_cast<DWORD64>(g[REG_R9]);
    c->R10 = static_cast<DWORD64>(g[REG_R10]);
    c->R11 = static_cast<DWORD64>(g[REG_R11]);
    c->R12 = static_cast<DWORD64>(g[REG_R12]);
    c->R13 = static_cast<DWORD64>(g[REG_R13]);
    c->R14 = static_cast<DWORD64>(g[REG_R14]);
    c->R15 = static_cast<DWORD64>(g[REG_R15]);
    c->Rip = static_cast<DWORD64>(g[REG_RIP]);
    c->EFlags = static_cast<DWORD>(g[REG_EFL]);
}

extern thread_local sigjmp_buf* t_fault_catch;   // C-level fault guard (runs after vectored handlers, before the top filter)

LONG dispatch_exception(EXCEPTION_RECORD& rec, CONTEXT& ctx) {
    EXCEPTION_POINTERS ep{&rec, &ctx};
    // The common path is a write-watch write fault: keep it allocation-free.
    PVECTORED_EXCEPTION_HANDLER stack_handlers[16];
    size_t n = 0;
    std::vector<PVECTORED_EXCEPTION_HANDLER> extra;
    {
        std::lock_guard lk(g_veh_mu);
        for (const auto& h : g_veh) {
            if (!h.active) continue;
            if (n < std::size(stack_handlers)) stack_handlers[n++] = h.fn;
            else extra.push_back(h.fn);
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const LONG r = stack_handlers[i](&ep);
        if (r != EXCEPTION_CONTINUE_SEARCH) return r;
    }
    for (auto fn : extra) {
        const LONG r = fn(&ep);
        if (r != EXCEPTION_CONTINUE_SEARCH) return r;
    }
    if (t_fault_catch) return EXCEPTION_CONTINUE_SEARCH;   // the guard takes it; skip SetUnhandledExceptionFilter
    if (auto top = g_top_filter.load()) {
        const LONG r = top(&ep);
        if (r != EXCEPTION_CONTINUE_SEARCH) return r;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

thread_local sigjmp_buf* t_fault_catch = nullptr;

void fault_signal_handler(int sig, siginfo_t* info, void* ucontext) {
    ucontext_t* uc = static_cast<ucontext_t*>(ucontext);
    EXCEPTION_RECORD rec{};
    CONTEXT ctx{};
    context_from_ucontext(&ctx, uc);
    const uint64_t addr = reinterpret_cast<uint64_t>(info ? info->si_addr : nullptr);
    const auto& g = uc->uc_mcontext.gregs;
    bool write = false;
    if (sig == SIGSEGV || sig == SIGBUS) {
        if (dmabuf_transition_wait(addr)) return;   // retry after the mapping replacement completed
        rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
        rec.NumberParameters = 2;
        write = (static_cast<unsigned long>(g[REG_ERR]) & 2u) != 0;
        rec.ExceptionInformation[0] = write ? 1 : 0;
        rec.ExceptionInformation[1] = addr;
    } else if (sig == SIGILL) {
        rec.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
        rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
    } else if (sig == SIGFPE) {
        rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
        rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
    } else if (sig == SIGTRAP) {
        rec.ExceptionCode = EXCEPTION_BREAKPOINT;
        rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
    } else {
        return;
    }
    if (dispatch_exception(rec, ctx) == EXCEPTION_CONTINUE_EXECUTION) return;
    // A fault that raced with the end of a dma-buf mapping transition (the handler ran after the active range was
    // cleared) is stale if the page is readable/writable now: retry it instead of treating it as a guest crash.
    if ((sig == SIGSEGV || sig == SIGBUS) && dmabuf_recent_has(addr) && dmabuf_page_accessible_now(addr, write)) return;
    // Nothing handled it: a C-level fault guard (tests, host probes) takes it; otherwise restore the default action
    // and let the signal kill the process (a crash report was written by the unhandled filter if the runtime installed one).
    if (t_fault_catch) siglongjmp(*t_fault_catch, 1);
    struct sigaction sa{};
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
    // Returning retries the faulting instruction; re-raise instead.
    ::syscall(SYS_tgkill, ::getpid(), ::syscall(SYS_gettid), sig);
}

thread_local uint32_t t_suspend_state = 0;   // set by SIGUSR1 suspend

void install_signal_handlers() {
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction sa{};
        sa.sa_sigaction = fault_signal_handler;
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&sa.sa_mask);
        for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP}) sigaction(s, &sa, nullptr);
    });
}

// ---- thread objects ---------------------------------------------------------------------------------------------
struct ThreadObj : Obj {
    ThreadObj() : Obj(Kind::Thread) {}
    ~ThreadObj() override {
        if (thread.joinable()) {
            if (thread.get_id() != std::this_thread::get_id()) thread.detach();
        }
    }
    std::thread thread;
    pthread_t native = pthread_self();
    uint32_t tid = 0;
    std::mutex mu;
    std::condition_variable cv;
    bool started = false;
    bool finished = false;
    uint32_t exit_code = 0;
    int suspend_count = 0;
    int priority = THREAD_PRIORITY_NORMAL;
    int ideal_cpu = 0;
    uint64_t affinity = 0;
    std::string name;
    // context captured by the diagnostic suspend
    CONTEXT ctx_snapshot{};
    bool has_ctx = false;
    std::atomic<uint32_t> suspend_state{0};   // 0 running, 1 parked in the SIGUSR1 handler, 2 resume requested
    std::atomic<bool> parked{false};
};

std::mutex g_threads_mu;
std::unordered_map<uint32_t, std::weak_ptr<ThreadObj>> g_threads;   // tid -> object
thread_local std::shared_ptr<ThreadObj>* t_self_obj_ptr = nullptr;
thread_local ThreadObj* t_current_fiber_thread = nullptr;
thread_local ThreadObj* t_current_thread_obj = nullptr;   // the ThreadObj of this thread (set by thread_trampoline)

std::shared_ptr<ThreadObj> self_thread() {
    uint32_t tid = static_cast<uint32_t>(::syscall(SYS_gettid));
    {
        std::lock_guard lk(g_threads_mu);
        auto it = g_threads.find(tid);
        if (it != g_threads.end()) {
            if (auto p = it->second.lock()) return p;
        }
    }
    auto t = std::make_shared<ThreadObj>();
    t->native = pthread_self();
    t->tid = tid;
    t->started = true;
    {
        std::lock_guard lk(g_threads_mu);
        g_threads[tid] = t;
    }
    return t;
}

void sigusr1_handler(int, siginfo_t*, void* ucontext) {
    ucontext_t* uc = static_cast<ucontext_t*>(ucontext);
    // Snapshot is stored through a pointer in the thread-local; the handler only touches the atomic state.
    (void)uc;
}

// Per-thread suspend state: the SIGUSR1 handler captures the context and parks the thread while suspend_state==1.
thread_local volatile uint32_t* t_suspend_flag = nullptr;
thread_local CONTEXT* t_suspend_ctx = nullptr;

void suspend_signal_handler(int, siginfo_t*, void* ucontext) {
    ucontext_t* uc = static_cast<ucontext_t*>(ucontext);
    if (t_suspend_ctx) context_from_ucontext(t_suspend_ctx, uc);
    if (t_suspend_flag) {
        volatile uint32_t* f = t_suspend_flag;
        __atomic_store_n(f, 1, __ATOMIC_SEQ_CST);
        while (__atomic_load_n(f, __ATOMIC_SEQ_CST) == 1) {
            ::syscall(SYS_futex, const_cast<uint32_t*>(t_suspend_flag), FUTEX_WAIT_PRIVATE, 1, nullptr, nullptr, 0);
        }
    }
}

}  // namespace

// Low aligned allocation (below 2 GiB, like the Windows build's HIGHENTROPYVA:NO heap): message buffers and descriptors
// whose host addresses travel through hipc must stay below 39 bits. Direct mmap calls invalidate the VirtualQuery
// map cache, since guest-memory probes (service buffer checks) go through it.
void* _aligned_malloc(size_t size, size_t alignment) {
    if (alignment < 16) alignment = 16;
    if (alignment & (alignment - 1)) alignment = 16;
    const size_t total = size + alignment + 2 * sizeof(void*);
    void* base = ::mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (base == MAP_FAILED) return nullptr;
    uintptr_t p = reinterpret_cast<uintptr_t>(base) + 2 * sizeof(void*);
    p = (p + alignment - 1) & ~static_cast<uintptr_t>(alignment - 1);
    reinterpret_cast<void**>(p)[-2] = base;
    reinterpret_cast<void**>(p)[-1] = reinterpret_cast<void*>(total);
    invalidate_maps();
    return reinterpret_cast<void*>(p);
}
void _aligned_free(void* p) {
    if (!p) return;
    void* base = reinterpret_cast<void**>(p)[-2];
    const size_t total = reinterpret_cast<size_t>(reinterpret_cast<void**>(p)[-1]);
    ::munmap(base, total);
    invalidate_maps();
}


// The rest of this file implements the API. The declarations have C linkage; definitions below are grouped by area.
#include "cpu_topology.h"
#include "win32_compat_core.inc"
#include "win32_compat_sync.inc"
#include "win32_compat_fs.inc"
#include "win32_compat_misc.inc"
