#!/usr/bin/env bash
set -euo pipefail

# Downloads and caches the official prebuilt tvOS-capable WebRTC.xcframework
# (webrtc-sdk/Specs 150.7871.10) into ios/Native/prebuilt/WebRTC.xcframework.

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT_DIR="${REPO_ROOT}/ios/Native/prebuilt"
TARGET_XCFRAMEWORK="${OUT_DIR}/WebRTC.xcframework"
URL="https://github.com/webrtc-sdk/Specs/releases/download/150.7871.10/WebRTC.xcframework.zip"
EXPECTED_SHA256="932388d130d5ff97adcee4a03f217a66f5ed24826d498e41bf4f45875e3bd572"

if [ -d "${TARGET_XCFRAMEWORK}" ]; then
  echo "==> WebRTC.xcframework already cached at ${TARGET_XCFRAMEWORK}"
  exit 0
fi

mkdir -p "${OUT_DIR}"
TMP_ZIP="${OUT_DIR}/.WebRTC.xcframework.zip.tmp"
TMP_EXTRACT="${OUT_DIR}/.WebRTC_extract_tmp"
rm -rf "${TMP_ZIP}" "${TMP_EXTRACT}"

echo "==> Downloading WebRTC.xcframework (150.7871.10)..."
curl -fL --progress-bar "${URL}" -o "${TMP_ZIP}"

echo "==> Verifying SHA-256 checksum..."
ACTUAL_SHA256="$(shasum -a 256 "${TMP_ZIP}" | awk '{print $1}')"
if [ "${ACTUAL_SHA256}" != "${EXPECTED_SHA256}" ]; then
  echo "ERROR: Checksum mismatch! expected=${EXPECTED_SHA256} actual=${ACTUAL_SHA256}" >&2
  rm -f "${TMP_ZIP}"
  exit 1
fi

echo "==> Extracting WebRTC.xcframework..."
mkdir -p "${TMP_EXTRACT}"
unzip -q "${TMP_ZIP}" -d "${TMP_EXTRACT}"
mv "${TMP_EXTRACT}/WebRTC.xcframework" "${TARGET_XCFRAMEWORK}"
rm -rf "${TMP_ZIP}" "${TMP_EXTRACT}"

echo "==> Cached WebRTC.xcframework slices:"
ls -1 "${TARGET_XCFRAMEWORK}"
