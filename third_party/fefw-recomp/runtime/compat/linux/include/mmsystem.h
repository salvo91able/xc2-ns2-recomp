// SPDX-License-Identifier: GPL-3.0-or-later
// Linux sleeps are precise already: the timer-resolution calls do nothing.
#pragma once
#include <windows.h>
static inline UINT timeBeginPeriod(UINT) { return 0; }
static inline UINT timeEndPeriod(UINT) { return 0; }
static inline DWORD timeGetTime() { return GetTickCount(); }
