// SPDX-License-Identifier: GPL-3.0-or-later
// <windows.h> for the Linux build: the subset of Win32 that the runtime and the XC2 game layer call, implemented on
// Linux in ../src. The point is to leave the shared sources as they are, so the fork can follow upstream.
// Types keep their Windows widths (LONG and DWORD are 32 bits, even though `long` is 64 bits here).
#pragma once

#ifndef NXRT_LINUX
#define NXRT_LINUX 1
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wchar.h>

// ---- calling conventions and annotations ------------------------------------------------------------------------
#define WINAPI
#define APIENTRY
#define CALLBACK
#define NTAPI
#define STDMETHODCALLTYPE
#define __stdcall
#define __cdecl
// the __declspec forms the sources use, one macro each
#define __declspec(x) __nxrt_declspec_##x
#define __nxrt_declspec_noinline __attribute__((noinline))
#define __nxrt_declspec_dllexport __attribute__((visibility("default")))
#define __nxrt_declspec_dllimport
#define __nxrt_declspec_align(n) __attribute__((aligned(n)))
#define __nxrt_declspec_thread __thread
#define __nxrt_declspec_noreturn __attribute__((noreturn))
#define __nxrt_declspec_deprecated(m) __attribute__((deprecated(m)))
#define DECLSPEC_ALIGN(x) __attribute__((aligned(x)))
#define FORCEINLINE inline __attribute__((always_inline))
#define IN
#define OUT
#define CONST const
#define VOID void

// ---- types ------------------------------------------------------------------------------------------------------
typedef int BOOL;
typedef uint8_t BYTE, UCHAR, BOOLEAN;
typedef uint16_t WORD, USHORT;
typedef uint32_t DWORD, ULONG;
typedef uint64_t DWORD64;
typedef unsigned int UINT;
typedef int INT;
typedef int32_t LONG, HRESULT, NTSTATUS;
typedef long long LONGLONG, LONG64;
typedef unsigned long long ULONGLONG, ULONG64, DWORDLONG;
typedef int8_t INT8;
typedef int16_t INT16, SHORT;
typedef int32_t INT32;
typedef int64_t INT64;
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef char CHAR;
typedef wchar_t WCHAR;
typedef float FLOAT;
typedef size_t SIZE_T;
typedef intptr_t SSIZE_T, LONG_PTR, INT_PTR;
typedef uintptr_t ULONG_PTR, DWORD_PTR, UINT_PTR, KAFFINITY;
typedef void* PVOID;
typedef void* LPVOID;
typedef const void* LPCVOID;
typedef void* HANDLE;
typedef HANDLE* PHANDLE;
typedef HANDLE HGLOBAL, HDC, HICON, HBITMAP, HBRUSH, HCURSOR, HKEY, HMONITOR, HRSRC, HDESK;
typedef struct HWND__* HWND;
typedef struct HINSTANCE__* HINSTANCE;
typedef HINSTANCE HMODULE;
typedef char* LPSTR;
typedef const char* LPCSTR;
typedef wchar_t* LPWSTR;
typedef const wchar_t* LPCWSTR;
typedef char* LPCH;
typedef DWORD* LPDWORD;
typedef DWORD* PDWORD;
typedef LONG* PLONG;
typedef ULONG* PULONG;
typedef BOOL* LPBOOL;
typedef BYTE* LPBYTE;
typedef BYTE* PBYTE;
typedef ULONG_PTR* PULONG_PTR;
typedef intptr_t (*FARPROC)();
typedef intptr_t LRESULT, LPARAM;
typedef uintptr_t WPARAM;

typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    struct { DWORD LowPart; LONG HighPart; } u;
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;
typedef union _ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; };
    struct { DWORD LowPart; DWORD HighPart; } u;
    ULONGLONG QuadPart;
} ULARGE_INTEGER;
typedef struct _FILETIME { DWORD dwLowDateTime; DWORD dwHighDateTime; } FILETIME, *LPFILETIME;
typedef struct _SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME, *LPSYSTEMTIME;
#define GUID_DEFINED   // headers such as ffnvcodec's define the struct unless told it exists
typedef struct _GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } GUID;
typedef struct _LUID { DWORD LowPart; LONG HighPart; } LUID;
typedef struct tagRECT { LONG left, top, right, bottom; } RECT;
typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; LPVOID lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
typedef struct _OVERLAPPED {
    ULONG_PTR Internal, InternalHigh;
    union { struct { DWORD Offset; DWORD OffsetHigh; }; PVOID Pointer; };
    HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;

#define TRUE 1
#define FALSE 0
#define MAX_PATH 4096
#define INVALID_HANDLE_VALUE ((HANDLE)(LONG_PTR)-1)
#define INFINITE 0xFFFFFFFFu
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define MAXDWORD 0xffffffffu
#define MAXLONG 0x7fffffff

#define LOWORD(l) ((WORD)(((DWORD_PTR)(l)) & 0xffff))
#define HIWORD(l) ((WORD)((((DWORD_PTR)(l)) >> 16) & 0xffff))
#define LOBYTE(w) ((BYTE)(((DWORD_PTR)(w)) & 0xff))
#define ZeroMemory(p, n) memset((p), 0, (n))
#define CopyMemory(d, s, n) memcpy((d), (s), (n))
#define FillMemory(p, n, v) memset((p), (v), (n))
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#define UNREFERENCED_PARAMETER(x) (void)(x)

// ---- errors -----------------------------------------------------------------------------------------------------
#define ERROR_SUCCESS 0
#define NO_ERROR 0
#define ERROR_INVALID_FUNCTION 1
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_OUTOFMEMORY 14
#define ERROR_HANDLE_EOF 38
#define ERROR_NOT_SUPPORTED 50
#define ERROR_FILE_EXISTS 80
#define ERROR_INVALID_PARAMETER 87
#define ERROR_NO_UNICODE_TRANSLATION 1113
#define ERROR_PARTIAL_COPY 299
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_ALREADY_EXISTS 183
#define ERROR_ENVVAR_NOT_FOUND 203
#define ERROR_INVALID_ADDRESS 487
#define ERROR_IO_PENDING 997
#define ERROR_NOT_FOUND 1168
#define ERROR_TIMEOUT 1460
#define ERROR_COMMITMENT_LIMIT 1455

DWORD GetLastError();
void SetLastError(DWORD e);

#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
#define E_FAIL ((HRESULT)0x80004005)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)

// ---- handles and waits ------------------------------------------------------------------------------------------
#define WAIT_OBJECT_0 0u
#define WAIT_ABANDONED 0x80u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xffffffffu
#define DUPLICATE_CLOSE_SOURCE 1
#define DUPLICATE_SAME_ACCESS 2
#define STILL_ACTIVE 259

BOOL CloseHandle(HANDLE h);
BOOL DuplicateHandle(HANDLE srcProc, HANDLE src, HANDLE dstProc, HANDLE* dst, DWORD access, BOOL inherit, DWORD options);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL alertable);
DWORD WaitForMultipleObjects(DWORD n, const HANDLE* hs, BOOL all, DWORD ms);

#define EVENT_ALL_ACCESS 0x1F0003
#define EVENT_MODIFY_STATE 0x0002
#define SYNCHRONIZE 0x00100000
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCSTR name);
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL initial, LPCWSTR name);
#define CreateEvent CreateEventA
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES, BOOL owned, LPCSTR name);
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES, BOOL owned, LPCWSTR name);
BOOL ReleaseMutex(HANDLE h);
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCSTR name);
HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES, LONG initial, LONG max, LPCWSTR name);
BOOL ReleaseSemaphore(HANDLE h, LONG n, PLONG prev);

#define CREATE_WAITABLE_TIMER_MANUAL_RESET 0x1
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#define TIMER_ALL_ACCESS 0x1F0003
#define TIMER_MODIFY_STATE 0x0002
HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES, LPCWSTR name, DWORD flags, DWORD access);
HANDLE CreateWaitableTimerW(LPSECURITY_ATTRIBUTES, BOOL manual, LPCWSTR name);
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG periodMs, void* cb, void* arg, BOOL resume);
BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG periodMs, void* cb, void* arg, void* wake, ULONG tolerance);
BOOL CancelWaitableTimer(HANDLE h);

// ---- slim locks, condition variables, critical sections ---------------------------------------------------------
typedef struct _SRWLOCK { uint32_t state; uint32_t waiters; } SRWLOCK, *PSRWLOCK;
typedef struct _CONDITION_VARIABLE { uint32_t seq; uint32_t waiters; } CONDITION_VARIABLE, *PCONDITION_VARIABLE;
#define SRWLOCK_INIT {0, 0}
#define CONDITION_VARIABLE_INIT {0, 0}
#define CONDITION_VARIABLE_LOCKMODE_SHARED 0x1
void InitializeSRWLock(PSRWLOCK l);
void AcquireSRWLockExclusive(PSRWLOCK l);
void ReleaseSRWLockExclusive(PSRWLOCK l);
void AcquireSRWLockShared(PSRWLOCK l);
void ReleaseSRWLockShared(PSRWLOCK l);
BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK l);
BOOLEAN TryAcquireSRWLockShared(PSRWLOCK l);
void InitializeConditionVariable(PCONDITION_VARIABLE cv);
void WakeConditionVariable(PCONDITION_VARIABLE cv);
void WakeAllConditionVariable(PCONDITION_VARIABLE cv);
BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE cv, PSRWLOCK l, DWORD ms, ULONG flags);

typedef struct _CRITICAL_SECTION { uint32_t state; uint32_t owner; uint32_t depth; } CRITICAL_SECTION, *LPCRITICAL_SECTION;
void InitializeCriticalSection(LPCRITICAL_SECTION cs);
BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION cs, DWORD spin);
void DeleteCriticalSection(LPCRITICAL_SECTION cs);
void EnterCriticalSection(LPCRITICAL_SECTION cs);
BOOL TryEnterCriticalSection(LPCRITICAL_SECTION cs);
void LeaveCriticalSection(LPCRITICAL_SECTION cs);
BOOL SleepConditionVariableCS(PCONDITION_VARIABLE cv, LPCRITICAL_SECTION cs, DWORD ms);

BOOL WaitOnAddress(volatile void* addr, void* compare, SIZE_T size, DWORD ms);
void WakeByAddressSingle(void* addr);
void WakeByAddressAll(void* addr);

// ---- atomics ----------------------------------------------------------------------------------------------------
static inline LONG InterlockedIncrement(volatile LONG* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedDecrement(volatile LONG* p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchange(volatile LONG* p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
static inline LONG InterlockedCompareExchange(volatile LONG* p, LONG v, LONG cmp) {
    __atomic_compare_exchange_n(p, &cmp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}
static inline LONG64 InterlockedIncrement64(volatile LONG64* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONG64 InterlockedExchangeAdd64(volatile LONG64* p, LONG64 v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
#define MemoryBarrier() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define YieldProcessor() __builtin_ia32_pause()

// ---- time -------------------------------------------------------------------------------------------------------
BOOL QueryPerformanceCounter(LARGE_INTEGER* c);      // 100 ns units, as on current Windows
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
ULONGLONG GetTickCount64();
DWORD GetTickCount();
void Sleep(DWORD ms);
DWORD SleepEx(DWORD ms, BOOL alertable);
BOOL SwitchToThread();
void GetSystemTimeAsFileTime(LPFILETIME ft);
void GetSystemTimePreciseAsFileTime(LPFILETIME ft);
void GetSystemTime(LPSYSTEMTIME st);
void GetLocalTime(LPSYSTEMTIME st);
BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st);
BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft);
LONG CompareFileTime(const FILETIME* a, const FILETIME* b);

// ---- virtual memory and sections --------------------------------------------------------------------------------
#define MEM_COMMIT 0x00001000u
#define MEM_RESERVE 0x00002000u
#define MEM_DECOMMIT 0x00004000u
#define MEM_RELEASE 0x00008000u
#define MEM_FREE 0x00010000u
#define MEM_PRIVATE 0x00020000u
#define MEM_MAPPED 0x00040000u
#define MEM_RESET 0x00080000u
#define MEM_TOP_DOWN 0x00100000u
#define MEM_WRITE_WATCH 0x00200000u
#define MEM_IMAGE 0x01000000u
#define MEM_LARGE_PAGES 0x20000000u
#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_WRITECOPY 0x08u
#define PAGE_EXECUTE 0x10u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u
#define PAGE_EXECUTE_WRITECOPY 0x80u
#define PAGE_GUARD 0x100u
#define PAGE_NOCACHE 0x200u
#define PAGE_WRITECOMBINE 0x400u
#define SEC_RESERVE 0x04000000u
#define SEC_COMMIT 0x08000000u
#define FILE_MAP_COPY 0x0001u
#define FILE_MAP_WRITE 0x0002u
#define FILE_MAP_READ 0x0004u
#define FILE_MAP_EXECUTE 0x0020u
#define FILE_MAP_ALL_ACCESS 0x000F001Fu
#define WRITE_WATCH_FLAG_RESET 0x01u

typedef struct _MEMORY_BASIC_INFORMATION {
    PVOID BaseAddress;
    PVOID AllocationBase;
    DWORD AllocationProtect;
    WORD PartitionId;
    SIZE_T RegionSize;
    DWORD State;
    DWORD Protect;
    DWORD Type;
} MEMORY_BASIC_INFORMATION, *PMEMORY_BASIC_INFORMATION;

LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect);
BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type);
BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old);
SIZE_T VirtualQuery(LPCVOID addr, PMEMORY_BASIC_INFORMATION mbi, SIZE_T len);
BOOL VirtualLock(LPVOID addr, SIZE_T size);
BOOL VirtualUnlock(LPVOID addr, SIZE_T size);
UINT GetWriteWatch(DWORD flags, PVOID base, SIZE_T size, PVOID* addresses, ULONG_PTR* count, LPDWORD granularity);
UINT ResetWriteWatch(LPVOID base, SIZE_T size);
HANDLE CreateFileMappingA(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD protect, DWORD sizeHi, DWORD sizeLo, LPCSTR name);
HANDLE CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES, DWORD protect, DWORD sizeHi, DWORD sizeLo, LPCWSTR name);
#define CreateFileMapping CreateFileMappingA
LPVOID MapViewOfFile(HANDLE sec, DWORD access, DWORD offHi, DWORD offLo, SIZE_T size);
LPVOID MapViewOfFileEx(HANDLE sec, DWORD access, DWORD offHi, DWORD offLo, SIZE_T size, LPVOID base);
BOOL UnmapViewOfFile(LPCVOID base);
BOOL FlushViewOfFile(LPCVOID base, SIZE_T size);
BOOL FlushInstructionCache(HANDLE process, LPCVOID base, SIZE_T size);

typedef struct _MEMORYSTATUSEX {
    DWORD dwLength, dwMemoryLoad;
    DWORDLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
} MEMORYSTATUSEX, *LPMEMORYSTATUSEX;
BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX ms);

typedef struct _SYSTEM_INFO {
    union { DWORD dwOemId; struct { WORD wProcessorArchitecture; WORD wReserved; }; };
    DWORD dwPageSize;
    LPVOID lpMinimumApplicationAddress, lpMaximumApplicationAddress;
    DWORD_PTR dwActiveProcessorMask;
    DWORD dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity;
    WORD wProcessorLevel, wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;
void GetSystemInfo(LPSYSTEM_INFO si);
#define ALL_PROCESSOR_GROUPS 0xffff
DWORD GetActiveProcessorCount(WORD group);

// ---- threads, fibers, TLS ---------------------------------------------------------------------------------------
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
typedef LPTHREAD_START_ROUTINE PTHREAD_START_ROUTINE;
#define CREATE_SUSPENDED 0x00000004u
#define STACK_SIZE_PARAM_IS_A_RESERVATION 0x00010000u
#define THREAD_TERMINATE 0x0001
#define THREAD_SUSPEND_RESUME 0x0002
#define THREAD_GET_CONTEXT 0x0008
#define THREAD_SET_INFORMATION 0x0020
#define THREAD_QUERY_INFORMATION 0x0040
#define THREAD_QUERY_LIMITED_INFORMATION 0x0800
#define THREAD_SET_LIMITED_INFORMATION 0x0400
#define THREAD_ALL_ACCESS 0x1FFFFF
#define THREAD_PRIORITY_IDLE (-15)
#define THREAD_PRIORITY_LOWEST (-2)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define THREAD_PRIORITY_ERROR_RETURN 0x7fffffff
#define TLS_OUT_OF_INDEXES 0xffffffffu

HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE start, LPVOID param, DWORD flags, LPDWORD tid);
void ExitThread(DWORD code);
BOOL GetExitCodeThread(HANDLE h, LPDWORD code);
HANDLE OpenThread(DWORD access, BOOL inherit, DWORD tid);
HANDLE GetCurrentThread();
DWORD GetCurrentThreadId();
DWORD GetThreadId(HANDLE h);
HANDLE GetCurrentProcess();
DWORD GetCurrentProcessId();
HANDLE OpenProcess(DWORD access, BOOL inherit, DWORD pid);
BOOL TerminateProcess(HANDLE process, UINT code);
void ExitProcess(UINT code);
DWORD SuspendThread(HANDLE h);
DWORD ResumeThread(HANDLE h);
BOOL SetThreadPriority(HANDLE h, int priority);
int GetThreadPriority(HANDLE h);
DWORD_PTR SetThreadAffinityMask(HANDLE h, DWORD_PTR mask);
BOOL GetProcessAffinityMask(HANDLE process, PULONG_PTR processMask, PULONG_PTR systemMask);
typedef struct _PROCESSOR_NUMBER { WORD Group; BYTE Number, Reserved; } PROCESSOR_NUMBER, *PPROCESSOR_NUMBER;
BOOL GetThreadIdealProcessorEx(HANDLE h, PPROCESSOR_NUMBER n);
DWORD SetThreadIdealProcessor(HANDLE h, DWORD cpu);
DWORD GetCurrentProcessorNumber();
HRESULT SetThreadDescription(HANDLE h, LPCWSTR name);
HRESULT GetThreadDescription(HANDLE h, LPWSTR* name);
BOOL SetThreadStackGuarantee(PULONG bytes);
BOOL GetThreadTimes(HANDLE h, LPFILETIME created, LPFILETIME exited, LPFILETIME kernel, LPFILETIME user);
BOOL GetProcessTimes(HANDLE p, LPFILETIME created, LPFILETIME exited, LPFILETIME kernel, LPFILETIME user);
BOOL GetSystemTimes(LPFILETIME idle, LPFILETIME kernel, LPFILETIME user);
BOOL QueryThreadCycleTime(HANDLE h, ULONG64* cycles);
void GetCurrentThreadStackLimits(PULONG_PTR low, PULONG_PTR high);
BOOL SetPriorityClass(HANDLE p, DWORD cls);
#define HIGH_PRIORITY_CLASS 0x80
#define ABOVE_NORMAL_PRIORITY_CLASS 0x8000
#define NORMAL_PRIORITY_CLASS 0x20

DWORD TlsAlloc();
BOOL TlsFree(DWORD index);
LPVOID TlsGetValue(DWORD index);
BOOL TlsSetValue(DWORD index, LPVOID value);

typedef void (*LPFIBER_START_ROUTINE)(LPVOID);
LPVOID ConvertThreadToFiber(LPVOID param);
BOOL ConvertFiberToThread();
LPVOID CreateFiber(SIZE_T stack, LPFIBER_START_ROUTINE start, LPVOID param);
LPVOID CreateFiberEx(SIZE_T commit, SIZE_T reserve, DWORD flags, LPFIBER_START_ROUTINE start, LPVOID param);
void SwitchToFiber(LPVOID fiber);
void DeleteFiber(LPVOID fiber);
LPVOID GetCurrentFiber();
BOOL IsThreadAFiber();

// ---- exceptions -------------------------------------------------------------------------------------------------
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_DATATYPE_MISALIGNMENT 0x80000002u
#define EXCEPTION_BREAKPOINT 0x80000003u
#define EXCEPTION_SINGLE_STEP 0x80000004u
#define EXCEPTION_ARRAY_BOUNDS_EXCEEDED 0xC000008Cu
#define EXCEPTION_FLT_DIVIDE_BY_ZERO 0xC000008Eu
#define EXCEPTION_FLT_INVALID_OPERATION 0xC0000090u
#define EXCEPTION_INT_DIVIDE_BY_ZERO 0xC0000094u
#define EXCEPTION_INT_OVERFLOW 0xC0000095u
#define EXCEPTION_PRIV_INSTRUCTION 0xC0000096u
#define EXCEPTION_IN_PAGE_ERROR 0xC0000006u
#define EXCEPTION_ILLEGAL_INSTRUCTION 0xC000001Du
#define EXCEPTION_NONCONTINUABLE 0x1
#define EXCEPTION_STACK_OVERFLOW 0xC00000FDu
#define EXCEPTION_GUARD_PAGE 0x80000001u
#define STATUS_HEAP_CORRUPTION 0xC0000374u
#define STATUS_STACK_BUFFER_OVERRUN 0xC0000409u
#define EXCEPTION_MAXIMUM_PARAMETERS 15
#define EXCEPTION_EXECUTE_HANDLER 1
#define EXCEPTION_CONTINUE_SEARCH 0
#define EXCEPTION_CONTINUE_EXECUTION (-1)

typedef struct _EXCEPTION_RECORD {
    DWORD ExceptionCode;
    DWORD ExceptionFlags;
    struct _EXCEPTION_RECORD* ExceptionRecord;
    PVOID ExceptionAddress;
    DWORD NumberParameters;
    ULONG_PTR ExceptionInformation[EXCEPTION_MAXIMUM_PARAMETERS];
} EXCEPTION_RECORD, *PEXCEPTION_RECORD;

#define CONTEXT_CONTROL 0x00100001u
#define CONTEXT_INTEGER 0x00100002u
#define CONTEXT_FLOATING_POINT 0x00100008u
#define CONTEXT_FULL (CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_FLOATING_POINT)
#define CONTEXT_ALL (CONTEXT_FULL)
typedef struct _CONTEXT {
    DWORD ContextFlags;
    DWORD EFlags;
    DWORD64 Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11, R12, R13, R14, R15, Rip;
} CONTEXT, *PCONTEXT;

typedef struct _EXCEPTION_POINTERS {
    PEXCEPTION_RECORD ExceptionRecord;
    PCONTEXT ContextRecord;
} EXCEPTION_POINTERS, *PEXCEPTION_POINTERS, *LPEXCEPTION_POINTERS;

typedef LONG (*PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS*);
typedef LONG (*LPTOP_LEVEL_EXCEPTION_FILTER)(EXCEPTION_POINTERS*);
PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler);
ULONG RemoveVectoredExceptionHandler(PVOID handle);
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter);
BOOL GetThreadContext(HANDLE h, PCONTEXT ctx);
BOOL SetThreadContext(HANDLE h, const CONTEXT* ctx);
void RtlCaptureContext(PCONTEXT ctx);
USHORT RtlCaptureStackBackTrace(DWORD skip, DWORD count, PVOID* frames, PDWORD hash);
#define CaptureStackBackTrace RtlCaptureStackBackTrace
void RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args);
void OutputDebugStringA(LPCSTR s);
void OutputDebugStringW(LPCWSTR s);
BOOL IsDebuggerPresent();
#define __debugbreak() __builtin_trap()
#define SEM_FAILCRITICALERRORS 0x0001
#define SEM_NOGPFAULTERRORBOX 0x0002
UINT SetErrorMode(UINT mode);

// ---- files ------------------------------------------------------------------------------------------------------
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define GENERIC_EXECUTE 0x20000000u
#define GENERIC_ALL 0x10000000u
#define FILE_APPEND_DATA 0x0004
#define FILE_SHARE_READ 0x1
#define FILE_SHARE_WRITE 0x2
#define FILE_SHARE_DELETE 0x4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_ATTRIBUTE_READONLY 0x1u
#define FILE_ATTRIBUTE_HIDDEN 0x2u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400u
#define FILE_FLAG_WRITE_THROUGH 0x80000000u
#define FILE_FLAG_OVERLAPPED 0x40000000u
#define FILE_FLAG_NO_BUFFERING 0x20000000u
#define FILE_FLAG_RANDOM_ACCESS 0x10000000u
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_WRITE_THROUGH 0x8

HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD flags, HANDLE templ);
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD flags, HANDLE templ);
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov);
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newPos, DWORD method);
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size);
BOOL SetEndOfFile(HANDLE h);
BOOL FlushFileBuffers(HANDLE h);
DWORD GetFileAttributesA(LPCSTR path);
DWORD GetFileAttributesW(LPCWSTR path);
BOOL SetFileAttributesA(LPCSTR path, DWORD attr);
BOOL SetFileAttributesW(LPCWSTR path, DWORD attr);
typedef struct _WIN32_FILE_ATTRIBUTE_DATA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA;
typedef enum { GetFileExInfoStandard } GET_FILEEX_INFO_LEVELS;
BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID data);
BOOL GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID data);
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags);
BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags);
BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL failIfExists);
BOOL DeleteFileA(LPCSTR path);
BOOL DeleteFileW(LPCWSTR path);
BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES);
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES);
DWORD GetFullPathNameA(LPCSTR path, DWORD n, LPSTR out, LPSTR* filePart);
DWORD GetTempPathA(DWORD n, LPSTR out);

// ---- modules, environment, strings ------------------------------------------------------------------------------
#define GET_MODULE_HANDLE_EX_FLAG_PIN 0x1
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x2
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 0x4
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x100
#define LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x200
#define LOAD_LIBRARY_SEARCH_DEFAULT_DIRS 0x1000
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800
#define LOAD_WITH_ALTERED_SEARCH_PATH 0x8
// nullptr = the executable. Windows DLL names are never found here, so optional Windows-only libraries read as absent.
HMODULE GetModuleHandleA(LPCSTR name);
HMODULE GetModuleHandleW(LPCWSTR name);
BOOL GetModuleHandleExA(DWORD flags, LPCSTR nameOrAddr, HMODULE* out);
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR nameOrAddr, HMODULE* out);
DWORD GetModuleFileNameA(HMODULE m, LPSTR out, DWORD n);
DWORD GetModuleFileNameW(HMODULE m, LPWSTR out, DWORD n);
HMODULE LoadLibraryA(LPCSTR name);
HMODULE LoadLibraryW(LPCWSTR name);
HMODULE LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags);
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags);
#define LoadLibrary LoadLibraryA
BOOL FreeLibrary(HMODULE m);
FARPROC GetProcAddress(HMODULE m, LPCSTR name);

DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR out, DWORD n);
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR out, DWORD n);
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value);
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value);
LPCH GetEnvironmentStringsA();
BOOL FreeEnvironmentStringsA(LPCH block);
LPSTR GetCommandLineA();

#define CP_ACP 0
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 0x8
int MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR in, int nIn, LPWSTR out, int nOut);
int WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR in, int nIn, LPSTR out, int nOut, LPCSTR def, LPBOOL usedDef);

typedef WORD LANGID;
LANGID GetUserDefaultUILanguage();
int GetUserDefaultLocaleName(LPWSTR out, int n);
DWORD GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file);

// ---- windowing (the runtime draws through SDL; these answer "no such thing") -------------------------------------
#define MB_OK 0x0
#define MB_ICONERROR 0x10
#define MB_ICONWARNING 0x30
#define MB_ICONINFORMATION 0x40
#define MB_SETFOREGROUND 0x10000
#define MB_TOPMOST 0x40000
int MessageBoxA(HWND, LPCSTR text, LPCSTR caption, UINT type);
int MessageBoxW(HWND, LPCWSTR text, LPCWSTR caption, UINT type);
HWND GetForegroundWindow();
DWORD GetWindowThreadProcessId(HWND, LPDWORD pid);
short GetAsyncKeyState(int vk);
// SDL owns keyboard, mouse and display on Linux: the platform layer (src/gfx/platform.cpp) answers these two.
void nxrt_set_async_key_provider(short (*provider)(int vk));
void nxrt_set_system_metrics_provider(int (*provider)(int index));
#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_NUMPAD0 0x60
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#define VK_OEM_1 0xBA
#define VK_OEM_PLUS 0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2 0xBF
#define VK_OEM_3 0xC0
#define VK_OEM_4 0xDB
#define VK_OEM_5 0xDC
#define VK_OEM_6 0xDD
#define VK_OEM_7 0xDE
BOOL GetCursorPos(POINT* p);
int GetSystemMetrics(int index);

// ---- character conversion extras ----------------------------------------------------------------------------------
#define WC_ERR_INVALID_CHARS 0x80

// std::filesystem::path::c_str() is wchar_t* on Windows and char* here: the path-taking W calls accept both.
inline HANDLE CreateFileW(const char* p, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE t) {
    return CreateFileA(p, access, share, sa, disposition, flags, t);
}
inline DWORD GetFileAttributesW(const char* p) { return GetFileAttributesA(p); }
inline BOOL GetFileAttributesExW(const char* p, GET_FILEEX_INFO_LEVELS l, LPVOID d) { return GetFileAttributesExA(p, l, d); }
inline BOOL SetFileAttributesW(const char* p, DWORD a) { return SetFileAttributesA(p, a); }
inline BOOL MoveFileExW(const char* from, const char* to, DWORD flags) { return MoveFileExA(from, to, flags); }
inline BOOL DeleteFileW(const char* p) { return DeleteFileA(p); }
inline BOOL CreateDirectoryW(const char* p, LPSECURITY_ATTRIBUTES sa) { return CreateDirectoryA(p, sa); }

// ---- processor topology -------------------------------------------------------------------------------------------
typedef ULONG_PTR KAFFINITY;
typedef struct _GROUP_AFFINITY { KAFFINITY Mask; WORD Group; WORD Reserved[3]; } GROUP_AFFINITY, *PGROUP_AFFINITY;
typedef enum _LOGICAL_PROCESSOR_RELATIONSHIP {
    RelationProcessorCore = 0, RelationNumaNode, RelationCache, RelationProcessorPackage, RelationGroup, RelationAll = 0xffff
} LOGICAL_PROCESSOR_RELATIONSHIP;
typedef struct _PROCESSOR_RELATIONSHIP { BYTE Flags; BYTE EfficiencyClass; BYTE Reserved[20]; WORD GroupCount; GROUP_AFFINITY GroupMask[1]; } PROCESSOR_RELATIONSHIP;
typedef struct _SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX {
    LOGICAL_PROCESSOR_RELATIONSHIP Relationship;
    DWORD Size;
    PROCESSOR_RELATIONSHIP Processor;
} SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, *PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
// Only RelationProcessorCore is answered (from /sys/devices/system/cpu).
BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP rel, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX out, PDWORD len);
void GetCurrentProcessorNumberEx(PPROCESSOR_NUMBER n);
BOOL SetThreadGroupAffinity(HANDLE h, const GROUP_AFFINITY* affinity, PGROUP_AFFINITY previous);
BOOL GetThreadGroupAffinity(HANDLE h, PGROUP_AFFINITY affinity);
BOOL SetThreadPriorityBoost(HANDLE h, BOOL disable);

// ---- processes, jobs, small file calls ----------------------------------------------------------------------------
#define CREATE_NO_WINDOW 0x08000000u
#define NORMAL_PRIORITY_CLASS 0x20
#define IDLE_PRIORITY_CLASS 0x40
#define HIGH_PRIORITY_CLASS 0x80
#define ABOVE_NORMAL_PRIORITY_CLASS 0x8000
#define BELOW_NORMAL_PRIORITY_CLASS 0x4000
#define STARTF_USESTDHANDLES 0x100
#define SEMAPHORE_MODIFY_STATE 0x0002
#define SEMAPHORE_ALL_ACCESS 0x1F0003
#define PROCESS_TERMINATE 0x0001
#define PROCESS_QUERY_INFORMATION 0x0400
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
typedef struct _STARTUPINFOA {
    DWORD cb; LPSTR lpReserved, lpDesktop, lpTitle; DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
    WORD wShowWindow, cbReserved2; BYTE* lpReserved2; HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOA, *LPSTARTUPINFOA;
typedef struct _PROCESS_INFORMATION { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } PROCESS_INFORMATION, *LPPROCESS_INFORMATION;
BOOL CreateProcessA(LPCSTR app, LPSTR commandLine, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL inherit, DWORD flags, LPVOID env, LPCSTR cwd,
                    LPSTARTUPINFOA startup, LPPROCESS_INFORMATION out);
BOOL GetExitCodeProcess(HANDLE process, LPDWORD code);
DWORD GetPriorityClass(HANDLE process);
BOOL GetProcessHandleCount(HANDLE process, PDWORD count);

#define JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x2000
typedef enum _JOBOBJECTINFOCLASS { JobObjectExtendedLimitInformation = 9 } JOBOBJECTINFOCLASS;
typedef struct _JOBOBJECT_BASIC_LIMIT_INFORMATION {
    LARGE_INTEGER PerProcessUserTimeLimit, PerJobUserTimeLimit; DWORD LimitFlags; SIZE_T MinimumWorkingSetSize, MaximumWorkingSetSize;
    DWORD ActiveProcessLimit; ULONG_PTR Affinity; DWORD PriorityClass, SchedulingClass;
} JOBOBJECT_BASIC_LIMIT_INFORMATION;
typedef struct _JOBOBJECT_EXTENDED_LIMIT_INFORMATION { JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation; } JOBOBJECT_EXTENDED_LIMIT_INFORMATION;
HANDLE CreateJobObjectA(LPSECURITY_ATTRIBUTES, LPCSTR name);   // children already die with the parent (PR_SET_PDEATHSIG)
BOOL SetInformationJobObject(HANDLE job, JOBOBJECTINFOCLASS cls, LPVOID info, DWORD len);
BOOL AssignProcessToJobObject(HANDLE job, HANDLE process);

DWORD SetFilePointer(HANDLE h, LONG distance, PLONG distanceHigh, DWORD method);
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
UINT GetTempFileNameA(LPCSTR dir, LPCSTR prefix, UINT unique, LPSTR out);

// ---- odds and ends --------------------------------------------------------------------------------------------------
BOOL ReadProcessMemory(HANDLE process, LPCVOID address, LPVOID out, SIZE_T n, SIZE_T* got);
BOOL IsBadReadPtr(const void* p, UINT_PTR n);
BOOL SystemTimeToTzSpecificLocalTime(const void* zone, const SYSTEMTIME* utc, LPSYSTEMTIME local);
BOOL SetThreadIdealProcessorEx(HANDLE h, PPROCESSOR_NUMBER ideal, PPROCESSOR_NUMBER previous);
BOOL SetProcessAffinityMask(HANDLE process, DWORD_PTR mask);
HANDLE OpenSemaphoreA(DWORD access, BOOL inherit, LPCSTR name);

#define PRIMARYLANGID(l) ((WORD)(l) & 0x3ff)
#define SUBLANGID(l) ((WORD)(l) >> 10)
#define LANG_CHINESE 0x04
#define LANG_GERMAN 0x07
#define LANG_ENGLISH 0x09
#define LANG_SPANISH 0x0a
#define LANG_FRENCH 0x0c
#define LANG_ITALIAN 0x10
#define LANG_JAPANESE 0x11
#define LANG_KOREAN 0x12
#define LANG_DUTCH 0x13
#define LANG_PORTUGUESE 0x16
#define LANG_RUSSIAN 0x19
#define SUBLANG_ENGLISH_US 0x01
#define SUBLANG_ENGLISH_UK 0x02
#define SUBLANG_ENGLISH_CAN 0x04
#define SUBLANG_SPANISH 0x01
#define SUBLANG_SPANISH_MODERN 0x03
#define SUBLANG_FRENCH_CANADIAN 0x03
#define SUBLANG_PORTUGUESE_BRAZILIAN 0x01
#define SUBLANG_CHINESE_TRADITIONAL 0x01
#define SUBLANG_CHINESE_SIMPLIFIED 0x02
#define SUBLANG_CHINESE_HONGKONG 0x03
#define SUBLANG_CHINESE_SINGAPORE 0x04
#define SUBLANG_CHINESE_MACAU 0x05

#define GR_GDIOBJECTS 0
#define GR_USEROBJECTS 1
static inline DWORD GetGuiResources(HANDLE, DWORD) { return 0; }   // no GDI/USER objects here

#include <nxrt_compat.h>
