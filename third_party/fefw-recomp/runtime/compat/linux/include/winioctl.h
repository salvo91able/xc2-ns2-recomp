// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#define FSCTL_SET_SPARSE 0x000900c4
// Only FSCTL_SET_SPARSE is used: files are sparse on Linux without asking.
static inline BOOL DeviceIoControl(HANDLE, DWORD code, LPVOID, DWORD, LPVOID, DWORD, LPDWORD returned, LPOVERLAPPED) {
    if (returned) *returned = 0;
    if (code == FSCTL_SET_SPARSE) return TRUE;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
