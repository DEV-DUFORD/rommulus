#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export BLOCKSDS="${BLOCKSDS:-/opt/blocksds/core}"
export BLOCKSDSEXT="${BLOCKSDSEXT:-/opt/blocksds/external}"
export PATH="${WONDERFUL_TOOLCHAIN:-/opt/wonderful}/toolchain/gcc-arm-none-eabi/bin:$PATH"
mkdir -p build/stream-libs
cd build/stream-libs

fetch() {
    if [[ ! -f "$1" ]]; then
        curl -fsSL --retry 2 "$2" -o "$1.part"
        mv "$1.part" "$1"
    fi
    echo "$3  $1" | sha256sum -c -
}

fetch mbedtls.tar.gz https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/mbedtls-3.6.4 \
    722a1d9af69f5ec5a5b728de93cdf90aad4355deac2842862ea924ec0e5c4a97
fetch opus.tar.gz https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz \
    65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1
tar xzf mbedtls.tar.gz
tar xzf opus.tar.gz

# Only the DTLS transport uses the extended SSL structs. Keep curl linked to the
# SDK's original TLS ABI, sharing its unmodified X.509 and crypto libraries.
sdk="$BLOCKSDSEXT/mbedtls/include"
grep -Eq '^#define MBEDTLS_VERSION_STRING +"3\.6\.4"' "$sdk/mbedtls/build_info.h" || {
    echo "Streaming requires the BlocksDS mbedTLS 3.6.4 headers and libraries" >&2
    exit 1
}
arch="-mcpu=arm946e-s+nofp -ffunction-sections -fdata-sections"
(
    cd mbedtls-mbedtls-3.6.4/library
    arm-none-eabi-gcc $arch -mthumb -Os -I"$sdk" -I. -DMBEDTLS_SSL_DTLS_SRTP \
        -specs="$BLOCKSDS/sys/crts/dsi_arm9.specs" -c ssl_*.c debug.c mps_*.c
    arm-none-eabi-nm --defined-only --extern-only *.o |
        awk 'NF==3 {print $3, "dsi_dtls_" $3}' | sort -u > ../../dtls.syms
    for obj in *.o; do arm-none-eabi-objcopy --redefine-syms=../../dtls.syms "$obj"; done
    arm-none-eabi-ar rcs ../../libdtls.a *.o
)
(
    cd opus-1.5.2
    CC=arm-none-eabi-gcc CFLAGS="$arch -marm -O3" LDFLAGS="-nostartfiles -nostdlib" \
        ./configure --quiet --host=arm-none-eabi --disable-shared --enable-fixed-point \
        --disable-float-api --disable-doc --disable-extra-programs --disable-rtcd \
        --disable-intrinsics --enable-asm
    grep -q '^#define OPUS_ARM_INLINE_EDSP 1' config.h || {
        echo "Opus did not detect ARM9 ARMv5TE instructions" >&2
        exit 1
    }
    make -s -j4 libopus.la
)
cat mbedtls-mbedtls-3.6.4/LICENSE opus-1.5.2/COPYING > notices.txt
