# SPDX-License-Identifier: GPL-3.0-or-later
# nxrt_compat: <windows.h> and friends for the Linux build (include/), implemented on POSIX (src/).
find_package(Threads REQUIRED)
add_library(nxrt_compat STATIC
    src/win_mem.cpp
    src/win_sync.cpp
    src/win_thread.cpp
    src/win_except.cpp
    src/win_file.cpp
    src/win_misc.cpp
    src/win_process.cpp
    src/elf_symbols.cpp
    src/low_address.cpp)
# SYSTEM so that this directory's headers are never a source of warnings in the code that includes them
target_include_directories(nxrt_compat SYSTEM PUBLIC include)
target_compile_definitions(nxrt_compat PUBLIC NXRT_LINUX=1 _GNU_SOURCE)
target_compile_options(nxrt_compat PUBLIC "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include nxrt_crt.h>")
target_compile_features(nxrt_compat PUBLIC cxx_std_20)
target_link_libraries(nxrt_compat PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# Executables: image and heap below 4 GiB, main() on a stack below 2^39 (src/low_address.cpp).
target_link_options(nxrt_compat INTERFACE "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:-no-pie;LINKER:--wrap=main;LINKER:--wrap=exit>")
