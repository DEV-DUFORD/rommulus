cmake_minimum_required(VERSION 3.16)
project(rommpsp_cores LANGUAGES C CXX ASM)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(ROMM_NATIVE_ROOT "${ROMM_REPO_ROOT}/native")
set(ROMM_LIBRETRO_INCLUDE "${ROMM_REPO_ROOT}/third_party/libretro")

if(NOT DEFINED PSPDEV)
    if(DEFINED ENV{PSPDEV})
        set(PSPDEV "$ENV{PSPDEV}")
    else()
        set(PSPDEV "$ENV{HOME}/pspdev")
    endif()
endif()

set(GAMBATTE_DIR "${ROMM_REPO_ROOT}/third_party/cores/gambatte")
set(FCEUMM_DIR "${ROMM_REPO_ROOT}/third_party/cores/fceumm")
set(SNES9X_DIR "${ROMM_REPO_ROOT}/third_party/cores/snes9x")
set(BEETLE_PCE_FAST_DIR "${ROMM_REPO_ROOT}/third_party/cores/beetle_pce_fast")
set(STELLA_DIR "${ROMM_REPO_ROOT}/third_party/cores/stella")
set(PROSYSTEM_DIR "${ROMM_REPO_ROOT}/third_party/cores/prosystem")
set(HANDY_DIR "${ROMM_REPO_ROOT}/third_party/cores/handy")
set(MEDNAFEN_NGP_DIR "${ROMM_REPO_ROOT}/third_party/cores/mednafen_ngp")
set(MEDNAFEN_WSWAN_DIR "${ROMM_REPO_ROOT}/third_party/cores/mednafen_wswan")

add_compile_options(-Os -DNDEBUG -G0 -Wno-error $<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types>)
add_compile_definitions(PSP __PSP__ HAVE_NO_LANGEXTRA)

function(add_library name type)
    if("${type}" STREQUAL "SHARED")
        _add_library(${name} OBJECT ${ARGN})
    else()
        _add_library(${name} ${type} ${ARGN})
    endif()
endfunction()

function(target_link_options target)
endfunction()

function(target_link_libraries target)
endfunction()

function(write_if_changed filepath content)
    set(_old "")
    if(EXISTS "${filepath}")
        file(READ "${filepath}" _old)
    endif()
    if(NOT _old STREQUAL "${content}")
        file(WRITE "${filepath}" "${content}")
    endif()
endfunction()

set(ROMMPSP_ENABLED_CORES "")

# 1. Gambatte (GB / GBC)
include(${ROMM_NATIVE_ROOT}/cmake/cores/gambatte-linux.cmake)
target_compile_options(gambatte_core PRIVATE -O3 -fomit-frame-pointer -ffast-math -fsingle-precision-constant)
list(APPEND ROMMPSP_ENABLED_CORES "gambatte:gambatte_core")

# 2. QuickNES (NES / Famicom — ultra-fast pure C, 60 FPS locked on PSP-1000!)
set(QNES_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/quicknes")
_add_library(quicknes_core OBJECT
    "${QNES_DIR}/libretro/libretro.c"
    "${QNES_DIR}/nes_emu/Blip_Buffer.c"
    "${QNES_DIR}/nes_emu/Effects_Buffer.c"
    "${QNES_DIR}/nes_emu/Multi_Buffer.c"
    "${QNES_DIR}/nes_emu/Nes_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Buffer.c"
    "${QNES_DIR}/nes_emu/Nes_Cart.c"
    "${QNES_DIR}/nes_emu/Nes_Core.c"
    "${QNES_DIR}/nes_emu/Nes_Cpu.c"
    "${QNES_DIR}/nes_emu/Nes_Cpu_Vt.c"
    "${QNES_DIR}/nes_emu/Nes_Emu.c"
    "${QNES_DIR}/nes_emu/Nes_Fds_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Fme7_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Mapper.c"
    "${QNES_DIR}/nes_emu/Nes_Mmc5_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Namco_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Ppu.c"
    "${QNES_DIR}/nes_emu/Nes_Ppu_Rendering.c"
    "${QNES_DIR}/nes_emu/Nes_State.c"
    "${QNES_DIR}/nes_emu/Nes_Vrc6_Apu.c"
    "${QNES_DIR}/nes_emu/Nes_Vrc7.c"
    "${QNES_DIR}/nes_emu/Nes_Vs.c"
    "${QNES_DIR}/nes_emu/Nes_Vt.c"
    "${QNES_DIR}/nes_emu/Nes_Vt369.c"
    "${QNES_DIR}/nes_emu/emu2413.c"
    "${QNES_DIR}/nes_emu/nes_ntsc.c"
    "${QNES_DIR}/nes_emu/nes_util.c"
)
target_include_directories(quicknes_core PRIVATE
    "${QNES_DIR}"
    "${QNES_DIR}/nes_emu"
    "${QNES_DIR}/libretro"
    "${QNES_DIR}/libretro/libretro-common/include"
    "${ROMM_LIBRETRO_INCLUDE}"
)
target_compile_definitions(quicknes_core PRIVATE __LIBRETRO__ FRONTEND_SUPPORTS_RGB565)
target_compile_options(quicknes_core PRIVATE -UPSP -O3 -fomit-frame-pointer -ffast-math -fsingle-precision-constant)
list(APPEND ROMMPSP_ENABLED_CORES "quicknes:quicknes_core")

# 3. Snes9x 2005 (SNES / SFC — pure C, lightweight ~4 MB RAM, 32 MB PSP-1000 safe!)
set(S9X05_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/snes9x2005")
_add_library(snes9x2005_core OBJECT
    "${S9X05_DIR}/source/c4.c" "${S9X05_DIR}/source/c4emu.c" "${S9X05_DIR}/source/cheats2.c"
    "${S9X05_DIR}/source/cheats.c" "${S9X05_DIR}/source/clip.c" "${S9X05_DIR}/source/cpu.c"
    "${S9X05_DIR}/source/cpuexec.c" "${S9X05_DIR}/source/cpuops.c" "${S9X05_DIR}/source/data.c"
    "${S9X05_DIR}/source/dma.c" "${S9X05_DIR}/source/dsp1.c" "${S9X05_DIR}/source/fxemu.c"
    "${S9X05_DIR}/source/fxinst.c" "${S9X05_DIR}/source/gfx.c" "${S9X05_DIR}/source/getset.c"
    "${S9X05_DIR}/source/globals.c" "${S9X05_DIR}/source/memmap.c" "${S9X05_DIR}/source/obc1.c"
    "${S9X05_DIR}/source/ppu.c" "${S9X05_DIR}/source/sa1.c" "${S9X05_DIR}/source/sa1cpu.c"
    "${S9X05_DIR}/source/sdd1.c" "${S9X05_DIR}/source/sdd1emu.c" "${S9X05_DIR}/source/seta010.c"
    "${S9X05_DIR}/source/seta011.c" "${S9X05_DIR}/source/seta018.c" "${S9X05_DIR}/source/seta.c"
    "${S9X05_DIR}/source/spc7110.c" "${S9X05_DIR}/source/spc7110dec.c" "${S9X05_DIR}/source/srtc.c"
    "${S9X05_DIR}/source/tile.c" "${S9X05_DIR}/source/apu.c" "${S9X05_DIR}/source/soundux.c"
    "${S9X05_DIR}/source/spc700.c" "${S9X05_DIR}/libretro.c"
)
target_include_directories(snes9x2005_core PRIVATE
    "${S9X05_DIR}"
    "${S9X05_DIR}/source"
    "${S9X05_DIR}/libretro-common/include"
    "${ROMM_LIBRETRO_INCLUDE}"
)
target_compile_definitions(snes9x2005_core PRIVATE
    __LIBRETRO__ LOAD_FROM_MEMORY INLINE=inline RIGHTSHIFT_IS_SAR FRONTEND_SUPPORTS_RGB565 ROMMPSP_FAST_SNES_AUDIO
)
target_compile_options(snes9x2005_core PRIVATE -UPSP -UHAVE_NO_LANGEXTRA -O3 -fomit-frame-pointer -ffast-math -fsingle-precision-constant -fno-strict-aliasing)
list(APPEND ROMMPSP_ENABLED_CORES "snes9x2005:snes9x2005_core")

# 4. Beetle PCE Fast (TG-16 / PC Engine)
include(${ROMM_NATIVE_ROOT}/cmake/cores/beetle_pce_fast-linux.cmake)
target_compile_options(beetle_pce_fast_core PRIVATE -O3 -fomit-frame-pointer -ffast-math)
list(APPEND ROMMPSP_ENABLED_CORES "beetle_pce_fast:beetle_pce_fast_core")

# 5. Stella (Atari 2600)
include(${ROMM_NATIVE_ROOT}/cmake/cores/stella-linux.cmake)
file(READ "${STELLA_DIR}/common/bspf.hxx" _stella_bspf_src)
string(REPLACE "using Int32  = int32_t;" "using Int32  = int;" _stella_bspf_src "${_stella_bspf_src}")
string(REPLACE "using uInt32 = uint32_t;" "using uInt32 = unsigned int;" _stella_bspf_src "${_stella_bspf_src}")
write_if_changed("${CMAKE_CURRENT_BINARY_DIR}/patched_stella/bspf.hxx" "${_stella_bspf_src}")
target_compile_options(stella_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_BINARY_DIR}/patched_stella/bspf.hxx>)
list(APPEND ROMMPSP_ENABLED_CORES "stella:stella_core")

# 6. ProSystem (Atari 7800)
include(${ROMM_NATIVE_ROOT}/cmake/cores/prosystem-linux.cmake)
list(APPEND ROMMPSP_ENABLED_CORES "prosystem:prosystem_core")

# 7. Handy (Atari Lynx)
include(${ROMM_NATIVE_ROOT}/cmake/cores/handy-linux.cmake)
list(APPEND ROMMPSP_ENABLED_CORES "handy:handy_core")

# 8. Beetle NeoPop (Neo Geo Pocket / Color)
include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_ngp-linux.cmake)
list(APPEND ROMMPSP_ENABLED_CORES "mednafen_ngp:mednafen_ngp_core")

# 9. Beetle WonderSwan (WonderSwan / Color)
include(${ROMM_NATIVE_ROOT}/cmake/cores/mednafen_wswan-linux.cmake)
list(APPEND ROMMPSP_ENABLED_CORES "mednafen_wswan:mednafen_wswan_core")

set(PSP_GCC     "${PSPDEV}/bin/psp-gcc")
set(PSP_GXX     "${PSPDEV}/bin/psp-g++")
set(PSP_FIXUP   "${PSPDEV}/bin/psp-fixup-imports")
set(PSP_PRXGEN  "${PSPDEV}/bin/psp-prxgen")
set(PSP_MKSFO   "${PSPDEV}/bin/mksfoex")
set(PSP_PACKPBP "${PSPDEV}/bin/pack-pbp")
set(PSPSDK      "${PSPDEV}/psp/sdk")
set(PSP_ROOT    "${CMAKE_CURRENT_LIST_DIR}/..")

# Shared lightweight RomMulus core runner objects (compiled once for all 9 core EBOOTs)
_add_library(rommpsp_runner_objs OBJECT
    "${PSP_ROOT}/source/emu/emu_session_psp.cpp"
    "${PSP_ROOT}/source/ui/gu_graphics.cpp"
    "${PSP_ROOT}/source/ui/controls_menu.cpp"
    "${PSP_ROOT}/source/platform/psp_launcher.cpp"
    "${PSP_ROOT}/core/src/romm_theme.cpp"
    "${PSP_ROOT}/core/src/crypto_utils.cpp"
    "${PSP_ROOT}/core/src/storage.cpp"
    "${PSP_ROOT}/core/src/controls.cpp"
    "${PSP_ROOT}/core/src/emulator_registry.cpp"
    "${PSP_ROOT}/core/src/psp_formats.cpp"
)
target_include_directories(rommpsp_runner_objs PRIVATE
    "${PSP_ROOT}/core/include"
    "${PSP_ROOT}/source"
    "${ROMM_REPO_ROOT}/third_party"
    "${ROMM_LIBRETRO_INCLUDE}"
)
target_compile_definitions(rommpsp_runner_objs PRIVATE
    JSON_NOEXCEPTION ROMMPSP_HAS_ZLIB ROMMPSP_APP_VERSION="0.5.2"
)
target_compile_options(rommpsp_runner_objs PRIVATE -std=c++17 -Os -fno-exceptions -fno-rtti)

set(ALL_CORE_PBPS "")
foreach(entry IN LISTS ROMMPSP_ENABLED_CORES)
    string(REPLACE ":" ";" parts "${entry}")
    list(GET parts 0 core_prefix)
    list(GET parts 1 core_target)

    set(main_obj "${CMAKE_CURRENT_BINARY_DIR}/pbp/${core_prefix}_main.o")
    set(out_elf  "${CMAKE_CURRENT_BINARY_DIR}/pbp/${core_prefix}.elf")
    set(out_prx  "${CMAKE_CURRENT_BINARY_DIR}/pbp/${core_prefix}.prx")
    set(out_sfo  "${CMAKE_CURRENT_BINARY_DIR}/pbp/${core_prefix}.SFO")
    set(out_pbp  "${CMAKE_CURRENT_BINARY_DIR}/pbp/${core_prefix}.pbp")

    add_custom_command(
        OUTPUT "${main_obj}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/pbp"
        COMMAND "${PSP_GXX}" -G0 -std=c++17 -Os -fno-exceptions -fno-rtti
            -D__PSP__ -DPSP -D_PSP_FW_VERSION=660 -DJSON_NOEXCEPTION
            "-DROMMPSP_CORE_NAME=\"${core_prefix}\""
            "-I${PSP_ROOT}/core/include"
            "-I${PSP_ROOT}/source"
            "-I${ROMM_REPO_ROOT}/third_party"
            "-I${ROMM_LIBRETRO_INCLUDE}"
            "-I${PSPDEV}/psp/include"
            "-I${PSPSDK}/include"
            -c "${CMAKE_CURRENT_LIST_DIR}/core_eboot_main.cpp"
            -o "${main_obj}"
        DEPENDS "${CMAKE_CURRENT_LIST_DIR}/core_eboot_main.cpp"
        COMMENT "Compiling EBOOT entry for PSP core: ${core_prefix}"
        VERBATIM
    )

    add_custom_command(
        OUTPUT "${out_pbp}"
        COMMAND "${PSP_GCC}" -G0 "-L${PSPDEV}/psp/lib" "-L${PSPSDK}/lib"
            "-specs=${PSPSDK}/lib/prxspecs" "-Wl,-q,-T${PSPSDK}/lib/linkfile.prx" -Wl,-zmax-page-size=128
            -o "${out_elf}"
            "${main_obj}"
            $<TARGET_OBJECTS:rommpsp_runner_objs>
            $<TARGET_OBJECTS:${core_target}>
            "${PSPSDK}/lib/prxexports.o"
            -Wl,--start-group -lz -lstdc++ -lm -Wl,--end-group
            -lpspgum -lpspgu -lpspaudio -lpsppower -lpspctrl -lpspdisplay -lpspge -lpspsystemctrl_user -lpspdebug
        COMMAND "${PSP_FIXUP}" "${out_elf}"
        COMMAND "${PSP_PRXGEN}" "${out_elf}" "${out_prx}"
        COMMAND "${PSP_MKSFO}" -d MEMSIZE=1 "RomMulus ${core_prefix}" "${out_sfo}"
        COMMAND "${PSP_PACKPBP}" "${out_pbp}" "${out_sfo}" NULL NULL NULL NULL NULL "${out_prx}" NULL
        DEPENDS "${main_obj}" rommpsp_runner_objs $<TARGET_OBJECTS:rommpsp_runner_objs> ${core_target} $<TARGET_OBJECTS:${core_target}>
        COMMENT "Packaging standalone PSP core EBOOT: ${core_prefix}.pbp"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
    list(APPEND ALL_CORE_PBPS "${out_pbp}")
endforeach()

add_custom_target(rommpsp_cores_bundle ALL DEPENDS ${ALL_CORE_PBPS})
