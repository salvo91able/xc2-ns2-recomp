// SPDX-License-Identifier: GPL-3.0-or-later
// Keep host memory below 2^39. The guest is a 39-bit process: a host pointer it can see (an IPC buffer, a handle to host
// data) must fit in 39 bits. Windows builds get that from /HIGHENTROPYVA:NO. Linux has no such switch, so at start the
// whole space above 2^39 is reserved, and so are the two windows the guest maps at fixed addresses (win_mem.cpp maps over
// its own reservation there, and puts it back on release). Executables are linked non-PIE (low image and brk heap) and
// main() runs on a thread whose stack is allocated after the reservation (see compat/linux/CMakeLists.txt).
#include "nxrt_lowmem.h"
#include "win_internal.h"

#include <dlfcn.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>

#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

namespace nxrt::compat {
namespace {

constexpr uintptr_t kTop = uintptr_t{1} << 39;
constexpr uintptr_t kUserEnd = 0x7ffffffff000ull;
struct Range {
    uintptr_t lo, hi;
};
constexpr Range kPools[] = {
    {0x2000000000ull, 0x4000000000ull},   // the guest's alias region
    {0x7000000000ull, 0x8000000000ull},   // modules, heap, stacks, kernel memory
};
bool g_pooled = false;

void* hold(uintptr_t at, size_t len, int fixed) {
    return mmap(reinterpret_cast<void*>(at), len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | fixed, -1, 0);
}

// Reserves every unmapped part of [lo, hi). Returns false when something could not be reserved.
bool reserve_gaps(uintptr_t lo, uintptr_t hi) {
    std::vector<Range> used;
    if (FILE* f = fopen("/proc/self/maps", "re")) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            uint64_t s, e;
            if (sscanf(line, "%" SCNx64 "-%" SCNx64, &s, &e) == 2) {
                // leave the main stack its room to grow
                if (strstr(line, "[stack]")) s -= 64u << 20;
                used.push_back({s, e});
            }
        }
        fclose(f);
    }
    bool ok = true;
    uintptr_t at = lo;
    auto take = [&](uintptr_t end) {
        if (end > at && hold(at, end - at, MAP_FIXED_NOREPLACE) == MAP_FAILED) ok = false;
    };
    for (const Range& r : used) {
        if (r.hi <= at) continue;
        if (r.lo >= hi) break;
        take(r.lo < hi ? r.lo : hi);
        at = r.hi;
    }
    take(hi);
    return ok;
}

}  // namespace

void reserve_low_address_space() {
    static bool done = false;
    if (done) return;
    done = true;
    const char* off = getenv("NXRT_NO_LOW_MEMORY");
    if (off && *off && *off != '0') return;
    bool ok = true;
    for (const Range& p : kPools) ok = reserve_gaps(p.lo, p.hi) && ok;
    g_pooled = ok;
    ok = reserve_gaps(kTop, kUserEnd) && ok;
    if (!ok) fprintf(stderr, "nxrt: could not reserve the address space (is `ulimit -v` set?); the game may not start\n");
}

bool pool_contains(uintptr_t base, size_t len) {
    if (!g_pooled) return false;
    for (const Range& p : kPools)
        if (base >= p.lo && base < p.hi && len <= p.hi - base) return true;
    return false;
}

void release_range(void* base, size_t len) {
    if (pool_contains(reinterpret_cast<uintptr_t>(base), len)) hold(reinterpret_cast<uintptr_t>(base), len, MAP_FIXED);
    else munmap(base, len);
}

uintptr_t pool_end(uintptr_t a) {
    if (!g_pooled) return 0;
    for (const Range& p : kPools)
        if (a >= p.lo && a < p.hi) return p.hi;
    return 0;
}

}  // namespace nxrt::compat

// At exit, static condition variables are destroyed while detached threads still wait on them. Windows does not mind;
// glibc's pthread_cond_destroy() waits for the waiters to leave and the process never ends. So once the process is
// exiting, destroying one does nothing (glibc condition variables own no kernel resource).
namespace {
std::atomic<bool> g_exiting{false};
}
extern "C" int pthread_cond_destroy(pthread_cond_t* c) noexcept {
    static const auto real = reinterpret_cast<int (*)(pthread_cond_t*)>(dlsym(RTLD_NEXT, "pthread_cond_destroy"));
    return g_exiting.load(std::memory_order_relaxed) || !real ? 0 : real(c);
}
extern "C" [[noreturn]] void __real_exit(int) noexcept;
extern "C" [[noreturn]] void __wrap_exit(int code) noexcept {
    g_exiting.store(true);
    __real_exit(code);
}

// -Wl,--wrap=main: every executable starts here.
extern "C" int __real_main(int, char**, char**);
extern "C" int __wrap_main(int argc, char** argv, char** envp) {
    nxrt::compat::reserve_low_address_space();
    struct Args {
        int argc;
        char** argv;
        char** envp;
        int result;
    } args{argc, argv, envp, 0};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, size_t{64} << 20);
    pthread_t t;
    const int err = pthread_create(&t, &attr, [](void* p) -> void* {
        auto* a = static_cast<Args*>(p);
        nxrt::compat::install_alt_stack();
        a->result = __real_main(a->argc, a->argv, a->envp);
        return nullptr;
    }, &args);
    pthread_attr_destroy(&attr);
    if (err) return __real_main(argc, argv, envp);
    pthread_join(t, nullptr);
    g_exiting.store(true);
    return args.result;
}
