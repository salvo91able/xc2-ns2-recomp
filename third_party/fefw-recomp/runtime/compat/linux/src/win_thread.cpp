// SPDX-License-Identifier: GPL-3.0-or-later
// Threads, thread handles, suspend/resume, priorities and affinity, TLS and fibers.
#include "win_internal.h"

#include <errno.h>
#include <limits.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#include <map>
#include <mutex>

namespace nxrt::compat {
namespace {

std::mutex& reg_mu() {
    static auto* m = new std::mutex();
    return *m;
}
std::map<DWORD, ThreadObject*>& registry() {
    static auto* m = new std::map<DWORD, ThreadObject*>();
    return *m;
}

thread_local ThreadObject* t_self = nullptr;
// Where ExitThread jumps back to on a CreateThread thread: like Windows, it runs no destructors, and it does not unwind
// through the lifted code (which has no exception support).
thread_local sigjmp_buf* t_exit = nullptr;

void register_thread(ThreadObject* t) {
    std::lock_guard<std::mutex> lk(reg_mu());
    registry()[t->tid.load()] = t;
}

void finish_thread(ThreadObject* t, DWORD code) {
    {
        std::lock_guard<std::mutex> lk(reg_mu());
        auto it = registry().find(t->tid.load());
        if (it != registry().end() && it->second == t) registry().erase(it);
    }
    DWORD running = STILL_ACTIVE;
    t->exit_code.compare_exchange_strong(running, code);
    t->finished.store(true, std::memory_order_release);
    futex_wake(reinterpret_cast<std::atomic<uint32_t>*>(&t->exit_code), INT_MAX);
}

// Releases the record of a thread that was not made by CreateThread when it ends.
struct SelfGuard {
    ThreadObject* t = nullptr;
    ~SelfGuard() {
        if (!t) return;
        finish_thread(t, 0);
        t_self = nullptr;
        t->release();
    }
};
thread_local SelfGuard t_guard;

int suspend_signal() { return SIGRTMIN + 6; }

void wait_while_suspended(ThreadObject* t) {
    for (;;) {
        const uint32_t gen = t->suspend_word.load(std::memory_order_seq_cst);
        if (t->suspend_count.load(std::memory_order_seq_cst) <= 0) return;
        futex_wait(&t->suspend_word, gen, nullptr);
    }
}

void on_suspend(int, siginfo_t*, void* uctx) {
    ThreadObject* t = t_self;
    if (!t) return;
    const int saved_errno = errno;
    const auto* uc = static_cast<const ucontext_t*>(uctx);
    const greg_t* g = uc->uc_mcontext.gregs;
    CONTEXT& c = t->saved;
    c.ContextFlags = CONTEXT_FULL;
    c.EFlags = static_cast<DWORD>(g[REG_EFL]);
    c.Rax = g[REG_RAX]; c.Rcx = g[REG_RCX]; c.Rdx = g[REG_RDX]; c.Rbx = g[REG_RBX];
    c.Rsp = g[REG_RSP]; c.Rbp = g[REG_RBP]; c.Rsi = g[REG_RSI]; c.Rdi = g[REG_RDI];
    c.R8 = g[REG_R8]; c.R9 = g[REG_R9]; c.R10 = g[REG_R10]; c.R11 = g[REG_R11];
    c.R12 = g[REG_R12]; c.R13 = g[REG_R13]; c.R14 = g[REG_R14]; c.R15 = g[REG_R15];
    c.Rip = g[REG_RIP];
    t->parked.store(1, std::memory_order_seq_cst);
    futex_wake(&t->parked, INT_MAX);
    wait_while_suspended(t);
    t->parked.store(0, std::memory_order_seq_cst);
    errno = saved_errno;
}

struct Start {
    ThreadObject* t;
    LPTHREAD_START_ROUTINE fn;
    void* param;
};

void* trampoline(void* arg) {
    Start s = *static_cast<Start*>(arg);
    delete static_cast<Start*>(arg);
    ThreadObject* t = s.t;
    t_self = t;
    t->tid.store(static_cast<DWORD>(syscall(SYS_gettid)), std::memory_order_release);
    register_thread(t);
    futex_wake(reinterpret_cast<std::atomic<uint32_t>*>(&t->tid), INT_MAX);
    install_alt_stack();
    wait_while_suspended(t);
    sigjmp_buf exit_jmp;
    if (sigsetjmp(exit_jmp, 0) == 0) {
        t_exit = &exit_jmp;
        const DWORD code = s.fn(s.param);
        finish_thread(t, code);
    } else {
        finish_thread(t, t->exit_code.load());
    }
    t_exit = nullptr;
    t_self = nullptr;
    t->release();
    return nullptr;
}

bool can_restore_nice() {
    rlimit r{};
    return geteuid() == 0 || (getrlimit(RLIMIT_NICE, &r) == 0 && r.rlim_cur >= 20);
}

}  // namespace

ThreadObject::~ThreadObject() = default;

DWORD ThreadObject::wait(DWORD ms) {
    auto* w = reinterpret_cast<std::atomic<uint32_t>*>(&exit_code);
    const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
    while (!finished.load(std::memory_order_acquire)) {
        const uint64_t now = monotonic_ns();
        if (now >= until) return WAIT_TIMEOUT;
        // short sleeps: exit_code may already differ from STILL_ACTIVE before `finished` is published
        const uint64_t nap = std::min<uint64_t>(until - now, 20000000ull);
        const timespec ts{0, static_cast<long>(nap)};
        futex_wait(w, STILL_ACTIVE, &ts);
    }
    return WAIT_OBJECT_0;
}

ThreadObject* current_thread_object() {
    if (t_self) return t_self;
    auto* t = new ThreadObject();
    t->tid.store(static_cast<DWORD>(syscall(SYS_gettid)));
    t->pt = pthread_self();
    t_self = t;
    t_guard.t = t;
    register_thread(t);
    return t;
}

ThreadObject* find_thread(DWORD tid) {
    std::lock_guard<std::mutex> lk(reg_mu());
    auto it = registry().find(tid);
    if (it == registry().end()) return nullptr;
    it->second->add_ref();
    return it->second;
}

}  // namespace nxrt::compat

using namespace nxrt::compat;

HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID param, DWORD flags, LPDWORD tid) {
    auto* t = new ThreadObject();
    t->add_ref();   // one for the running thread, one for the handle
    if (flags & CREATE_SUSPENDED) t->suspend_count.store(1);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    size_t size = 8u << 20;
    if (stack > size) size = (stack + 0xffff) & ~size_t{0xffff};
    pthread_attr_setstacksize(&a, size);
    auto* s = new Start{t, start, param};
    const int rc = pthread_create(&t->pt, &a, trampoline, s);
    pthread_attr_destroy(&a);
    if (rc != 0) {
        delete s;
        delete t;
        errno = rc;
        set_error_from_errno();
        return nullptr;
    }
    auto* w = reinterpret_cast<std::atomic<uint32_t>*>(&t->tid);
    while (t->tid.load(std::memory_order_acquire) == 0) futex_wait(w, 0, nullptr);
    if (tid) *tid = t->tid.load();
    return to_handle(t);
}

void ExitThread(DWORD code) {
    if (t_self) t_self->exit_code.store(code);
    if (t_exit) siglongjmp(*t_exit, 1);
    pthread_exit(nullptr);
}

BOOL GetExitCodeThread(HANDLE h, LPDWORD code) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t) return FALSE;
    *code = t->finished.load() ? t->exit_code.load() : STILL_ACTIVE;
    return TRUE;
}

HANDLE OpenThread(DWORD, BOOL, DWORD tid) {
    ThreadObject* t = find_thread(tid);
    if (!t) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    return to_handle(t);
}

HANDLE GetCurrentThread() { return reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-2)); }
DWORD GetCurrentThreadId() {
    static thread_local DWORD tid = 0;
    if (!tid) tid = static_cast<DWORD>(syscall(SYS_gettid));
    return tid;
}
DWORD GetThreadId(HANDLE h) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    return t ? t->tid.load() : 0;
}

DWORD SuspendThread(HANDLE h) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t || t->finished.load()) return static_cast<DWORD>(-1);
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction sa{};
        sa.sa_sigaction = on_suspend;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigfillset(&sa.sa_mask);
        sigaction(suspend_signal(), &sa, nullptr);
    });
    const int prev = t->suspend_count.fetch_add(1);
    if (prev > 0) return static_cast<DWORD>(prev);
    if (t->tid.load() == GetCurrentThreadId()) {
        wait_while_suspended(t);
        return 0;
    }
    if (syscall(SYS_tgkill, getpid(), t->tid.load(), suspend_signal()) != 0) {
        t->suspend_count.fetch_sub(1);
        return static_cast<DWORD>(-1);
    }
    const uint64_t until = monotonic_ns() + 200000000ull;
    while (!t->parked.load()) {
        if (monotonic_ns() > until || t->finished.load()) {   // blocked signals or a dead thread: give up
            ResumeThread(h);
            return static_cast<DWORD>(-1);
        }
        const timespec ts{0, 1000000};
        futex_wait(&t->parked, 0, &ts);
    }
    return 0;
}

DWORD ResumeThread(HANDLE h) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t) return static_cast<DWORD>(-1);
    if (resume_child_thread(t)) return 1;
    int prev = t->suspend_count.load();
    while (prev > 0 && !t->suspend_count.compare_exchange_weak(prev, prev - 1)) {
    }
    if (prev == 1) {
        t->suspend_word.fetch_add(1);
        futex_wake(&t->suspend_word, INT_MAX);
    }
    return static_cast<DWORD>(prev > 0 ? prev : 0);
}

BOOL GetThreadContext(HANDLE h, PCONTEXT ctx) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t || !t->parked.load()) return FALSE;
    *ctx = t->saved;
    return TRUE;
}
BOOL SetThreadContext(HANDLE, const CONTEXT*) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL SetThreadPriority(HANDLE h, int priority) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t) return FALSE;
    t->priority = priority;
    // Raising priority needs CAP_SYS_NICE; lowering it is only undoable with the same right, so without it leave the
    // scheduler alone rather than demote a thread for good.
    if (can_restore_nice()) {
        const int nice = priority >= THREAD_PRIORITY_TIME_CRITICAL ? -10
                         : priority >= THREAD_PRIORITY_HIGHEST     ? -5
                         : priority >= THREAD_PRIORITY_ABOVE_NORMAL ? -2
                         : priority >= THREAD_PRIORITY_NORMAL       ? 0
                         : priority >= THREAD_PRIORITY_BELOW_NORMAL ? 5
                         : priority >= THREAD_PRIORITY_LOWEST       ? 10
                                                                    : 19;
        setpriority(PRIO_PROCESS, t->tid.load(), nice);
    }
    return TRUE;
}
int GetThreadPriority(HANDLE h) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    return t ? t->priority : THREAD_PRIORITY_ERROR_RETURN;
}

DWORD_PTR SetThreadAffinityMask(HANDLE h, DWORD_PTR mask) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t) return 0;
    cpu_set_t set, old;
    if (sched_getaffinity(t->tid.load(), sizeof old, &old) != 0) return 0;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; ++i)
        if (mask & (DWORD_PTR{1} << i)) CPU_SET(i, &set);
    if (sched_setaffinity(t->tid.load(), sizeof set, &set) != 0) return 0;
    DWORD_PTR prev = 0;
    for (int i = 0; i < 64; ++i)
        if (CPU_ISSET(i, &old)) prev |= DWORD_PTR{1} << i;
    return prev;
}
BOOL GetProcessAffinityMask(HANDLE, PULONG_PTR process, PULONG_PTR system) {
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof set, &set) != 0) return FALSE;
    ULONG_PTR m = 0;
    for (int i = 0; i < 64; ++i)
        if (CPU_ISSET(i, &set)) m |= ULONG_PTR{1} << i;
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    *process = m;
    *system = n >= 64 ? ~ULONG_PTR{0} : (ULONG_PTR{1} << n) - 1;
    return TRUE;
}
BOOL GetThreadIdealProcessorEx(HANDLE, PPROCESSOR_NUMBER n) {
    *n = PROCESSOR_NUMBER{};
    n->Number = static_cast<BYTE>(sched_getcpu());
    return TRUE;
}
DWORD SetThreadIdealProcessor(HANDLE, DWORD) { return 0; }
DWORD GetCurrentProcessorNumber() { return static_cast<DWORD>(sched_getcpu()); }

HRESULT SetThreadDescription(HANDLE h, LPCWSTR name) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t || !name) return E_FAIL;
    wcsncpy(t->name, name, 63);
    char n[16] = {};   // the kernel keeps 15 characters
    for (int i = 0; i < 15 && name[i]; ++i) n[i] = name[i] < 128 ? static_cast<char>(name[i]) : '?';
    if (!t->finished.load()) pthread_setname_np(t->pt, n);
    return S_OK;
}
HRESULT GetThreadDescription(HANDLE h, LPWSTR* out) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t) return E_FAIL;
    *out = static_cast<LPWSTR>(malloc(sizeof t->name));   // released with LocalFree
    memcpy(*out, t->name, sizeof t->name);
    return S_OK;
}
BOOL SetThreadStackGuarantee(PULONG) { return TRUE; }   // the alternate signal stack covers the overflow report

static void filetime_from_ns(uint64_t ns, LPFILETIME ft) {
    if (!ft) return;
    const uint64_t t = ns / 100;
    ft->dwLowDateTime = static_cast<DWORD>(t);
    ft->dwHighDateTime = static_cast<DWORD>(t >> 32);
}

BOOL GetThreadTimes(HANDLE h, LPFILETIME created, LPFILETIME exited, LPFILETIME kernel, LPFILETIME user) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    if (!t || t->finished.load()) return FALSE;
    clockid_t cid;
    timespec ts{};
    if (pthread_getcpuclockid(t->pt, &cid) != 0 || clock_gettime(cid, &ts) != 0) return FALSE;
    filetime_from_ns(0, created);
    filetime_from_ns(0, exited);
    filetime_from_ns(0, kernel);
    filetime_from_ns(static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + ts.tv_nsec, user);
    return TRUE;
}
BOOL QueryThreadCycleTime(HANDLE h, ULONG64* cycles) {
    FILETIME u{};
    if (!GetThreadTimes(h, nullptr, nullptr, nullptr, &u)) return FALSE;
    const uint64_t t = (static_cast<uint64_t>(u.dwHighDateTime) << 32) | u.dwLowDateTime;
    *cycles = t * 300;   // a nominal 3 GHz: callers compare shares, not absolute cycles
    return TRUE;
}

void GetCurrentThreadStackLimits(PULONG_PTR low, PULONG_PTR high) {
    pthread_attr_t a;
    void* addr = nullptr;
    size_t size = 0;
    if (pthread_getattr_np(pthread_self(), &a) == 0) {
        pthread_attr_getstack(&a, &addr, &size);
        pthread_attr_destroy(&a);
    }
    *low = reinterpret_cast<ULONG_PTR>(addr);
    *high = reinterpret_cast<ULONG_PTR>(addr) + size;
}

// ---- TLS ------------------------------------------------------------------------------------------------------------
DWORD TlsAlloc() {
    pthread_key_t k;
    return pthread_key_create(&k, nullptr) == 0 ? static_cast<DWORD>(k) : TLS_OUT_OF_INDEXES;
}
BOOL TlsFree(DWORD i) { return pthread_key_delete(static_cast<pthread_key_t>(i)) == 0; }
LPVOID TlsGetValue(DWORD i) {
    SetLastError(ERROR_SUCCESS);
    return pthread_getspecific(static_cast<pthread_key_t>(i));
}
BOOL TlsSetValue(DWORD i, LPVOID v) { return pthread_setspecific(static_cast<pthread_key_t>(i), v) == 0; }

// ---- fibers ---------------------------------------------------------------------------------------------------------
namespace {
struct Fiber {
    ucontext_t ctx{};
    void* map = nullptr;    // guard page + stack; null for a converted thread
    size_t map_size = 0;
    LPFIBER_START_ROUTINE fn = nullptr;
    void* param = nullptr;
};
thread_local Fiber* t_fiber = nullptr;
// A fiber may resume on another thread, so the TLS address must be taken again after every switch.
__attribute__((noinline)) Fiber* current_fiber() {
    asm volatile("" ::: "memory");
    return t_fiber;
}
__attribute__((noinline)) void set_current_fiber(Fiber* f) {
    asm volatile("" ::: "memory");
    t_fiber = f;
}

void fiber_main(unsigned hi, unsigned lo) {
    auto* f = reinterpret_cast<Fiber*>((static_cast<uintptr_t>(hi) << 32) | lo);
    f->fn(f->param);
    pthread_exit(nullptr);   // returning from a fiber function ends the thread, as on Windows
}
}  // namespace

LPVOID ConvertThreadToFiber(LPVOID param) {
    if (current_fiber()) return nullptr;
    auto* f = new Fiber();
    f->param = param;
    set_current_fiber(f);
    return f;
}
BOOL ConvertFiberToThread() {
    Fiber* f = current_fiber();
    if (!f) return FALSE;
    set_current_fiber(nullptr);
    if (!f->map) delete f;
    return TRUE;
}
LPVOID CreateFiberEx(SIZE_T commit, SIZE_T reserve, DWORD, LPFIBER_START_ROUTINE start, LPVOID param) {
    size_t size = reserve ? reserve : commit;
    if (size < (1u << 20)) size = 1u << 20;
    size = (size + 0xffff) & ~size_t{0xffff};
    void* m = mmap(nullptr, size + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (m == MAP_FAILED) {
        set_error_from_errno();
        return nullptr;
    }
    mprotect(m, 4096, PROT_NONE);
    auto* f = new Fiber();
    f->map = m;
    f->map_size = size + 4096;
    f->fn = start;
    f->param = param;
    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = static_cast<char*>(m) + 4096;
    f->ctx.uc_stack.ss_size = size;
    f->ctx.uc_link = nullptr;
    const auto p = reinterpret_cast<uintptr_t>(f);
    makecontext(&f->ctx, reinterpret_cast<void (*)()>(fiber_main), 2, static_cast<unsigned>(p >> 32), static_cast<unsigned>(p));
    return f;
}
LPVOID CreateFiber(SIZE_T stack, LPFIBER_START_ROUTINE start, LPVOID param) { return CreateFiberEx(stack, 0, 0, start, param); }
void SwitchToFiber(LPVOID target) {
    auto* to = static_cast<Fiber*>(target);
    Fiber* from = current_fiber();
    if (!to || to == from) return;
    if (!from) {
        from = new Fiber();
    }
    set_current_fiber(to);
    swapcontext(&from->ctx, &to->ctx);
    set_current_fiber(from);
}
void DeleteFiber(LPVOID fiber) {
    auto* f = static_cast<Fiber*>(fiber);
    if (!f) return;
    if (f == current_fiber()) pthread_exit(nullptr);
    if (f->map) munmap(f->map, f->map_size);
    delete f;
}
LPVOID GetCurrentFiber() { return current_fiber(); }
BOOL IsThreadAFiber() { return current_fiber() != nullptr; }
