// SPDX-License-Identifier: GPL-3.0-or-later
// Shared internals of the Linux compat layer: the handle object model and the hooks between memory and faults.
#pragma once
#include <windows.h>

#include <pthread.h>
#include <sys/types.h>

#include <atomic>
#include <cstdint>

namespace nxrt::compat {

// ---- kernel objects behind a HANDLE -----------------------------------------------------------------------------
enum class Kind : uint32_t { Event, Mutex, Semaphore, Timer, Thread, File, Section, Process, Job };
inline std::atomic<int> g_live_objects{0};   // GetProcessHandleCount

struct Object {
    static constexpr uint32_t kMagic = 0x4E584F42;   // 'NXOB': catches a stray pointer used as a handle
    uint32_t magic = kMagic;
    const Kind kind;
    std::atomic<int> refs{1};
    explicit Object(Kind k) : kind(k) { g_live_objects.fetch_add(1, std::memory_order_relaxed); }
    virtual ~Object() {
        magic = 0;
        g_live_objects.fetch_sub(1, std::memory_order_relaxed);
    }
    // Waits up to `ms` for the object to be signalled and applies the wait's side effect. WAIT_OBJECT_0 / WAIT_TIMEOUT.
    virtual DWORD wait(DWORD ms) {
        (void)ms;
        return WAIT_FAILED;
    }
    void add_ref() { refs.fetch_add(1, std::memory_order_relaxed); }
    void release() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
    }
};

HANDLE to_handle(Object* o);
Object* from_handle(HANDLE h);                 // nullptr for pseudo, invalid or foreign values
template <typename T>
T* as(HANDLE h, Kind k) {
    Object* o = from_handle(h);
    return o && o->kind == k ? static_cast<T*>(o) : nullptr;
}

// Per-thread record, shared by the thread itself and every handle to it.
struct ThreadObject : Object {
    ThreadObject() : Object(Kind::Thread) {}
    ~ThreadObject() override;
    DWORD wait(DWORD ms) override;

    pthread_t pt{};
    std::atomic<DWORD> tid{0};
    std::atomic<bool> finished{false};
    std::atomic<DWORD> exit_code{STILL_ACTIVE};
    std::atomic<int> suspend_count{0};          // CREATE_SUSPENDED and SuspendThread
    std::atomic<uint32_t> suspend_word{0};      // futex: bumped on resume
    std::atomic<uint32_t> parked{0};            // futex: set by the target once its context is saved
    CONTEXT saved{};
    int priority = THREAD_PRIORITY_NORMAL;
    wchar_t name[64]{};
};

ThreadObject* current_thread_object();          // creates the record of a foreign (std::thread, main) thread on first use
ThreadObject* find_thread(DWORD tid);           // returns a new reference or nullptr
void install_signal_handlers();
void install_alt_stack();                       // per thread, so a stack overflow still reaches the handler

// ---- memory <-> faults ------------------------------------------------------------------------------------------
// True when the write fault at `addr` was the layer's own write tracking (fallback without userfaultfd): the page is
// made writable again and the access must be retried.
bool write_watch_fault(uintptr_t addr);

int futex_wait(std::atomic<uint32_t>* word, uint32_t expected, const struct timespec* rel);
int futex_wake(std::atomic<uint32_t>* word, int n);
uint64_t monotonic_ns();

void set_error_from_errno();
int fd_of_handle(HANDLE h);                      // the descriptor behind a file handle, or -1
bool resume_child_thread(ThreadObject* t);       // true when `t` stands for a child process's primary thread

}  // namespace nxrt::compat
