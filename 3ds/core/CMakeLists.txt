cmake_minimum_required(VERSION 3.16)
project(romm3ds_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROMM_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

add_library(romm3ds_core STATIC
    src/romm_theme.cpp
    src/romm_url.cpp
    src/crypto_utils.cpp
    src/core_manifest.cpp
    src/romm_json.cpp
    src/romm_api.cpp
    src/http_client_curl.cpp
    src/storage.cpp
    src/rom_match.cpp
    src/save_sync.cpp
    src/archive_extract.cpp
    src/ncsd_to_cia.cpp
    src/qr_code.cpp
    src/streaming_protocol.cpp
    src/webrtc_protocol.cpp
)

target_include_directories(romm3ds_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${ROMM_REPO_ROOT}/third_party"
)

set(ROMM_APP_VERSION "0.5.2" CACHE STRING "RomMulus version string")

target_compile_definitions(romm3ds_core PUBLIC ROMM3DS_APP_VERSION="${ROMM_APP_VERSION}")
target_compile_options(romm3ds_core PRIVATE -Wall -Wextra -Wno-unused-parameter)

option(ROMM3DS_BUILD_TESTS "Build native host unit tests for romm3ds_core" ON)
if(ROMM3DS_BUILD_TESTS)
    enable_testing()
    add_executable(test_romm3ds_core tests/test_romm3ds_core.cpp)
    target_link_libraries(test_romm3ds_core PRIVATE romm3ds_core)
    add_test(NAME romm3ds_core_unit_tests COMMAND test_romm3ds_core)
endif()
