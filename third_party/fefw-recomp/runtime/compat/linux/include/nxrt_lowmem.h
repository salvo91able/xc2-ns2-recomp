// SPDX-License-Identifier: GPL-3.0-or-later
// See src/low_address.cpp.
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt::compat {
void reserve_low_address_space();                  // once; no-op after
bool pool_contains(uintptr_t base, size_t len);    // inside a window held for fixed-address mappings
uintptr_t pool_end(uintptr_t addr);                // end of the window holding addr, 0 when in none
void release_range(void* base, size_t len);        // munmap, or hand a window's pages back to its reservation
}
