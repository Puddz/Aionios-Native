// SPDX-License-Identifier: GPL-3.0-or-later
// Crash handler (declared in nxrt/diag.h): an unhandled-exception filter that writes the "HOST EXCEPTION" report, plus a
// vectored handler that catches stack overflow on a fresh helper thread. Guest traps (0xE0000001 / 0xE0000002) arrive at
// the unhandled filter like any other exception. The layout of the report follows crash_build_report() in diag.h.
// A program can also end without any exception reaching a handler: abort() (std::terminate after an exception nobody caught,
// a pure virtual call) and an invalid argument to the C library stop the process with 0xC0000409. Handlers for those write
// the same report. A __fastfail instruction in a driver passes no handler at all: the launcher asks Windows for its entry.
// Idea from smo-recomp runtime/core/hostrt.c crash_filter; written here from scratch.
#include "nxrt/diag.h"

#include <windows.h>

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <eh.h>
#include <werapi.h>
#else
#include <unistd.h>

#include <typeinfo>
#endif

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nxrt/memguard.h"
#include "nxrt/symbols.h"
#include "stackwalk.h"

namespace nxrt {
namespace {

constexpr DWORD kTrapCode = 0xE0000001u;
constexpr DWORD kUntranslatedCode = 0xE0000002u;
constexpr DWORD kGuestBreakCode = 0xE0000003u;   // svcBreak / svcReturnFromException (svc_thread.cpp)
constexpr size_t kMaxHostFrames = 32;
constexpr int kMaxGuestFrames = 24;
constexpr DWORD kOverflowWaitMs = 30000;
constexpr DWORD kAbortCode = 0xC0000409u;        // what Windows reports for a program that ended itself
#ifdef _WIN32
constexpr DWORD kCppExceptionCode = 0xE06D7363u;  // a C++ exception of the Microsoft compilers
#endif

std::mutex g_install_mu;
bool g_installed = false;
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;
void* g_veh = nullptr;

// Options copied at install time and read by the handler.
bool g_path_given = false;  // false: default "<exe>_crash.txt" next to the exe; true with "" : no file
std::string g_path;
bool g_terminate = true;
uint32_t g_exit_code = 4;
void (*g_on_report)(const char*, void*) = nullptr;
void* g_user = nullptr;

std::atomic<bool> g_in_handler{false};          // set while the handler runs: a second exception terminates
std::atomic<bool> g_overflow_reported{false};   // the vectored handler already reported this stack overflow
std::atomic<uint32_t> g_reports{0};

// Stack overflow: the faulting thread has no stack left, so its record and context are copied into these statics and a
// helper thread builds the report from them.
EXCEPTION_RECORD g_ov_rec{};
CONTEXT g_ov_ctx{};
DWORD g_ov_tid = 0;

#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
void appendf(std::string& out, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    if (n >= 0 && static_cast<size_t>(n) < sizeof buf) {
        out.append(buf, static_cast<size_t>(n));
    } else if (n > 0) {
        std::string big(static_cast<size_t>(n) + 1, '\0');
        std::vsnprintf(big.data(), big.size(), fmt, ap2);
        out.append(big.data(), static_cast<size_t>(n));
    }
    va_end(ap);
    va_end(ap2);
}

// True when every byte of [addr, addr+n) is committed, readable and not a guard page. Never faults.
bool readable(uint64_t addr, uint64_t n) {
    if (n == 0) return true;
    uint64_t p = addr;
    const uint64_t end = addr + n;
    if (end < addr) return false;
    const DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(p)), &mbi, sizeof mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (!(mbi.Protect & kReadable)) return false;
        const uint64_t next = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mbi.BaseAddress)) + mbi.RegionSize;
        if (next <= p) return false;
        p = next;
    }
    return true;
}

// <exe path without extension>_crash.txt
std::string default_report_path() {
    char exe[1024] = {};
    DWORD n = GetModuleFileNameA(nullptr, exe, sizeof exe);
    std::string p(exe, n < sizeof exe ? n : sizeof exe - 1);
    size_t slash = p.find_last_of("\\/");
    size_t dot = p.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) p.erase(dot);
    return p + "_crash.txt";
}

bool write_file(const std::string& path, const std::string& text) {
    HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    BOOL ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &done, nullptr);
    CloseHandle(h);
    return ok && done == text.size();
}

#ifdef _WIN32
// "bad_alloc@std" -> "std::bad_alloc"; names with template arguments stay as they are.
std::string plain_type_name(const char* mangled) {
    std::string n = mangled;
    if (n.rfind(".?A", 0) == 0) n.erase(0, 4);
    if (n.size() > 2 && n.compare(n.size() - 2, 2, "@@") == 0) n.resize(n.size() - 2);
    if (n.find('?') != std::string::npos || n.find('$') != std::string::npos) return n;
    std::string out;
    while (!n.empty()) {
        const size_t at = n.rfind('@');
        if (!out.empty()) out += "::";
        out += n.substr(at == std::string::npos ? 0 : at + 1);
        n.resize(at == std::string::npos ? 0 : at);
    }
    return out;
}

// What a thrown C++ object is, read from the exception record: its type, and the text of a std::exception. The text gets a
// line of its own because a report drops a line that holds a path.
std::string describe_cpp(const EXCEPTION_RECORD* rec) {
    std::string out;
    if (!rec || rec->ExceptionCode != kCppExceptionCode || rec->NumberParameters < 4) return out;
    const uint64_t obj = rec->ExceptionInformation[1], info = rec->ExceptionInformation[2], base = rec->ExceptionInformation[3];
    // ThrowInfo: attributes, destructor, forward, array of catchable types. CatchableType: properties, type, displacement (3), ...
    // All references are 32-bit offsets from the module the exception was thrown in.
    if (!info || !readable(info, 16)) return out;
    const auto at = [](uint64_t a) { return *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(a)); };
    const uint64_t types = base + at(info + 12);
    if (!readable(types, 4)) return out;
    const uint32_t count = at(types);
    for (uint32_t i = 0; i < count && i < 16 && readable(types + 4 + i * 4ull, 4); ++i) {
        const uint64_t ct = base + at(types + 4 + i * 4ull);
        if (!readable(ct, 20)) break;
        const uint64_t name = base + at(ct + 4) + 16;      // TypeDescriptor: vtable, spare, name
        if (!readable(name, 64)) break;
        const char* n = reinterpret_cast<const char*>(static_cast<uintptr_t>(name));
        if (i == 0) appendf(out, "  C++ exception: %s\n", plain_type_name(n).c_str());
        const uint64_t e = obj + static_cast<int64_t>(static_cast<int32_t>(at(ct + 8)));
        if (std::strcmp(n, ".?AVexception@std@@") == 0 && readable(e, sizeof(std::exception))) {
            const char* text = reinterpret_cast<const std::exception*>(static_cast<uintptr_t>(e))->what();
            if (text && readable(reinterpret_cast<uint64_t>(text), 1)) appendf(out, "  its text: %.400s\n", text);
            break;
        }
    }
    return out;
}

// The exception a C runtime is ending the program for. Each runtime keeps its own: ours is linked in, the DLLs of AMD's FSR
// and NVIDIA's Streamline share Microsoft's.
extern "C" void** __cdecl __current_exception();
const EXCEPTION_RECORD* current_cpp_record(bool shared_runtime) {
    void** p = nullptr;
    if (shared_runtime) {
        const HMODULE m = GetModuleHandleA("vcruntime140.dll");
        const auto fn = m ? reinterpret_cast<void** (__cdecl*)()>(GetProcAddress(m, "__current_exception")) : nullptr;
        p = fn ? fn() : nullptr;
    } else {
        p = __current_exception();
    }
    const auto* rec = p ? static_cast<const EXCEPTION_RECORD*>(*p) : nullptr;
    return rec && readable(reinterpret_cast<uint64_t>(rec), sizeof *rec) ? rec : nullptr;
}
#endif

// Builds the whole report text for an exception raised on thread `tid`. `title` names a code of our own, `why` adds lines.
std::string build_report(const EXCEPTION_RECORD* rec, const CONTEXT* cx, DWORD tid, const char* title = nullptr,
                         const std::string& why = {}) {
    g_reports.fetch_add(1, std::memory_order_relaxed);
    std::string out;
    const uint64_t rip = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rec->ExceptionAddress));
    const std::vector<ThreadRecord> threads = diag_threads();

    // The faulting thread: its registered name and Ctx. The current thread uses its thread-local Ctx; another thread
    // (stack-overflow helper) uses the Ctx its registry record holds.
    std::string tname = "unregistered";
    bool named = false;
    ::Ctx* gctx = nullptr;
    for (const auto& t : threads) {
        if (t.host_tid != tid) continue;
        if (!named) {
            tname = t.name.empty() ? std::string("(unnamed)") : t.name;
            named = true;
        }
        if (!gctx && t.ctx) gctx = t.ctx;
    }
    if (tid == GetCurrentThreadId()) {
        gctx = diag_thread_ctx();
        if (!named && log_thread_name()[0]) tname = log_thread_name();
    }
    if (gctx && !readable(reinterpret_cast<uint64_t>(gctx), sizeof(::Ctx))) gctx = nullptr;

    // Header.
    const char* code_name = title;
    if (rec->ExceptionCode == kTrapCode) code_name = "GUEST TRAP";
    else if (rec->ExceptionCode == kUntranslatedCode) code_name = "UNTRANSLATED INSTRUCTION";
    else if (rec->ExceptionCode == kGuestBreakCode) code_name = "GUEST BREAK (svcBreak)";
    if (code_name) {
        appendf(out, "HOST EXCEPTION 0x%08lX (%s) at host address 0x%llx on thread %s (tid %lu)\n",
                static_cast<unsigned long>(rec->ExceptionCode), code_name, static_cast<unsigned long long>(rip),
                tname.c_str(), static_cast<unsigned long>(tid));
    } else {
        appendf(out, "HOST EXCEPTION 0x%08lX at host address 0x%llx on thread %s (tid %lu)\n",
                static_cast<unsigned long>(rec->ExceptionCode), static_cast<unsigned long long>(rip), tname.c_str(),
                static_cast<unsigned long>(tid));
    }
    appendf(out, "  in %s\n", symbols_describe(rip).c_str());
    out += why;
#ifdef _WIN32
    out += describe_cpp(rec);
#endif
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        const ULONG_PTR kind = rec->ExceptionInformation[0];
        const char* what = kind == 0 ? "reading" : kind == 1 ? "writing" : kind == 8 ? "executing" : "accessing";
        appendf(out, "  %s address 0x%llx\n", what, static_cast<unsigned long long>(rec->ExceptionInformation[1]));
    }

    appendf(out, "  memory: %s\n", memguard_summary().c_str());

    // Last guest function: the lifted function whose host code contains the faulting instruction.
    if (const uint64_t g = title ? 0 : guest_function_of(rip))       // with a title the address is our own handler's
        appendf(out, "last guest function entered: f_%llx\n", static_cast<unsigned long long>(g));
    else
        out += "last guest function entered: (unknown: fault address is not inside lifted code)\n";

    // Guest registers.
    if (!gctx) {
        out += "guest registers: (no guest context on this thread)\n";
    } else {
        out += "guest registers:\n";
        for (int n = 0; n <= 30; ++n) {
            out += (n % 3 == 0) ? (n == 0 ? "  " : "\n  ") : "   ";
            appendf(out, "x%-2d %016llx", n, static_cast<unsigned long long>(reg(gctx, n)));
        }
        out += "\n";
        appendf(out, "  sp %016llx   tpidr %016llx   tpidrro %016llx\n", static_cast<unsigned long long>(sp(gctx)),
                static_cast<unsigned long long>(tpidr_el0(gctx)), static_cast<unsigned long long>(tpidrro_el0(gctx)));

        // [debug] dump_ptrs = <bytes> (HANDOVER 77.3): hex dump the guest memory every register points at. A guest assertion
        // that indexes a table by a value nothing else in the report explains cannot be read back otherwise.
        int64_t dlen = config_get_int("debug", "dump_ptrs", 0);
        if (dlen > 1024) dlen = 1024;
        // [debug] dump_at = 0x<addr>[>N][,0x<addr>[>N]...]: hex dump those guest addresses as well (the address a
        // register points into, or an entry of the table it indexes). ">N" follows the u64 pointer at the address N times
        // first, so a two-level chain (singleton -> object -> table bytes) can be read in one report.
        const std::string at = config_get_str("debug", "dump_at", "");
        for (size_t p = 0; p < at.size() && dlen >= 16;) {
            size_t q = at.find(',', p);
            if (q == std::string::npos) q = at.size();
            const std::string item = at.substr(p, q - p);
            p = q + 1;
            uint64_t a = std::strtoull(item.c_str(), nullptr, 0);
            const size_t arrow = item.find('>');
            const int hops = arrow == std::string::npos ? 0 : std::atoi(item.c_str() + arrow + 1);
            for (int h = 0; h < hops && a; ++h) {
                if (!readable(a, 8)) { a = 0; break; }
                a = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(a));
            }
            if (!a || !readable(a, static_cast<size_t>(dlen))) continue;
            appendf(out, "mem[at 0x%llx%s] (%lld bytes):\n", static_cast<unsigned long long>(a),
                    hops ? " (followed)" : "", static_cast<long long>(dlen));
            for (int64_t off = 0; off + 16 <= dlen; off += 16) {
                appendf(out, "  %04llx:", static_cast<unsigned long long>(off));
                for (int k = 0; k < 16; ++k)
                    appendf(out, " %02x", *reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a + off + k)));
                out += "\n";
            }
        }
        for (int n = 0; n <= 30 && dlen >= 16; ++n) {
            const uint64_t v = reg(gctx, n);
            if (v < 0x10000 || (v & 15) || !readable(v, static_cast<size_t>(dlen))) continue;
            appendf(out, "mem[x%d] at 0x%llx (%lld bytes):\n", n, static_cast<unsigned long long>(v), static_cast<long long>(dlen));
            for (int64_t off = 0; off + 16 <= dlen; off += 16) {
                appendf(out, "  %04llx:", static_cast<unsigned long long>(off));
                for (int k = 0; k < 16; ++k)
                    appendf(out, " %02x", *reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(v + off + k)));
                out += "\n";
            }
        }
    }

    // Guest frame chain: lr of the Ctx, then the return address of every frame reachable through x29.
    if (!gctx) {
        out += "guest frame chain (x29): (none)\n";
    } else {
        appendf(out, "guest frame chain (x29): lr=0x%llx", static_cast<unsigned long long>(lr(gctx)));
        uint64_t f = fp(gctx);
        for (int i = 0; i < kMaxGuestFrames && f && readable(f, 16); ++i) {
            const uint64_t next = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(f));
            const uint64_t ret = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(f + 8));
            if (ret) appendf(out, " <- 0x%llx", static_cast<unsigned long long>(ret));
            if (next <= f) break;  // frames must go up the stack; anything else is a broken chain
            f = next;
        }
        out += "\n";
    }

    // Host call stack, symbolised.
    uint64_t frames[kMaxHostFrames] = {};
    const size_t nframes = detail::capture_stack(cx, frames, kMaxHostFrames);
    out += "host call stack (innermost first):\n";
    if (!nframes) out += "  (none)\n";
    for (size_t i = 0; i < nframes; ++i) appendf(out, "  %s\n", symbols_describe(frames[i]).c_str());

    // Guest call stack: the lifted functions among the host frames, consecutive repeats dropped.
    out += "guest call stack (innermost first):";
    uint64_t last = 0;
    bool any = false;
    for (size_t i = 0; i < nframes; ++i) {
        const uint64_t g = guest_function_of(frames[i]);
        if (!g || g == last) continue;
        out += " ";
        out += symbols_describe_guest(g);   // "subsdk0!movie::MediaDecoder::Stop+0x12", or f_<VA>
        last = g;
        any = true;
    }
    if (!any) out += " (none)";
    out += "\n";

    // Threads of the registry.
    out += "threads:\n";
    if (threads.empty()) out += "  (none)\n";
    for (const auto& t : threads) {
        char lrbuf[32] = "-";
        if (t.ctx && readable(reinterpret_cast<uint64_t>(t.ctx), sizeof(::Ctx)))
            std::snprintf(lrbuf, sizeof lrbuf, "0x%llx", static_cast<unsigned long long>(lr(t.ctx)));
        appendf(out, "  %s tid=%lu guest_tid=%llu lr=%s\n", t.name.empty() ? "(unnamed)" : t.name.c_str(),
                static_cast<unsigned long>(t.host_tid), static_cast<unsigned long long>(t.guest_tid), lrbuf);
    }

    // Recent files, oldest first.
    const std::vector<std::string> files = diag_recent_files();
    out += "last files opened (oldest first):\n";
    if (files.empty()) out += "  (none)\n";
    for (const auto& f : files) appendf(out, "  %s\n", f.c_str());

    // The last 30 s of frame times: what the game was doing before it went wrong.
    out += frame_times_summary(30.0);
    // Registered non-blocking GPU/replay reports (draw_ring, NVN backend state).
    out += diag_extra_reports();
    return out;
}

// Log block, report file, stderr, then the on_report callback. Terminating is the caller's decision.
void emit(const std::string& text) {
    for (size_t pos = 0; pos < text.size();) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        NXLOG_E("crash", "%.*s", static_cast<int>(eol - pos), text.data() + pos);
        pos = eol + 1;
    }
    log_flush();
    const std::string path = g_path_given ? g_path : default_report_path();
    if (!path.empty()) write_file(path, text);
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
    if (g_on_report) g_on_report(text.c_str(), g_user);
}

[[noreturn]] void second_exception() {
    std::fputs("nxrt: second exception inside the crash handler, terminating\n", stderr);
    std::fflush(stderr);
    TerminateProcess(GetCurrentProcess(), g_exit_code);
    for (;;) Sleep(1000);
}

std::atomic<DWORD> g_report_tid{0};       // the thread that writes the report

// True: this thread may write its report. Another thread's report that is being written counts more than this one: it is waited for.
bool take_report() {
    const DWORD tid = GetCurrentThreadId();
    if (!g_in_handler.exchange(true)) {
        g_report_tid = tid;
        return true;
    }
    if (g_report_tid.load() != tid) {
        Sleep(10000);
        TerminateProcess(GetCurrentProcess(), g_exit_code);
    }
    return false;                         // the report itself failed
}

LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW &&
        g_overflow_reported.exchange(false))
        return EXCEPTION_CONTINUE_SEARCH;  // the vectored handler already wrote this report
    if (!take_report()) second_exception();
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        g_in_handler = false;
        return EXCEPTION_CONTINUE_SEARCH;
    }
    // As in report_abort: first a line that needs no memory. The guest's threads come here with an exception nobody caught.
    char line[160];
    std::snprintf(line, sizeof line, "crash: exception 0x%08lx on thread %s (tid %lu)", static_cast<unsigned long>(ep->ExceptionRecord->ExceptionCode),
                  log_thread_name()[0] ? log_thread_name() : "-", static_cast<unsigned long>(GetCurrentThreadId()));
    log_last_words(line);
    try {
        emit(build_report(ep->ExceptionRecord, ep->ContextRecord, GetCurrentThreadId()));
    } catch (...) {
        log_last_words("crash: no memory was left for the full report");
    }
    if (g_terminate) TerminateProcess(GetCurrentProcess(), g_exit_code);
    g_in_handler = false;
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI overflow_thread(LPVOID) {
    g_report_tid = GetCurrentThreadId();
    emit(build_report(&g_ov_rec, &g_ov_ctx, g_ov_tid));
    if (g_terminate) TerminateProcess(GetCurrentProcess(), g_exit_code);
    return 0;
}

// ---- ends that pass no exception handler -----------------------------------------------------------------------------

// Writes the report for a program that is ending itself, then ends it. Returns only in tests (terminate = false).
void report_abort(const char* title, const std::string& why) {
    const DWORD tid = GetCurrentThreadId();
    if (!take_report()) second_exception();
#ifndef _WIN32
    // The C library calls abort() for a damaged heap while it holds the heap's lock, and the report needs memory: it would wait for that
    // lock for good. The alarm ends the program then; the line below is in the log by that time.
    std::signal(SIGALRM, SIG_DFL);
    alarm(10);
#endif
    // First a line that needs no memory: running out of it is a common reason to be here.
    char line[160];
    std::snprintf(line, sizeof line, "crash: the game ends itself: %s on thread %s (tid %lu)", title,
                  log_thread_name()[0] ? log_thread_name() : "-", static_cast<unsigned long>(tid));
    log_last_words(line);
    try {
        CONTEXT cx{};
        RtlCaptureContext(&cx);
        EXCEPTION_RECORD rec{};
        rec.ExceptionCode = kAbortCode;
#ifdef __linux__
        rec.ExceptionAddress = reinterpret_cast<void*>(cx.Rip);
#else
        rec.ExceptionAddress = reinterpret_cast<void*>(static_cast<uintptr_t>(cx.Rip));
#endif
        emit(build_report(&rec, &cx, tid, title, why));
    } catch (...) {
        log_last_words("crash: no memory was left for the full report");
    }
    if (g_terminate) TerminateProcess(GetCurrentProcess(), g_exit_code);
#ifndef _WIN32
    alarm(0);
#endif
    g_in_handler = false;
}

void report_signal(bool shared_runtime) {
    std::string why;
#ifdef _WIN32
    if (const EXCEPTION_RECORD* rec = current_cpp_record(shared_runtime)) {
        try {
            why = describe_cpp(rec);
        } catch (...) {
        }
    }
#else
    (void)shared_runtime;
    if (const std::exception_ptr e = std::current_exception()) {
        why = std::string("  C++ exception: ");
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            why += std::string(typeid(x).name()) + "\n  its text: " + x.what() + "\n";
        } catch (...) {
            why += "(not a std::exception)\n";
        }
    }
#endif
    report_abort(why.empty() ? "PROGRAM ABORT" : "UNCAUGHT C++ EXCEPTION", why);
}

// The runtime puts the default action back before it calls the handler, and a second thread may be ending too.
void __cdecl on_abort(int) {
    std::signal(SIGABRT, on_abort);
    report_signal(false);
}

#ifdef _WIN32
using SignalFn = void(__cdecl*)(int);
using SetSignalFn = SignalFn(__cdecl*)(int, SignalFn);
using InvalidFn = void(__cdecl*)(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t);
using SetInvalidFn = InvalidFn(__cdecl*)(InvalidFn);
SetSignalFn g_shared_signal = nullptr;
SetInvalidFn g_shared_invalid = nullptr;

void __cdecl on_shared_abort(int) {
    if (g_shared_signal) g_shared_signal(SIGABRT, on_shared_abort);
    report_signal(true);
}

// Release builds pass no function name or text: the call stack says which call it was.
void __cdecl on_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    report_abort("INVALID ARGUMENT TO A C LIBRARY FUNCTION", {});
}
void __cdecl on_pure_call() { report_abort("PURE VIRTUAL CALL", {}); }
#endif

void catch_aborts() {
    std::signal(SIGABRT, on_abort);
#ifdef _WIN32
    _set_invalid_parameter_handler(on_invalid_parameter);
    _set_purecall_handler(on_pure_call);
    // The C library of Windows itself, used by xc3_boot.exe and by the upscalers' DLLs. A handler that is there already stays:
    // the start code of the exe's compiler lets a call with an invalid argument fail and go on.
    if (const HMODULE m = GetModuleHandleA("ucrtbase.dll")) {
        g_shared_signal = reinterpret_cast<SetSignalFn>(GetProcAddress(m, "signal"));
        if (g_shared_signal) g_shared_signal(SIGABRT, on_shared_abort);
        const auto set = reinterpret_cast<SetInvalidFn>(GetProcAddress(m, "_set_invalid_parameter_handler"));
        const InvalidFn old = set ? set(on_invalid_parameter) : nullptr;
        if (old && old != on_invalid_parameter) set(old);
        else g_shared_invalid = set;
    }
    // Some launchers switch off Windows' note of a crash for themselves and for all they start. That note is the only thing that
    // names the file when a driver ends the process. The heap stays out of the small dump Windows may make for it; whether Windows
    // sends such a note to Microsoft is the player's own Windows setting, as for every other program.
    SetErrorMode(GetErrorMode() & ~static_cast<UINT>(SEM_NOGPFAULTERRORBOX));
    if (const HMODULE k = GetModuleHandleA("kernel32.dll"))
        if (const auto flags = reinterpret_cast<HRESULT(WINAPI*)(DWORD)>(GetProcAddress(k, "WerSetFlags"))) flags(WER_FAULT_REPORTING_FLAG_NOHEAP);
#endif
}

void leave_aborts() {
    std::signal(SIGABRT, SIG_DFL);
#ifdef _WIN32
    _set_invalid_parameter_handler(nullptr);
    _set_purecall_handler(nullptr);
    if (g_shared_signal) g_shared_signal(SIGABRT, SIG_DFL);
    if (g_shared_invalid) g_shared_invalid(nullptr);
#endif
}

LONG WINAPI crash_vectored(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW) return EXCEPTION_CONTINUE_SEARCH;
    if (g_in_handler.exchange(true)) second_exception();
    g_ov_rec = *ep->ExceptionRecord;
    g_ov_ctx = *ep->ContextRecord;
    g_ov_tid = GetCurrentThreadId();
    HANDLE th = CreateThread(nullptr, 0, overflow_thread, nullptr, 0, nullptr);
    if (th) {
        WaitForSingleObject(th, kOverflowWaitMs);
        CloseHandle(th);
        g_overflow_reported = true;
    }
    g_in_handler = false;
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void crash_install(const CrashOptions& opt) {
    std::lock_guard<std::mutex> lk(g_install_mu);
    g_path_given = opt.report_path != nullptr;
    g_path = opt.report_path ? opt.report_path : "";
    g_terminate = opt.terminate;
    g_exit_code = opt.exit_code;
    g_on_report = opt.on_report;
    g_user = opt.user;
    if (g_installed) return;
    g_prev_filter = SetUnhandledExceptionFilter(crash_filter);
    ULONG guarantee = 64 * 1024;  // stack reserved for the handlers if the thread overflows
    SetThreadStackGuarantee(&guarantee);
    g_veh = AddVectoredExceptionHandler(0, crash_vectored);
    catch_aborts();
    g_installed = true;
}

void crash_uninstall() {
    std::lock_guard<std::mutex> lk(g_install_mu);
    if (!g_installed) return;
    leave_aborts();
    SetUnhandledExceptionFilter(g_prev_filter);
    if (g_veh) RemoveVectoredExceptionHandler(g_veh);
    g_veh = nullptr;
    g_installed = false;
}

std::string crash_build_report(void* exception_pointers) {
    auto* ep = static_cast<EXCEPTION_POINTERS*>(exception_pointers);
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return "HOST EXCEPTION: no exception information\n";
    return build_report(ep->ExceptionRecord, ep->ContextRecord, GetCurrentThreadId());
}

std::string crash_report_path() { return g_path_given ? g_path : default_report_path(); }

uint32_t crash_exceptions_reported() { return g_reports.load(std::memory_order_relaxed); }

}  // namespace nxrt
