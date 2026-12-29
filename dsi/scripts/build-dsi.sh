#!/usr/bin/env bash
set -euo pipefail

# Builds & tests RomMulus for Nintendo DSi:
#   1. Builds & runs native host unit tests for dsi/core/
#   2. Builds the ARM7/ARM9 nds-bootloader + bootstub binaries
#   3. Builds dsi/dist/RomMulus.nds using BlocksDS

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DSI_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_ROOT="$(cd "${DSI_DIR}/.." && pwd)"

export WONDERFUL_TOOLCHAIN="${WONDERFUL_TOOLCHAIN:-/opt/wonderful}"
export BLOCKSDS="${BLOCKSDS:-${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/core}"
export BLOCKSDSEXT="${BLOCKSDSEXT:-${WONDERFUL_TOOLCHAIN}/thirdparty/blocksds/external}"

# Derive version from app/build.gradle.kts unless overridden
if [ -z "${APP_VERSION:-}" ]; then
    APP_VERSION="$(sed -nE 's/^[[:space:]]*versionName[[:space:]]*=[[:space:]]*"([^"]+)".*/\1/p' "${REPO_ROOT}/app/build.gradle.kts" | head -n 1 || true)"
    APP_VERSION="${APP_VERSION:-0.5.2}"
fi
if printf '%s' "${APP_VERSION}" | grep -q '[[:space:]]'; then
    echo "ERROR: Invalid APP_VERSION containing whitespace: '${APP_VERSION}'" >&2
    exit 1
fi

echo "==> [1/3] Running rommdsi_core host unit tests..."
cmake -G Ninja -S "${DSI_DIR}/core" -B "${DSI_DIR}/build/host-tests" -DROMM_APP_VERSION="${APP_VERSION}"
cmake --build "${DSI_DIR}/build/host-tests" -j"$(nproc)"
ctest --test-dir "${DSI_DIR}/build/host-tests" --output-on-failure

echo "==> [2/3] Building ARM7/ARM9 nds-bootloader & return bootstub..."
make -C "${DSI_DIR}/bootloader"

echo "==> [3/3] Building RomMulus.nds (v${APP_VERSION}) with BlocksDS..."
make -C "${DSI_DIR}" APP_VERSION="${APP_VERSION}" -j"$(nproc)"

echo "==> Build complete:"
ls -lh "${DSI_DIR}/dist/RomMulus.nds"
