// SPDX-License-Identifier: GPL-3.0-or-later
// The MSVC intrinsics header: on Linux the compiler's own x86 headers have the instructions; only __cpuid differs in shape.
#pragma once
#include <cpuid.h>
#include <x86intrin.h>

#undef __cpuid
static inline void __cpuid(int regs[4], int leaf) { __cpuid_count(leaf, 0, regs[0], regs[1], regs[2], regs[3]); }
// newer compilers' cpuid.h defines its own __cpuidex (clang 23): ours takes the name through a macro
static inline void nxrt_cpuidex(int regs[4], int leaf, int sub) { __cpuid_count(leaf, sub, regs[0], regs[1], regs[2], regs[3]); }
#define __cpuidex nxrt_cpuidex
