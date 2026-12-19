cmake_minimum_required(VERSION 3.22.1)
project(rommulus_ios_native LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MACOSX_RPATH ON)

get_filename_component(ROMM_IOS_NATIVE_ROOT ${CMAKE_CURRENT_LIST_DIR} ABSOLUTE)
get_filename_component(ROMM_REPO_ROOT ${ROMM_IOS_NATIVE_ROOT}/../.. ABSOLUTE)
set(ROMM_NATIVE_ROOT ${ROMM_REPO_ROOT}/native)
set(ROMM_ENGINE_SRC ${ROMM_NATIVE_ROOT}/engine/src)
set(ROMM_ENGINE_INCLUDE ${ROMM_NATIVE_ROOT}/engine/include)
set(ROMM_LIBRETRO_INCLUDE ${ROMM_REPO_ROOT}/third_party/libretro)

# Platform-neutral RomMulus C++17 libretro host engine compiled as a static library
# and linked directly into the RomMulus iOS app alongside RommLibretroBridge.mm.
add_library(romm_engine_ios STATIC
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
)
target_include_directories(romm_engine_ios PUBLIC
    ${ROMM_ENGINE_INCLUDE}
    ${ROMM_ENGINE_SRC}
    ${ROMM_LIBRETRO_INCLUDE}
)
target_compile_options(romm_engine_ios PRIVATE -Wall -Wextra -O2 -DNDEBUG)

# Path anchors consumed by native/cmake/cores/*-linux.cmake fragments.
set(GAMBATTE_DIR ${ROMM_REPO_ROOT}/third_party/cores/gambatte)
set(FCEUMM_DIR ${ROMM_REPO_ROOT}/third_party/cores/fceumm)
set(PROSYSTEM_DIR ${ROMM_REPO_ROOT}/third_party/cores/prosystem)
set(HANDY_DIR ${ROMM_REPO_ROOT}/third_party/cores/handy)
set(STELLA_DIR ${ROMM_REPO_ROOT}/third_party/cores/stella)
set(MEDNAFEN_WSWAN_DIR ${ROMM_REPO_ROOT}/third_party/cores/mednafen_wswan)
set(MEDNAFEN_NGP_DIR ${ROMM_REPO_ROOT}/third_party/cores/mednafen_ngp)
set(SNES9X_DIR ${ROMM_REPO_ROOT}/third_party/cores/snes9x)
set(MGBA_DIR ${ROMM_REPO_ROOT}/third_party/cores/mgba)
set(BEETLE_PCE_FAST_DIR ${ROMM_REPO_ROOT}/third_party/cores/beetle_pce_fast)
set(GENESIS_PLUS_GX_DIR ${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx)
set(PCSX_REARMED_DIR ${ROMM_REPO_ROOT}/third_party/cores/pcsx_rearmed)

option(ROMM_IOS_BUILD_CORES "Build vendored libretro cores as iOS frameworks" ON)
option(ROMM_IOS_BUILD_PSX "Build PCSX-ReARMed (disabled by default on iOS)" OFF)

if(ROMM_IOS_BUILD_CORES)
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

    set(ROMM_IOS_CORE_TARGETS
        gambatte_core
        fceumm_core
        prosystem_core
        handy_core
        stella_core
        mednafen_wswan_core
        mednafen_ngp_core
        snes9x_core
        mgba_core
        beetle_pce_fast_core
        genesis_plus_gx_core
    )

    if(ROMM_IOS_BUILD_PSX)
        include(${ROMM_NATIVE_ROOT}/cmake/cores/pcsx_rearmed-linux.cmake)
        # iOS has no physical CD-ROM drives (no IOKit/IOBSD.h); disable HAVE_CDROM
        # while retaining full .cue/.bin/.chd/.iso/.pbp disc image support.
        get_target_property(_pcsx_defs pcsx_rearmed_core COMPILE_DEFINITIONS)
        list(REMOVE_ITEM _pcsx_defs HAVE_CDROM)
        set_target_properties(pcsx_rearmed_core PROPERTIES COMPILE_DEFINITIONS "${_pcsx_defs}")

        get_target_property(_pcsx_srcs pcsx_rearmed_core SOURCES)
        list(FILTER _pcsx_srcs EXCLUDE REGEX "libretro-cdrom\\.c$|vfs_implementation_cdrom\\.c$")
        set_target_properties(pcsx_rearmed_core PROPERTIES SOURCES "${_pcsx_srcs}")

        list(APPEND ROMM_IOS_CORE_TARGETS pcsx_rearmed_core)
    endif()

    if(NOT DEFINED CORE_SUPPORTED_PLATFORM)
        set(CORE_SUPPORTED_PLATFORM "iPhoneOS")
    endif()
    # Package every core shared library as an Apple .framework bundle suitable for
    # embedding in RomMulus.app/Frameworks/ and dlopen() on signed iOS/tvOS devices.
    foreach(core_target IN LISTS ROMM_IOS_CORE_TARGETS)
        set(CORE_FRAMEWORK_NAME "${core_target}")
        string(REPLACE "_" "-" _core_id_slug "${core_target}")
        set(CORE_BUNDLE_ID "com.devduford.rommulus.core.${_core_id_slug}")
        set(CORE_PLIST_PATH "${CMAKE_CURRENT_BINARY_DIR}/plists/${core_target}-Info.plist")
        configure_file(
            "${ROMM_IOS_NATIVE_ROOT}/CoreFrameworkInfo.plist.in"
            "${CORE_PLIST_PATH}"
            @ONLY
        )
        set_target_properties(${core_target} PROPERTIES
            FRAMEWORK TRUE
            FRAMEWORK_VERSION A
            MACOSX_FRAMEWORK_IDENTIFIER "${CORE_BUNDLE_ID}"
            MACOSX_FRAMEWORK_INFO_PLIST "${CORE_PLIST_PATH}"
            INSTALL_NAME_DIR "@rpath"
            BUILD_WITH_INSTALL_RPATH TRUE
            OUTPUT_NAME "${core_target}"
            XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        )
    endforeach()
endif()
