// SPDX-License-Identifier: GPL-3.0-or-later
// Errors, time, modules, environment, strings and process information.
#include "win_internal.h"
#include <climits>
#include <atomic>
#include <psapi.h>

#include <dlfcn.h>
#include <map>
#include <elf.h>
#include <errno.h>
#include <link.h>
#include <locale.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <set>
#include <string>

extern char** environ;

namespace {
thread_local DWORD t_error = ERROR_SUCCESS;
}
DWORD GetLastError() { return t_error; }
void SetLastError(DWORD e) { t_error = e; }

// ---- time -----------------------------------------------------------------------------------------------------------
static uint64_t ns_of(clockid_t c) {
    timespec t{};
    clock_gettime(c, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000000ull + t.tv_nsec;
}
BOOL QueryPerformanceCounter(LARGE_INTEGER* c) {
    c->QuadPart = static_cast<LONGLONG>(ns_of(CLOCK_MONOTONIC) / 100);
    return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) {
    f->QuadPart = 10000000;
    return TRUE;
}
ULONGLONG GetTickCount64() { return ns_of(CLOCK_MONOTONIC) / 1000000; }
DWORD GetTickCount() { return static_cast<DWORD>(GetTickCount64()); }
void Sleep(DWORD ms) {
    if (!ms) {
        sched_yield();
        return;
    }
    if (ms == INFINITE) {
        for (;;) pause();
    }
    timespec t{static_cast<time_t>(ms / 1000), static_cast<long>(ms % 1000) * 1000000};
    while (clock_nanosleep(CLOCK_MONOTONIC, 0, &t, &t) == EINTR) {
    }
}
DWORD SleepEx(DWORD ms, BOOL) {
    Sleep(ms);
    return 0;
}
BOOL SwitchToThread() { return sched_yield() == 0; }

static constexpr uint64_t kEpochDiff = 11644473600ull;   // seconds between 1601 and 1970
void GetSystemTimeAsFileTime(LPFILETIME ft) {
    const uint64_t n = ns_of(CLOCK_REALTIME);
    const uint64_t v = (n / 100) + kEpochDiff * 10000000ull;
    ft->dwLowDateTime = static_cast<DWORD>(v);
    ft->dwHighDateTime = static_cast<DWORD>(v >> 32);
}
void GetSystemTimePreciseAsFileTime(LPFILETIME ft) { GetSystemTimeAsFileTime(ft); }

static void systemtime_of(const tm& t, int ms, LPSYSTEMTIME st) {
    st->wYear = static_cast<WORD>(t.tm_year + 1900);
    st->wMonth = static_cast<WORD>(t.tm_mon + 1);
    st->wDayOfWeek = static_cast<WORD>(t.tm_wday);
    st->wDay = static_cast<WORD>(t.tm_mday);
    st->wHour = static_cast<WORD>(t.tm_hour);
    st->wMinute = static_cast<WORD>(t.tm_min);
    st->wSecond = static_cast<WORD>(t.tm_sec);
    st->wMilliseconds = static_cast<WORD>(ms);
}
void GetSystemTime(LPSYSTEMTIME st) {
    const uint64_t n = ns_of(CLOCK_REALTIME);
    const time_t s = static_cast<time_t>(n / 1000000000ull);
    tm t{};
    gmtime_r(&s, &t);
    systemtime_of(t, static_cast<int>(n / 1000000 % 1000), st);
}
void GetLocalTime(LPSYSTEMTIME st) {
    const uint64_t n = ns_of(CLOCK_REALTIME);
    const time_t s = static_cast<time_t>(n / 1000000000ull);
    tm t{};
    localtime_r(&s, &t);
    systemtime_of(t, static_cast<int>(n / 1000000 % 1000), st);
}
BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st) {
    const uint64_t v = (static_cast<uint64_t>(ft->dwHighDateTime) << 32) | ft->dwLowDateTime;
    const time_t s = static_cast<time_t>(v / 10000000ull) - static_cast<time_t>(kEpochDiff);
    tm t{};
    if (!gmtime_r(&s, &t)) return FALSE;
    systemtime_of(t, static_cast<int>(v / 10000 % 1000), st);
    return TRUE;
}
BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft) {
    tm t{};
    t.tm_year = st->wYear - 1900;
    t.tm_mon = st->wMonth - 1;
    t.tm_mday = st->wDay;
    t.tm_hour = st->wHour;
    t.tm_min = st->wMinute;
    t.tm_sec = st->wSecond;
    const time_t s = timegm(&t);
    const uint64_t v = (static_cast<uint64_t>(s) + kEpochDiff) * 10000000ull + st->wMilliseconds * 10000ull;
    ft->dwLowDateTime = static_cast<DWORD>(v);
    ft->dwHighDateTime = static_cast<DWORD>(v >> 32);
    return TRUE;
}
LONG CompareFileTime(const FILETIME* a, const FILETIME* b) {
    const uint64_t x = (static_cast<uint64_t>(a->dwHighDateTime) << 32) | a->dwLowDateTime;
    const uint64_t y = (static_cast<uint64_t>(b->dwHighDateTime) << 32) | b->dwLowDateTime;
    return x < y ? -1 : x > y ? 1 : 0;
}

// ---- process --------------------------------------------------------------------------------------------------------
HANDLE GetCurrentProcess() { return reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-1)); }
DWORD GetCurrentProcessId() { return static_cast<DWORD>(getpid()); }
// Like Windows: no static destructors or atexit handlers (other threads are still running and would be pulled apart),
// only the C streams are flushed.
void ExitProcess(UINT code) {
    fflush(nullptr);
    _exit(static_cast<int>(code));
}
BOOL SetPriorityClass(HANDLE, DWORD) { return TRUE; }

static void ft_from_us(uint64_t us, LPFILETIME ft) {
    if (!ft) return;
    const uint64_t v = us * 10;
    ft->dwLowDateTime = static_cast<DWORD>(v);
    ft->dwHighDateTime = static_cast<DWORD>(v >> 32);
}
BOOL GetProcessTimes(HANDLE, LPFILETIME created, LPFILETIME exited, LPFILETIME kernel, LPFILETIME user) {
    rusage r{};
    if (getrusage(RUSAGE_SELF, &r) != 0) return FALSE;
    ft_from_us(0, created);
    ft_from_us(0, exited);
    ft_from_us(static_cast<uint64_t>(r.ru_stime.tv_sec) * 1000000 + r.ru_stime.tv_usec, kernel);
    ft_from_us(static_cast<uint64_t>(r.ru_utime.tv_sec) * 1000000 + r.ru_utime.tv_usec, user);
    return TRUE;
}
BOOL GetSystemTimes(LPFILETIME idle, LPFILETIME kernel, LPFILETIME user) {
    FILE* f = fopen("/proc/stat", "re");
    if (!f) return FALSE;
    unsigned long long u = 0, n = 0, s = 0, i = 0, w = 0, irq = 0, soft = 0;
    const int got = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &w, &irq, &soft);
    fclose(f);
    if (got < 4) return FALSE;
    const uint64_t tick_us = 1000000ull / static_cast<uint64_t>(sysconf(_SC_CLK_TCK));
    ft_from_us((i + w) * tick_us, idle);
    ft_from_us((s + irq + soft + i + w) * tick_us, kernel);   // Windows counts idle inside kernel time
    ft_from_us((u + n) * tick_us, user);
    return TRUE;
}

BOOL GetProcessMemoryInfo(HANDLE, PROCESS_MEMORY_COUNTERS* out, DWORD cb) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb = cb;
    FILE* f = fopen("/proc/self/status", "re");
    if (!f) return FALSE;
    char line[160];
    unsigned long long v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "VmRSS: %llu", &v) == 1) m.WorkingSetSize = v << 10;
        else if (sscanf(line, "VmHWM: %llu", &v) == 1) m.PeakWorkingSetSize = v << 10;
        else if (sscanf(line, "RssAnon: %llu", &v) == 1) m.PrivateUsage = v << 10;
        else if (sscanf(line, "VmSwap: %llu", &v) == 1) m.PagefileUsage = v << 10;
    }
    fclose(f);
    m.PagefileUsage += m.PrivateUsage;
    m.PeakPagefileUsage = m.PagefileUsage;
    rusage r{};
    if (getrusage(RUSAGE_SELF, &r) == 0) m.PageFaultCount = static_cast<DWORD>(r.ru_minflt + r.ru_majflt);
    memcpy(out, &m, std::min<size_t>(cb, sizeof m));
    return TRUE;
}

// ---- modules ----------------------------------------------------------------------------------------------------------
namespace {
uintptr_t exe_base() {
    static const uintptr_t base = [] {
        uintptr_t out = 0;
        dl_iterate_phdr(
            [](dl_phdr_info* info, size_t, void* arg) {
                uintptr_t lo = UINTPTR_MAX;
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    if (info->dlpi_phdr[i].p_type == PT_LOAD) lo = std::min<uintptr_t>(lo, info->dlpi_phdr[i].p_vaddr);
                }
                *static_cast<uintptr_t*>(arg) = info->dlpi_addr + (lo == UINTPTR_MAX ? 0 : lo);
                return 1;   // the first object is the executable
            },
            &out);
        return out;
    }();
    return base;
}
std::mutex& libs_mu() {
    static auto* m = new std::mutex();
    return *m;
}
// An HMODULE is the module's load address, as on Windows (symbols.cpp and the crash report rely on it); the dlopen
// handle behind it and how many LoadLibrary calls it owes a dlclose are kept here.
struct Lib {
    void* handle = nullptr;
    int loads = 0;
};
std::map<uintptr_t, Lib>& libs() {
    static auto* m = new std::map<uintptr_t, Lib>();
    return *m;
}
// Takes over one dlopen reference and returns the module.
HMODULE module_of(void* handle, bool loaded) {
    link_map* lm = nullptr;
    if (dlinfo(handle, RTLD_DI_LINKMAP, &lm) != 0 || !lm) return nullptr;
    std::lock_guard<std::mutex> lk(libs_mu());
    Lib& l = libs()[lm->l_addr];
    if (!l.handle) l.handle = handle;   // the first reference stays, so the handle stays valid
    else if (!loaded) dlclose(handle);
    if (loaded) ++l.loads;
    return reinterpret_cast<HMODULE>(lm->l_addr);
}
std::string narrow(LPCWSTR w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
bool is_shared_object(const char* n) { return strstr(n, ".so") != nullptr; }
}  // namespace

HMODULE GetModuleHandleA(LPCSTR name) {
    if (!name) return reinterpret_cast<HMODULE>(exe_base());
    if (is_shared_object(name)) {
        if (void* h = dlopen(name, RTLD_NOLOAD | RTLD_NOW)) return module_of(h, false);
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return nullptr;
}
HMODULE GetModuleHandleW(LPCWSTR name) { return GetModuleHandleA(name ? narrow(name).c_str() : nullptr); }
BOOL GetModuleHandleExA(DWORD flags, LPCSTR nameOrAddr, HMODULE* out) {
    *out = nullptr;
    if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) {
        Dl_info i{};
        if (!dladdr(nameOrAddr, &i) || !i.dli_fbase) return FALSE;
        *out = static_cast<HMODULE>(i.dli_fbase);
        return TRUE;
    }
    *out = GetModuleHandleA(nameOrAddr);
    return *out != nullptr;
}
BOOL GetModuleHandleExW(DWORD flags, LPCWSTR nameOrAddr, HMODULE* out) {
    if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) return GetModuleHandleExA(flags, reinterpret_cast<LPCSTR>(nameOrAddr), out);
    return GetModuleHandleExA(flags, nameOrAddr ? narrow(nameOrAddr).c_str() : nullptr, out);
}
DWORD GetModuleFileNameA(HMODULE m, LPSTR out, DWORD n) {
    if (!n) return 0;
    std::string path;
    if (!m || reinterpret_cast<uintptr_t>(m) == exe_base()) {
        char b[PATH_MAX];
        const ssize_t r = readlink("/proc/self/exe", b, sizeof b);
        if (r > 0) path.assign(b, static_cast<size_t>(r));
    } else {
        Dl_info i{};
        if (dladdr(m, &i) && i.dli_fname) path = i.dli_fname;
    }
    if (path.empty()) return 0;
    const DWORD len = static_cast<DWORD>(std::min<size_t>(path.size(), n - 1));
    memcpy(out, path.data(), len);
    out[len] = 0;
    return path.size() >= n ? n : len;
}
DWORD GetModuleFileNameW(HMODULE m, LPWSTR out, DWORD n) {
    char b[PATH_MAX];
    if (!GetModuleFileNameA(m, b, sizeof b) || !n) return 0;
    const int r = MultiByteToWideChar(CP_UTF8, 0, b, -1, out, static_cast<int>(n));
    if (r <= 0) {
        out[n - 1] = 0;
        return n;
    }
    return static_cast<DWORD>(r - 1);
}
HMODULE LoadLibraryA(LPCSTR name) {
    if (name && is_shared_object(name)) {
        if (void* h = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return module_of(h, true);
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return nullptr;
}
HMODULE LoadLibraryW(LPCWSTR name) { return LoadLibraryA(name ? narrow(name).c_str() : nullptr); }
HMODULE LoadLibraryExA(LPCSTR name, HANDLE, DWORD) { return LoadLibraryA(name); }
HMODULE LoadLibraryExW(LPCWSTR name, HANDLE, DWORD) { return LoadLibraryW(name); }
BOOL FreeLibrary(HMODULE m) {
    std::lock_guard<std::mutex> lk(libs_mu());
    auto it = libs().find(reinterpret_cast<uintptr_t>(m));
    if (it == libs().end() || it->second.loads <= 0) return TRUE;
    --it->second.loads;
    if (it->second.loads > 0) dlclose(it->second.handle);   // the last reference is kept for GetProcAddress
    return TRUE;
}
FARPROC GetProcAddress(HMODULE m, LPCSTR name) {
    if (!m) return nullptr;
    void* h = RTLD_DEFAULT;
    if (reinterpret_cast<uintptr_t>(m) != exe_base()) {
        {
            std::lock_guard<std::mutex> lk(libs_mu());
            auto it = libs().find(reinterpret_cast<uintptr_t>(m));
            h = it == libs().end() ? nullptr : it->second.handle;
        }
        if (!h) {   // a module handle taken from an address
            Dl_info i{};
            if (!dladdr(m, &i) || !i.dli_fname) return nullptr;
            void* opened = dlopen(i.dli_fname, RTLD_NOLOAD | RTLD_NOW);
            if (!opened || !module_of(opened, false)) return nullptr;
            h = opened;
        }
    }
    return reinterpret_cast<FARPROC>(dlsym(h, name));
}

// ---- environment ------------------------------------------------------------------------------------------------------
DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR out, DWORD n) {
    const char* v = getenv(name);
    if (!v) {
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    const size_t len = strlen(v);
    if (len + 1 > n) return static_cast<DWORD>(len + 1);
    memcpy(out, v, len + 1);
    SetLastError(ERROR_SUCCESS);
    return static_cast<DWORD>(len);
}
DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR out, DWORD n) {
    const char* v = getenv(narrow(name).c_str());
    if (!v) {
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    const int need = MultiByteToWideChar(CP_UTF8, 0, v, -1, nullptr, 0);
    if (static_cast<DWORD>(need) > n) return static_cast<DWORD>(need);
    MultiByteToWideChar(CP_UTF8, 0, v, -1, out, static_cast<int>(n));
    return static_cast<DWORD>(need - 1);
}
BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value) { return (value ? setenv(name, value, 1) : unsetenv(name)) == 0; }
BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value) {
    return SetEnvironmentVariableA(narrow(name).c_str(), value ? narrow(value).c_str() : nullptr);
}
LPCH GetEnvironmentStringsA() {
    std::string all;
    for (char** e = environ; e && *e; ++e) {
        all += *e;
        all.push_back('\0');
    }
    all.push_back('\0');
    char* p = static_cast<char*>(malloc(all.size()));
    memcpy(p, all.data(), all.size());
    return p;
}
BOOL FreeEnvironmentStringsA(LPCH p) {
    free(p);
    return TRUE;
}
LPSTR GetCommandLineA() {
    static std::string line = [] {
        std::string s;
        if (FILE* f = fopen("/proc/self/cmdline", "re")) {
            int c;
            while ((c = fgetc(f)) != EOF) s.push_back(c ? static_cast<char>(c) : ' ');
            fclose(f);
        }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }();
    return line.data();
}

// ---- strings: wchar_t is UTF-32 here ----------------------------------------------------------------------------------
int MultiByteToWideChar(UINT, DWORD flags, LPCSTR in, int nIn, LPWSTR out, int nOut) {
    if (!in) return 0;
    const size_t len = nIn < 0 ? strlen(in) + 1 : static_cast<size_t>(nIn);
    int n = 0;
    for (size_t i = 0; i < len;) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        uint32_t cp;
        int extra;
        if (c < 0x80) cp = c, extra = 0;
        else if ((c & 0xE0) == 0xC0) cp = c & 0x1F, extra = 1;
        else if ((c & 0xF0) == 0xE0) cp = c & 0x0F, extra = 2;
        else if ((c & 0xF8) == 0xF0) cp = c & 0x07, extra = 3;
        else cp = 0xFFFD, extra = -1;
        ++i;
        for (int k = 0; k < extra; ++k) {
            if (i >= len || (static_cast<unsigned char>(in[i]) & 0xC0) != 0x80) {
                cp = 0xFFFD;
                extra = -1;
                break;
            }
            cp = (cp << 6) | (static_cast<unsigned char>(in[i++]) & 0x3F);
        }
        if (extra < 0 && (flags & MB_ERR_INVALID_CHARS)) return 0;
        if (nOut) {
            if (n >= nOut) {
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return 0;
            }
            out[n] = static_cast<wchar_t>(cp);
        }
        ++n;
    }
    return n;
}

int WideCharToMultiByte(UINT, DWORD flags, LPCWSTR in, int nIn, LPSTR out, int nOut, LPCSTR, LPBOOL usedDef) {
    if (!in) return 0;
    if (usedDef) *usedDef = FALSE;
    const size_t len = nIn < 0 ? wcslen(in) + 1 : static_cast<size_t>(nIn);
    int n = 0;
    for (size_t i = 0; i < len; ++i) {
        uint32_t cp = static_cast<uint32_t>(in[i]);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < len && static_cast<uint32_t>(in[i + 1]) >= 0xDC00 && static_cast<uint32_t>(in[i + 1]) < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<uint32_t>(in[++i]) - 0xDC00);
        }
        if ((flags & WC_ERR_INVALID_CHARS) && ((cp >= 0xD800 && cp < 0xE000) || cp > 0x10FFFF)) {
            SetLastError(ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
        char b[4];
        int k;
        if (cp < 0x80) b[0] = static_cast<char>(cp), k = 1;
        else if (cp < 0x800) b[0] = static_cast<char>(0xC0 | (cp >> 6)), b[1] = static_cast<char>(0x80 | (cp & 63)), k = 2;
        else if (cp < 0x10000) b[0] = static_cast<char>(0xE0 | (cp >> 12)), b[1] = static_cast<char>(0x80 | ((cp >> 6) & 63)), b[2] = static_cast<char>(0x80 | (cp & 63)), k = 3;
        else b[0] = static_cast<char>(0xF0 | (cp >> 18)), b[1] = static_cast<char>(0x80 | ((cp >> 12) & 63)), b[2] = static_cast<char>(0x80 | ((cp >> 6) & 63)), b[3] = static_cast<char>(0x80 | (cp & 63)), k = 4;
        if (nOut) {
            if (n + k > nOut) {
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return 0;
            }
            memcpy(out + n, b, static_cast<size_t>(k));
        }
        n += k;
    }
    return n;
}

// ---- locale and ini ---------------------------------------------------------------------------------------------------
static std::string locale_name() {
    for (const char* v : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* e = getenv(v);
        if (e && *e) return e;
    }
    return "en_US";
}
LANGID GetUserDefaultUILanguage() {
    const std::string l = locale_name();
    const std::string two = l.substr(0, 2);
    const std::string five = l.substr(0, 5);
    if (five == "pt_BR") return 0x0416;
    if (two == "pt") return 0x0816;
    if (two == "nl") return 0x0413;
    if (two == "ru") return 0x0419;
    if (two == "es" && five != "es_ES") return 0x080a;
    if (five == "fr_CA") return 0x0c0c;
    if (five == "en_CA") return 0x1009;
    if (two == "ja") return 0x0411;
    if (two == "fr") return 0x040c;
    if (two == "de") return 0x0407;
    if (two == "it") return 0x0410;
    if (two == "es") return 0x0c0a;
    if (two == "ko") return 0x0412;
    if (two == "zh") return (l.rfind("zh_TW", 0) == 0 || l.rfind("zh_HK", 0) == 0) ? 0x0404 : 0x0804;
    return l.rfind("en_GB", 0) == 0 ? 0x0809 : 0x0409;
}
int GetUserDefaultLocaleName(LPWSTR out, int n) {
    std::string l = locale_name();
    l = l.substr(0, l.find_first_of(".@"));
    std::replace(l.begin(), l.end(), '_', '-');
    return MultiByteToWideChar(CP_UTF8, 0, l.c_str(), -1, out, n);
}

DWORD GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file) {
    std::string value = def ? def : "";
    if (FILE* f = fopen(file, "re")) {
        char line[2048];
        bool in = false;
        auto trim = [](std::string s) {
            const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        while (fgets(line, sizeof line, f)) {
            const std::string s = trim(line);
            if (s.empty() || s[0] == ';') continue;
            if (s[0] == '[') {
                in = s.size() > 1 && strcasecmp(s.substr(1, s.find(']') - 1).c_str(), section) == 0;
                continue;
            }
            const size_t eq = s.find('=');
            if (in && eq != std::string::npos && strcasecmp(trim(s.substr(0, eq)).c_str(), key) == 0) {
                value = trim(s.substr(eq + 1));
                break;
            }
        }
        fclose(f);
    }
    if (!n) return 0;
    const DWORD len = static_cast<DWORD>(std::min<size_t>(value.size(), n - 1));
    memcpy(out, value.data(), len);
    out[len] = 0;
    return len;
}

// ---- windowing: SDL owns the window; these report that there is no Win32 one ------------------------------------------
int MessageBoxA(HWND, LPCSTR text, LPCSTR caption, UINT) {
    fprintf(stderr, "== %s ==\n%s\n", caption ? caption : "message", text ? text : "");
    fflush(stderr);
    return 1;
}
int MessageBoxW(HWND h, LPCWSTR text, LPCWSTR caption, UINT type) {
    return MessageBoxA(h, narrow(text).c_str(), narrow(caption).c_str(), type);
}
HWND GetForegroundWindow() { return nullptr; }
DWORD GetWindowThreadProcessId(HWND, LPDWORD pid) {
    if (pid) *pid = 0;
    return 0;
}
namespace {
std::atomic<short (*)(int)> g_key_provider{nullptr};
std::atomic<int (*)(int)> g_metrics_provider{nullptr};
}
void nxrt_set_async_key_provider(short (*provider)(int vk)) { g_key_provider.store(provider); }
void nxrt_set_system_metrics_provider(int (*provider)(int index)) { g_metrics_provider.store(provider); }
short GetAsyncKeyState(int vk) {
    const auto p = g_key_provider.load();
    return p ? p(vk) : 0;
}
BOOL GetCursorPos(POINT*) { return FALSE; }
int GetSystemMetrics(int index) {
    const auto p = g_metrics_provider.load();
    return p ? p(index) : 0;
}
