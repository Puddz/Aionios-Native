// SPDX-License-Identifier: GPL-3.0-or-later
// Included from win32_compat.cpp: synchronisation objects, waits, critical sections, SRW locks, condition variables,
// waitable timers and fibers.

namespace {

// A generic kernel object with a wait predicate. Each concrete object keeps its own state under mu and notifies cv.
struct SyncObj : Obj {
    explicit SyncObj(Kind k) : Obj(k) {}
    std::mutex mu;
    std::condition_variable cv;
};

struct EventObj : SyncObj {
    EventObj() : SyncObj(Kind::Event) {}
    bool manual_reset = false;
    bool signaled = false;
};

struct MutexObj : SyncObj {
    MutexObj() : SyncObj(Kind::Mutex) {}
    uint32_t owner = 0;
    int recursion = 0;
    bool abandoned = false;
};

struct SemObj : SyncObj {
    SemObj() : SyncObj(Kind::Semaphore) {}
    int32_t count = 0;
    int32_t max_count = 1;
};

struct TimerObj : SyncObj {
    TimerObj() : SyncObj(Kind::Timer) {}
    bool signaled = false;
    bool manual_reset = false;
    bool active = false;
    int64_t due_ns = 0;      // CLOCK_MONOTONIC nanoseconds
    int64_t period_ns = 0;
};

int64_t monotonic_ns() {
    struct timespec ts{};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
}

std::shared_ptr<Obj> lookup_any(HANDLE h) {
    if (h == reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1)) || h == reinterpret_cast<HANDLE>(static_cast<intptr_t>(-2)))
        return nullptr;
    std::lock_guard lk(g_handles_mu);
    auto it = g_handles.find(h);
    return it == g_handles.end() ? nullptr : it->second->obj;
}

// Waits for one object. consume = true performs the state change (for WaitForMultipleObjects' all check it is called
// with false first and only consumed once every object is ready).
DWORD wait_one(const std::shared_ptr<Obj>& obj, uint64_t deadline_ns, bool consume, bool* signaled_out) {
    if (signaled_out) *signaled_out = false;
    if (!obj) return WAIT_FAILED;
    if (obj->kind == Kind::Process) {
        auto p = std::dynamic_pointer_cast<ProcessObj>(obj);
        DWORD wait_ms = INFINITE;
        if (deadline_ns) {
            const int64_t rem = static_cast<int64_t>(deadline_ns) - monotonic_ns();
            wait_ms = rem <= 0 ? 0 : static_cast<DWORD>((rem + 999999) / 1000000);
        }
        if (!p->poll(true, wait_ms)) return WAIT_TIMEOUT;
        if (signaled_out) *signaled_out = true;
        return WAIT_OBJECT_0;
    }
    if (obj->kind == Kind::Thread) {
        auto t = std::dynamic_pointer_cast<ThreadObj>(obj);
        std::unique_lock lk(t->mu);
        auto pred = [&] { return t->finished; };
        if (!deadline_ns && !pred()) return WAIT_TIMEOUT;
        if (deadline_ns) {
            if (!t->cv.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)), pred)) return WAIT_TIMEOUT;
        } else {
            t->cv.wait(lk, pred);
        }
        if (signaled_out) *signaled_out = true;
        return WAIT_OBJECT_0;
    }
    if (obj->kind == Kind::Event) {
        auto e = std::dynamic_pointer_cast<EventObj>(obj);
        std::unique_lock lk(e->mu);
        auto pred = [&] { return e->signaled; };
        if (!deadline_ns && !pred()) return WAIT_TIMEOUT;
        if (deadline_ns) {
            if (!e->cv.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)), pred)) return WAIT_TIMEOUT;
        } else {
            e->cv.wait(lk, pred);
        }
        if (consume && !e->manual_reset) e->signaled = false;
        if (signaled_out) *signaled_out = true;
        return WAIT_OBJECT_0;
    }
    if (obj->kind == Kind::Mutex) {
        auto m = std::dynamic_pointer_cast<MutexObj>(obj);
        const uint32_t me = GetCurrentThreadId();
        std::unique_lock lk(m->mu);
        auto pred = [&] { return m->owner == 0 || m->owner == me; };
        if (!deadline_ns && !pred()) return WAIT_TIMEOUT;
        if (deadline_ns) {
            if (!m->cv.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)), pred)) return WAIT_TIMEOUT;
        } else {
            m->cv.wait(lk, pred);
        }
        bool abandoned = false;
        if (m->owner == me) {
            if (consume) ++m->recursion;
        } else if (consume) {
            m->owner = me;
            m->recursion = 1;
            abandoned = m->abandoned;
            m->abandoned = false;
        }
        if (signaled_out) *signaled_out = true;
        return abandoned ? WAIT_ABANDONED_0 : WAIT_OBJECT_0;
    }
    if (obj->kind == Kind::Semaphore) {
        auto s = std::dynamic_pointer_cast<SemObj>(obj);
        std::unique_lock lk(s->mu);
        auto pred = [&] { return s->count > 0; };
        if (!deadline_ns && !pred()) return WAIT_TIMEOUT;
        if (deadline_ns) {
            if (!s->cv.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline_ns)), pred)) return WAIT_TIMEOUT;
        } else {
            s->cv.wait(lk, pred);
        }
        if (consume) --s->count;
        if (signaled_out) *signaled_out = true;
        return WAIT_OBJECT_0;
    }
    if (obj->kind == Kind::Timer) {
        auto t = std::dynamic_pointer_cast<TimerObj>(obj);
        std::unique_lock lk(t->mu);
        for (;;) {
            const int64_t now = monotonic_ns();
            // Fire the timer when its due time passed: it becomes signaled; a periodic timer re-arms for its next period,
            // a one-shot stops (auto-reset: one waiter consumes the signal; manual-reset: stays signaled until reset).
            if (t->active && now >= t->due_ns) {
                t->signaled = true;
                if (t->period_ns > 0) {
                    t->due_ns += t->period_ns;
                    if (t->due_ns <= now) t->due_ns = now + t->period_ns;
                } else {
                    t->active = false;
                }
            }
            if (t->signaled) {
                if (consume && !t->manual_reset) t->signaled = false;
                if (signaled_out) *signaled_out = true;
                return WAIT_OBJECT_0;
            }
            if (deadline_ns && now >= static_cast<int64_t>(deadline_ns)) return WAIT_TIMEOUT;
            int64_t wake = 0;
            bool timed = false;
            if (t->active) { wake = t->due_ns; timed = true; }
            if (deadline_ns && (!timed || static_cast<int64_t>(deadline_ns) < wake)) {
                wake = static_cast<int64_t>(deadline_ns);
                timed = true;
            }
            if (timed) t->cv.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(wake)));
            else t->cv.wait(lk);
        }
    }
    return WAIT_FAILED;
}

uint64_t deadline_from_ms(DWORD ms) {
    if (ms == INFINITE) return 0;
    return static_cast<uint64_t>(monotonic_ns() + static_cast<int64_t>(ms) * 1000000ull);
}

}  // namespace

extern "C" {

DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    std::shared_ptr<Obj> obj;
    if (h == reinterpret_cast<HANDLE>(static_cast<intptr_t>(-1))) {
        SetLastError(ERROR_INVALID_HANDLE);
        return WAIT_FAILED;
    }
    if (h == reinterpret_cast<HANDLE>(static_cast<intptr_t>(-2))) return WAIT_TIMEOUT;
    obj = lookup_any(h);
    if (!obj) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    return wait_one(obj, deadline_from_ms(ms), true, nullptr);
}
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return WaitForSingleObject(h, ms); }

DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD ms) {
    if (!count || count > MAXIMUM_WAIT_OBJECTS || !handles) { SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    const uint64_t deadline = deadline_from_ms(ms);
    std::vector<std::shared_ptr<Obj>> objs;
    objs.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        auto o = lookup_any(handles[i]);
        if (!o) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
        objs.push_back(o);
    }
    for (;;) {
        if (!all) {
            for (DWORD i = 0; i < count; ++i) {
                bool sig = false;
                const DWORD r = wait_one(objs[i], deadline ? std::max<uint64_t>(deadline, static_cast<uint64_t>(monotonic_ns()) + 1) : 0, true, &sig);
                // wait_one with a deadline of "now" polls once; a real wait would block on the first object only.
                if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED_0) return WAIT_OBJECT_0 + i;
            }
        } else {
            bool ok = true;
            for (DWORD i = 0; i < count; ++i) {
                bool sig = false;
                wait_one(objs[i], 1, false, &sig);
                if (!sig) { ok = false; break; }
            }
            if (ok) {
                for (DWORD i = 0; i < count; ++i) wait_one(objs[i], 1, true, nullptr);
                return WAIT_OBJECT_0;
            }
        }
        if (deadline && static_cast<uint64_t>(monotonic_ns()) >= deadline) return WAIT_TIMEOUT;
        // Poll politely: WaitForMultipleObjects is used for rare multi-handle waits in the runtime.
        struct timespec ts{0, 200000};
        ::nanosleep(&ts, nullptr);
    }
}
DWORD WaitForMultipleObjectsEx(DWORD count, const HANDLE* handles, BOOL all, DWORD ms, BOOL) {
    return WaitForMultipleObjects(count, handles, all, ms);
}

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual_reset, BOOL initial_state, LPCWSTR) {
    auto e = std::make_shared<EventObj>();
    e->manual_reset = manual_reset != 0;
    e->signaled = initial_state != 0;
    return add_obj(e);
}
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL mr, BOOL init, LPCSTR) { return CreateEventW(sa, mr, init, nullptr); }
HANDLE CreateEventExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD) {
    return CreateEventW(sa, (flags & CREATE_EVENT_MANUAL_RESET) != 0, (flags & CREATE_EVENT_INITIAL_SET) != 0, name);
}
BOOL SetEvent(HANDLE h) {
    auto e = lookup<EventObj>(h, Kind::Event);
    if (!e) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    { std::lock_guard lk(e->mu); e->signaled = true; }
    e->cv.notify_all();
    return TRUE;
}
BOOL ResetEvent(HANDLE h) {
    auto e = lookup<EventObj>(h, Kind::Event);
    if (!e) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    { std::lock_guard lk(e->mu); e->signaled = false; }
    return TRUE;
}
BOOL PulseEvent(HANDLE h) { SetEvent(h); return ResetEvent(h); }

HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES, BOOL initial_owner, LPCWSTR) {
    auto m = std::make_shared<MutexObj>();
    if (initial_owner) { m->owner = GetCurrentThreadId(); m->recursion = 1; }
    return add_obj(m);
}
HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL initial_owner, LPCSTR) { return CreateMutexW(sa, initial_owner, nullptr); }
HANDLE CreateMutexExW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name, DWORD flags, DWORD) {
    return CreateMutexW(sa, (flags & CREATE_MUTEX_INITIAL_OWNER) != 0, name);
}
BOOL ReleaseMutex(HANDLE h) {
    auto m = lookup<MutexObj>(h, Kind::Mutex);
    if (!m) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    const uint32_t me = GetCurrentThreadId();
    {
        std::lock_guard lk(m->mu);
        if (m->owner != me) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
        if (--m->recursion <= 0) { m->owner = 0; m->recursion = 0; }
    }
    m->cv.notify_one();
    return TRUE;
}

HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCWSTR) {
    auto s = std::make_shared<SemObj>();
    s->count = initial;
    s->max_count = max;
    return add_obj(s);
}
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCSTR) { return CreateSemaphoreW(sa, initial, max, nullptr); }
BOOL ReleaseSemaphore(HANDLE h, LONG count, PLONG prev) {
    auto s = lookup<SemObj>(h, Kind::Semaphore);
    if (!s) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    {
        std::lock_guard lk(s->mu);
        if (prev) *prev = s->count;
        s->count = std::min(s->max_count, s->count + count);
    }
    s->cv.notify_all();
    return TRUE;
}

HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD) {
    auto t = std::make_shared<TimerObj>();
    t->manual_reset = (flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) != 0;
    return add_obj(t);
}
HANDLE CreateWaitableTimerW(LPSECURITY_ATTRIBUTES sa, BOOL manual_reset, LPCWSTR name) {
    return CreateWaitableTimerExW(sa, name, manual_reset ? CREATE_WAITABLE_TIMER_MANUAL_RESET : 0, TIMER_ALL_ACCESS);
}
static BOOL set_timer_impl(HANDLE h, const LARGE_INTEGER* due, LONG period, LPVOID arg, void* completion) {
    auto t = lookup<TimerObj>(h, Kind::Timer);
    if (!t || !due) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    // due < 0: relative 100ns units; due > 0: absolute FILETIME (100ns since 1601-01-01).
    int64_t due_ns = 0;
    if (due->QuadPart < 0) {
        due_ns = monotonic_ns() + static_cast<int64_t>(-due->QuadPart) * 100ll;
    } else {
        const uint64_t now_ft = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() / 100 + 116444736000000000ull);
        const int64_t delta = static_cast<int64_t>(static_cast<uint64_t>(due->QuadPart) - now_ft);
        due_ns = monotonic_ns() + delta * 100ll;
    }
    {
        std::lock_guard lk(t->mu);
        t->period_ns = period > 0 ? static_cast<int64_t>(period) * 1000000ll : 0;
        t->due_ns = due_ns;
        t->active = true;
        t->signaled = false;
    }
    t->cv.notify_all();
    (void)arg;
    (void)completion;
    return TRUE;
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, void*, LPVOID arg, BOOL) {
    return set_timer_impl(h, due, period, arg, nullptr);
}
BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG period, void*, LPVOID arg, void*, DWORD) {
    return set_timer_impl(h, due, period, arg, nullptr);
}
BOOL CancelWaitableTimer(HANDLE h) {
    auto t = lookup<TimerObj>(h, Kind::Timer);
    if (!t) return FALSE;
    { std::lock_guard lk(t->mu); t->active = false; t->signaled = false; }
    t->cv.notify_all();
    return TRUE;
}

// ---- critical sections ------------------------------------------------------------------------------------------
namespace {
struct CriticalImpl {
    std::recursive_mutex m;
    std::thread::id owner{};
    int depth = 0;
};
std::recursive_mutex g_crit_table_mu;
CriticalImpl* as_crit(CRITICAL_SECTION* cs) {
    if (!cs) return nullptr;
    if (!cs->p) {
        std::lock_guard lk(g_crit_table_mu);
        if (!cs->p) cs->p = new CriticalImpl();
    }
    return static_cast<CriticalImpl*>(cs->p);
}
}  // namespace

void InitializeSRWLock(PSRWLOCK lock) { if (lock) lock->p = nullptr; }
void InitializeCriticalSection(PCRITICAL_SECTION cs) { if (cs) { std::lock_guard lk(g_crit_table_mu); if (!cs->p) cs->p = new CriticalImpl(); } }
void InitializeCriticalSectionAndSpinCount(PCRITICAL_SECTION cs, DWORD) { InitializeCriticalSection(cs); }
void InitializeCriticalSectionEx(PCRITICAL_SECTION cs, DWORD, DWORD) { InitializeCriticalSection(cs); }
void DeleteCriticalSection(PCRITICAL_SECTION cs) {
    if (!cs) return;
    std::lock_guard lk(g_crit_table_mu);
    if (cs->p) { delete static_cast<CriticalImpl*>(cs->p); cs->p = nullptr; }
}
void EnterCriticalSection(PCRITICAL_SECTION cs) {
    CriticalImpl* c = as_crit(cs);
    if (!c) return;
    c->m.lock();
    std::lock_guard lk(g_crit_table_mu);
    c->owner = std::this_thread::get_id();
    ++c->depth;
}
void LeaveCriticalSection(PCRITICAL_SECTION cs) {
    if (!cs || !cs->p) return;
    CriticalImpl* c = static_cast<CriticalImpl*>(cs->p);
    {
        std::lock_guard lk(g_crit_table_mu);
        if (c->depth > 0) --c->depth;
    }
    c->m.unlock();
}
BOOL TryEnterCriticalSection(PCRITICAL_SECTION cs) {
    CriticalImpl* c = as_crit(cs);
    if (!c) return FALSE;
    if (!c->m.try_lock()) return FALSE;
    std::lock_guard lk(g_crit_table_mu);
    c->owner = std::this_thread::get_id();
    ++c->depth;
    return TRUE;
}

// ---- SRW locks and condition variables --------------------------------------------------------------------------
namespace {
struct RwImpl {
    std::mutex m;
    std::condition_variable cv;
    int readers = 0;
    bool writer = false;
};
RwImpl* as_rw(SRWLOCK* lock) {
    if (!lock) return nullptr;
    void* p = __atomic_load_n(&lock->p, __ATOMIC_ACQUIRE);
    if (p) return static_cast<RwImpl*>(p);
    RwImpl* fresh = new RwImpl();
    void* expected = nullptr;
    if (__atomic_compare_exchange_n(&lock->p, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return fresh;
    delete fresh;
    return static_cast<RwImpl*>(expected);
}
struct CvImpl {
    std::mutex m;
    std::condition_variable cv;
    uint64_t epoch = 0;
    int waiters = 0;
};
CvImpl* as_cv(CONDITION_VARIABLE* cv) {
    if (!cv) return nullptr;
    void* p = __atomic_load_n(&cv->p, __ATOMIC_ACQUIRE);
    if (p) return static_cast<CvImpl*>(p);
    CvImpl* fresh = new CvImpl();
    void* expected = nullptr;
    if (__atomic_compare_exchange_n(&cv->p, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return fresh;
    delete fresh;
    return static_cast<CvImpl*>(expected);
}
void acquire_srw(RwImpl* r, bool shared) {
    std::unique_lock lk(r->m);
    if (shared) { r->cv.wait(lk, [&] { return !r->writer; }); ++r->readers; }
    else { r->cv.wait(lk, [&] { return !r->writer && r->readers == 0; }); r->writer = true; }
}
void release_srw(RwImpl* r, bool shared) {
    { std::lock_guard lk(r->m); if (shared) --r->readers; else r->writer = false; }
    r->cv.notify_all();
}
}  // namespace

void AcquireSRWLockExclusive(PSRWLOCK lock) { acquire_srw(as_rw(lock), false); }
void AcquireSRWLockShared(PSRWLOCK lock) { acquire_srw(as_rw(lock), true); }
void ReleaseSRWLockExclusive(PSRWLOCK lock) { release_srw(static_cast<RwImpl*>(lock ? lock->p : nullptr), false); }
void ReleaseSRWLockShared(PSRWLOCK lock) { release_srw(static_cast<RwImpl*>(lock ? lock->p : nullptr), true); }
BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK lock) {
    RwImpl* r = as_rw(lock);
    std::lock_guard lk(r->m);
    if (r->writer || r->readers) return FALSE;
    r->writer = true;
    return TRUE;
}
BOOLEAN TryAcquireSRWLockShared(PSRWLOCK lock) {
    RwImpl* r = as_rw(lock);
    std::lock_guard lk(r->m);
    if (r->writer) return FALSE;
    ++r->readers;
    return TRUE;
}
void InitializeConditionVariable(PCONDITION_VARIABLE cv) { if (cv) cv->p = nullptr; }
void WakeConditionVariable(PCONDITION_VARIABLE cv) {
    CvImpl* c = as_cv(cv);
    { std::lock_guard lk(c->m); ++c->epoch; }
    c->cv.notify_one();
}
void WakeAllConditionVariable(PCONDITION_VARIABLE cv) {
    CvImpl* c = as_cv(cv);
    { std::lock_guard lk(c->m); ++c->epoch; }
    c->cv.notify_all();
}
BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE pcv, PSRWLOCK plock, DWORD ms, ULONG flags) {
    CvImpl* c = as_cv(pcv);
    RwImpl* r = as_rw(plock);
    const bool shared = (flags & 1u) != 0;
    std::unique_lock lk(c->m);
    const uint64_t start_epoch = c->epoch;
    release_srw(r, shared);
    ++c->waiters;
    bool woken;
    if (ms == INFINITE) {
        c->cv.wait(lk, [&] { return c->epoch != start_epoch; });
        woken = true;
    } else if (ms == 0) {
        woken = c->epoch != start_epoch;
    } else {
        woken = c->cv.wait_until(lk, std::chrono::steady_clock::now() + std::chrono::milliseconds(ms),
                                 [&] { return c->epoch != start_epoch; });
    }
    --c->waiters;
    lk.unlock();
    acquire_srw(r, shared);
    if (!woken) SetLastError(ERROR_TIMEOUT);
    return woken ? TRUE : FALSE;
}
BOOL SleepConditionVariableCS(PCONDITION_VARIABLE pcv, PCRITICAL_SECTION pcs, DWORD ms) {
    CvImpl* c = as_cv(pcv);
    std::unique_lock lk(c->m);
    const uint64_t start_epoch = c->epoch;
    LeaveCriticalSection(pcs);
    bool woken;
    if (ms == INFINITE) {
        c->cv.wait(lk, [&] { return c->epoch != start_epoch; });
        woken = true;
    } else {
        woken = c->cv.wait_until(lk, std::chrono::steady_clock::now() + std::chrono::milliseconds(ms),
                                 [&] { return c->epoch != start_epoch; });
    }
    lk.unlock();
    EnterCriticalSection(pcs);
    if (!woken) SetLastError(ERROR_TIMEOUT);
    return woken ? TRUE : FALSE;
}

// ---- init-once / futex-style address waits ----------------------------------------------------------------------
namespace {
struct OnceImpl { std::once_flag flag; };
std::mutex g_once_mu;
struct AddrWait { std::mutex m; std::condition_variable cv; };
std::mutex g_addrwait_mu;
std::map<volatile void*, std::shared_ptr<AddrWait>> g_addrwait;
}  // namespace

BOOL InitOnceExecuteOnce(PINIT_ONCE once, BOOL(CALLBACK* fn)(PINIT_ONCE, PVOID, PVOID*), PVOID param, PVOID* ctx) {
    if (!once || !fn) return FALSE;
    OnceImpl* impl;
    {
        std::lock_guard lk(g_once_mu);
        if (!once->p) once->p = new OnceImpl();
        impl = static_cast<OnceImpl*>(once->p);
    }
    BOOL ok = TRUE;
    try {
        std::call_once(impl->flag, [&] {
            PVOID local = ctx ? *ctx : nullptr;
            if (!fn(once, param, &local)) ok = FALSE;
            if (ctx) *ctx = local;
        });
    } catch (...) {
        ok = FALSE;
    }
    return ok;
}
BOOL WaitOnAddress(volatile void* addr, void* compare, SIZE_T size, DWORD ms) {
    std::shared_ptr<AddrWait> w;
    {
        std::lock_guard lk(g_addrwait_mu);
        auto& p = g_addrwait[addr];
        if (!p) p = std::make_shared<AddrWait>();
        w = p;
    }
    std::unique_lock lk(w->m);
    if (std::memcmp(const_cast<const void*>(addr), compare, size) != 0) return FALSE;
    if (ms == INFINITE) { w->cv.wait(lk); return TRUE; }
    if (ms == 0) return FALSE;
    return w->cv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
        return std::memcmp(const_cast<const void*>(addr), compare, size) != 0;
    }) || std::memcmp(const_cast<const void*>(addr), compare, size) != 0;
}
void WakeByAddressSingle(PVOID addr) {
    std::shared_ptr<AddrWait> w;
    { std::lock_guard lk(g_addrwait_mu); auto it = g_addrwait.find(addr); if (it != g_addrwait.end()) w = it->second; }
    if (w) w->cv.notify_one();
}
void WakeByAddressAll(PVOID addr) {
    std::shared_ptr<AddrWait> w;
    { std::lock_guard lk(g_addrwait_mu); auto it = g_addrwait.find(addr); if (it != g_addrwait.end()) w = it->second; }
    if (w) w->cv.notify_all();
}

// ---- fibers (ucontext) ------------------------------------------------------------------------------------------
namespace {
struct Fiber {
    ucontext_t ctx{};
    void* stack = nullptr;
    size_t stack_size = 0;
    void (__stdcall* start)(LPVOID) = nullptr;
    LPVOID param = nullptr;
    bool started = false;
    bool done = false;
    Fiber* caller = nullptr;
};
thread_local Fiber* t_fiber = nullptr;
thread_local Fiber* t_root_fiber = nullptr;

void fiber_entry_fn() {
    Fiber* f = t_fiber;
    if (f && f->start) f->start(f->param);
    f->done = true;
    Fiber* back = f->caller;
    if (back) {
        Fiber* cur = t_fiber;
        t_fiber = back;
        back->caller = cur;
        ::setcontext(&back->ctx);
    }
    for (;;) {}
}
}  // namespace

HANDLE CreateFiber(SIZE_T stack, void (__stdcall* start)(LPVOID), LPVOID param) {
    Fiber* f = new Fiber();
    f->stack_size = stack ? stack : (1u << 20);
    f->stack = std::malloc(f->stack_size);
    if (!f->stack) { delete f; return nullptr; }
    f->start = start;
    f->param = param;
    f->started = true;
    ::getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = f->stack_size;
    f->ctx.uc_link = nullptr;
    ::makecontext(&f->ctx, fiber_entry_fn, 0);
    return f;
}
LPVOID ConvertThreadToFiber(LPVOID param) {
    if (t_root_fiber) return t_root_fiber;
    Fiber* f = new Fiber();
    f->param = param;
    f->started = true;
    t_root_fiber = f;
    t_fiber = f;
    return f;
}
BOOL DeleteFiber(LPVOID fiber) {
    Fiber* f = static_cast<Fiber*>(fiber);
    if (!f) return FALSE;
    if (f == t_fiber) return FALSE;
    if (f->stack) std::free(f->stack);
    delete f;
    return TRUE;
}
void SwitchToFiber(LPVOID fiber) {
    Fiber* tgt = static_cast<Fiber*>(fiber);
    Fiber* cur = t_fiber;
    if (!cur) { cur = static_cast<Fiber*>(ConvertThreadToFiber(nullptr)); }
    if (!tgt || tgt == cur) return;
    t_fiber = tgt;
    tgt->caller = cur;
    ::swapcontext(&cur->ctx, &tgt->ctx);
}
LPVOID GetCurrentFiber(void) { return t_fiber; }
LPVOID GetFiberData(void) { return t_fiber ? t_fiber->param : nullptr; }

// ---- process affinity / priority (pragmatic Linux equivalents) -------------------------------------------------
namespace {
// The processors (0..63) the process was started with. Linux has an affinity for each thread only, and a new thread inherits its creator's:
// asked later, or from a thread the scheduler code has placed, the system call would name that thread's own few processors. Read once, while
// the library is loaded. *ok: whether the call worked.
uint64_t process_affinity(bool* ok = nullptr) {
    static const std::pair<uint64_t, bool> at_start = [] {
        cpu_set_t set;
        CPU_ZERO(&set);
        if (::sched_getaffinity(0, sizeof set, &set) != 0) return std::pair<uint64_t, bool>{0, false};
        uint64_t mask = 0;
        for (int i = 0; i < CPU_SETSIZE && i < 64; ++i)
            if (CPU_ISSET(i, &set)) mask |= 1ull << i;
        return std::pair<uint64_t, bool>{mask, true};
    }();
    if (ok) *ok = at_start.second;
    return at_start.first;
}
[[maybe_unused]] const uint64_t g_read_while_loading = process_affinity();
}  // namespace

BOOL GetProcessAffinityMask(HANDLE, PDWORD_PTR proc, PDWORD_PTR sys) {
    bool ok = false;
    const uint64_t mask = process_affinity(&ok);
    if (!ok) return FALSE;
    if (proc) *proc = mask;
    if (sys) *sys = mask;
    return TRUE;
}
DWORD_PTR SetThreadAffinityMask(HANDLE h, DWORD_PTR mask) {
    auto t = lookup<ThreadObj>(h, Kind::Thread);
    if (!t) return 0;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; ++i)
        if (mask & (1ull << i)) CPU_SET(i, &set);
    int rc = 0;
    if (t->tid == GetCurrentThreadId()) rc = ::sched_setaffinity(0, sizeof set, &set);
    else {
        // pthread_setaffinity_np wants the pthread_t; for another process thread the tid works through sched_setaffinity.
        rc = ::sched_setaffinity(static_cast<pid_t>(t->tid), sizeof set, &set);
    }
    return rc == 0 ? mask : 0;
}
BOOL SetProcessAffinityMask(HANDLE, DWORD_PTR mask) { return SetThreadAffinityMask(GetCurrentThread(), mask) ? TRUE : FALSE; }
BOOL GetThreadIdealProcessorEx(HANDLE h, PPROCESSOR_NUMBER pn) {
    auto t = lookup<ThreadObj>(h, Kind::Thread);
    if (!t || !pn) return FALSE;
    std::memset(pn, 0, sizeof *pn);
    pn->Number = static_cast<BYTE>(t->ideal_cpu & 0xFF);
    return TRUE;
}
BOOL SetThreadIdealProcessorEx(HANDLE h, PPROCESSOR_NUMBER pn, PPROCESSOR_NUMBER prev) {
    auto t = lookup<ThreadObj>(h, Kind::Thread);
    if (!t || !pn) return FALSE;
    if (prev) { std::memset(prev, 0, sizeof *prev); prev->Number = static_cast<BYTE>(t->ideal_cpu & 0xFF); }
    t->ideal_cpu = pn->Number;
    return TRUE;
}
DWORD SetThreadIdealProcessor(HANDLE h, DWORD ideal) {
    auto t = lookup<ThreadObj>(h, Kind::Thread);
    if (!t) return static_cast<DWORD>(-1);
    const int prev = t->ideal_cpu;
    t->ideal_cpu = static_cast<int>(ideal);
    return static_cast<DWORD>(prev);
}
DWORD GetCurrentProcessorNumber(void) {
    const int c = ::sched_getcpu();
    return c < 0 ? 0 : static_cast<DWORD>(c);
}
void GetCurrentProcessorNumberEx(PPROCESSOR_NUMBER pn) {
    if (!pn) return;
    std::memset(pn, 0, sizeof *pn);
    pn->Number = static_cast<BYTE>(GetCurrentProcessorNumber() & 0xFF);
}
BOOL SetPriorityClass(HANDLE, DWORD cls) {
    int nice = 0;
    if (cls == IDLE_PRIORITY_CLASS) nice = 19;
    else if (cls == BELOW_NORMAL_PRIORITY_CLASS) nice = 5;
    else if (cls == ABOVE_NORMAL_PRIORITY_CLASS) nice = -5;
    else if (cls == HIGH_PRIORITY_CLASS) nice = -10;
    else if (cls == REALTIME_PRIORITY_CLASS) nice = -20;
    // Below 0 needs rights a player's account usually lacks (RLIMIT_NICE). Linux shares a processor by weight and has no bands to fall behind,
    // so the game does without; the caller is told.
    if (::setpriority(PRIO_PROCESS, 0, nice) != 0) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return TRUE;
}
DWORD GetPriorityClass(HANDLE) { return NORMAL_PRIORITY_CLASS; }

BOOL GetLogicalProcessorInformationEx(int relationship, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buf, PDWORD len) {
    if (!len) return FALSE;
    uint64_t mask = process_affinity();
    if (!mask) {
        int cpus = static_cast<int>(std::thread::hardware_concurrency());
        cpus = std::clamp(cpus, 1, 64);
        mask = cpus == 64 ? ~0ull : ((1ull << cpus) - 1);
    }
    if (relationship == RelationProcessorCore) {
        static const std::vector<nxrt::linux_compat::CpuCore> cores = nxrt::linux_compat::read_cpu_cores(mask);
        const DWORD need = static_cast<DWORD>(cores.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX));
        if (!buf || *len < need) { *len = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        auto* p = reinterpret_cast<BYTE*>(buf);
        for (const auto& c : cores) {
            auto* e = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(p);
            std::memset(e, 0, sizeof *e);
            e->Relationship = RelationProcessorCore;
            e->Size = sizeof *e;
            e->Processor.Flags = (c.mask & (c.mask - 1)) ? LTP_PC_SMT : 0;
            e->Processor.EfficiencyClass = static_cast<BYTE>(c.eff);
            e->Processor.GroupCount = 1;
            e->Processor.GroupMask[0].Mask = c.mask;
            p += sizeof *e;
        }
        *len = need;
        return TRUE;
    }
    if (relationship == RelationGroup) {
        const DWORD need = static_cast<DWORD>(sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX));
        if (!buf || *len < need) { *len = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        std::memset(buf, 0, need);
        buf->Relationship = RelationGroup;
        buf->Size = need;
        buf->Group.MaximumGroupCount = 1;
        buf->Group.ActiveGroupCount = 1;
        buf->Group.GroupInfo[0].MaximumProcessorCount = static_cast<BYTE>(std::popcount(mask));
        buf->Group.GroupInfo[0].ActiveProcessorCount = static_cast<BYTE>(std::popcount(mask));
        buf->Group.GroupInfo[0].ActiveProcessorMask = mask;
        *len = need;
        return TRUE;
    }
    *len = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

}  // extern "C"
