// SPDX-License-Identifier: GPL-3.0-or-later
// Vectored exception handlers and the unhandled filter on top of POSIX signals, plus the guarded copy that stands in
// for __try/__except. Order, as on Windows: our own write tracking, the vectored handlers, the guard of the faulting
// frame, the unhandled filter, then the default action (core dump).
#include "win_internal.h"
#include <nxrt_compat.h>

#include <errno.h>
#include <execinfo.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>

namespace nxrt::compat {
namespace {

constexpr int kMaxHandlers = 16;
std::atomic<PVECTORED_EXCEPTION_HANDLER> g_veh[kMaxHandlers];
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_filter{nullptr};

thread_local NxrtSehFrame* t_seh = nullptr;
thread_local uintptr_t t_stack_low = 0;

void to_context(const greg_t* g, CONTEXT& c) {
    c.ContextFlags = CONTEXT_FULL;
    c.EFlags = static_cast<DWORD>(g[REG_EFL]);
    c.Rax = g[REG_RAX]; c.Rcx = g[REG_RCX]; c.Rdx = g[REG_RDX]; c.Rbx = g[REG_RBX];
    c.Rsp = g[REG_RSP]; c.Rbp = g[REG_RBP]; c.Rsi = g[REG_RSI]; c.Rdi = g[REG_RDI];
    c.R8 = g[REG_R8]; c.R9 = g[REG_R9]; c.R10 = g[REG_R10]; c.R11 = g[REG_R11];
    c.R12 = g[REG_R12]; c.R13 = g[REG_R13]; c.R14 = g[REG_R14]; c.R15 = g[REG_R15];
    c.Rip = g[REG_RIP];
}
void from_context(const CONTEXT& c, greg_t* g) {
    g[REG_EFL] = c.EFlags;
    g[REG_RAX] = c.Rax; g[REG_RCX] = c.Rcx; g[REG_RDX] = c.Rdx; g[REG_RBX] = c.Rbx;
    g[REG_RSP] = c.Rsp; g[REG_RBP] = c.Rbp; g[REG_RSI] = c.Rsi; g[REG_RDI] = c.Rdi;
    g[REG_R8] = c.R8; g[REG_R9] = c.R9; g[REG_R10] = c.R10; g[REG_R11] = c.R11;
    g[REG_R12] = c.R12; g[REG_R13] = c.R13; g[REG_R14] = c.R14; g[REG_R15] = c.R15;
    g[REG_RIP] = c.Rip;
}

void default_action(int sig) {
    signal(sig, SIG_DFL);
    // a synchronous fault repeats by itself when the handler returns; the others have to be sent again
    if (sig == SIGABRT || sig == SIGTRAP) raise(sig);
}

void on_signal(int sig, siginfo_t* info, void* uctx) {
    const int saved_errno = errno;
    auto* uc = static_cast<ucontext_t*>(uctx);
    greg_t* g = uc->uc_mcontext.gregs;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(info->si_addr);
    const bool page_fault = (sig == SIGSEGV || sig == SIGBUS) && info->si_code > 0 && g[REG_TRAPNO] == 14;
    const bool is_write = page_fault && (g[REG_ERR] & 2);

    if (page_fault && is_write && write_watch_fault(addr)) {
        errno = saved_errno;
        return;
    }

    EXCEPTION_RECORD rec{};
    CONTEXT ctx{};
    to_context(g, ctx);
    rec.ExceptionAddress = reinterpret_cast<void*>(g[REG_RIP]);
    switch (sig) {
        case SIGSEGV:
        case SIGBUS:
            rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
            rec.NumberParameters = 2;
            rec.ExceptionInformation[0] = page_fault && (g[REG_ERR] & 16) ? 8 : (is_write ? 1 : 0);
            rec.ExceptionInformation[1] = page_fault ? addr : ~uintptr_t{0};   // a general protection fault has no address
            if (page_fault && t_stack_low && addr < t_stack_low && t_stack_low - addr <= 0x10000) rec.ExceptionCode = EXCEPTION_STACK_OVERFLOW;
            break;
        case SIGILL: rec.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION; break;
        case SIGFPE: rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO; break;
        case SIGTRAP: rec.ExceptionCode = EXCEPTION_BREAKPOINT; break;
        default: rec.ExceptionCode = STATUS_STACK_BUFFER_OVERRUN; break;   // abort()
    }
    EXCEPTION_POINTERS ep{&rec, &ctx};

    if (sig != SIGABRT) {
        for (auto& slot : g_veh) {
            const auto h = slot.load(std::memory_order_acquire);
            if (h && h(&ep) == EXCEPTION_CONTINUE_EXECUTION) {
                from_context(ctx, g);
                errno = saved_errno;
                return;
            }
        }
        if (NxrtSehFrame* f = t_seh) {
            f->record = rec;
            f->context = ctx;
            t_seh = f->outer;   // a fault inside the handler goes further out
            siglongjmp(f->jb, 1);
        }
    }
    if (const auto f = g_filter.load(std::memory_order_acquire)) {
        const LONG r = f(&ep);
        if (r == EXCEPTION_CONTINUE_EXECUTION && sig != SIGABRT) {
            from_context(ctx, g);
            errno = saved_errno;
            return;
        }
        if (r == EXCEPTION_EXECUTE_HANDLER) _exit(static_cast<int>(rec.ExceptionCode));
    }
    default_action(sig);
}

}  // namespace

void install_alt_stack() {
    constexpr size_t kSize = 256 * 1024;
    struct Alt {
        void* mem = nullptr;
        ~Alt() {
            if (!mem) return;
            stack_t off{};
            off.ss_flags = SS_DISABLE;
            sigaltstack(&off, nullptr);
            munmap(mem, kSize);
        }
    };
    static thread_local Alt alt;
    if (alt.mem) return;
    void* m = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return;
    stack_t ss{};
    ss.ss_sp = m;
    ss.ss_size = kSize;
    if (sigaltstack(&ss, nullptr) != 0) {
        munmap(m, kSize);
        return;
    }
    alt.mem = m;
    ULONG_PTR lo = 0, hi = 0;
    GetCurrentThreadStackLimits(&lo, &hi);
    t_stack_low = lo;
}

void install_signal_handlers() {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    struct sigaction sa{};
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;   // a handler may itself probe memory
    sigemptyset(&sa.sa_mask);
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT}) sigaction(s, &sa, nullptr);
    void* warm[2];
    backtrace(warm, 2);   // loads the unwinder now rather than inside a crash
}

namespace {
// Before main: the main thread gets the 64 MiB the Windows build links with, and faults are routed from the start.
struct Init {
    Init() {
        rlimit r{};
        if (getrlimit(RLIMIT_STACK, &r) == 0 && r.rlim_cur != RLIM_INFINITY && r.rlim_cur < (64u << 20)) {
            r.rlim_cur = r.rlim_max == RLIM_INFINITY || r.rlim_max >= (64u << 20) ? (64u << 20) : r.rlim_max;
            setrlimit(RLIMIT_STACK, &r);
        }
        signal(SIGPIPE, SIG_IGN);
        install_alt_stack();
        install_signal_handlers();
    }
} g_init __attribute__((init_priority(200)));
}  // namespace

}  // namespace nxrt::compat

using namespace nxrt::compat;

PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler) {
    install_signal_handlers();
    if (!handler) return nullptr;
    for (int k = 0; k < kMaxHandlers; ++k) {
        // "first" fills from the front, the others from the back, which keeps the two groups in order
        const int i = first ? k : kMaxHandlers - 1 - k;
        PVECTORED_EXCEPTION_HANDLER none = nullptr;
        if (g_veh[i].compare_exchange_strong(none, handler)) return reinterpret_cast<PVOID>(static_cast<uintptr_t>(i + 1));
    }
    return nullptr;
}
ULONG RemoveVectoredExceptionHandler(PVOID handle) {
    const uintptr_t i = reinterpret_cast<uintptr_t>(handle);
    if (!i || i > kMaxHandlers) return 0;
    g_veh[i - 1].store(nullptr);
    return 1;
}
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) {
    install_signal_handlers();
    return g_filter.exchange(filter);
}

NxrtSehFrame::NxrtSehFrame() : outer(t_seh) { t_seh = this; }
NxrtSehFrame::~NxrtSehFrame() {
    if (t_seh == this) t_seh = outer;
}
bool nxrt_seh_filter(NxrtSehFrame& frame, long verdict) {
    if (verdict == EXCEPTION_EXECUTE_HANDLER) return true;
    if (NxrtSehFrame* f = frame.outer) {
        f->record = frame.record;
        f->context = frame.context;
        t_seh = f->outer;
        siglongjmp(f->jb, 1);
    }
    abort();
}

bool nxrt_guarded_copy(void* dst, const void* src, size_t n) {
    NxrtSehFrame frame;
    if (sigsetjmp(frame.jb, 0) != 0) return false;
    memcpy(dst, src, n);
    asm volatile("" ::: "memory");
    return true;
}

void nxrt_backtrace_fd(int fd) {
    void* f[64];
    const int n = backtrace(f, 64);
    backtrace_symbols_fd(f, n, fd);
}

void RtlCaptureContext(PCONTEXT c) {
    ucontext_t u;
    getcontext(&u);
    to_context(u.uc_mcontext.gregs, *c);
}
USHORT RtlCaptureStackBackTrace(DWORD skip, DWORD count, PVOID* frames, PDWORD hash) {
    void* tmp[128];
    const DWORD want = std::min<DWORD>(128, skip + 1 + count);
    const int n = backtrace(tmp, static_cast<int>(want));
    USHORT out = 0;
    DWORD h = 0;
    for (int i = static_cast<int>(skip) + 1; i < n && out < count; ++i) {
        frames[out++] = tmp[i];
        h = h * 31 + static_cast<DWORD>(reinterpret_cast<uintptr_t>(tmp[i]));
    }
    if (hash) *hash = h;
    return out;
}

void RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args) {
    EXCEPTION_RECORD rec{};
    CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    rec.ExceptionCode = code;
    rec.ExceptionFlags = flags;
    rec.ExceptionAddress = __builtin_return_address(0);
    rec.NumberParameters = std::min<DWORD>(n, EXCEPTION_MAXIMUM_PARAMETERS);
    for (DWORD i = 0; i < rec.NumberParameters; ++i) rec.ExceptionInformation[i] = args[i];
    EXCEPTION_POINTERS ep{&rec, &ctx};
    for (auto& slot : g_veh) {
        const auto h = slot.load();
        if (h && h(&ep) == EXCEPTION_CONTINUE_EXECUTION) return;
    }
    if (NxrtSehFrame* f = t_seh) {
        f->record = rec;
        f->context = ctx;
        t_seh = f->outer;
        siglongjmp(f->jb, 1);
    }
    if (const auto f = g_filter.load()) {
        const LONG r = f(&ep);
        if (r == EXCEPTION_CONTINUE_EXECUTION) return;
        if (r == EXCEPTION_EXECUTE_HANDLER) _exit(static_cast<int>(code));
    }
    if (flags & EXCEPTION_NONCONTINUABLE) abort();
}

BOOL IsDebuggerPresent() {
    FILE* f = fopen("/proc/self/status", "re");
    if (!f) return FALSE;
    char line[128];
    int tracer = 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "TracerPid: %d", &tracer) == 1) break;
    fclose(f);
    return tracer != 0;
}
void OutputDebugStringA(LPCSTR s) {
    if (IsDebuggerPresent() && s) fputs(s, stderr);
}
void OutputDebugStringW(LPCWSTR) {}
UINT SetErrorMode(UINT) { return 0; }
