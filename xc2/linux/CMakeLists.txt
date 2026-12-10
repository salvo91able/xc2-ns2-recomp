# SPDX-License-Identifier: GPL-3.0-or-later
# Native Linux build of the game: one executable, xc2_boot = stub + boot code + runtime + the libraries lifted from
# the player's own dump. tools/linux/build_game.py lifts the modules and drives this project.
#
# Everything is linked statically and the executable is not position independent: the guest has a 39-bit address
# space, so the host code and data have to sit below 2^39 (runtime/compat/linux/src/low_address.cpp), which a shared
# runtime library would not.
cmake_minimum_required(VERSION 3.25)
project(xc2_linux CXX C)
if(WIN32)
    message(FATAL_ERROR "xc2/linux is the Linux build; on Windows use xc2/release")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(XC2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(FEFW "${XC2_ROOT}/third_party/fefw-recomp")
set(XC2_LIFT_DIR "" CACHE PATH "Directory with the lifted modules (one folder per module)")

if(NOT DEFINED XC2_BUILD_STAMP)
    execute_process(COMMAND git -C "${XC2_ROOT}" describe --tags --always --dirty
                    OUTPUT_VARIABLE XC2_BUILD_STAMP OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _stamp_rc)
    if(_stamp_rc OR NOT XC2_BUILD_STAMP)
        set(XC2_BUILD_STAMP "unknown")
    endif()
endif()
message(STATUS "xc2 build stamp: ${XC2_BUILD_STAMP}")

set(NXRT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NXRT_BUILD_GFX ON CACHE BOOL "" FORCE)
set(NXRT_BUILD_GAMES ON CACHE BOOL "" FORCE)
set(NXRT_GAMES "xc2ns2" CACHE STRING "" FORCE)
set(NXRT_TEST_GAME "xc2ns2" CACHE STRING "" FORCE)
set(NXRT_RECOMP_INCLUDE "${XC2_ROOT}/third_party/nxrecomp/recomp/include" CACHE PATH "")
if(NOT EXISTS "${NXRT_RECOMP_INCLUDE}")
    set(NXRT_RECOMP_INCLUDE "${FEFW}/recomp/include" CACHE PATH "" FORCE)
endif()
add_subdirectory("${FEFW}/runtime" runtime)

add_library(xc2_rt STATIC
    "${XC2_ROOT}/xc2/src/xc2_boot.cpp"
    "${XC2_ROOT}/xc2/src/x2_opus301.cpp"
    "${XC2_ROOT}/xc2/src/x2_audio301.cpp"
    "${XC2_ROOT}/xc2/src/xc2_nav_overlay.cpp"
    "${XC2_ROOT}/xc2/src/xc2_nav_mesh.cpp"
    "${XC2_ROOT}/xc2/src/xc2_party_overlay.cpp"
    "${XC2_ROOT}/xc2/src/xc2_party_switch.cpp"
    "${XC2_ROOT}/xc2/src/xc2_prompts.cpp"
    "${XC2_ROOT}/xc2/src/voice/xc2_voice_db.cpp"
    "${XC2_ROOT}/xc2/src/voice/xc2_voice_director.cpp"
    "${XC2_ROOT}/xc2/src/voice/xc2_voice_renderer.cpp"
    "${XC2_ROOT}/xc2/src/voice/xc2_voice_hooks.cpp"
    "${XC2_ROOT}/xc2/src/voice/xc2_voice_overlay.cpp")
target_include_directories(xc2_rt PRIVATE
    "${NXRT_RECOMP_INCLUDE}"
    "${FEFW}/runtime/include"
    "${FEFW}/runtime/games"
    "${FEFW}/runtime/src/gfx/play")
target_compile_definitions(xc2_rt PRIVATE XC2_RT_DLL=1 XC2_MODULES_7=1 XC2_BUILD_STAMP="${XC2_BUILD_STAMP}")
target_compile_options(xc2_rt PRIVATE -fno-omit-frame-pointer)
target_link_libraries(xc2_rt PUBLIC nxrt_game_xc2ns2_core nxrt_gfx nxrt)

if(NOT XC2_LIFT_DIR)
    message(STATUS "xc2: XC2_LIFT_DIR is not set - building the runtime only, no game executable")
    return()
endif()

# The lifted code, with the flags the Windows release uses for it (tools/build/build-release.ps1).
include(CheckCXXCompilerFlag)
set(_lift_flags -O1 -w -fno-exceptions -fno-rtti -fno-strict-aliasing -ffp-contract=off -fno-math-errno
    -fno-threadsafe-statics -fno-omit-frame-pointer -mcx16 -msse4.2 -mpopcnt)
set(XC2_CPU "compat" CACHE STRING "compat: any x86-64 with SSE4.2; fma: FMA3 (Haswell, Zen) and newer")
if(XC2_CPU STREQUAL "fma")
    list(APPEND _lift_flags -mfma)
endif()

set(_lifted)
foreach(_m main sdk subsdk0 subsdk1 subsdk2 subsdk3 rtld)
    file(GLOB _sources CONFIGURE_DEPENDS "${XC2_LIFT_DIR}/${_m}/*.cpp")
    if(NOT _sources)
        message(FATAL_ERROR "no lifted sources for module '${_m}' in ${XC2_LIFT_DIR}/${_m} (run tools/linux/build_game.py)")
    endif()
    add_library(xc2_lift_${_m} STATIC ${_sources})
    target_include_directories(xc2_lift_${_m} PRIVATE "${NXRT_RECOMP_INCLUDE}" "${XC2_LIFT_DIR}/${_m}")
    target_compile_definitions(xc2_lift_${_m} PRIVATE NX_INLINE_INDIRECT)
    target_compile_options(xc2_lift_${_m} PRIVATE ${_lift_flags})
    # the lifted code calls into the runtime (hooks, dispatch, SVCs): this orders the static libraries
    target_link_libraries(xc2_lift_${_m} PUBLIC nxrt)
    list(APPEND _lifted xc2_lift_${_m})
endforeach()

add_executable(xc2_boot "${XC2_ROOT}/xc2/src/xc2_stub.cpp")
target_include_directories(xc2_boot PRIVATE "${NXRT_RECOMP_INCLUDE}" "${XC2_ROOT}/xc2/src" "${FEFW}/runtime/include")
target_compile_definitions(xc2_boot PRIVATE XC2_MODULES_7=1 XC2_BUILD_STAMP="${XC2_BUILD_STAMP}")
target_link_libraries(xc2_boot PRIVATE ${_lifted} xc2_rt)
# -rdynamic: crash and freeze reports name the host frames from the executable's own symbol table
set_target_properties(xc2_boot PROPERTIES ENABLE_EXPORTS ON)
