// SPDX-License-Identifier: GPL-3.0-or-later
// BCryptGenRandom on getrandom(2).
#pragma once
#include <windows.h>
#include <sys/random.h>
typedef void* BCRYPT_ALG_HANDLE;
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x00000002
#define BCRYPT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
static inline NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE, unsigned char* buf, ULONG n, ULONG) {
    while (n) {
        const ssize_t got = getrandom(buf, n, 0);
        if (got <= 0) return (NTSTATUS)0xC0000001;
        buf += got;
        n -= static_cast<ULONG>(got);
    }
    return 0;
}
