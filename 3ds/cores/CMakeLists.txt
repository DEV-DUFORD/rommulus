cmake_minimum_required(VERSION 3.16)
project(romm3ds_cores LANGUAGES C CXX ASM)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(ROMM_NATIVE_ROOT "${ROMM_REPO_ROOT}/native")
set(ROMM_LIBRETRO_INCLUDE "${ROMM_REPO_ROOT}/third_party/libretro")

# Path anchors expected by native/cmake/cores/*-linux.cmake
set(GAMBATTE_DIR "${ROMM_REPO_ROOT}/third_party/cores/gambatte")
set(FCEUMM_DIR "${ROMM_REPO_ROOT}/third_party/cores/fceumm")
set(PROSYSTEM_DIR "${ROMM_REPO_ROOT}/third_party/cores/prosystem")
set(HANDY_DIR "${ROMM_REPO_ROOT}/third_party/cores/handy")
set(STELLA_DIR "${ROMM_REPO_ROOT}/third_party/cores/stella")
set(MEDNAFEN_WSWAN_DIR "${ROMM_REPO_ROOT}/third_party/cores/mednafen_wswan")
set(MEDNAFEN_NGP_DIR "${ROMM_REPO_ROOT}/third_party/cores/mednafen_ngp")
set(SNES9X_DIR "${ROMM_REPO_ROOT}/third_party/cores/snes9x")
set(SNES9X2002_DIR "${ROMM_REPO_ROOT}/third_party/cores/snes9x2002")
set(MGBA_DIR "${ROMM_REPO_ROOT}/third_party/cores/mgba")
set(GPSP_DIR "${ROMM_REPO_ROOT}/third_party/cores/gpsp")
set(BEETLE_PCE_FAST_DIR "${ROMM_REPO_ROOT}/third_party/cores/beetle_pce_fast")
set(GENESIS_PLUS_GX_DIR "${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx")

# Compile flags suited to ARM11 3DS (compact code, hardware VFPv2, no POSIX dlopen/pthreads)
add_compile_options(-Os -DNDEBUG -Wno-error $<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types>)
add_compile_definitions(_3DS __3DS__ ARM11 HAVE_NO_LANGEXTRA)

# Intercept add_library(... SHARED ...) from *-linux.cmake to produce OBJECT libraries
# so each core can be localized & symbol-prefixed into a single static 3DS binary.
function(add_library name type)
    if("${type}" STREQUAL "SHARED")
        _add_library(${name} OBJECT ${ARGN})
    else()
        _add_library(${name} ${type} ${ARGN})
    endif()
endfunction()

function(target_link_options target)
    # No-op for OBJECT targets
endfunction()

function(target_link_libraries target)
    # No-op for OBJECT targets
endfunction()

# Helper: write file only when contents differ so Ninja skips unnecessary rebuilds
function(write_if_changed filepath content)
    set(_old "")
    if(EXISTS "${filepath}")
        file(READ "${filepath}" _old)
    endif()
    if(NOT _old STREQUAL "${content}")
        file(WRITE "${filepath}" "${content}")
    endif()
endfunction()

# Include selected vendored cores
option(ROMM3DS_CORE_GAMBATTE "Build Gambatte (GB/GBC)" ON)
option(ROMM3DS_CORE_FCEUMM "Build FCEUmm (NES)" ON)
option(ROMM3DS_CORE_MGBA "Build mGBA (GBA for New 3DS)" ON)
option(ROMM3DS_CORE_GPSP "Build gpSP ARM11 JIT (60 FPS GBA for Old 3DS/2DS)" ON)
option(ROMM3DS_CORE_SNES9X "Build Snes9x (SNES for New 3DS)" ON)
option(ROMM3DS_CORE_SNES9X2002 "Build Snes9x 2002 ARM-optimized (60 FPS SNES for Old 3DS/2DS)" ON)
option(ROMM3DS_CORE_GENESIS "Build Genesis Plus GX (Genesis/SMS/GG/SegaCD)" ON)
option(ROMM3DS_CORE_PCE "Build Beetle PCE Fast (TG16/PCE)" ON)
option(ROMM3DS_CORE_STELLA "Build Stella (Atari 2600)" ON)
option(ROMM3DS_CORE_PROSYSTEM "Build ProSystem (Atari 7800)" ON)
option(ROMM3DS_CORE_HANDY "Build Handy (Atari Lynx)" ON)
option(ROMM3DS_CORE_NGP "Build Beetle NeoPop (NGP/NGPC)" ON)
option(ROMM3DS_CORE_WSWAN "Build Beetle WonderSwan" ON)

set(ROMM3DS_ENABLED_CORES "")

if(ROMM3DS_CORE_GAMBATTE)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/gambatte-linux.cmake)
    target_compile_options(gambatte_core PRIVATE -O3)
    list(APPEND ROMM3DS_ENABLED_CORES "gambatte:gambatte_core")
endif()
if(ROMM3DS_CORE_FCEUMM)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/fceumm-linux.cmake)
    get_target_property(_fceumm_defs fceumm_core COMPILE_DEFINITIONS)
    list(REMOVE_ITEM _fceumm_defs FRONTEND_SUPPORTS_RGB888)
    list(APPEND _fceumm_defs FRONTEND_SUPPORTS_RGB565)
    set_target_properties(fceumm_core PROPERTIES COMPILE_DEFINITIONS "${_fceumm_defs}")
    target_compile_options(fceumm_core PRIVATE -O3)
    list(APPEND ROMM3DS_ENABLED_CORES "fceumm:fceumm_core")
endif()
if(ROMM3DS_CORE_MGBA)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mgba-linux.cmake)
    target_compile_definitions(mgba_core PRIVATE DISABLE_THREADING MINIMAL_CORE=2)
    target_compile_options(mgba_core PRIVATE -O3 -funroll-loops -fomit-frame-pointer -fno-math-errno)
    # On 3DS (like Wii), VFile ROM mappings already live in writable heap memory; skip _pristineCow's
    # redundant 32 MB GBA_SIZE_ROM0 clone on HW_GPIO (Pokemon RTC) games so 64 MB Old 3DS/2DS never OOMs!
    file(READ "${MGBA_DIR}/src/gba/memory.c" _mgba_mem_src)
    string(REPLACE
        "#if !defined(FIXED_ROM_BUFFER) && !defined(__wii__)"
        "#if !defined(FIXED_ROM_BUFFER) && !defined(__wii__) && !defined(_3DS)"
        _mgba_mem_src "${_mgba_mem_src}")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/patched_mgba")
    write_if_changed("${CMAKE_CURRENT_BINARY_DIR}/patched_mgba/memory.c" "${_mgba_mem_src}")
    get_target_property(_mgba_srcs mgba_core SOURCES)
    list(TRANSFORM _mgba_srcs REPLACE "^${MGBA_DIR}/src/gba/memory\\.c$" "${CMAKE_CURRENT_BINARY_DIR}/patched_mgba/memory.c")
    set_target_properties(mgba_core PROPERTIES SOURCES "${_mgba_srcs}")
    list(APPEND ROMM3DS_ENABLED_CORES "mgba:mgba_core")
endif()
if(ROMM3DS_CORE_GPSP)
    set(GPSP_LR_COMM "${GPSP_DIR}/libretro/libretro-common")
    _add_library(gpsp_core OBJECT
        "${GPSP_DIR}/bios_data.S"
        "${GPSP_DIR}/arm/arm_stub.S"
        "${GPSP_DIR}/3ds/3ds_cache_utils.S"
        "${GPSP_DIR}/3ds/3ds_utils.c"
        "${GPSP_DIR}/video.cc"
        "${GPSP_DIR}/cpu.cc"
        "${GPSP_DIR}/cpu_threaded.c"
        "${GPSP_DIR}/main.c"
        "${GPSP_DIR}/gba_memory.c"
        "${GPSP_DIR}/savestate.c"
        "${GPSP_DIR}/input.c"
        "${GPSP_DIR}/sound.c"
        "${GPSP_DIR}/cheats.c"
        "${GPSP_DIR}/memmap.c"
        "${GPSP_DIR}/serial.c"
        "${GPSP_DIR}/gbp.c"
        "${GPSP_DIR}/rfu.c"
        "${GPSP_DIR}/serial_proto.c"
        "${GPSP_DIR}/libretro/libretro.c"
        "${GPSP_DIR}/gba_cc_lut.c"
        "${GPSP_LR_COMM}/compat/compat_posix_string.c"
        "${GPSP_LR_COMM}/compat/compat_strl.c"
        "${GPSP_LR_COMM}/compat/fopen_utf8.c"
        "${GPSP_LR_COMM}/encodings/encoding_utf.c"
        "${GPSP_LR_COMM}/file/file_path.c"
        "${GPSP_LR_COMM}/file/file_path_io.c"
        "${GPSP_LR_COMM}/streams/file_stream.c"
        "${GPSP_LR_COMM}/string/stdstring.c"
        "${GPSP_LR_COMM}/time/rtime.c"
        "${GPSP_LR_COMM}/vfs/vfs_implementation.c"
    )
    target_include_directories(gpsp_core PRIVATE
        "${GPSP_DIR}/libretro"
        "${GPSP_LR_COMM}/include"
        "${GPSP_DIR}"
        "${DEVKITPRO}/libctru/include"
    )
    target_compile_definitions(gpsp_core PRIVATE
        ARM11
        _3DS
        HAVE_STRINGS_H
        HAVE_STDINT_H
        HAVE_INTTYPES_H
        __LIBRETRO__
        INLINE=inline
        HAVE_DYNAREC
        ARM_ARCH
        SMALL_TRANSLATION_CACHE
        FRONTEND_SUPPORTS_RGB565
    )
    target_compile_options(gpsp_core PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-O3 -mword-relocations -fomit-frame-pointer -ffast-math -Wno-unused-variable -Wno-unused-label>
        $<$<COMPILE_LANGUAGE:CXX>:-O3 -mword-relocations -fomit-frame-pointer -ffast-math -fno-rtti -fno-exceptions -std=c++11>
        $<$<COMPILE_LANGUAGE:ASM>:-O3 -Wa,-I${GPSP_DIR}>
    )
    list(APPEND ROMM3DS_ENABLED_CORES "gpsp:gpsp_core")
endif()
if(ROMM3DS_CORE_SNES9X)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/snes9x-linux.cmake)
    target_compile_definitions(snes9x_core PRIVATE HAVE_STDINT_H)
    target_compile_options(snes9x_core PRIVATE -O3 -funroll-loops -fomit-frame-pointer -fno-math-errno)
    # On arm-none-eabi newlib, uint32_t is unsigned long (still 32-bit) whereas
    # Snes9x's XPSdecode declared `unsigned &addr`. Generate a 1-line patched copy
    # in the build directory so third_party/ stays untouched.
    file(READ "${SNES9X_DIR}/core/memmap.cpp" _snes9x_memmap_src)
    string(REPLACE
        "static uint32 XPSdecode (const uint8 *data, unsigned &addr, unsigned size)"
        "static uint32 XPSdecode (const uint8 *data, uint32 &addr, unsigned size)"
        _snes9x_memmap_src
        "${_snes9x_memmap_src}"
    )
    set(_snes9x_memmap_patched "${CMAKE_CURRENT_BINARY_DIR}/patched/snes9x_memmap.cpp")
    write_if_changed("${_snes9x_memmap_patched}" "${_snes9x_memmap_src}")
    file(READ "${SNES9X_DIR}/libretro/libretro.cpp" _snes9x_lr_src)
    string(REPLACE "bool S9xPollButton(unsigned int, bool*)" "bool S9xPollButton(uint32, bool*)" _snes9x_lr_src "${_snes9x_lr_src}")
    string(REPLACE "bool S9xPollAxis(unsigned int, short*)" "bool S9xPollAxis(uint32, short*)" _snes9x_lr_src "${_snes9x_lr_src}")
    string(REPLACE "bool S9xPollPointer(unsigned int, short*, short*)" "bool S9xPollPointer(uint32, short*, short*)" _snes9x_lr_src "${_snes9x_lr_src}")
    set(_snes9x_lr_patched "${CMAKE_CURRENT_BINARY_DIR}/patched/snes9x_libretro.cpp")
    write_if_changed("${_snes9x_lr_patched}" "${_snes9x_lr_src}")
    get_target_property(_snes9x_srcs snes9x_core SOURCES)
    list(REMOVE_ITEM _snes9x_srcs "${SNES9X_DIR}/core/memmap.cpp" "${SNES9X_DIR}/libretro/libretro.cpp")
    list(APPEND _snes9x_srcs "${_snes9x_memmap_patched}" "${_snes9x_lr_patched}")
    set_target_properties(snes9x_core PROPERTIES SOURCES "${_snes9x_srcs}")
    list(APPEND ROMM3DS_ENABLED_CORES "snes9x:snes9x_core")
endif()
if(ROMM3DS_CORE_SNES9X2002)
    set(S9X02_SRC "${SNES9X2002_DIR}/src")
    set(S9X02_LR  "${SNES9X2002_DIR}/libretro")
    _add_library(snes9x2002_core OBJECT
        "${S9X02_SRC}/apu.c"
        "${S9X02_SRC}/apuaux.c"
        "${S9X02_SRC}/c4.c"
        "${S9X02_SRC}/c4emu.c"
        "${S9X02_SRC}/cheats.c"
        "${S9X02_SRC}/cheats2.c"
        "${S9X02_SRC}/clip.c"
        "${S9X02_SRC}/data.c"
        "${S9X02_SRC}/dsp1.c"
        "${S9X02_SRC}/fxemu.c"
        "${S9X02_SRC}/fxinst.c"
        "${S9X02_SRC}/globals.c"
        "${S9X02_SRC}/dma.c"
        "${S9X02_SRC}/memmap.c"
        "${S9X02_SRC}/cpu.c"
        "${S9X02_SRC}/cpuexec.c"
        "${S9X02_SRC}/cpuops.c"
        "${S9X02_SRC}/sa1.c"
        "${S9X02_SRC}/sa1cpu.c"
        "${S9X02_SRC}/sdd1.c"
        "${S9X02_SRC}/sdd1emu.c"
        "${S9X02_SRC}/snapshot.c"
        "${S9X02_SRC}/soundux.c"
        "${S9X02_SRC}/spc700.c"
        "${S9X02_SRC}/srtc.c"
        "${S9X02_SRC}/ppu.c"
        "${S9X02_SRC}/rops.c"
        "${S9X02_SRC}/mode7new.c"
        "${S9X02_SRC}/mode7.c"
        "${S9X02_SRC}/mode7add.c"
        "${S9X02_SRC}/mode7add1_2.c"
        "${S9X02_SRC}/mode7sub.c"
        "${S9X02_SRC}/mode7sub1_2.c"
        "${S9X02_SRC}/mode7prio.c"
        "${S9X02_SRC}/mode7addprio.c"
        "${S9X02_SRC}/mode7add1_2prio.c"
        "${S9X02_SRC}/mode7subprio.c"
        "${S9X02_SRC}/mode7sub1_2prio.c"
        "${S9X02_SRC}/gfx16.c"
        "${S9X02_SRC}/tile16.c"
        "${S9X02_SRC}/tile16add.c"
        "${S9X02_SRC}/tile16add1_2.c"
        "${S9X02_SRC}/tile16fadd1_2.c"
        "${S9X02_SRC}/tile16sub.c"
        "${S9X02_SRC}/tile16sub1_2.c"
        "${S9X02_SRC}/tile16fsub1_2.c"
        "${S9X02_LR}/libretro.c"
        "${S9X02_LR}/libretro-common/streams/memory_stream.c"
    )
    target_include_directories(snes9x2002_core PRIVATE
        "${SNES9X2002_DIR}"
        "${S9X02_LR}"
        "${S9X02_LR}/libretro-common/include"
        "${S9X02_SRC}"
    )
    target_compile_definitions(snes9x2002_core PRIVATE
        ARM11
        _3DS
        ARM_ASM
        RIGHTSHIFT_IS_SAR
        HAVE_STRINGS_H
        HAVE_STDINT_H
        HAVE_INTTYPES_H
        __LIBRETRO__
        USE_SA1
    )
    target_compile_options(snes9x2002_core PRIVATE
        -O3 -fomit-frame-pointer -ffast-math -fno-strict-aliasing -fsigned-char -mword-relocations -Wno-unused-parameter -Wno-parentheses
    )
    list(APPEND ROMM3DS_ENABLED_CORES "snes9x2002:snes9x2002_core")
endif()
if(ROMM3DS_CORE_GENESIS)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/genesis_plus_gx-linux.cmake)
    get_target_property(_gen_defs genesis_plus_gx_core COMPILE_DEFINITIONS)
    list(REMOVE_ITEM _gen_defs "INLINE=inline")
    list(APPEND _gen_defs "INLINE=static inline" "USE_DYNAMIC_ALLOC")
    set_target_properties(genesis_plus_gx_core PROPERTIES COMPILE_DEFINITIONS "${_gen_defs}")
    # Patch libchdr headers (which write `static INLINE`) into build dir so INLINE=static inline works cleanly everywhere
    foreach(_hdr coretypes.h cdrom.h)
        file(READ "${GENESIS_PLUS_GX_DIR}/libretro/deps/libchdr/include/libchdr/${_hdr}" _hdr_src)
        string(REPLACE "static INLINE" "static inline" _hdr_src "${_hdr_src}")
        write_if_changed("${CMAKE_CURRENT_BINARY_DIR}/patched_gen/libchdr/${_hdr}" "${_hdr_src}")
    endforeach()
    target_include_directories(genesis_plus_gx_core BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/patched_gen")
    list(APPEND ROMM3DS_ENABLED_CORES "genesis_plus_gx:genesis_plus_gx_core")
endif()
if(ROMM3DS_CORE_PCE)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/beetle_pce_fast-linux.cmake)
    target_compile_options(beetle_pce_fast_core PRIVATE -O3 -fomit-frame-pointer -ffast-math)
    list(APPEND ROMM3DS_ENABLED_CORES "beetle_pce_fast:beetle_pce_fast_core")
endif()
if(ROMM3DS_CORE_STELLA)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/stella-linux.cmake)
    file(READ "${STELLA_DIR}/common/bspf.hxx" _stella_bspf_src)
    string(REPLACE "using Int32  = int32_t;" "using Int32  = int;" _stella_bspf_src "${_stella_bspf_src}")
    string(REPLACE "using uInt32 = uint32_t;" "using uInt32 = unsigned int;" _stella_bspf_src "${_stella_bspf_src}")
    write_if_changed("${CMAKE_CURRENT_BINARY_DIR}/patched_stella/bspf.hxx" "${_stella_bspf_src}")
    target_compile_options(stella_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_BINARY_DIR}/patched_stella/bspf.hxx>)
    list(APPEND ROMM3DS_ENABLED_CORES "stella:stella_core")
endif()
if(ROMM3DS_CORE_PROSYSTEM)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/prosystem-linux.cmake)
    list(APPEND ROMM3DS_ENABLED_CORES "prosystem:prosystem_core")
endif()
if(ROMM3DS_CORE_HANDY)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/handy-linux.cmake)
    list(APPEND ROMM3DS_ENABLED_CORES "handy:handy_core")
endif()
if(ROMM3DS_CORE_NGP)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_ngp-linux.cmake)
    list(APPEND ROMM3DS_ENABLED_CORES "mednafen_ngp:mednafen_ngp_core")
endif()
if(ROMM3DS_CORE_WSWAN)
    include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_wswan-linux.cmake)
    list(APPEND ROMM3DS_ENABLED_CORES "mednafen_wswan:mednafen_wswan_core")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(DKP_ARM_LD "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-ld")
set(DKP_ARM_OBJCOPY "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-objcopy")
set(DKP_ARM_AR "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-ar")

set(ALL_PREFIXED_OBJS "")
foreach(entry IN LISTS ROMM3DS_ENABLED_CORES)
    string(REPLACE ":" ";" parts "${entry}")
    list(GET parts 0 core_prefix)
    list(GET parts 1 core_target)

    set(out_obj "${CMAKE_CURRENT_BINARY_DIR}/prefixed/${core_prefix}_3ds.o")
    add_custom_command(
        OUTPUT "${out_obj}"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_LIST_DIR}/../scripts/localize_core.py"
            "${DKP_ARM_LD}"
            "${DKP_ARM_OBJCOPY}"
            "${core_prefix}"
            "${CMAKE_CURRENT_LIST_DIR}/retro_symbols.txt"
            "${out_obj}"
            $<TARGET_OBJECTS:${core_target}>
        DEPENDS ${core_target} $<TARGET_OBJECTS:${core_target}> "${CMAKE_CURRENT_LIST_DIR}/retro_symbols.txt" "${CMAKE_CURRENT_LIST_DIR}/../scripts/localize_core.py"
        COMMENT "Localizing & prefixing 3DS libretro core: ${core_prefix}"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
    list(APPEND ALL_PREFIXED_OBJS "${out_obj}")
endforeach()

set(CORES_ARCHIVE "${CMAKE_CURRENT_BINARY_DIR}/libromm3ds_cores.a")
add_custom_command(
    OUTPUT "${CORES_ARCHIVE}"
    COMMAND ${CMAKE_COMMAND} -E rm -f "${CORES_ARCHIVE}"
    COMMAND "${DKP_ARM_AR}" rcs "${CORES_ARCHIVE}" ${ALL_PREFIXED_OBJS}
    DEPENDS ${ALL_PREFIXED_OBJS}
    COMMENT "Archiving all statically linked 3DS libretro cores -> libromm3ds_cores.a"
    VERBATIM
)

add_custom_target(romm3ds_cores_bundle ALL DEPENDS "${CORES_ARCHIVE}")
