#!/usr/bin/env bash
set -euo pipefail

# Builds libromm_engine_ios.a and all vendored iOS libretro core .framework bundles
# for either iphonesimulator (arm64) or iphoneos (arm64).
#
# Usage:
#   ./ios/scripts/build-ios-cores.sh simulator
#   ./ios/scripts/build-ios-cores.sh device

TARGET="${1:-simulator}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
NATIVE_SRC="${REPO_ROOT}/ios/Native"
BUILD_ROOT="${REPO_ROOT}/ios/build/native"

case "${TARGET}" in
  simulator)
    SDK_NAME="iphonesimulator"
    SYSROOT="$(xcrun --sdk iphonesimulator --show-sdk-path)"
    TARGET_TRIPLE="arm64-apple-ios16.0-simulator"
    MIN_FLAG="-mios-simulator-version-min=16.0"
    SUPPORTED_PLATFORM="iPhoneSimulator"
    ;;
  device)
    SDK_NAME="iphoneos"
    SYSROOT="$(xcrun --sdk iphoneos --show-sdk-path)"
    TARGET_TRIPLE="arm64-apple-ios16.0"
    MIN_FLAG="-miphoneos-version-min=16.0"
    SUPPORTED_PLATFORM="iPhoneOS"
    ;;
  *)
    echo "Usage: $0 [simulator|device]" >&2
    exit 1
    ;;
esac

BUILD_DIR="${BUILD_ROOT}/${TARGET}"
OUT_DIR="${REPO_ROOT}/ios/Native/prebuilt/${TARGET}"
CC_BIN="$(xcrun --sdk "${SDK_NAME}" -f clang)"
CXX_BIN="$(xcrun --sdk "${SDK_NAME}" -f clang++)"

echo "==> Configuring RomMulus iOS native engine + libretro cores (${TARGET}, SDK=${SDK_NAME})"
cmake -G Ninja \
  -S "${NATIVE_SRC}" \
  -B "${BUILD_DIR}" \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_SYSROOT="${SYSROOT}" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 \
  -DCMAKE_C_COMPILER="${CC_BIN}" \
  -DCMAKE_CXX_COMPILER="${CXX_BIN}" \
  -DCMAKE_C_FLAGS="-target ${TARGET_TRIPLE} ${MIN_FLAG}" \
  -DCMAKE_CXX_FLAGS="-target ${TARGET_TRIPLE} ${MIN_FLAG}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCORE_SUPPORTED_PLATFORM="${SUPPORTED_PLATFORM}" \
  -DROMM_IOS_BUILD_CORES=ON \
  -DROMM_IOS_BUILD_PSX=OFF

echo "==> Building native engine + cores (${TARGET})"
cmake --build "${BUILD_DIR}" --parallel

echo "==> Staging prebuilt static engine and core frameworks into ${OUT_DIR}"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}/Frameworks"
cp "${BUILD_DIR}/libromm_engine_ios.a" "${OUT_DIR}/libromm_engine_ios.a"

for fw in "${BUILD_DIR}"/*.framework; do
  if [ -d "${fw}" ]; then
    cp -R "${fw}" "${OUT_DIR}/Frameworks/"
  fi
done

echo "==> Built artifacts in ${OUT_DIR}:"
ls -la "${OUT_DIR}/libromm_engine_ios.a"
ls -1 "${OUT_DIR}/Frameworks"
