// SPDX-License-Identifier: GPL-3.0-or-later
// Slim locks, condition variables, critical sections, WaitOnAddress, events, mutexes, semaphores and timers.
// The address-sized primitives are futexes (zero-initialised is valid, as with Win32's *_INIT); the kernel objects
// behind a HANDLE are a pthread mutex and a CLOCK_MONOTONIC condition variable.
#include "win_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <semaphore.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <string>

namespace nxrt::compat {

uint64_t monotonic_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

int futex_wait(std::atomic<uint32_t>* word, uint32_t expected, const timespec* rel) {
    return static_cast<int>(syscall(SYS_futex, reinterpret_cast<uint32_t*>(word), FUTEX_WAIT_PRIVATE, expected, rel, nullptr, 0));
}
int futex_wake(std::atomic<uint32_t>* word, int n) {
    return static_cast<int>(syscall(SYS_futex, reinterpret_cast<uint32_t*>(word), FUTEX_WAKE_PRIVATE, n, nullptr, nullptr, 0));
}

namespace {

timespec rel_of(uint64_t ns) { return timespec{static_cast<time_t>(ns / 1000000000ull), static_cast<long>(ns % 1000000000ull)}; }
std::atomic<uint32_t>* word(uint32_t* p) { return reinterpret_cast<std::atomic<uint32_t>*>(p); }

constexpr uint32_t kWriter = 0x80000000u;

// ---- kernel-object waits ----------------------------------------------------------------------------------------
struct Waitable : Object {
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv;
    explicit Waitable(Kind k) : Object(k) {
        pthread_condattr_t a;
        pthread_condattr_init(&a);
        pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
        pthread_cond_init(&cv, &a);
        pthread_condattr_destroy(&a);
    }
    ~Waitable() override {
        pthread_cond_destroy(&cv);
        pthread_mutex_destroy(&mu);
    }
    // `ready` consumes the signal when it returns true. `extra_deadline` lets a timer wake the wait at its due time.
    template <typename F>
    DWORD wait_for(DWORD ms, F ready, const uint64_t* extra_deadline = nullptr) {
        const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
        pthread_mutex_lock(&mu);
        for (;;) {
            if (ready()) {
                pthread_mutex_unlock(&mu);
                return WAIT_OBJECT_0;
            }
            const uint64_t now = monotonic_ns();
            if (now >= until) break;
            uint64_t wake = until;
            if (extra_deadline && *extra_deadline) wake = std::min(wake, *extra_deadline);
            if (wake == UINT64_MAX) {
                pthread_cond_wait(&cv, &mu);
            } else {
                const timespec ts = rel_of(wake);   // absolute on CLOCK_MONOTONIC
                pthread_cond_timedwait(&cv, &mu, &ts);
            }
        }
        pthread_mutex_unlock(&mu);
        return WAIT_TIMEOUT;
    }
};

struct Event : Waitable {
    bool manual = false, set = false;
    Event() : Waitable(Kind::Event) {}
    DWORD wait(DWORD ms) override {
        return wait_for(ms, [this] {
            if (!set) return false;
            if (!manual) set = false;
            return true;
        });
    }
};

struct Mutex : Waitable {
    DWORD owner = 0;
    uint32_t depth = 0;
    Mutex() : Waitable(Kind::Mutex) {}
    DWORD wait(DWORD ms) override {
        const DWORD me = GetCurrentThreadId();
        return wait_for(ms, [this, me] {
            if (owner && owner != me) return false;
            owner = me;
            ++depth;
            return true;
        });
    }
};

struct Semaphore : Waitable {
    LONG count = 0, max = 0;
    Semaphore() : Waitable(Kind::Semaphore) {}
    DWORD wait(DWORD ms) override {
        return wait_for(ms, [this] {
            if (count <= 0) return false;
            --count;
            return true;
        });
    }
};

struct Timer : Waitable {
    bool manual = false, signalled = false;
    uint64_t due = 0;        // monotonic ns, 0 = not armed
    uint64_t period = 0;
    Timer() : Waitable(Kind::Timer) {}
    DWORD wait(DWORD ms) override {
        return wait_for(
            ms,
            [this] {
                if (due && monotonic_ns() >= due) {
                    signalled = true;
                    due = period ? due + period : 0;
                }
                if (!signalled) return false;
                if (!manual) signalled = false;
                return true;
            },
            &due);
    }
};

// "Local\\name" -> a name usable for a file or a POSIX semaphore, private to this user.
std::string object_name(const char* name) {
    std::string n = "nxrt-" + std::to_string(getuid()) + "-";
    for (const char* p = name; *p; ++p) n.push_back(*p == '\\' || *p == '/' ? '_' : *p);
    return n;
}

// A named mutex: the in-process ownership of Mutex plus an flock() on a file that every process opens.
struct NamedMutex : Mutex {
    int fd = -1, users_fd = -1;
    ~NamedMutex() override {
        if (fd >= 0) close(fd);   // drops the lock
        if (users_fd >= 0) close(users_fd);
    }
    DWORD wait(DWORD ms) override {
        const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
        const DWORD r = Mutex::wait(ms);
        if (r != WAIT_OBJECT_0 || depth > 1) return r;
        while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (monotonic_ns() >= until) {
                pthread_mutex_lock(&mu);
                owner = 0;
                depth = 0;
                pthread_mutex_unlock(&mu);
                return WAIT_TIMEOUT;
            }
            usleep(1000);
        }
        return WAIT_OBJECT_0;
    }
};

struct NamedSemaphore : Object {
    NamedSemaphore() : Object(Kind::Semaphore) {}
    ~NamedSemaphore() override {
        if (sem) sem_close(sem);
        if (creator) sem_unlink(name.c_str());
    }
    sem_t* sem = nullptr;
    std::string name;
    bool creator = false;
    DWORD wait(DWORD ms) override {
        if (ms == INFINITE) {
            while (sem_wait(sem) != 0)
                if (errno != EINTR) return WAIT_FAILED;
            return WAIT_OBJECT_0;
        }
        const timespec until = rel_of(monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull);
        while (sem_clockwait(sem, CLOCK_MONOTONIC, &until) != 0) {
            if (errno == ETIMEDOUT) return WAIT_TIMEOUT;
            if (errno != EINTR) return WAIT_FAILED;
        }
        return WAIT_OBJECT_0;
    }
};

}  // namespace
}  // namespace nxrt::compat

using namespace nxrt::compat;

// ---- SRW locks ----------------------------------------------------------------------------------------------------
void InitializeSRWLock(PSRWLOCK l) { l->state = 0; l->waiters = 0; }

BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK l) {
    uint32_t v = 0;
    return word(&l->state)->compare_exchange_strong(v, kWriter, std::memory_order_acquire);
}
BOOLEAN TryAcquireSRWLockShared(PSRWLOCK l) {
    uint32_t v = word(&l->state)->load(std::memory_order_relaxed);
    while (!(v & kWriter)) {
        if (word(&l->state)->compare_exchange_weak(v, v + 1, std::memory_order_acquire)) return TRUE;
    }
    return FALSE;
}

static void srw_slow(PSRWLOCK l, bool shared) {
    for (int spin = 0;; ++spin) {
        if (shared ? TryAcquireSRWLockShared(l) : TryAcquireSRWLockExclusive(l)) return;
        if (spin < 100) {
            __builtin_ia32_pause();
            continue;
        }
        word(&l->waiters)->fetch_add(1, std::memory_order_seq_cst);
        const uint32_t v = word(&l->state)->load(std::memory_order_seq_cst);
        if (shared ? (v & kWriter) != 0 : v != 0) futex_wait(word(&l->state), v, nullptr);
        word(&l->waiters)->fetch_sub(1, std::memory_order_relaxed);
    }
}
void AcquireSRWLockExclusive(PSRWLOCK l) {
    if (!TryAcquireSRWLockExclusive(l)) srw_slow(l, false);
}
void AcquireSRWLockShared(PSRWLOCK l) {
    if (!TryAcquireSRWLockShared(l)) srw_slow(l, true);
}
void ReleaseSRWLockExclusive(PSRWLOCK l) {
    word(&l->state)->store(0, std::memory_order_seq_cst);
    if (word(&l->waiters)->load(std::memory_order_seq_cst)) futex_wake(word(&l->state), INT_MAX);
}
void ReleaseSRWLockShared(PSRWLOCK l) {
    if (word(&l->state)->fetch_sub(1, std::memory_order_seq_cst) == 1 && word(&l->waiters)->load(std::memory_order_seq_cst))
        futex_wake(word(&l->state), INT_MAX);
}

// ---- condition variables ------------------------------------------------------------------------------------------
void InitializeConditionVariable(PCONDITION_VARIABLE cv) { cv->seq = 0; cv->waiters = 0; }
void WakeConditionVariable(PCONDITION_VARIABLE cv) {
    word(&cv->seq)->fetch_add(1, std::memory_order_seq_cst);
    if (word(&cv->waiters)->load(std::memory_order_seq_cst)) futex_wake(word(&cv->seq), 1);
}
void WakeAllConditionVariable(PCONDITION_VARIABLE cv) {
    word(&cv->seq)->fetch_add(1, std::memory_order_seq_cst);
    if (word(&cv->waiters)->load(std::memory_order_seq_cst)) futex_wake(word(&cv->seq), INT_MAX);
}

BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE cv, PSRWLOCK l, DWORD ms, ULONG flags) {
    const bool shared = (flags & CONDITION_VARIABLE_LOCKMODE_SHARED) != 0;
    word(&cv->waiters)->fetch_add(1, std::memory_order_seq_cst);
    const uint32_t seq = word(&cv->seq)->load(std::memory_order_seq_cst);
    shared ? ReleaseSRWLockShared(l) : ReleaseSRWLockExclusive(l);
    int rc = 0, err = 0;
    if (ms == INFINITE) {
        rc = futex_wait(word(&cv->seq), seq, nullptr);
    } else {
        const timespec ts = rel_of(static_cast<uint64_t>(ms) * 1000000ull);
        rc = futex_wait(word(&cv->seq), seq, &ts);
    }
    err = errno;
    word(&cv->waiters)->fetch_sub(1, std::memory_order_relaxed);
    shared ? AcquireSRWLockShared(l) : AcquireSRWLockExclusive(l);
    if (rc != 0 && err == ETIMEDOUT) {
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    return TRUE;
}

// ---- critical sections (recursive) ----------------------------------------------------------------------------------
void InitializeCriticalSection(LPCRITICAL_SECTION cs) { cs->state = cs->owner = cs->depth = 0; }
BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION cs, DWORD) {
    InitializeCriticalSection(cs);
    return TRUE;
}
void DeleteCriticalSection(LPCRITICAL_SECTION) {}
BOOL TryEnterCriticalSection(LPCRITICAL_SECTION cs) {
    const DWORD me = GetCurrentThreadId();
    if (word(&cs->owner)->load(std::memory_order_relaxed) == me) {
        ++cs->depth;
        return TRUE;
    }
    uint32_t v = 0;
    if (!word(&cs->state)->compare_exchange_strong(v, 1, std::memory_order_acquire)) return FALSE;
    word(&cs->owner)->store(me, std::memory_order_relaxed);
    cs->depth = 1;
    return TRUE;
}
void EnterCriticalSection(LPCRITICAL_SECTION cs) {
    if (TryEnterCriticalSection(cs)) return;
    // 0 free, 1 held, 2 held with waiters
    while (word(&cs->state)->exchange(2, std::memory_order_acquire) != 0) futex_wait(word(&cs->state), 2, nullptr);
    word(&cs->owner)->store(GetCurrentThreadId(), std::memory_order_relaxed);
    cs->depth = 1;
}
void LeaveCriticalSection(LPCRITICAL_SECTION cs) {
    if (--cs->depth) return;
    word(&cs->owner)->store(0, std::memory_order_relaxed);
    if (word(&cs->state)->exchange(0, std::memory_order_release) == 2) futex_wake(word(&cs->state), 1);
}
BOOL SleepConditionVariableCS(PCONDITION_VARIABLE cv, LPCRITICAL_SECTION cs, DWORD ms) {
    word(&cv->waiters)->fetch_add(1, std::memory_order_seq_cst);
    const uint32_t seq = word(&cv->seq)->load(std::memory_order_seq_cst);
    const uint32_t depth = cs->depth;
    cs->depth = 1;
    LeaveCriticalSection(cs);
    const timespec ts = rel_of(static_cast<uint64_t>(ms) * 1000000ull);
    const int rc = futex_wait(word(&cv->seq), seq, ms == INFINITE ? nullptr : &ts);
    const int err = errno;
    word(&cv->waiters)->fetch_sub(1, std::memory_order_relaxed);
    EnterCriticalSection(cs);
    cs->depth = depth;
    if (rc != 0 && err == ETIMEDOUT) {
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    return TRUE;
}

// ---- WaitOnAddress --------------------------------------------------------------------------------------------------
// Waiters hash their address into a table of sequence words: any size from 1 to 8 bytes can be watched.
namespace {
struct AddrSlot {
    std::atomic<uint32_t> seq{0};
};
AddrSlot g_addr[256];
AddrSlot& slot_of(const void* a) { return g_addr[(reinterpret_cast<uintptr_t>(a) >> 4) & 255]; }
}  // namespace

BOOL WaitOnAddress(volatile void* addr, void* compare, SIZE_T size, DWORD ms) {
    AddrSlot& s = slot_of(const_cast<const void*>(addr));
    const uint32_t seq = s.seq.load(std::memory_order_seq_cst);
    if (memcmp(const_cast<const void*>(addr), compare, size) != 0) return TRUE;
    const timespec ts = rel_of(static_cast<uint64_t>(ms) * 1000000ull);
    if (futex_wait(&s.seq, seq, ms == INFINITE ? nullptr : &ts) != 0 && errno == ETIMEDOUT) {
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }
    return TRUE;
}
void WakeByAddressAll(void* addr) {
    AddrSlot& s = slot_of(addr);
    s.seq.fetch_add(1, std::memory_order_seq_cst);
    futex_wake(&s.seq, INT_MAX);
}
void WakeByAddressSingle(void* addr) { WakeByAddressAll(addr); }   // slots are shared: waking one could wake the wrong waiter

// ---- kernel objects -------------------------------------------------------------------------------------------------
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR) {
    auto* e = new Event();
    e->manual = manual != 0;
    e->set = initial != 0;
    return to_handle(e);
}
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCWSTR) { return CreateEventA(sa, manual, initial, nullptr); }
BOOL SetEvent(HANDLE h) {
    Event* e = as<Event>(h, Kind::Event);
    if (!e) return FALSE;
    pthread_mutex_lock(&e->mu);
    e->set = true;
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    return TRUE;
}
BOOL ResetEvent(HANDLE h) {
    Event* e = as<Event>(h, Kind::Event);
    if (!e) return FALSE;
    pthread_mutex_lock(&e->mu);
    e->set = false;
    pthread_mutex_unlock(&e->mu);
    return TRUE;
}

HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES, BOOL owned, LPCSTR name) {
    if (!name) {
        auto* m = new Mutex();
        if (owned) {
            m->owner = GetCurrentThreadId();
            m->depth = 1;
        }
        SetLastError(ERROR_SUCCESS);
        return to_handle(m);
    }
    const char* dir = getenv("XDG_RUNTIME_DIR");
    const std::string path = std::string(dir && *dir ? dir : "/tmp") + "/" + object_name(name) + ".lock";
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        set_error_from_errno();
        return nullptr;
    }
    auto* m = new NamedMutex();
    m->fd = fd;
    // "already exists" means another live handle: every handle keeps a shared lock on a second file for as long as it lives
    const int users = open((path + ".users").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    bool existed = false;
    if (users >= 0) {
        existed = flock(users, LOCK_EX | LOCK_NB) != 0;
        flock(users, LOCK_SH);
    }
    m->users_fd = users;
    if (owned && !existed) m->wait(0);
    SetLastError(existed ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return to_handle(m);
}
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCWSTR name) {
    if (!name) return CreateMutexA(sa, owned, nullptr);
    std::string n;
    for (; *name; ++name) n.push_back(*name < 128 ? static_cast<char>(*name) : '_');
    return CreateMutexA(sa, owned, n.c_str());
}
BOOL ReleaseMutex(HANDLE h) {
    Mutex* m = as<Mutex>(h, Kind::Mutex);
    if (!m) return FALSE;
    pthread_mutex_lock(&m->mu);
    const bool mine = m->owner == GetCurrentThreadId();
    if (mine && --m->depth == 0) {
        m->owner = 0;
        pthread_cond_broadcast(&m->cv);
    }
    pthread_mutex_unlock(&m->mu);
    return mine;
}

static HANDLE named_semaphore(const char* name, bool create, LONG initial) {
    const std::string n = "/" + object_name(name);
    sem_t* sem = create ? sem_open(n.c_str(), O_CREAT | O_EXCL, 0600, static_cast<unsigned>(initial)) : SEM_FAILED;
    const bool created = sem != SEM_FAILED;
    if (!created) sem = sem_open(n.c_str(), 0);
    if (sem == SEM_FAILED) {
        set_error_from_errno();
        return nullptr;
    }
    auto* s = new NamedSemaphore();
    s->sem = sem;
    s->name = n;
    s->creator = created;
    SetLastError(create && !created ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return to_handle(s);
}
HANDLE OpenSemaphoreA(DWORD, BOOL, LPCSTR name) { return name ? named_semaphore(name, false, 0) : nullptr; }

HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCSTR name) {
    if (name) return named_semaphore(name, true, initial);
    auto* s = new Semaphore();
    s->count = initial;
    s->max = max;
    return to_handle(s);
}
HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG initial, LONG max, LPCWSTR) { return CreateSemaphoreA(sa, initial, max, nullptr); }
BOOL ReleaseSemaphore(HANDLE h, LONG n, PLONG prev) {
    Object* o = from_handle(h);
    if (auto* named = dynamic_cast<NamedSemaphore*>(o)) {
        for (LONG i = 0; i < n; ++i) sem_post(named->sem);
        return TRUE;
    }
    Semaphore* s = as<Semaphore>(h, Kind::Semaphore);
    if (!s) return FALSE;
    pthread_mutex_lock(&s->mu);
    const bool ok = n > 0 && s->count <= s->max - n;
    if (ok) {
        if (prev) *prev = s->count;
        s->count += n;
        pthread_cond_broadcast(&s->cv);
    }
    pthread_mutex_unlock(&s->mu);
    return ok;
}

HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD flags, DWORD) {
    auto* t = new Timer();
    t->manual = (flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) != 0;
    return to_handle(t);
}
HANDLE CreateWaitableTimerW(LPSECURITY_ATTRIBUTES sa, BOOL manual, LPCWSTR name) {
    return CreateWaitableTimerExW(sa, name, manual ? CREATE_WAITABLE_TIMER_MANUAL_RESET : 0, 0);
}
BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG periodMs, void*, void*, void*, ULONG) {
    Timer* t = as<Timer>(h, Kind::Timer);
    if (!t || !due) return FALSE;
    uint64_t at;
    if (due->QuadPart <= 0) {
        at = monotonic_ns() + static_cast<uint64_t>(-due->QuadPart) * 100;
    } else {   // absolute, 100 ns since 1601
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        const int64_t now = static_cast<int64_t>((static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime);
        at = monotonic_ns() + static_cast<uint64_t>(std::max<int64_t>(0, due->QuadPart - now)) * 100;
    }
    pthread_mutex_lock(&t->mu);
    t->signalled = false;
    t->due = at;
    t->period = static_cast<uint64_t>(periodMs) * 1000000ull;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return TRUE;
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG periodMs, void* cb, void* arg, BOOL) {
    return SetWaitableTimerEx(h, due, periodMs, cb, arg, nullptr, 0);
}
BOOL CancelWaitableTimer(HANDLE h) {
    Timer* t = as<Timer>(h, Kind::Timer);
    if (!t) return FALSE;
    pthread_mutex_lock(&t->mu);
    t->due = 0;
    pthread_mutex_unlock(&t->mu);
    return TRUE;
}

DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    Object* o = from_handle(h);
    if (!o) {
        SetLastError(ERROR_INVALID_HANDLE);
        return WAIT_FAILED;
    }
    o->add_ref();   // a CloseHandle from another thread must not free it under the wait
    const DWORD r = o->wait(ms);
    o->release();
    return r;
}
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return WaitForSingleObject(h, ms); }

DWORD WaitForMultipleObjects(DWORD n, const HANDLE* hs, BOOL all, DWORD ms) {
    // Polling: the runtime has no hot wait-for-several path.
    const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
    std::atomic<uint32_t> nap{0};
    DWORD done = 0;
    for (;;) {
        for (DWORD i = 0; i < n; ++i) {
            if (all && i != done) continue;
            const DWORD r = WaitForSingleObject(hs[i], 0);
            if (r == WAIT_FAILED) return r;
            if (r == WAIT_OBJECT_0) {
                if (!all) return WAIT_OBJECT_0 + i;
                if (++done == n) return WAIT_OBJECT_0;
            }
        }
        if (monotonic_ns() >= until) return WAIT_TIMEOUT;
        const timespec ts{0, 500000};
        futex_wait(&nap, 0, &ts);
    }
}
