cmake_minimum_required(VERSION 3.16)
project(rommdsi_core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

find_package(ZLIB REQUIRED)

add_library(rommdsi_7z STATIC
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
target_include_directories(rommdsi_7z PUBLIC "${CMAKE_CURRENT_LIST_DIR}/third_party/lzma")
target_compile_definitions(rommdsi_7z PUBLIC _7ZIP_ST)
target_compile_options(rommdsi_7z PRIVATE -O2 -Wno-unused-parameter -Wno-sign-compare)

add_library(rommdsi_core STATIC
    src/stream.cpp
    src/stream_controls.cpp
    src/romm_theme.cpp
    src/romm_url.cpp
    src/crypto_utils.cpp
    src/emulator_registry.cpp
    src/romm_json.cpp
    src/romm_api.cpp
    src/http_client_curl.cpp
    src/storage.cpp
    src/rom_match.cpp
    src/save_sync.cpp
    src/lzma_paged_dec.cpp
    src/archive_extract.cpp
    src/qr_code.cpp
)

set(STREAM_CORE "${ROMM_REPO_ROOT}/3ds/core")
add_library(dsi_protocol STATIC
    "${STREAM_CORE}/src/streaming_protocol.cpp"
    "${STREAM_CORE}/src/webrtc_protocol.cpp"
    "${STREAM_CORE}/src/romm_url.cpp"
    "${STREAM_CORE}/src/crypto_utils.cpp"
    "${STREAM_CORE}/src/core_manifest.cpp"
)
target_compile_definitions(dsi_protocol PRIVATE JSON_NOEXCEPTION)
target_compile_options(dsi_protocol PRIVATE -include cstdint)
target_include_directories(dsi_protocol PUBLIC "${STREAM_CORE}/include" PRIVATE "${ROMM_REPO_ROOT}/third_party")
target_link_libraries(rommdsi_core PUBLIC dsi_protocol)

target_include_directories(rommdsi_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${CMAKE_CURRENT_LIST_DIR}/third_party/lzma"
    "${ROMM_REPO_ROOT}/third_party"
)

set(ROMM_APP_VERSION "0.5.2" CACHE STRING "RomMulus version string")
target_compile_definitions(rommdsi_core PUBLIC
    ROMMDSI_APP_VERSION="${ROMM_APP_VERSION}"
    ROMMDSI_HAS_ZLIB
    JSON_NOEXCEPTION
)
target_link_libraries(rommdsi_core PUBLIC ZLIB::ZLIB rommdsi_7z)
target_compile_options(rommdsi_core PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti)

option(ROMMDSI_BUILD_TESTS "Build native host unit tests for rommdsi_core" ON)
if(ROMMDSI_BUILD_TESTS)
    enable_testing()
    add_executable(test_rommdsi_core tests/test_rommdsi_core.cpp)
    target_link_libraries(test_rommdsi_core PRIVATE rommdsi_core)
    target_compile_options(test_rommdsi_core PRIVATE -fno-exceptions -fno-rtti)
    add_test(NAME rommdsi_core_unit_tests COMMAND test_rommdsi_core)
endif()
