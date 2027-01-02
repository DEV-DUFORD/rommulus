#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PSP_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_ROOT="$(cd "$PSP_DIR/.." && pwd)"

export PSPDEV="${PSPDEV:-$HOME/pspdev}"
export PATH="$PSPDEV/bin:$PATH"

if [ -z "${APP_VERSION:-}" ]; then
    APP_VERSION="$(grep -oE 'versionName\s*=\s*"[^"]+"' "$REPO_ROOT/app/build.gradle.kts" | head -n 1 | cut -d'"' -f2 || echo "0.5.2")"
fi
export APP_VERSION

echo "==> Building & running PSP core host unit tests (v${APP_VERSION}) ..."
cmake -G Ninja -S "$PSP_DIR/core" -B "$PSP_DIR/build/host-tests" -DROMM_APP_VERSION="$APP_VERSION"
cmake --build "$PSP_DIR/build/host-tests"
ctest --test-dir "$PSP_DIR/build/host-tests" --output-on-failure

if [ "${SKIP_PSP_BINARY:-0}" != "1" ]; then
    echo "==> Building statically linked PSP libretro cores ..."
    cmake -G Ninja -S "$PSP_DIR/cores" -B "$PSP_DIR/build/cores" \
        -DCMAKE_TOOLCHAIN_FILE="$PSP_DIR/cores/psp-toolchain.cmake"
    cmake --build "$PSP_DIR/build/cores" -j"$(nproc)"

    echo "==> Building RomMulus PSP with Media Engine H.264, return and POPS helpers (v${APP_VERSION}) ..."
    make -C "$PSP_DIR" -j"$(nproc)" APP_VERSION="$APP_VERSION"
    ls -lh "$PSP_DIR/dist/"{EBOOT.PBP,rommulus_avc.prx,rommulus_return.prx,pops_data.psp}
fi
