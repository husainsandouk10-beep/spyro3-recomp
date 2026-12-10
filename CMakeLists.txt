cmake_minimum_required(VERSION 3.24)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
endif()
project(spyro3_recomp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # Statically link the MSVC runtime (/MT) so released binaries run on any Windows PC without VC++ Redistributable.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /permissive- /utf-8 /EHsc)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Common utilities: PS1 BIN/ISO9660 reader, PS-X EXE loader, Spyro 3 WAD parser
# ---------------------------------------------------------------------------
add_library(spyro3_common STATIC
    src/common/disc_verify.cpp
    src/common/psx_disc.cpp
    src/common/psx_exe.cpp
    src/common/spyro_wad.cpp
)
target_include_directories(spyro3_common PUBLIC src)

# ---------------------------------------------------------------------------
# MIPS R3000A + COP0 + GTE (COP2) decoder & disassembler
# ---------------------------------------------------------------------------
add_library(spyro3_mips STATIC
    src/mips/decoder.cpp
)
target_include_directories(spyro3_mips PUBLIC src)
target_link_libraries(spyro3_mips PUBLIC spyro3_common)

# ---------------------------------------------------------------------------
# PS1 Runtime library (CPU state, 2MB RAM, GTE, BIOS HLE, reference interpreter)
# ---------------------------------------------------------------------------
add_library(spyro3_runtime STATIC
    src/runtime/memory.cpp
    src/runtime/gte.cpp
    src/runtime/gpu.cpp
    src/runtime/cdrom.cpp
    src/runtime/dma.cpp
    src/runtime/sio0.cpp
    src/runtime/spu.cpp
    src/runtime/audio_out.cpp
    src/runtime/memcard.cpp
    src/runtime/playtest_logger.cpp
    src/runtime/qa_runner.cpp
    src/runtime/bios_hle.cpp
    src/runtime/interpreter.cpp
    src/runtime/runtime.cpp
    src/runtime/renderer_d3d11.cpp
    src/runtime/window_win32.cpp
)
target_include_directories(spyro3_runtime PUBLIC src)
target_link_libraries(spyro3_runtime PUBLIC spyro3_common spyro3_mips)
if(WIN32)
    target_link_libraries(spyro3_runtime PUBLIC user32 gdi32 winmm d3d11 dxgi d3dcompiler comdlg32)
endif()

# ---------------------------------------------------------------------------
# Static Recompiler CLI (extract, inspect WAD/overlays, analyze & emit C++)
# ---------------------------------------------------------------------------
add_executable(spyro3_recomp
    src/recomp/analyzer.cpp
    src/recomp/emitter.cpp
    src/recomp/main.cpp
)
target_link_libraries(spyro3_recomp PRIVATE spyro3_common spyro3_mips)

# ---------------------------------------------------------------------------
# Unit & Verification Test Suite
# ---------------------------------------------------------------------------
add_executable(spyro3_tests
    src/tests/test_core.cpp
)
target_link_libraries(spyro3_tests PRIVATE spyro3_runtime spyro3_mips spyro3_common)

# ---------------------------------------------------------------------------
# Native Windows Direct2D GUI Launcher (Drop ROM -> Verify -> Build -> Play)
# ---------------------------------------------------------------------------
if(WIN32)
    add_executable(Spyro3Launcher WIN32
        src/launcher/launcher_main.cpp
        src/resources/spyro3.rc
    )
    # spyro3_common gives the launcher the disc reader and the SHA-256 disc check (no game code).
    target_link_libraries(Spyro3Launcher PRIVATE spyro3_common user32 gdi32 d2d1 dwrite dwmapi comdlg32 shell32)
    add_custom_command(TARGET Spyro3Launcher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Spyro3Launcher>"
            "${CMAKE_CURRENT_SOURCE_DIR}/Spyro3Launcher.exe"
    )
endif()

# ---------------------------------------------------------------------------
# Console front end for spyro3_game.exe (terminals and scripts; not shipped in the release zip)
# ---------------------------------------------------------------------------
if(WIN32)
    add_executable(spyro3_cli src/cli/spyro3_cli.cpp)
endif()

# ---------------------------------------------------------------------------
# Optional Recompiled Game Target (enabled once generated/scus_94467.cpp exists)
# ---------------------------------------------------------------------------
option(SPYRO3_BUILD_RECOMPILED "Build the statically recompiled SCUS_944.67 runner" OFF)
if(SPYRO3_BUILD_RECOMPILED AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/scus_94467_manifest.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/generated/scus_94467_manifest.cmake")
    add_executable(spyro3_game
        src/runtime/game_main.cpp
        ${SPYRO3_GENERATED_SOURCES}
        $<$<BOOL:${WIN32}>:src/resources/spyro3.rc>
    )
    target_include_directories(spyro3_game PRIVATE generated src)
    target_link_libraries(spyro3_game PRIVATE spyro3_runtime)
    if(WIN32)
        # GUI program (subsystem 2): no console window when started from Explorer or a launcher.
        # It attaches to the parent console when started from a terminal (see game_main.cpp).
        set_target_properties(spyro3_game PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(spyro3_game PRIVATE /ENTRY:mainCRTStartup)
        endif()
    endif()
    if(MSVC)
        # Provide 8 MB host stack headroom for large statically recompiled 3D routines (e.g., fn_8002239C).
        target_link_options(spyro3_game PRIVATE /STACK:8388608)
    endif()
endif()
