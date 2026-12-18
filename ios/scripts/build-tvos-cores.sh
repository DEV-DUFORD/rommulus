#!/usr/bin/env bash
set -euo pipefail

# Builds libromm_engine_tvos.a and all 11 vendored tvOS libretro core .framework bundles
# for either appletvsimulator (arm64) or appletvos (arm64).
#
# Usage:
#   ./ios/scripts/build-tvos-cores.sh simulator
#   ./ios/scripts/build-tvos-cores.sh device

TARGET="${1:-simulator}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
NATIVE_SRC="${REPO_ROOT}/ios/Native"
BUILD_ROOT="${REPO_ROOT}/ios/build/native"

case "${TARGET}" in
  simulator)
    SDK_NAME="appletvsimulator"
    SYSROOT="$(xcrun --sdk appletvsimulator --show-sdk-path)"
    TARGET_TRIPLE="arm64-apple-tvos17.0-simulator"
    MIN_FLAG="-mtvos-simulator-version-min=17.0"
    SUPPORTED_PLATFORM="AppleTVSimulator"
    OUT_SUBDIR="tvos-simulator"
    ;;
  device)
    SDK_NAME="appletvos"
    SYSROOT="$(xcrun --sdk appletvos --show-sdk-path)"
    TARGET_TRIPLE="arm64-apple-tvos17.0"
    MIN_FLAG="-mappletvos-version-min=17.0"
    SUPPORTED_PLATFORM="AppleTVOS"
    OUT_SUBDIR="tvos-device"
    ;;
  *)
    echo "Usage: $0 [simulator|device]" >&2
    exit 1
    ;;
esac

BUILD_DIR="${BUILD_ROOT}/${OUT_SUBDIR}"
OUT_DIR="${REPO_ROOT}/ios/Native/prebuilt/${OUT_SUBDIR}"
CC_BIN="$(xcrun --sdk "${SDK_NAME}" -f clang)"
CXX_BIN="$(xcrun --sdk "${SDK_NAME}" -f clang++)"

echo "==> Configuring RomMulus tvOS native engine + 11 libretro cores (${TARGET}, SDK=${SDK_NAME})"
cmake -G Ninja \
  -S "${NATIVE_SRC}" \
  -B "${BUILD_DIR}" \
  -DCMAKE_SYSTEM_NAME=tvOS \
  -DCMAKE_OSX_SYSROOT="${SYSROOT}" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
  -DCMAKE_C_COMPILER="${CC_BIN}" \
  -DCMAKE_CXX_COMPILER="${CXX_BIN}" \
  -DCMAKE_C_FLAGS="-target ${TARGET_TRIPLE} ${MIN_FLAG}" \
  -DCMAKE_CXX_FLAGS="-target ${TARGET_TRIPLE} ${MIN_FLAG}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCORE_SUPPORTED_PLATFORM="${SUPPORTED_PLATFORM}" \
  -DROMM_IOS_BUILD_CORES=ON \
  -DROMM_IOS_BUILD_PSX=OFF

echo "==> Building tvOS native engine + cores (${TARGET})"
cmake --build "${BUILD_DIR}" --parallel

echo "==> Staging prebuilt tvOS static engine and core frameworks into ${OUT_DIR}"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}/Frameworks"
cp "${BUILD_DIR}/libromm_engine_ios.a" "${OUT_DIR}/libromm_engine_tvos.a"

for fw in "${BUILD_DIR}"/*.framework; do
  if [ -d "${fw}" ]; then
    cp -R "${fw}" "${OUT_DIR}/Frameworks/"
  fi
done

echo "==> Built tvOS artifacts in ${OUT_DIR}:"
ls -la "${OUT_DIR}/libromm_engine_tvos.a"
ls -1 "${OUT_DIR}/Frameworks"
