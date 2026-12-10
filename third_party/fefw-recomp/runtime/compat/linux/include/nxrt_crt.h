// SPDX-License-Identifier: GPL-3.0-or-later
// The spellings MSVC's C runtime offers through <stdlib.h>, <string.h> and <malloc.h>. Force-included into every
// translation unit of the Linux build (see CMakeLists.txt) so the shared sources compile unchanged.
#pragma once
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#define _strtoui64 strtoull
#define _strtoi64 strtoll

#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _wcsicmp wcscasecmp
#define _strdup strdup
#define _snprintf snprintf
#define _vsnprintf vsnprintf
#define sprintf_s snprintf
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define _getpid getpid
#define _aligned_free free

static inline void* _aligned_malloc(size_t size, size_t align) {
    void* p = NULL;
    return posix_memalign(&p, align < sizeof(void*) ? sizeof(void*) : align, size) == 0 ? p : NULL;
}
static inline int localtime_s(struct tm* out, const time_t* t) { return localtime_r(t, out) ? 0 : 22; }
static inline int gmtime_s(struct tm* out, const time_t* t) { return gmtime_r(t, out) ? 0 : 22; }
static inline int _putenv_s(const char* name, const char* value) {
    return (value && *value) ? setenv(name, value, 1) : unsetenv(name);
}
static inline int fopen_s(FILE** f, const char* path, const char* mode) {
    *f = fopen(path, mode);
    return *f ? 0 : 2;
}
#ifdef __cplusplus
FILE* _wfopen(const wchar_t* path, const wchar_t* mode);
inline FILE* _wfopen(const char* path, const wchar_t* mode) {
    char m[8] = {};
    for (int i = 0; i < 7 && mode[i]; ++i) m[i] = static_cast<char>(mode[i]);
    return fopen(path, m);
}
#endif
