# native/player/CMakeLists.txt — standalone build for rommulus-player, the
# Linux SDL3 player executable (Phase 8, LINUX_X64.md section 12).
#
# Mirrors native/tests/CMakeLists.txt: a standalone host project that
# compiles the platform-neutral engine sources directly into the player
# executable plus the SDL3 platform adapters. It also builds the synthetic
# test_core and all Linux cores (via the cmake/cores/*-linux.cmake
# fragments) so the player can load them, but nothing Android.
#
# SDL3 is found via its installed CMake package (brew on macOS, vendored
# source build on Linux CI):
#   cmake -S native/player -B build/player
#   cmake --build build/player
#   ./build/player/rommulus-player --request <request.json>
cmake_minimum_required(VERSION 3.22.1)
project(rommulus_player LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROMM_NATIVE_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
get_filename_component(ROMM_REPO_ROOT ${ROMM_NATIVE_ROOT}/.. ABSOLUTE)

set(ROMM_ENGINE_SRC ${ROMM_NATIVE_ROOT}/engine/src)
set(ROMM_ENGINE_INCLUDE ${ROMM_NATIVE_ROOT}/engine/include)
set(ROMM_PLAYER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(ROMM_PLAYER_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(ROMM_LIBRETRO_INCLUDE ${ROMM_REPO_ROOT}/third_party/libretro)

# Anchor for the vendored Gambatte core fragment (cmake/cores/gambatte-linux.cmake),
# which expects both GAMBATTE_DIR and ROMM_LIBRETRO_INCLUDE defined by the
# including project (the Android build derives them from ROMM_APP_CPP_DIR).
set(GAMBATTE_DIR ${ROMM_REPO_ROOT}/third_party/cores/gambatte)
set(FCEUMM_DIR ${ROMM_REPO_ROOT}/third_party/cores/fceumm)
set(PROSYSTEM_DIR ${ROMM_REPO_ROOT}/third_party/cores/prosystem)
set(HANDY_DIR ${ROMM_REPO_ROOT}/third_party/cores/handy)

# Anchors for the 7 new Linux cores (stella, mednafen_wswan, mednafen_ngp,
# snes9x, mgba, beetle_pce_fast, genesis_plus_gx). Each android fragment
# (cmake/cores/<core>.cmake) sets the corresponding variable; the Linux
# fragment (cmake/cores/<core>-linux.cmake) consumes it.
set(STELLA_DIR ${ROMM_REPO_ROOT}/third_party/cores/stella)
set(MEDNAFEN_WSWAN_DIR ${ROMM_REPO_ROOT}/third_party/cores/mednafen_wswan)
set(MEDNAFEN_NGP_DIR ${ROMM_REPO_ROOT}/third_party/cores/mednafen_ngp)
set(SNES9X_DIR ${ROMM_REPO_ROOT}/third_party/cores/snes9x)
set(MGBA_DIR ${ROMM_REPO_ROOT}/third_party/cores/mgba)
set(BEETLE_PCE_FAST_DIR ${ROMM_REPO_ROOT}/third_party/cores/beetle_pce_fast)
set(GENESIS_PLUS_GX_DIR ${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx)
set(PCSX_REARMED_DIR ${ROMM_REPO_ROOT}/third_party/cores/pcsx_rearmed)
set(MUPEN64_DIR ${ROMM_REPO_ROOT}/third_party/cores/mupen64plus_next)

find_package(SDL3 REQUIRED CONFIG)
if(APPLE)
    find_package(OpenGL REQUIRED)
elseif(NOT WIN32)
    find_library(GLESV2_LIBRARY GLESv2 REQUIRED)
endif()

option(ROMM_BUILD_CORES "Build vendored libretro cores" ON)
if(APPLE)
    # macOS caps OpenGL at 4.1 Core (lacking GL_ARB_buffer_storage for Dolphin
    # and GL_ARB_shading_language_420pack for LRPS2); GameCube & PS2 use RomM
    # Container Streaming on macOS, matching Android.
    option(ROMM_BUILD_HEAVY_CORES "Build Dolphin and LRPS2 submodule cores" OFF)
else()
    option(ROMM_BUILD_HEAVY_CORES "Build Dolphin and LRPS2 submodule cores" ON)
endif()

set(ROMM_PLAYER_COMMON_SOURCES
    # Platform-neutral engine (compiled in; the engine tree carries no
    # platform headers of its own).
    ${ROMM_ENGINE_SRC}/core_library.cpp
    ${ROMM_ENGINE_SRC}/environment.cpp
    ${ROMM_ENGINE_SRC}/emulation_session.cpp
    ${ROMM_ENGINE_SRC}/n64_rom.cpp
    ${ROMM_ENGINE_SRC}/atomic_file_store.cpp
    ${ROMM_ENGINE_SRC}/log.cpp
    ${ROMM_ENGINE_SRC}/dynamic_library.cpp
    ${ROMM_ENGINE_SRC}/audio_sink.cpp
    ${ROMM_ENGINE_SRC}/video_sink.cpp
    ${ROMM_ENGINE_SRC}/hardware_context.cpp
    ${ROMM_ENGINE_SRC}/pixel_format.cpp
    # Desktop player: protocol/validation plus SDL3 platform adapters.
    ${ROMM_PLAYER_SRC}/protocol.cpp
    ${ROMM_PLAYER_SRC}/save_metadata.cpp
    ${ROMM_PLAYER_SRC}/validation.cpp
    ${ROMM_PLAYER_SRC}/sdl_log_sink.cpp
    ${ROMM_PLAYER_SRC}/sdl_dynamic_library.cpp
    ${ROMM_PLAYER_SRC}/sdl_audio_sink.cpp
    ${ROMM_PLAYER_SRC}/sdl_video_sink.cpp
    ${ROMM_PLAYER_SRC}/sdl_input.cpp
    ${ROMM_PLAYER_SRC}/binding_sidecar.cpp
    ${ROMM_PLAYER_SRC}/keyboard_binding_sidecar.cpp
    ${ROMM_PLAYER_SRC}/pause_overlay.cpp
    ${ROMM_PLAYER_SRC}/main.cpp
)
add_executable(rommulus_player
    ${ROMM_PLAYER_COMMON_SOURCES}
    ${ROMM_PLAYER_SRC}/sdl_hardware_context.cpp
)
# ${ROMM_REPO_ROOT}/third_party is required by protocol.cpp/validation.cpp
# (vendored header-only nlohmann/json, included as <nlohmann/json.hpp>).
target_include_directories(rommulus_player PRIVATE
    ${ROMM_ENGINE_INCLUDE}
    ${ROMM_ENGINE_SRC}
    ${ROMM_PLAYER_INCLUDE}
    ${ROMM_LIBRETRO_INCLUDE}
    ${ROMM_REPO_ROOT}/third_party
)
target_compile_definitions(rommulus_player PRIVATE
    ROMM_PAUSE_FONT_PATH="${MUPEN64_DIR}/mupen64plus-core/data/font.ttf"
    ROMM_CONTROLLER_ART_PATH="${ROMM_REPO_ROOT}/assets/controllers"
)
if(WIN32)
    target_sources(rommulus_player PRIVATE
        ${ROMM_REPO_ROOT}/packaging/windows/rommulus.rc
    )
    target_link_libraries(rommulus_player PRIVATE SDL3::SDL3 opengl32 psapi shell32)
    if(MINGW)
        # Keep the Windows player self-contained (no MSYS2 runtime DLLs required).
        # --whole-archive on static winpthread ensures GCC's implicit trailing -lpthread
        # does not pull in libwinpthread-1.dll dynamically.
        target_link_options(rommulus_player PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic
        )
    endif()
    if(NOT MSVC)
        target_compile_options(rommulus_player PRIVATE -Wall -Wextra)
    endif()

    # Native Windows GUI launcher (RomMulus.exe) with embedded multi-size .ico
    # and zero console window flash.
    add_executable(rommulus_launcher WIN32
        ${ROMM_REPO_ROOT}/packaging/windows/rommulus_launcher.cpp
        ${ROMM_REPO_ROOT}/packaging/windows/rommulus.rc
    )
    set_target_properties(rommulus_launcher PROPERTIES OUTPUT_NAME "RomMulus")
    target_link_libraries(rommulus_launcher PRIVATE shell32 user32)
    if(MINGW)
        target_link_options(rommulus_launcher PRIVATE
            -municode -static-libgcc -static-libstdc++
            -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic
        )
    endif()
    if(NOT MSVC)
        target_compile_options(rommulus_launcher PRIVATE -Wall -Wextra)
    endif()
elseif(APPLE)
    target_link_libraries(rommulus_player PRIVATE SDL3::SDL3 OpenGL::GL m dl pthread)
    target_compile_options(rommulus_player PRIVATE -Wall -Wextra)

    # Native macOS app bundle launcher (RomMulus.app/Contents/MacOS/RomMulus).
    add_executable(rommulus_launcher
        ${ROMM_REPO_ROOT}/packaging/macos/rommulus_launcher.cpp
    )
    set_target_properties(rommulus_launcher PROPERTIES OUTPUT_NAME "RomMulus")
    target_compile_options(rommulus_launcher PRIVATE -Wall -Wextra)

    add_library(rommulus_macos_gamepad SHARED
        ${ROMM_PLAYER_SRC}/macos_gamepad_bridge.mm
    )
    target_compile_options(rommulus_macos_gamepad PRIVATE -Wall -Wextra -fobjc-arc)
    target_link_libraries(rommulus_macos_gamepad PRIVATE
        "-framework Foundation"
        "-framework GameController"
    )
else()
    add_executable(rommulus_player_deck
        ${ROMM_PLAYER_COMMON_SOURCES}
        ${ROMM_PLAYER_SRC}/sdl_hardware_context_legacy.cpp
    )
    set_target_properties(rommulus_player_deck PROPERTIES
        OUTPUT_NAME "rommulus-player-deck"
    )
    target_include_directories(rommulus_player_deck PRIVATE
        ${ROMM_ENGINE_INCLUDE}
        ${ROMM_ENGINE_SRC}
        ${ROMM_PLAYER_INCLUDE}
        ${ROMM_LIBRETRO_INCLUDE}
        ${ROMM_REPO_ROOT}/third_party
    )
    target_compile_definitions(rommulus_player_deck PRIVATE
        ROMM_PAUSE_FONT_PATH="${MUPEN64_DIR}/mupen64plus-core/data/font.ttf"
        ROMM_CONTROLLER_ART_PATH="${ROMM_REPO_ROOT}/assets/controllers"
        ROMM_STEAM_DECK_PLAYER=1
        ROMM_FORCE_DEFAULT_FRAMEBUFFER=1
    )
    target_link_libraries(rommulus_player PRIVATE SDL3::SDL3 ${GLESV2_LIBRARY} m dl pthread)
    target_link_libraries(rommulus_player_deck PRIVATE SDL3::SDL3 m dl pthread)
    target_compile_options(rommulus_player PRIVATE -Wall -Wextra)
    target_compile_options(rommulus_player_deck PRIVATE -Wall -Wextra)
endif()

# Synthetic core the player loads (Phase 8): a minimal software-rendering
# Libretro core used for end-to-end player verification.
add_library(test_core SHARED
    ${ROMM_REPO_ROOT}/app/src/main/cpp/test_core/test_core.c
)
target_include_directories(test_core PRIVATE ${ROMM_LIBRETRO_INCLUDE})
if(WIN32)
    if(MINGW)
        target_link_options(test_core PRIVATE -static-libgcc)
    endif()
else()
    target_link_libraries(test_core PRIVATE m)
endif()
if(NOT MSVC)
    target_compile_options(test_core PRIVATE -Wall -Wextra)
endif()

function(romm_configure_windows_core target_name)
    if(WIN32 AND MINGW AND TARGET ${target_name})
        target_link_options(${target_name} PRIVATE
            -static-libgcc -static-libstdc++
            -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic
        )
    endif()
endfunction()

option(ROMM_BUILD_N64_CORE "Build Mupen64Plus-Next N64 core" ON)

if(ROMM_BUILD_CORES)
    # ---------------------------------------------------------------------------
    # Vendored libretro cores (Linux & Windows desktop builds).
    # ---------------------------------------------------------------------------
    include(${ROMM_NATIVE_ROOT}/cmake/cores/gambatte-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/fceumm-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/prosystem-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/handy-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/stella-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_wswan-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_ngp-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/snes9x-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mgba-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/beetle_pce_fast-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/genesis_plus_gx-linux.cmake)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/pcsx_rearmed-linux.cmake)
    foreach(_core_target
        gambatte_core fceumm_core prosystem_core handy_core
        stella_core mednafen_wswan_core mednafen_ngp_core
        snes9x_core mgba_core beetle_pce_fast_core
        genesis_plus_gx_core pcsx_rearmed_core
    )
        romm_configure_windows_core(${_core_target})
    endforeach()
    if(ROMM_BUILD_N64_CORE)
        include(${ROMM_NATIVE_ROOT}/cmake/cores/mupen64plus_next-linux.cmake)
        romm_configure_windows_core(mupen64plus_next_core)
    endif()
    if(ROMM_BUILD_HEAVY_CORES)
        include(${ROMM_NATIVE_ROOT}/cmake/cores/dolphin-linux.cmake)
        include(${ROMM_NATIVE_ROOT}/cmake/cores/lrps2-linux.cmake)
    endif()
endif()
