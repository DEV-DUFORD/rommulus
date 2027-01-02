#!/usr/bin/env bash
set -euo pipefail

# Builds RomMulus for Nintendo 3DS:
#   1. Native host unit tests (3ds/core/)
#   2. 13 statically localized & prefixed ARM11 libretro cores (libromm3ds_cores.a)
#   3. RomMulus.elf + RomMulus.3dsx (Homebrew Launcher)
#   4. RomMulus.cia (HOME Menu installable CIA, when bannertool & makerom are available)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DS3_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
DIST_DIR="${DS3_ROOT}/dist"

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
if [ ! -d "${DEVKITPRO}/devkitARM" ]; then
    if [ -d "${HOME}/toolchains/devkitpro/devkitARM" ]; then
        export DEVKITPRO="${HOME}/toolchains/devkitpro"
    else
        echo "ERROR: devkitARM not found under DEVKITPRO=${DEVKITPRO}" >&2
        exit 1
    fi
fi

BANNERTOOL="${BANNERTOOL:-$(command -v bannertool || echo "${HOME}/bin/3ds-tools/bannertool")}"
MAKEROM="${MAKEROM:-$(command -v makerom || echo "${HOME}/bin/3ds-tools/makerom")}"

# Parse RomMulus versionName (e.g. "0.5.2") once up front so C++ runtime version, SMDH, and CIA TMD stay in sync!
APP_VERSION=$(python3 - "${APP_VERSION:-}" "${DS3_ROOT}/../app/build.gradle.kts" <<'PY'
import re, sys
override, gradle = sys.argv[1], sys.argv[2]
m = re.search(r"(\d+)\.(\d+)\.(\d+)", override)
if not m:
    try:
        m = re.search(r'versionName\s*=\s*"(\d+)\.(\d+)\.(\d+)', open(gradle, encoding="utf-8").read())
    except Exception:
        m = None
print(f"{m.group(1)}.{m.group(2)}.{m.group(3)}" if m else "0.5.2")
PY
)
IFS='.' read -r VER_MAJOR VER_MINOR VER_MICRO <<< "${APP_VERSION}"
# 3DS TMD TitleVersion bit-fields cap major<=63, minor<=63, micro<=15; clamp so makerom never aborts on .16+ releases!
TMD_MAJOR=$(( VER_MAJOR > 63 ? 63 : VER_MAJOR ))
TMD_MINOR=$(( VER_MINOR > 63 ? 63 : VER_MINOR ))
TMD_MICRO=$(( VER_MICRO > 15 ? 15 : VER_MICRO ))

echo "==> [1/4] Building & running native host unit tests (3ds/core) [v${APP_VERSION}]"
cmake -G Ninja -S "${DS3_ROOT}/core" -B "${DS3_ROOT}/build/host-tests" \
    -DROMM_APP_VERSION="${APP_VERSION}"
cmake --build "${DS3_ROOT}/build/host-tests" -j"$(nproc)"
ctest --test-dir "${DS3_ROOT}/build/host-tests" --output-on-failure

echo "==> [2/4] Cross-compiling 13 vendored libretro cores + OpenCORE AVC for ARM11 3DS"
make -C "${DS3_ROOT}/benchmark" decoder DEVKITPRO="${DEVKITPRO}" -j"$(nproc)"
cmake -G Ninja \
    -S "${DS3_ROOT}/cores" \
    -B "${DS3_ROOT}/build/cores-3ds" \
    -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" \
    -DDEVKITPRO="${DEVKITPRO}"
cmake --build "${DS3_ROOT}/build/cores-3ds" -j"$(nproc)"

echo "==> [3/4] Building RomMulus.elf & RomMulus.3dsx [v${APP_VERSION}]"
cmake -G Ninja \
    -S "${DS3_ROOT}" \
    -B "${DS3_ROOT}/build/app-3ds" \
    -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/3DS.cmake" \
    -DDEVKITPRO="${DEVKITPRO}" \
    -DROMM_APP_VERSION="${APP_VERSION}" \
    -DROMM_CORES_ARCHIVE="${DS3_ROOT}/build/cores-3ds/libromm3ds_cores.a" \
    -DROMM_AVC_ARCHIVE="${DS3_ROOT}/build/bench-3ds/libavc.a" \
    -DROMM_AVC_INCLUDE="${DS3_ROOT}/build/bench-3ds/include"
cmake --build "${DS3_ROOT}/build/app-3ds" -j"$(nproc)"

mkdir -p "${DIST_DIR}"
cp "${DS3_ROOT}/build/app-3ds/RomMulus.3dsx" "${DIST_DIR}/RomMulus.3dsx"

echo "==> [4/4] Packaging RomMulus.cia"
if [ -x "${BANNERTOOL}" ] && [ -x "${MAKEROM}" ]; then
    "${BANNERTOOL}" makebanner \
        -i "${DS3_ROOT}/meta/banner.png" \
        -a "${DS3_ROOT}/meta/audio.wav" \
        -o "${DS3_ROOT}/build/app-3ds/banner.bin"

    "${BANNERTOOL}" makesmdh \
        -s "RomMulus" \
        -l "RomMulus v${APP_VERSION} for Nintendo 3DS" \
        -p "DEV-DUFORD" \
        -i "${DS3_ROOT}/meta/icon.png" \
        -o "${DS3_ROOT}/build/app-3ds/icon.icn"

    "${MAKEROM}" -f cia \
        -o "${DIST_DIR}/RomMulus.cia" \
        -elf "${DS3_ROOT}/build/app-3ds/RomMulus.elf" \
        -rsf "${DS3_ROOT}/meta/rommulus.rsf" \
        -icon "${DS3_ROOT}/build/app-3ds/icon.icn" \
        -banner "${DS3_ROOT}/build/app-3ds/banner.bin" \
        -major "${TMD_MAJOR}" \
        -minor "${TMD_MINOR}" \
        -micro "${TMD_MICRO}" \
        -exefslogo \
        -DROMFS_DIR="${DS3_ROOT}/romfs" \
        -DAPP_ENCRYPTED=false

    # makerom v0.19.0 has a bug where its internal VER_MINOR macro (19) collides
    # with titleVersion[VER_MINOR], dropping the minor version bits in the TMD.
    # Verify TMD+0x1DC and patch it if needed (no SHA-256 hash covers TMD+0x1DC).
    python3 - "${DIST_DIR}/RomMulus.cia" "${TMD_MAJOR}" "${TMD_MINOR}" "${TMD_MICRO}" "${APP_VERSION}" <<'PY'
import struct, sys
cia_path = sys.argv[1]
maj, mn, mic, ver_str = int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
expected = ((maj & 0x3F) << 10) | ((mn & 0x3F) << 4) | (mic & 0xF)
with open(cia_path, "r+b") as f:
    hdr = f.read(0x20)
    hdr_sz, _, _, cert_sz, tik_sz, tmd_sz = struct.unpack_from("<IHHIII", hdr, 0)
    align64 = lambda x: (x + 63) & ~63
    off_tmd = align64(hdr_sz) + align64(cert_sz) + align64(tik_sz)
    f.seek(off_tmd + 0x1DC)
    actual = struct.unpack(">H", f.read(2))[0]
    if actual != expected:
        f.seek(off_tmd + 0x1DC)
        f.write(struct.pack(">H", expected))
        print(f"    Patched CIA TMD TitleVersion: 0x{actual:04X} -> 0x{expected:04X} (v{ver_str})")
    else:
        print(f"    Verified CIA TMD TitleVersion: 0x{actual:04X} (v{ver_str})")
PY

    echo "==> Built deliverables:"
    ls -lh "${DIST_DIR}/RomMulus.3dsx" "${DIST_DIR}/RomMulus.cia"
else
    echo "NOTE: bannertool or makerom not found — skipped .cia packaging (built .3dsx only)."
    ls -lh "${DIST_DIR}/RomMulus.3dsx"
fi
