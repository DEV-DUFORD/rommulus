cmake_minimum_required(VERSION 3.16)
project(RomMulus3DS LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(ROMM_LIBRETRO_INCLUDE "${ROMM_REPO_ROOT}/third_party/libretro")
set(ROMM_CORES_ARCHIVE "${CMAKE_CURRENT_LIST_DIR}/build/cores-3ds/libromm3ds_cores.a"
    CACHE FILEPATH "Prebuilt static archive of all localized 3DS libretro cores")
set(ROMM_AVC_ARCHIVE "${CMAKE_CURRENT_LIST_DIR}/build/bench-3ds/libavc.a"
    CACHE FILEPATH "Prebuilt static archive of OpenCORE AVC (pvavc) for Old 3DS/2DS streaming")
set(ROMM_AVC_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/build/bench-3ds/include"
    CACHE PATH "Header directory for OpenCORE AVC (vdec.h, log.h)")

# Assemble PICA200 stereoscopic 3D box art shader (box3d.v.pica -> box3d_shbin.h + box3d_shbin.o)
set(SHADER_SRC "${CMAKE_CURRENT_LIST_DIR}/shaders/box3d.v.pica")
set(SHADER_SHBIN "${CMAKE_CURRENT_BINARY_DIR}/box3d.shbin")
set(SHADER_HDR "${CMAKE_CURRENT_BINARY_DIR}/box3d_shbin.h")
set(SHADER_OBJ "${CMAKE_CURRENT_BINARY_DIR}/box3d_shbin.o")

add_custom_command(
    OUTPUT "${SHADER_SHBIN}"
    COMMAND "${DEVKITPRO}/tools/bin/picasso" -o "${SHADER_SHBIN}" "${SHADER_SRC}"
    DEPENDS "${SHADER_SRC}"
    COMMENT "Assembling PICA200 stereoscopic 3D shader: box3d.v.pica"
    VERBATIM
)

add_custom_command(
    OUTPUT "${SHADER_OBJ}" "${SHADER_HDR}"
    COMMAND "${DEVKITPRO}/tools/bin/bin2s" -a 4 -H "${SHADER_HDR}" "${SHADER_SHBIN}" > "${CMAKE_CURRENT_BINARY_DIR}/box3d_shbin.s"
    COMMAND "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-gcc" -x assembler-with-cpp -c "${CMAKE_CURRENT_BINARY_DIR}/box3d_shbin.s" -o "${SHADER_OBJ}"
    DEPENDS "${SHADER_SHBIN}"
    COMMENT "Embedding box3d.shbin into object file"
)

# Platform-neutral core library compiled for 3DS with libcurl + libarchive + zlib enabled!
add_library(romm3ds_core_arm STATIC
    core/src/romm_theme.cpp
    core/src/romm_url.cpp
    core/src/crypto_utils.cpp
    core/src/core_manifest.cpp
    core/src/romm_json.cpp
    core/src/romm_api.cpp
    core/src/http_client_curl.cpp
    core/src/storage.cpp
    core/src/rom_match.cpp
    core/src/save_sync.cpp
    core/src/archive_extract.cpp
    core/src/ncsd_to_cia.cpp
    core/src/qr_code.cpp
    core/src/streaming_protocol.cpp
    core/src/webrtc_protocol.cpp
)
target_include_directories(romm3ds_core_arm PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/core/include"
    "${ROMM_REPO_ROOT}/third_party"
    "${DEVKITPRO}/libctru/include"
    "${DEVKITPRO}/portlibs/3ds/include"
)
target_compile_definitions(romm3ds_core_arm PUBLIC
    ROMM3DS_HAS_LIBCURL
    ROMM3DS_HAS_LIBARCHIVE
    ROMM3DS_HAS_ZLIB
)
target_compile_options(romm3ds_core_arm PRIVATE -Os -Wall -Wextra -Wno-unused-parameter)
set_source_files_properties(
    core/src/webrtc_protocol.cpp
    core/src/crypto_utils.cpp
    core/src/archive_extract.cpp
    PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops"
)

# Main RomMulus 3DS ELF executable
add_executable(RomMulus
    source/main.cpp
    source/emu/static_cores.cpp
    source/emu/emu_session_3ds.cpp
    source/platform/platform_3ds.cpp
    source/stream/ws_client_3ds.cpp
    source/stream/webrtc_session_3ds.cpp
    source/stream/stream_session_3ds.cpp
    source/ui/texture_cache.cpp
    source/ui/box3d_renderer.cpp
    source/ui/romm_app.cpp
    source/ui/romm_app_render.cpp
    "${SHADER_OBJ}"
    "${SHADER_HDR}"
)

target_include_directories(RomMulus PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/source"
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${ROMM_LIBRETRO_INCLUDE}"
    "${ROMM_AVC_INCLUDE}"
    "${DEVKITPRO}/libctru/include"
    "${DEVKITPRO}/portlibs/3ds/include"
)

target_compile_options(RomMulus PRIVATE -Os -Wall -Wextra -Wno-unused-parameter)
set_source_files_properties(
    source/stream/stream_session_3ds.cpp
    source/stream/webrtc_session_3ds.cpp
    source/ui/texture_cache.cpp
    PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops"
)

# Link with citro2d, citro3d, libctru, curl+mbedtls, libpng, libjpeg-turbo, libarchive+lzma+bz2+z,
# and our 11 statically localized & prefixed libretro cores!
target_link_options(RomMulus PRIVATE
    "-Wl,--gc-sections"
)

target_link_libraries(RomMulus PRIVATE
    romm3ds_core_arm
    "${ROMM_CORES_ARCHIVE}"
    "${ROMM_AVC_ARCHIVE}"
    citro2d
    citro3d
    curl
    mbedtls
    mbedx509
    mbedcrypto
    archive
    zstd
    lz4
    lzma
    bz2
    png
    jpeg
    webpdecoder
    opus
    z
    ctru
    m
)
set(ROMM_APP_VERSION "0.5.2" CACHE STRING "RomMulus version string")
target_compile_definitions(romm3ds_core_arm PUBLIC ROMM3DS_APP_VERSION="${ROMM_APP_VERSION}")
target_compile_definitions(RomMulus PRIVATE ROMM3DS_HAS_WEBP=1 ROMM3DS_APP_VERSION="${ROMM_APP_VERSION}")

# Generate SMDH metadata & RomMulus.3dsx with bundled RomFS (cacert.pem)
set(ROMM_SMDH "${CMAKE_CURRENT_BINARY_DIR}/RomMulus.smdh")
ctr_generate_smdh(
    OUTPUT "${ROMM_SMDH}"
    NAME "RomMulus"
    DESCRIPTION "RomM client, 3DS/DS installer, Save Sync & Retro Emulator"
    AUTHOR "DEV-DUFORD"
    ICON "${CMAKE_CURRENT_LIST_DIR}/meta/icon.png"
)

ctr_create_3dsx(RomMulus
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/RomMulus.3dsx"
    SMDH "${ROMM_SMDH}"
    ROMFS "${CMAKE_CURRENT_LIST_DIR}/romfs"
)
