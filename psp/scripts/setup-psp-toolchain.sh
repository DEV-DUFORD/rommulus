#!/usr/bin/env bash
set -euo pipefail

# Sets up the official pspdev prebuilt toolchain (GCC 15 + libcurl + mbedTLS + zlib + png + jpeg + un7zip)
# plus ARK-4 SystemControl SDK stubs (libpspsystemctrl_user.a, libpspkubridge.a, headers).

PSPDEV_VERSION="${PSPDEV_VERSION:-v20261203}"
ARK4_VERSION="${ARK4_VERSION:-v42069r206}"
PSPDEV_DIR="${PSPDEV:-$HOME/pspdev}"

ARCH="$(uname -m)"
case "$ARCH" in
    x86_64|amd64)
        PSPDEV_TARBALL="pspdev-ubuntu-latest-x86_64.tar.gz"
        ;;
    aarch64|arm64)
        PSPDEV_TARBALL="pspdev-ubuntu-24.04-arm-arm64.tar.gz"
        ;;
    *)
        echo "Unsupported host architecture for prebuilt pspdev: $ARCH" >&2
        exit 1
        ;;
esac

if [ ! -x "$PSPDEV_DIR/bin/psp-gcc" ]; then
    echo "==> Installing pspdev ($PSPDEV_VERSION) into $PSPDEV_DIR ..."
    mkdir -p "$PSPDEV_DIR"
    TMP_TAR="$(mktemp /tmp/pspdev.XXXXXX.tar.gz)"
    trap 'rm -f "$TMP_TAR"' EXIT
    curl -fL -o "$TMP_TAR" \
        "https://github.com/pspdev/pspdev/releases/download/${PSPDEV_VERSION}/${PSPDEV_TARBALL}"
    tar -xzf "$TMP_TAR" -C "$PSPDEV_DIR" --strip-components=1
    rm -f "$TMP_TAR"
else
    echo "==> pspdev already present at $PSPDEV_DIR ($("$PSPDEV_DIR/bin/psp-gcc" --version | head -n 1))"
fi

if [ ! -f "$PSPDEV_DIR/psp/lib/libpspsystemctrl_user.a" ] || [ ! -f "$PSPDEV_DIR/psp/include/ark/systemctrl.h" ] ||
   [ ! -f "$PSPDEV_DIR/psp/lib/libpspkubridge.a" ] || [ ! -f "$PSPDEV_DIR/psp/include/ark/kubridge.h" ]; then
    echo "==> Installing ARK-4 ($ARK4_VERSION) SystemControl SDK stubs into $PSPDEV_DIR ..."
    TMP_DIR="$(mktemp -d /tmp/ark4-sdk.XXXXXX)"
    curl -fL -o "$TMP_DIR/ARK4.zip" \
        "https://github.com/PSP-Archive/ARK-4/releases/download/${ARK4_VERSION}/ARK4.zip"
    unzip -o -q "$TMP_DIR/ARK4.zip" "PC/sdk/*" -d "$TMP_DIR"
    mkdir -p "$PSPDEV_DIR/psp/include/ark" "$PSPDEV_DIR/psp/lib"
    cp "$TMP_DIR/PC/sdk/include/"*.h "$PSPDEV_DIR/psp/include/ark/"
    cp "$TMP_DIR/PC/sdk/lib/libpspsystemctrl_user.a" \
       "$TMP_DIR/PC/sdk/lib/libpspsystemctrl_kernel.a" \
       "$TMP_DIR/PC/sdk/lib/libpspkubridge.a" \
       "$PSPDEV_DIR/psp/lib/"
    rm -rf "$TMP_DIR"
else
    echo "==> ARK-4 SystemControl SDK stubs already installed in $PSPDEV_DIR"
fi

# Rebuild mbedtls-2.28.10 with MBEDTLS_SSL_DTLS_SRTP (RFC 5764 WebRTC streaming) + ABI-matched curl-7.64.1
if ! "$PSPDEV_DIR/bin/psp-nm" "$PSPDEV_DIR/psp/lib/libmbedtls.a" 2>/dev/null | grep -q "mbedtls_ssl_conf_dtls_srtp_protection_profiles"; then
    echo "==> Rebuilding mbedtls-2.28.10 (with DTLS-SRTP) + curl-7.64.1 for PSP WebRTC streaming ..."
    TMP_TLS="$(mktemp -d /tmp/psp-dtls-srtp.XXXXXX)"
    export PSPDEV="$PSPDEV_DIR"
    export PATH="$PSPDEV_DIR/bin:$PATH"
    (
        cd "$TMP_TLS"
        curl -fsSL "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-2.28.10/mbedtls-2.28.10.tar.bz2" -o mbedtls.tar.bz2
        curl -fsSL "https://raw.githubusercontent.com/pspdev/psp-packages/master/mbedtls/mbedtls-2.28.10-PSP.patch" -o mbedtls-psp.patch
        tar -xjf mbedtls.tar.bz2
        cd mbedtls-2.28.10
        patch -p1 < ../mbedtls-psp.patch
        sed -i 's|^//#define MBEDTLS_SSL_DTLS_SRTP|#define MBEDTLS_SSL_DTLS_SRTP|' include/mbedtls/config.h
        mkdir build && cd build
        cmake -Wno-dev -DCMAKE_TOOLCHAIN_FILE="$PSPDEV_DIR/psp/share/pspdev.cmake" \
            -DCMAKE_INSTALL_PREFIX="$PSPDEV_DIR/psp" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
            -DCMAKE_BUILD_TYPE=Release -DENABLE_TESTING=FALSE -DENABLE_PROGRAMS=FALSE ..
        make -j"$(nproc)" && make install

        cd "$TMP_TLS"
        curl -fsSL "https://curl.haxx.se/download/curl-7.64.1.tar.gz" -o curl.tar.gz
        curl -fsSL "https://raw.githubusercontent.com/pspdev/psp-packages/master/curl/curl-7.64.1-PSP.patch" -o curl-psp.patch
        tar -xzf curl.tar.gz
        cd curl-7.64.1
        patch -p1 < ../curl-psp.patch
        mkdir build && cd build
        cmake -Wno-dev -DCMAKE_TOOLCHAIN_FILE="$PSPDEV_DIR/psp/share/pspdev.cmake" \
            -DCMAKE_INSTALL_PREFIX="$PSPDEV_DIR/psp" -DCMAKE_USE_MBEDTLS=1 -DUSE_UNIX_SOCKETS=0 \
            -DCURL_CA_PATH=none -DCURL_CA_BUNDLE=none \
            -DENABLE_IPV6=0 -DENABLE_THREADED_RESOLVER=0 -DBUILD_CURL_EXE=OFF -DBUILD_SHARED_LIBS=OFF \
            -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 ..
        make -j"$(nproc)" && make install
    )
    rm -rf "$TMP_TLS"
else
    echo "==> mbedTLS DTLS-SRTP already enabled in $PSPDEV_DIR"
fi

echo "==> Done! Export PSPDEV=$PSPDEV_DIR and PATH=\"\$PSPDEV/bin:\$PATH\" before building."
