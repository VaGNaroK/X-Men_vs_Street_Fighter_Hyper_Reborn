cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" XMVSF_VERSION_FULL LIMIT_COUNT 1)
string(STRIP "${XMVSF_VERSION_FULL}" XMVSF_VERSION_FULL)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" XMVSF_VERSION_NUMERIC "${XMVSF_VERSION_FULL}")
if(NOT XMVSF_VERSION_NUMERIC)
    set(XMVSF_VERSION_NUMERIC "0.1.0")
endif()

project(xmvsf_native
    VERSION ${XMVSF_VERSION_NUMERIC}
    DESCRIPTION "Native PC Port Architecture & HAL for X-Men vs. Street Fighter (Capcom CPS-2)"
    LANGUAGES CXX
)
add_compile_definitions(XMVSF_VERSION_STRING="${XMVSF_VERSION_FULL}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
include(cmake/CompilerWarnings.cmake)

if(WIN32)
    add_compile_definitions(SDL_MAIN_HANDLED)
    # Match Linux's 8 MB default stack on Windows (default Win32 stack is only 1 MB,
    # which overflows easily with ~302 KB FullMachineState rollback snapshots).
    if(MSVC)
        add_link_options(/STACK:8388608)
    else()
        add_link_options(-Wl,--stack,8388608)
    endif()
endif()

find_package(SDL2 CONFIG QUIET)
if(SDL2_FOUND AND TARGET SDL2::SDL2)
    if(NOT TARGET PkgConfig::SDL2)
        add_library(PkgConfig::SDL2 INTERFACE IMPORTED)
        target_link_libraries(PkgConfig::SDL2 INTERFACE SDL2::SDL2)
    endif()
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
endif()
find_package(OpenGL REQUIRED)

# ==============================================================================
# Core library: CPS-2 cryptography, GFX planar decoder, ROM manifest/hashing
# ==============================================================================
add_library(cps2_core STATIC
    src/core/cps2_crypt.cpp
    src/core/cps2_gfx.cpp
    src/core/rom_manifest.cpp
)
target_include_directories(cps2_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
xmvsf_set_warnings(cps2_core)

# ==============================================================================
# HAL library: M68k CPS-2 memory bus, CPS-A/B PPU regs, EEPROM, Input, SDL2+GL3
# ==============================================================================
add_library(cps2_hal STATIC
    src/hal/air_dash.cpp
    src/hal/combo_breaker.cpp
    src/hal/country_flags.cpp
    src/hal/custom_palette.cpp
    src/hal/eeprom.cpp
    src/hal/input_manager.cpp
    src/hal/memory_bus.cpp
    src/hal/mvc2_team_system.cpp
    src/hal/overlay_menu.cpp
    src/hal/parry_system.cpp
    src/hal/patch_system.cpp
    src/hal/ppu_regs.cpp
    src/hal/roll_system.cpp
    src/hal/ppu_renderer.cpp
    src/hal/secret_roster.cpp
    src/hal/training_mode.cpp
    src/hal/video_gl.cpp
    src/debug/flight_recorder.cpp
)
target_include_directories(cps2_hal PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(cps2_hal PUBLIC
    cps2_core
    cps2_debug
    PkgConfig::SDL2
    OpenGL::GL
)
xmvsf_set_warnings(cps2_hal)

# ==============================================================================
# Debug: deterministic read-only machine trace (ring buffer + CLI viewer)
# ==============================================================================
add_library(cps2_debug STATIC
    src/debug/machine_trace.cpp
)
target_include_directories(cps2_debug PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
xmvsf_set_warnings(cps2_debug)

# ==============================================================================
# Audio Subsystem: Zilog Z80 (8 MHz) + Capcom QSound 16-ch Stereo DSP (Phase 3)
# ==============================================================================
add_library(cps2_audio STATIC
    src/audio/z80_cpu.cpp
    src/audio/qsound_dsp.cpp
    src/audio/audio_system.cpp
)
target_include_directories(cps2_audio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(cps2_audio PUBLIC cps2_hal)
xmvsf_set_warnings(cps2_audio)

# ==============================================================================
# M68k Static Recompiler, Reference Interpreter & Runtime Support (Phase 2/4)
# ==============================================================================
add_library(cps2_m68k STATIC
    src/m68k/cpu_context.cpp
    src/m68k/decoder.cpp
    src/m68k/cfg_analyzer.cpp
    src/m68k/recompiler.cpp
    src/m68k/interpreter.cpp
    src/m68k/hybrid_runner.cpp
)
target_include_directories(cps2_m68k PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(cps2_m68k PUBLIC cps2_hal)
xmvsf_set_warnings(cps2_m68k)

# ==============================================================================
# Rollback Netcode & Deterministic Full-Machine Snapshot Library (GGPO-ready)
# ==============================================================================
add_library(cps2_net STATIC
    src/net/lobby_client.cpp
    src/net/netplay_session.cpp
    src/net/online_overlay.cpp
    src/net/player_identity.cpp
    src/net/replay.cpp
    src/net/replay_player.cpp
    src/net/rollback.cpp
    src/net/spectator.cpp
    src/net/udp_transport.cpp
)
target_include_directories(cps2_net PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(cps2_net PUBLIC cps2_m68k cps2_audio)
if(WIN32)
    target_link_libraries(cps2_net PUBLIC ws2_32)
endif()
xmvsf_set_warnings(cps2_net)

# ==============================================================================
# Phase 1 CLI: ROM verification, CPS-2 decryption, GFX/Z80/QSound extraction
# ==============================================================================
add_executable(xmvsf_extract
    src/tools/extractor_main.cpp
)
target_link_libraries(xmvsf_extract PRIVATE cps2_core)
xmvsf_set_warnings(xmvsf_extract)

# ==============================================================================
# Phase 2 CLI: Static CFG Analyzer & M68k -> C++20 Recompiler
# ==============================================================================
add_executable(xmvsf_recomp
    src/tools/recomp_main.cpp
)
target_link_libraries(xmvsf_recomp PRIVATE cps2_m68k)
xmvsf_set_warnings(xmvsf_recomp)

# ==============================================================================
# Phase 2/4 CLI: Boot Harness & Trace-Guided Seed Collector
# ==============================================================================
add_executable(xmvsf_trace
    src/tools/trace_main.cpp
)
target_link_libraries(xmvsf_trace PRIVATE cps2_m68k)
xmvsf_set_warnings(xmvsf_trace)

add_executable(xmvsf_trace_view
    src/tools/trace_view_main.cpp
)
target_link_libraries(xmvsf_trace_view PRIVATE cps2_debug)
xmvsf_set_warnings(xmvsf_trace_view)

# ==============================================================================
# Optional Static Recompiled Game Library (auto-enabled when recomp_out/ exists)
# Pass -DXMVSF_ENABLE_RECOMP=OFF for 100% Clean-Room portable distributions!
# ==============================================================================
option(XMVSF_ENABLE_RECOMP "Link locally generated recomp_out/ if present" ON)
file(GLOB XMVSF_RECOMP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/recomp_out/recomp_*.cpp"
)
if(XMVSF_ENABLE_RECOMP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/recomp_out/recomp_funcs.hpp" AND XMVSF_RECOMP_SOURCES)
    message(STATUS "Found generated C++20 recompilation in recomp_out/ — enabling Native Hybrid mode & xmvsf_diff")
    add_library(xmvsf_recomp_game STATIC ${XMVSF_RECOMP_SOURCES})
    target_include_directories(xmvsf_recomp_game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/recomp_out")
    target_link_libraries(xmvsf_recomp_game PUBLIC cps2_m68k)
    xmvsf_set_warnings(xmvsf_recomp_game)

    add_executable(xmvsf_diff src/tools/diff_main.cpp)
    target_link_libraries(xmvsf_diff PRIVATE xmvsf_recomp_game)
    xmvsf_set_warnings(xmvsf_diff)

    add_executable(xmvsf_rollback_bench src/tools/rollback_bench_main.cpp)
    target_link_libraries(xmvsf_rollback_bench PRIVATE xmvsf_recomp_game cps2_net)
    xmvsf_set_warnings(xmvsf_rollback_bench)
endif()

# ==============================================================================
# Phase 3 Runtime Host: HAL + SDL2/OpenGL 3.3 frontend
# ==============================================================================
add_executable(xmvsf_runtime
    src/runtime/main.cpp
)
target_link_libraries(xmvsf_runtime PRIVATE cps2_net)
if(TARGET xmvsf_recomp_game)
    target_link_libraries(xmvsf_runtime PRIVATE xmvsf_recomp_game)
    target_compile_definitions(xmvsf_runtime PRIVATE XMVSF_HAS_RECOMP=1)
endif()
xmvsf_set_warnings(xmvsf_runtime)

# ==============================================================================
# Unit Tests
# ==============================================================================
if(BUILD_TESTING)
    add_executable(xmvsf_tests
        tests/test_core_hal.cpp
        tests/test_machine_trace.cpp
    )
    target_link_libraries(xmvsf_tests PRIVATE cps2_net)
    xmvsf_set_warnings(xmvsf_tests)
    add_test(NAME xmvsf_core_hal_tests COMMAND xmvsf_tests)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME xmvsf_launcher_tests
                 COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -p test_launcher.py)
        add_test(NAME xmvsf_verify_addresses_tests
                 COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -p test_verify_rom_addresses.py)
    endif()
endif()
