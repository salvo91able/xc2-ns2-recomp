// SPDX-License-Identifier: GPL-3.0-or-later
// Linux-only helpers of the compat layer, for the few places where there is no Win32 call to imitate.
#pragma once
#include <stddef.h>

// The stand-in for `__try { memcpy } __except { }`: copies n bytes and returns false, instead of crashing, when
// either side is not accessible. Registered vectored exception handlers run first, as they do before SEH.
bool nxrt_guarded_copy(void* dst, const void* src, size_t n);

// Writes the host backtrace of the calling thread to a file descriptor (async-signal-safe enough for a crash path).
void nxrt_backtrace_fd(int fd);

#ifdef __cplusplus
#include <setjmp.h>
// One guarded block (nxrt_seh.h). Frames form a per-thread chain; the fault handler fills the record of the innermost
// one, unlinks it and jumps back to its sigsetjmp.
struct NxrtSehFrame {
    sigjmp_buf jb;
    NxrtSehFrame* outer;
    EXCEPTION_RECORD record{};
    CONTEXT context{};
    EXCEPTION_POINTERS pointers{&record, &context};
    NxrtSehFrame();
    ~NxrtSehFrame();
    NxrtSehFrame(const NxrtSehFrame&) = delete;
};
// True for EXCEPTION_EXECUTE_HANDLER; otherwise passes the fault on to the next frame out.
bool nxrt_seh_filter(NxrtSehFrame& frame, long verdict);

// A HANDLE that waits for a std::thread without joining it (Windows hands out native_handle() for this).
HANDLE nxrt_pthread_handle(unsigned long pthread);
#endif
