// SPDX-License-Identifier: GPL-3.0-or-later
// __try / __except on signals + sigsetjmp, for the few guarded reads of the shared sources. Include it LAST: libstdc++
// has its own __try macro, which this one replaces for the rest of the file.
//
// As with MSVC without /EHa, destructors of objects created inside the __try block do not run when it faults, and
// locals written inside the block have unspecified values in the handler.
#pragma once
#include <windows.h>

#undef __try
#undef __except
#undef GetExceptionCode
#undef GetExceptionInformation

#define __try if (NxrtSehFrame nxrt_seh_frame; sigsetjmp(nxrt_seh_frame.jb, 0) == 0)
#define __except(...) else if (nxrt_seh_filter(nxrt_seh_frame, static_cast<long>(__VA_ARGS__)))
#define GetExceptionCode() (nxrt_seh_frame.record.ExceptionCode)
#define GetExceptionInformation() (&nxrt_seh_frame.pointers)
