cmake_minimum_required(VERSION 3.16)
project(rommpsp_pops LANGUAGES C)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# PS1VMC Tool v2.0.0 (GPL-3.0), without the CLI or PS2 filesystem.
FetchContent_Declare(ps1vmc
    URL https://codeload.github.com/bucanero/ps2vmc-tool/tar.gz/2a1594e0b5dda89b49d65d22e1ae8d5076ce5396
    URL_HASH SHA256=62c8c3610ff0adcbcce3fae2d8625ec6557fb9d81e02a1961e151eed55238716
    SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/upstream"
)
FetchContent_MakeAvailable(ps1vmc)
add_library(rommpsp_ps1vmc STATIC
    "${ps1vmc_SOURCE_DIR}/src/ps1card.c"
    "${ps1vmc_SOURCE_DIR}/src/ps2png.c"
    "${ps1vmc_SOURCE_DIR}/src/util.c"
    "${ps1vmc_SOURCE_DIR}/src/aes.c"
    "${ps1vmc_SOURCE_DIR}/src/hmac.c"
    "${ps1vmc_SOURCE_DIR}/src/sha1.c"
    "${ps1vmc_SOURCE_DIR}/src/sha256.c"
    "${ps1vmc_SOURCE_DIR}/src/psv_resign.c"
)
target_include_directories(rommpsp_ps1vmc PUBLIC "${ps1vmc_SOURCE_DIR}/include")
target_compile_definitions(rommpsp_ps1vmc PRIVATE ECB=1 _GNU_SOURCE)
target_compile_options(rommpsp_ps1vmc PRIVATE -Os -ffunction-sections -fdata-sections)

foreach(option ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO LIBWEBPMUX WEBPMUX EXTRAS)
    set(WEBP_BUILD_${option} OFF)
endforeach()
set(WEBP_ENABLE_SIMD OFF)
set(WEBP_USE_THREAD OFF)
FetchContent_Declare(libwebp
    URL https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz
    URL_HASH SHA256=e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564
    SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/webp"
)
FetchContent_MakeAvailable(libwebp)
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "mips")
    # libwebp forces PIC on its object targets, which Allegrex EABI does not support.
    set_target_properties(webpdecode webpdspdecode webputilsdecode webpdecoder
        PROPERTIES POSITION_INDEPENDENT_CODE OFF)
endif()
set_target_properties(webpdecoder PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# Embed the app artwork so offline conversions need no extra files on the Memory Stick.
set(meta "${CMAKE_CURRENT_SOURCE_DIR}/../../meta")
set(art_header "${CMAKE_CURRENT_BINARY_DIR}/pops_defaults.h")
file(WRITE "${art_header}" "#pragma once\n")
foreach(image ICON0 PIC1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${meta}/${image}.PNG")
    file(READ "${meta}/${image}.PNG" png HEX)
    string(REGEX REPLACE "(..)" "0x\\1," png "${png}")
    file(APPEND "${art_header}" "static const unsigned char k${image}[] = {${png}};\n")
endforeach()
