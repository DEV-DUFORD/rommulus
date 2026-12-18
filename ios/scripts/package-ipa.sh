#!/usr/bin/env bash
set -euo pipefail

# Packages a built Release .app bundle (iOS/iPadOS, tvOS, or watchOS) into an unsigned .ipa
# suitable for AltStore / SideStore / Sideloadly / Xcode re-signing, plus a .sha256 file.
#
# Usage:
#   ./ios/scripts/package-ipa.sh [--no-cores] <path/to/App.app> <path/to/output.ipa>

REQUIRE_CORES=1
if [ "${1:-}" = "--no-cores" ]; then
  REQUIRE_CORES=0
  shift
fi

if [ "$#" -ne 2 ]; then
  echo "Usage: $0 [--no-cores] <path/to/App.app> <path/to/output.ipa>" >&2
  exit 1
fi

APP_PATH="$1"
OUT_IPA="$2"

if [ ! -d "${APP_PATH}" ]; then
  echo "error: .app bundle not found at ${APP_PATH}" >&2
  exit 1
fi

if [ ! -f "${APP_PATH}/PrivacyInfo.xcprivacy" ]; then
  echo "error: PrivacyInfo.xcprivacy missing from ${APP_PATH}" >&2
  exit 1
fi

CORE_COUNT=0
if [ -d "${APP_PATH}/Frameworks" ]; then
  CORE_COUNT="$(find "${APP_PATH}/Frameworks" -maxdepth 1 -type d -name '*_core.framework' 2>/dev/null | wc -l | tr -d ' ')"
fi
if [ "${REQUIRE_CORES}" -eq 1 ] && [ "${CORE_COUNT}" -lt 11 ]; then
  echo "error: Expected 11 embedded *_core.framework bundles in ${APP_PATH}/Frameworks, found ${CORE_COUNT}" >&2
  exit 1
fi

OUT_DIR="$(dirname "${OUT_IPA}")"
OUT_NAME="$(basename "${OUT_IPA}")"
mkdir -p "${OUT_DIR}"

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/romm_ipa_stage.XXXXXX")"
trap 'rm -rf "${STAGE_DIR}"' EXIT

mkdir -p "${STAGE_DIR}/Payload"
cp -R "${APP_PATH}" "${STAGE_DIR}/Payload/"

rm -f "${OUT_IPA}" "${OUT_IPA}.sha256"
(
  cd "${STAGE_DIR}"
  zip -qry -9 "${OUT_IPA}" Payload
)

(
  cd "${OUT_DIR}"
  shasum -a 256 "${OUT_NAME}" > "${OUT_NAME}.sha256"
)

echo "Packaged ${OUT_IPA} ($(stat -f%z "${OUT_IPA}") bytes, ${CORE_COUNT} embedded cores)"
cat "${OUT_IPA}.sha256"
