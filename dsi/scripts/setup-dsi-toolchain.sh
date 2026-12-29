#!/usr/bin/env bash
set -euo pipefail

# Idempotent Nintendo DSi (BlocksDS) toolchain bootstrapper for Linux x86_64 / aarch64.
# Installs Wonderful Toolchain into /opt/wonderful, enables the blocksds repository,
# and installs blocksds-toolchain + zlib + mbedtls + libcurl for DSi ARM9/ARM7 builds.

WONDERFUL_TOOLCHAIN="${WONDERFUL_TOOLCHAIN:-/opt/wonderful}"
BLOCKSDS_LINK="${BLOCKSDS_LINK:-/opt/blocksds}"

ARCH="$(uname -m)"
case "${ARCH}" in
    x86_64)  WF_ARCH="x86_64" ;;
    aarch64) WF_ARCH="aarch64" ;;
    *)
        echo "ERROR: Unsupported architecture for Wonderful Toolchain: ${ARCH}" >&2
        exit 1
        ;;
esac

if [ ! -x "${WONDERFUL_TOOLCHAIN}/bin/wf-pacman" ]; then
    echo "==> Bootstrapping Wonderful Toolchain (${WF_ARCH}) into ${WONDERFUL_TOOLCHAIN}"
    if ! mkdir -p "${WONDERFUL_TOOLCHAIN}" 2>/dev/null || [ ! -w "${WONDERFUL_TOOLCHAIN}" ]; then
        if command -v sudo >/dev/null 2>&1; then
            sudo mkdir -p "${WONDERFUL_TOOLCHAIN}"
            sudo chown -R "$(id -un):$(id -gn)" "${WONDERFUL_TOOLCHAIN}"
        else
            echo "ERROR: ${WONDERFUL_TOOLCHAIN} is not writable. Create it or set WONDERFUL_TOOLCHAIN." >&2
            exit 1
        fi
    fi
    TMP_WF="$(mktemp -d)"
    trap 'rm -rf "${TMP_WF}"' EXIT
    curl -fsSL "https://wonderful.asie.pl/bootstrap/wf-bootstrap-${WF_ARCH}.tar.gz" \
        -o "${TMP_WF}/wf-bootstrap.tar.gz"
    tar -xzf "${TMP_WF}/wf-bootstrap.tar.gz" -C "${WONDERFUL_TOOLCHAIN}"
    rm -rf "${TMP_WF}"
    trap - EXIT
else
    echo "==> Reusing existing Wonderful Toolchain in ${WONDERFUL_TOOLCHAIN}"
fi

export PATH="${WONDERFUL_TOOLCHAIN}/bin:${PATH}"

if [ ! -f "${WONDERFUL_TOOLCHAIN}/.rommulus-dsi-ready" ] \
    || [ ! -x "${WONDERFUL_TOOLCHAIN}/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-gcc" ] \
    || [ ! -f "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/external/libcurl/lib/libcurl.a" ] \
    || [ ! -f "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/external/mbedtls/lib/libmbedtls.a" ]; then
    echo "==> Installing BlocksDS toolchain + mbedTLS + libcurl + zlib via wf-pacman"
    # First sync handles wf-pacman self-upgrades cleanly before installing packages
    wf-pacman -Syu --noconfirm || true
    wf-pacman -Syu --noconfirm --needed wf-tools
    wf-config repo enable blocksds
    wf-pacman -Syu --noconfirm --needed \
        blocksds-toolchain \
        toolchain-gcc-arm-none-eabi-zlib \
        blocksds-mbedtls \
        blocksds-libcurl
    touch "${WONDERFUL_TOOLCHAIN}/.rommulus-dsi-ready"
else
    echo "==> Reusing existing BlocksDS toolchain and portlibs in ${WONDERFUL_TOOLCHAIN}"
fi

if [ -d "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds" ] \
    && [ "$(readlink -f "${BLOCKSDS_LINK}" 2>/dev/null || true)" != "$(readlink -f "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds")" ]; then
    ln -sfn "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds" "${BLOCKSDS_LINK}" 2>/dev/null \
        || (command -v sudo >/dev/null 2>&1 && sudo ln -sfn "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds" "${BLOCKSDS_LINK}") \
        || true
fi

echo "==> BlocksDS DSi toolchain ready:"
"${WONDERFUL_TOOLCHAIN}/toolchain/gcc-arm-none-eabi/bin/arm-none-eabi-gcc" --version | head -n 1
ls -lh "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/external/libcurl/lib/libcurl.a" \
       "${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/external/mbedtls/lib/libmbedtls.a"
