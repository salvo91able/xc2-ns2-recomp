// SPDX-License-Identifier: GPL-3.0-or-later
// Linux stand-in for src/gfx/extras/win_display.cpp (the Windows HDR state of a monitor).
#include "extras/win_display.h"

#include <cstdio>

namespace nxrt::extras {
bool query_display_hdr(void*, DisplayHdrInfo* out) {
    if (!out) return false;
    *out = DisplayHdrInfo{};
    std::snprintf(out->how, sizeof out->how, "Linux: the monitor's HDR state is not queried");
    return false;
}
}  // namespace nxrt::extras
