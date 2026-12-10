// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// (offset from the module's load address, name) of every function in an ELF file. Empty when it cannot be read.
std::vector<std::pair<uint64_t, std::string>> nxrt_elf_functions(const std::string& path);
