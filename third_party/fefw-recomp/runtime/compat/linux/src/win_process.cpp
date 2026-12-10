// SPDX-License-Identifier: GPL-3.0-or-later
// Child and foreign processes, job objects (stubs), processor topology and a few leftovers.
#include "win_internal.h"
#include <nxrt_compat.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/uio.h>
#include <time.h>
#include <tlhelp32.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace nxrt::compat {
namespace {

struct ProcessObject : Object {
    ProcessObject() : Object(Kind::Process) {}
    pid_t pid = 0;
    bool child = false;
    bool done = false;
    DWORD code = STILL_ACTIVE;
    std::mutex mu;

    // True once the process has ended.
    bool poll() {
        std::lock_guard<std::mutex> lk(mu);
        if (done) return true;
        if (child) {
            int st = 0;
            const pid_t r = waitpid(pid, &st, WNOHANG);
            if (r != pid) return false;
            if (WIFEXITED(st)) {
                code = static_cast<DWORD>(WEXITSTATUS(st));
            } else if (WIFSIGNALED(st)) {
                switch (WTERMSIG(st)) {
                    case SIGSEGV:
                    case SIGBUS: code = EXCEPTION_ACCESS_VIOLATION; break;
                    case SIGILL: code = EXCEPTION_ILLEGAL_INSTRUCTION; break;
                    case SIGFPE: code = EXCEPTION_INT_DIVIDE_BY_ZERO; break;
                    case SIGTRAP: code = EXCEPTION_BREAKPOINT; break;
                    case SIGABRT: code = 3; break;   // the CRT's abort() exit code
                    default: code = 1; break;
                }
            } else {
                return false;
            }
        } else {
            if (kill(pid, 0) == 0 || errno != ESRCH) return false;
            code = 0;
        }
        done = true;
        return true;
    }
    DWORD wait(DWORD ms) override {
        const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
        while (!poll()) {
            if (monotonic_ns() >= until) return WAIT_TIMEOUT;
            usleep(2000);
        }
        return WAIT_OBJECT_0;
    }
};

// The "primary thread" of a child created suspended: ResumeThread lets the stopped process go.
struct ChildThread : ThreadObject {
    pid_t pid = 0;
};

struct Job : Object {
    Job() : Object(Kind::Job) {}
};

// Windows command line quoting rules (backslashes only escape before a quote).
std::vector<std::string> split_command_line(const char* s) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, have = false;
    for (size_t i = 0; s[i]; ++i) {
        const char c = s[i];
        if (c == '\\') {
            size_t n = 1;
            while (s[i + n] == '\\') ++n;
            if (s[i + n] == '"') {
                cur.append(n / 2, '\\');
                if (n & 1) cur.push_back('"');
                else quoted = !quoted;
                i += n;
            } else {
                cur.append(n, '\\');
                i += n - 1;
            }
            have = true;
        } else if (c == '"') {
            quoted = !quoted;
            have = true;
        } else if (!quoted && (c == ' ' || c == '\t')) {
            if (have) out.push_back(cur);
            cur.clear();
            have = false;
        } else {
            cur.push_back(c);
            have = true;
        }
    }
    if (have) out.push_back(cur);
    return out;
}

std::string read_text(const std::string& path) {
    std::string s;
    if (FILE* f = fopen(path.c_str(), "re")) {
        char b[4096];
        const size_t n = fread(b, 1, sizeof b - 1, f);
        s.assign(b, n);
        fclose(f);
    }
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// "0-3,8" -> bit mask (the first 64 logical processors: one Windows processor group).
uint64_t parse_cpu_list(const std::string& s) {
    uint64_t m = 0;
    const char* p = s.c_str();
    while (*p) {
        char* e;
        long a = strtol(p, &e, 10), b = a;
        if (e == p) break;
        if (*e == '-') b = strtol(e + 1, &e, 10);
        for (long i = a; i <= b && i < 64; ++i)
            if (i >= 0) m |= 1ull << i;
        p = *e ? e + 1 : e;
    }
    return m;
}

struct Core {
    uint64_t mask;
    BYTE efficiency;
    bool smt;
};

std::vector<Core> read_cores() {
    std::vector<Core> cores;
    const std::string base = "/sys/devices/system/cpu/";
    uint64_t online = parse_cpu_list(read_text(base + "online"));
    if (!online) online = 1;
    // Intel hybrid parts list their P and E cores; elsewhere every core has the same class
    const uint64_t perf = parse_cpu_list(read_text("/sys/devices/cpu_core/cpus"));
    const bool hybrid = perf && !read_text("/sys/devices/cpu_atom/cpus").empty();
    uint64_t seen = 0;
    for (int i = 0; i < 64; ++i) {
        if (!(online >> i & 1) || (seen >> i & 1)) continue;
        uint64_t sib = parse_cpu_list(read_text(base + "cpu" + std::to_string(i) + "/topology/thread_siblings_list")) & online;
        sib |= 1ull << i;
        seen |= sib;
        cores.push_back({sib, static_cast<BYTE>(hybrid && (perf >> i & 1) ? 1 : 0), __builtin_popcountll(sib) > 1});
    }
    return cores;
}

}  // namespace
}  // namespace nxrt::compat

using namespace nxrt::compat;

BOOL CreateProcessA(LPCSTR app, LPSTR commandLine, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL inherit, DWORD flags, LPVOID env,
                    LPCSTR cwd, LPSTARTUPINFOA startup, LPPROCESS_INFORMATION out) {
    std::vector<std::string> args = split_command_line(commandLine ? commandLine : app);
    if (args.empty()) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    const std::string exe = app ? app : args[0];
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    std::vector<char*> envp;
    if (env) {
        for (char* p = static_cast<char*>(env); *p; p += strlen(p) + 1) envp.push_back(p);
        envp.push_back(nullptr);
    }
    int std_fd[3] = {-1, -1, -1};
    (void)inherit;
    if (startup && (startup->dwFlags & STARTF_USESTDHANDLES)) {
        // file handles redirect the child's standard streams
        const HANDLE h[3] = {startup->hStdInput, startup->hStdOutput, startup->hStdError};
        for (int i = 0; i < 3; ++i) std_fd[i] = fd_of_handle(h[i]);
    }
    int err_pipe[2];
    if (pipe2(err_pipe, O_CLOEXEC) != 0) {
        set_error_from_errno();
        return FALSE;
    }
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127);
        for (int i = 0; i < 3; ++i)
            if (std_fd[i] >= 0) dup2(std_fd[i], i);
        if (cwd && chdir(cwd) != 0) _exit(127);
        if (flags & CREATE_SUSPENDED) raise(SIGSTOP);
        if (env) execve(exe.c_str(), argv.data(), envp.data());
        else execv(exe.c_str(), argv.data());
        const int e = errno;
        (void)!write(err_pipe[1], &e, sizeof e);
        _exit(127);
    }
    close(err_pipe[1]);
    if (pid < 0) {
        close(err_pipe[0]);
        set_error_from_errno();
        return FALSE;
    }
    if (flags & CREATE_SUSPENDED) {
        int st = 0;
        waitpid(pid, &st, WUNTRACED);
    } else {
        int e = 0;
        if (read(err_pipe[0], &e, sizeof e) == sizeof e) {
            close(err_pipe[0]);
            waitpid(pid, nullptr, 0);
            errno = e;
            set_error_from_errno();
            return FALSE;
        }
    }
    close(err_pipe[0]);
    auto* p = new ProcessObject();
    p->pid = pid;
    p->child = true;
    auto* t = new ChildThread();
    t->pid = pid;
    t->tid.store(static_cast<DWORD>(pid));
    t->suspend_count.store((flags & CREATE_SUSPENDED) ? 1 : 0);
    out->hProcess = to_handle(p);
    out->hThread = to_handle(t);
    out->dwProcessId = static_cast<DWORD>(pid);
    out->dwThreadId = static_cast<DWORD>(pid);
    return TRUE;
}

namespace nxrt::compat {
bool resume_child_thread(ThreadObject* t) {
    auto* c = dynamic_cast<ChildThread*>(t);
    if (!c) return false;
    if (c->suspend_count.exchange(0) > 0) kill(c->pid, SIGCONT);
    return true;
}
}  // namespace nxrt::compat

HANDLE OpenProcess(DWORD, BOOL, DWORD pid) {
    if (pid == GetCurrentProcessId()) return GetCurrentProcess();
    if (pid == 0 || (kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    auto* p = new ProcessObject();
    p->pid = static_cast<pid_t>(pid);
    return to_handle(p);
}

BOOL GetExitCodeProcess(HANDLE h, LPDWORD code) {
    if (h == GetCurrentProcess()) {
        *code = STILL_ACTIVE;
        return TRUE;
    }
    ProcessObject* p = as<ProcessObject>(h, Kind::Process);
    if (!p) return FALSE;
    *code = p->poll() ? p->code : STILL_ACTIVE;
    return TRUE;
}

BOOL TerminateProcess(HANDLE h, UINT code) {
    if (h == GetCurrentProcess()) {
        fflush(nullptr);
        _exit(static_cast<int>(code));
    }
    ProcessObject* p = as<ProcessObject>(h, Kind::Process);
    return p && kill(p->pid, SIGKILL) == 0;
}

DWORD GetPriorityClass(HANDLE) { return NORMAL_PRIORITY_CLASS; }

HANDLE CreateJobObjectA(LPSECURITY_ATTRIBUTES, LPCSTR) { return to_handle(new Job()); }
BOOL SetInformationJobObject(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD) { return TRUE; }
BOOL AssignProcessToJobObject(HANDLE, HANDLE) { return TRUE; }

BOOL GetProcessHandleCount(HANDLE, PDWORD count) {
    DWORD fds = 0;
    if (DIR* d = opendir("/proc/self/fd")) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') ++fds;
        closedir(d);
        if (fds) --fds;   // the directory stream itself
    }
    *count = fds + static_cast<DWORD>(g_live_objects.load());
    return TRUE;
}

BOOL SetThreadPriorityBoost(HANDLE, BOOL) { return TRUE; }

BOOL GetLogicalProcessorInformationEx(LOGICAL_PROCESSOR_RELATIONSHIP rel, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX out, PDWORD len) {
    if (rel != RelationProcessorCore) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    static const std::vector<Core> cores = read_cores();
    const DWORD need = static_cast<DWORD>(cores.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX));
    if (!out || *len < need) {
        *len = need;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    for (size_t i = 0; i < cores.size(); ++i) {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e{};
        e.Relationship = RelationProcessorCore;
        e.Size = sizeof e;
        e.Processor.Flags = cores[i].smt ? 1 : 0;
        e.Processor.EfficiencyClass = cores[i].efficiency;
        e.Processor.GroupCount = 1;
        e.Processor.GroupMask[0].Mask = cores[i].mask;
        out[i] = e;
    }
    *len = need;
    return TRUE;
}

void GetCurrentProcessorNumberEx(PPROCESSOR_NUMBER n) {
    *n = PROCESSOR_NUMBER{};
    n->Number = static_cast<BYTE>(sched_getcpu());
}
BOOL SetThreadGroupAffinity(HANDLE h, const GROUP_AFFINITY* a, PGROUP_AFFINITY previous) {
    if (!a || a->Group != 0) return FALSE;
    const DWORD_PTR prev = SetThreadAffinityMask(h, a->Mask);
    if (previous) *previous = GROUP_AFFINITY{prev, 0, {}};
    return prev != 0;
}
BOOL GetThreadGroupAffinity(HANDLE h, PGROUP_AFFINITY a) {
    ThreadObject* t = as<ThreadObject>(h, Kind::Thread);
    cpu_set_t set;
    if (!t || sched_getaffinity(static_cast<pid_t>(t->tid.load()), sizeof set, &set) != 0) return FALSE;
    KAFFINITY m = 0;
    for (int i = 0; i < 64; ++i)
        if (CPU_ISSET(i, &set)) m |= KAFFINITY{1} << i;
    *a = GROUP_AFFINITY{m, 0, {}};
    return TRUE;
}

// ---- std::thread handles ------------------------------------------------------------------------------------------
namespace {
struct ForeignThread : ThreadObject {
    DWORD wait(DWORD ms) override {
        const uint64_t until = ms == INFINITE ? UINT64_MAX : monotonic_ns() + static_cast<uint64_t>(ms) * 1000000ull;
        while (syscall(SYS_tgkill, getpid(), tid.load(), 0) == 0) {
            if (monotonic_ns() >= until) return WAIT_TIMEOUT;
            usleep(1000);
        }
        finished.store(true);
        return WAIT_OBJECT_0;
    }
};
}  // namespace

HANDLE nxrt_pthread_handle(unsigned long pt) {
    clockid_t cid;
    auto* t = new ForeignThread();
    t->pt = static_cast<pthread_t>(pt);
    // the kernel's per-thread CPU clock id carries the tid; an ended thread yields an error and counts as finished
    t->tid.store(pthread_getcpuclockid(t->pt, &cid) == 0 ? static_cast<DWORD>(~(cid >> 3)) : 0x7fffffff);
    return to_handle(t);
}

DWORD SetFilePointer(HANDLE h, LONG distance, PLONG high, DWORD method) {
    LARGE_INTEGER d{}, pos{};
    d.QuadPart = high ? static_cast<LONGLONG>((static_cast<uint64_t>(static_cast<DWORD>(*high)) << 32) | static_cast<DWORD>(distance)) : distance;
    if (!SetFilePointerEx(h, d, &pos, method)) return INVALID_SET_FILE_POINTER;
    if (high) *high = static_cast<LONG>(pos.QuadPart >> 32);
    return static_cast<DWORD>(pos.QuadPart);
}

UINT GetTempFileNameA(LPCSTR dir, LPCSTR prefix, UINT unique, LPSTR out) {
    std::string d = dir && *dir ? dir : ".";
    if (d.back() != '/') d.push_back('/');
    std::string name = d + std::string(prefix ? prefix : "tmp").substr(0, 3) + "XXXXXX.tmp";
    if (unique) {
        snprintf(out, MAX_PATH, "%s%.3s%X.tmp", d.c_str(), prefix, unique & 0xffff);
        return unique;
    }
    std::vector<char> b(name.begin(), name.end());
    b.push_back(0);
    const int fd = mkstemps(b.data(), 4);
    if (fd < 0) {
        set_error_from_errno();
        return 0;
    }
    close(fd);
    snprintf(out, MAX_PATH, "%s", b.data());
    return 1;
}

BOOL ReadProcessMemory(HANDLE, LPCVOID address, LPVOID out, SIZE_T n, SIZE_T* got) {
    // the kernel copies, so an unmapped or protected page is an error code instead of a fault
    const iovec local{out, n}, remote{const_cast<void*>(address), n};
    const ssize_t r = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (got) *got = r > 0 ? static_cast<SIZE_T>(r) : 0;
    if (r == static_cast<ssize_t>(n)) return TRUE;
    SetLastError(ERROR_PARTIAL_COPY);
    return FALSE;
}

BOOL IsBadReadPtr(const void* p, UINT_PTR n) {
    if (!n) return FALSE;
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    char c;
    for (uintptr_t at = a;; at = (at & ~uintptr_t{4095}) + 4096) {
        if (!nxrt_guarded_copy(&c, reinterpret_cast<const void*>(at), 1)) return TRUE;
        if ((at & ~uintptr_t{4095}) >= ((a + n - 1) & ~uintptr_t{4095})) return FALSE;
    }
}

BOOL SystemTimeToTzSpecificLocalTime(const void*, const SYSTEMTIME* utc, LPSYSTEMTIME local) {
    FILETIME ft;
    if (!SystemTimeToFileTime(utc, &ft)) return FALSE;
    const uint64_t v = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const time_t t = static_cast<time_t>(v / 10000000ull) - static_cast<time_t>(11644473600ll);
    tm l{};
    if (!localtime_r(&t, &l)) return FALSE;
    *local = SYSTEMTIME{static_cast<WORD>(l.tm_year + 1900), static_cast<WORD>(l.tm_mon + 1), static_cast<WORD>(l.tm_wday),
                        static_cast<WORD>(l.tm_mday), static_cast<WORD>(l.tm_hour), static_cast<WORD>(l.tm_min),
                        static_cast<WORD>(l.tm_sec), utc->wMilliseconds};
    return TRUE;
}

BOOL SetThreadIdealProcessorEx(HANDLE, PPROCESSOR_NUMBER, PPROCESSOR_NUMBER previous) {   // Linux has no soft preference
    if (previous) *previous = PROCESSOR_NUMBER{};
    return TRUE;
}

BOOL SetProcessAffinityMask(HANDLE h, DWORD_PTR mask) {
    pid_t pid = getpid();
    if (h != GetCurrentProcess()) {
        ProcessObject* p = as<ProcessObject>(h, Kind::Process);
        if (!p) return FALSE;
        pid = p->pid;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; ++i)
        if (mask & (DWORD_PTR{1} << i)) CPU_SET(i, &set);
    bool ok = false;
    const std::string dir = "/proc/" + std::to_string(pid) + "/task";
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') ok = sched_setaffinity(static_cast<pid_t>(atoi(e->d_name)), sizeof set, &set) == 0 || ok;
        closedir(d);
    }
    return ok;
}

// ---- toolhelp: the threads of this process --------------------------------------------------------------------------
namespace {
struct Snapshot : Object {
    Snapshot() : Object(Kind::Job) {}
    std::vector<DWORD> tids;
    size_t at = 0;
};
BOOL next_thread(HANDLE h, LPTHREADENTRY32 e) {
    auto* s = dynamic_cast<Snapshot*>(from_handle(h));
    if (!s || s->at >= s->tids.size()) return FALSE;
    e->th32ThreadID = s->tids[s->at++];
    e->th32OwnerProcessID = static_cast<DWORD>(getpid());
    return TRUE;
}
}  // namespace

HANDLE CreateToolhelp32Snapshot(DWORD, DWORD) {
    auto* s = new Snapshot();
    if (DIR* d = opendir("/proc/self/task")) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') s->tids.push_back(static_cast<DWORD>(atoi(e->d_name)));
        closedir(d);
    }
    return to_handle(s);
}
BOOL Thread32First(HANDLE h, LPTHREADENTRY32 e) {
    if (auto* s = dynamic_cast<Snapshot*>(from_handle(h))) s->at = 0;
    return next_thread(h, e);
}
BOOL Thread32Next(HANDLE h, LPTHREADENTRY32 e) { return next_thread(h, e); }
