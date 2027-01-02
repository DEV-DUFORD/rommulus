cmake_minimum_required(VERSION 3.16)
project(rommpsp_core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

find_package(ZLIB REQUIRED)
add_subdirectory(pops EXCLUDE_FROM_ALL)

add_library(rommpsp_7z STATIC
    third_party/lzma/7zAlloc.c
    third_party/lzma/7zArcIn.c
    third_party/lzma/7zBuf.c
    third_party/lzma/7zCrc.c
    third_party/lzma/7zCrcOpt.c
    third_party/lzma/7zDec.c
    third_party/lzma/7zStream.c
    third_party/lzma/Bcj2.c
    third_party/lzma/Bra.c
    third_party/lzma/Bra86.c
    third_party/lzma/CpuArch.c
    third_party/lzma/Delta.c
    third_party/lzma/Lzma2Dec.c
    third_party/lzma/LzmaDec.c
)
target_include_directories(rommpsp_7z PUBLIC "${CMAKE_CURRENT_LIST_DIR}/third_party/lzma")
target_compile_definitions(rommpsp_7z PUBLIC _7ZIP_ST)
target_compile_options(rommpsp_7z PRIVATE -O2 -Wno-unused-parameter -Wno-sign-compare)

set(LIBCHDR_DIR "${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx/libretro/deps/libchdr")
set(LIBCHDR_LZMA_DIR "${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx/libretro/deps/lzma-19.00")
set(LIBCHDR_LZMA_INC "${LIBCHDR_LZMA_DIR}/include")
set(LIBCHDR_ZSTD_DIR "${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx/libretro/deps/zstd/lib")
set(LIBCHDR_LR_COMMON "${ROMM_REPO_ROOT}/third_party/cores/genesis_plus_gx/libretro/libretro-common/include")

add_library(rommpsp_chdr STATIC
    "${LIBCHDR_DIR}/src/libchdr_bitstream.c"
    "${LIBCHDR_DIR}/src/libchdr_cdrom.c"
    "${LIBCHDR_DIR}/src/libchdr_chd.c"
    "${LIBCHDR_DIR}/src/libchdr_flac.c"
    "${LIBCHDR_DIR}/src/libchdr_huffman.c"
    "${LIBCHDR_LZMA_DIR}/src/LzFind.c"
    "${LIBCHDR_LZMA_DIR}/src/LzmaEnc.c"
    "${LIBCHDR_ZSTD_DIR}/common/entropy_common.c"
    "${LIBCHDR_ZSTD_DIR}/common/error_private.c"
    "${LIBCHDR_ZSTD_DIR}/common/fse_decompress.c"
    "${LIBCHDR_ZSTD_DIR}/common/zstd_common.c"
    "${LIBCHDR_ZSTD_DIR}/common/xxhash.c"
    "${LIBCHDR_ZSTD_DIR}/decompress/huf_decompress.c"
    "${LIBCHDR_ZSTD_DIR}/decompress/zstd_ddict.c"
    "${LIBCHDR_ZSTD_DIR}/decompress/zstd_decompress.c"
    "${LIBCHDR_ZSTD_DIR}/decompress/zstd_decompress_block.c"
)
target_include_directories(rommpsp_chdr PUBLIC "${LIBCHDR_DIR}/include")
target_include_directories(rommpsp_chdr PRIVATE "${LIBCHDR_LZMA_INC}" "${LIBCHDR_ZSTD_DIR}" "${LIBCHDR_LR_COMMON}" "${CMAKE_CURRENT_LIST_DIR}/third_party/lzma")
target_compile_definitions(rommpsp_chdr PRIVATE _7ZIP_ST ZSTD_DISABLE_ASM)
target_compile_options(rommpsp_chdr PRIVATE -O2 -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function -Wno-unused-variable)
target_link_libraries(rommpsp_chdr PUBLIC ZLIB::ZLIB rommpsp_7z)

add_library(rommpsp_core STATIC
    src/romm_theme.cpp
    src/romm_url.cpp
    src/crypto_utils.cpp
    src/psp_formats.cpp
    src/psx_popstation.cpp
    src/pops_artwork.cpp
    src/streaming_protocol.cpp
    src/webrtc_protocol.cpp
    src/emulator_registry.cpp
    src/romm_json.cpp
    src/romm_api.cpp
    src/http_client_curl.cpp
    src/storage.cpp
    src/controls.cpp
    src/rom_match.cpp
    src/save_sync.cpp
    src/lzma_paged_dec.cpp
    src/archive_extract.cpp
    src/qr_code.cpp
)

target_include_directories(rommpsp_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${CMAKE_CURRENT_LIST_DIR}/third_party/lzma"
    "${ROMM_REPO_ROOT}/third_party"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/pops"
)

set(ROMM_APP_VERSION "0.5.2" CACHE STRING "RomMulus version string")
target_compile_definitions(rommpsp_core PUBLIC
    ROMMPSP_APP_VERSION="${ROMM_APP_VERSION}"
    ROMMPSP_HAS_ZLIB
    ROMMPSP_HAS_LIBCHDR
    JSON_NOEXCEPTION
)
target_link_libraries(rommpsp_core PUBLIC ZLIB::ZLIB rommpsp_7z rommpsp_chdr PRIVATE rommpsp_ps1vmc webpdecoder)
target_compile_options(rommpsp_core PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti)

option(ROMMPSP_BUILD_TESTS "Build native host unit tests for rommpsp_core" ON)
if(ROMMPSP_BUILD_TESTS)
    enable_testing()
    add_executable(test_rommpsp_core
        tests/test_rommpsp_core.cpp
        ../source/platform/platform_psp.cpp
        ../source/platform/psp_launcher.cpp
    )
    target_link_libraries(test_rommpsp_core PRIVATE rommpsp_core)
    target_compile_options(test_rommpsp_core PRIVATE -fno-exceptions -fno-rtti)
    add_test(NAME rommpsp_core_unit_tests COMMAND test_rommpsp_core)
endif()
