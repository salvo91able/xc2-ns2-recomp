// SPDX-License-Identifier: GPL-3.0-or-later
// Linux stand-in for src/media/movie_mf.cpp: the Media Foundation player serves Switch 1 titles only.
#include <nxrt/movie.h>

namespace nxrt::media {
bool install_movie_hle() { return false; }
const char* const* movie_import_names(size_t* count) {
    if (count) *count = 0;
    return nullptr;
}
MovieStats movie_stats() { return {}; }
}  // namespace nxrt::media
