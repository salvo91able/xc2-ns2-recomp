// SPDX-License-Identifier: GPL-3.0-or-later
// Multimedia Class Scheduler: not there on Linux. Registration "fails", so callers take their SetThreadPriority path.
#pragma once
#include <windows.h>
#define AVRT_PRIORITY_HIGH 1
#define AVRT_PRIORITY_CRITICAL 2
static inline HANDLE AvSetMmThreadCharacteristicsW(LPCWSTR, LPDWORD) { return nullptr; }
static inline HANDLE AvSetMmThreadCharacteristicsA(LPCSTR, LPDWORD) { return nullptr; }
static inline BOOL AvSetMmThreadPriority(HANDLE, int) { return FALSE; }
static inline BOOL AvRevertMmThreadCharacteristics(HANDLE) { return FALSE; }
