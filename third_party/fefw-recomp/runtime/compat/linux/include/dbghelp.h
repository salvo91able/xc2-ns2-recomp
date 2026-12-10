// SPDX-License-Identifier: GPL-3.0-or-later
// The few dbghelp and PE declarations src/diag/symbols.cpp needs to compile. A Linux module is ELF: its PE signature
// checks fail by design and the ELF symbol table is used instead (nxrt_elf.h).
#pragma once
#include <windows.h>
#include <cxxabi.h>

#define IMAGE_DOS_SIGNATURE 0x5A4D
#define IMAGE_NT_SIGNATURE 0x00004550
#define IMAGE_DIRECTORY_ENTRY_DEBUG 6
#define IMAGE_DEBUG_TYPE_CODEVIEW 2
typedef struct { WORD e_magic; WORD e_pad[29]; LONG e_lfanew; } IMAGE_DOS_HEADER;
typedef struct { DWORD VirtualAddress, Size; } IMAGE_DATA_DIRECTORY;
typedef struct { DWORD TimeDateStamp; } IMAGE_FILE_HEADER;
typedef struct { IMAGE_DATA_DIRECTORY DataDirectory[16]; } IMAGE_OPTIONAL_HEADER;
typedef struct { DWORD Signature; IMAGE_FILE_HEADER FileHeader; IMAGE_OPTIONAL_HEADER OptionalHeader; } IMAGE_NT_HEADERS;
typedef struct { DWORD Characteristics, TimeDateStamp; WORD MajorVersion, MinorVersion; DWORD Type, SizeOfData, AddressOfRawData, PointerToRawData; } IMAGE_DEBUG_DIRECTORY;

#define UNDNAME_COMPLETE 0x0000
#define UNDNAME_NAME_ONLY 0x1000
#define UNDNAME_NO_LEADING_UNDERSCORES 0x0001
#define UNDNAME_NO_MS_KEYWORDS 0x0002
#define UNDNAME_NO_FUNCTION_RETURNS 0x0004
#define UNDNAME_NO_ALLOCATION_MODEL 0x0008
#define UNDNAME_NO_ALLOCATION_LANGUAGE 0x0010
#define UNDNAME_NO_ACCESS_SPECIFIERS 0x0080
#define UNDNAME_NO_THROW_SIGNATURES 0x0100
#define UNDNAME_NO_MEMBER_TYPE 0x0200
// Itanium names are demangled; MSVC-decorated ones (a test's fabricated map) are returned as failures, so callers keep them.
static inline DWORD UnDecorateSymbolName(LPCSTR name, LPSTR out, DWORD n, DWORD) {
    if (!name || !n) return 0;
    if (name[0] == '?' && name[1] != '?') {   // plain MSVC names, "?fn@inner@outer@@..." -> outer::inner::fn
        const char* end = strstr(name, "@@");
        if (!end) return 0;
        char joined[1024] = {};
        for (const char* p = end; p > name + 1;) {
            const char* q = p;
            while (q > name + 1 && q[-1] != '@') --q;
            if (strlen(joined) + static_cast<size_t>(p - q) + 3 >= sizeof joined) return 0;
            if (joined[0]) strcat(joined, "::");
            strncat(joined, q, static_cast<size_t>(p - q));
            p = q > name + 1 ? q - 1 : q;
        }
        snprintf(out, n, "%s", joined);
        return static_cast<DWORD>(strlen(out));
    }
    if (name[0] != '_' || name[1] != 'Z') return 0;
    int status = 0;
    char* d = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    if (!d) return 0;
    snprintf(out, n, "%s", d);
    free(d);
    return static_cast<DWORD>(strlen(out));
}
