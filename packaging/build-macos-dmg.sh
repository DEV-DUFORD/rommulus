#!/usr/bin/env bash
# ============================================================================
# RomMulus — assemble RomMulus.app and rommulus-<version>-macos-arm64.dmg
#
# MACOS ONLY (Apple Silicon arm64). Requires: hdiutil, codesign, shasum,
# otool (all built into macOS).
#
# Inputs (all overridable via environment):
#   PLAYER_BUILD_DIR  build/player            CMake player build tree; must
#                                             contain RomMulus, rommulus_player,
#                                             and lib*_core.dylib
#   APP_JAR           desktop/build/libs/desktop.jar
#                     Compose Multiplatform desktop application jar
#                     (./gradlew -c settings-desktop-only.gradle.kts :desktop:jar)
#   APP_LIB_DIR       desktop/build/runtime-libs
#                     Runtime dependency jars
#                     (./gradlew -c settings-desktop-only.gradle.kts :desktop:copyRuntimeClasspath)
#   RUNTIME_DIR       build/runtime           jlink Java 17 arm64 runtime image
#   OUT_DIR           dist                    Output directory for .app, .dmg, .sha256
#   CODESIGN_IDENTITY "-"                     Ad-hoc by default; override with
#                                             Developer ID Application identity if signing
#
# Usage:
#   packaging/build-macos-dmg.sh [VERSION]
#   OUT_DIR=build/dist ROMMULUS_VERSION=0.5.0 packaging/build-macos-dmg.sh
# ============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd -P)"

die() { printf 'build-macos-dmg: error: %s\n' "$*" >&2; exit 1; }

VERSION="${1:-${ROMMULUS_VERSION:-0.5.0}}"
PLAYER_BUILD_DIR="${PLAYER_BUILD_DIR:-$REPO_ROOT/build/player}"
APP_JAR="${APP_JAR:-$REPO_ROOT/desktop/build/libs/desktop.jar}"
APP_LIB_DIR="${APP_LIB_DIR:-$REPO_ROOT/desktop/build/runtime-libs}"
RUNTIME_DIR="${RUNTIME_DIR:-$REPO_ROOT/build/runtime}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/dist}"
CODESIGN_IDENTITY="${CODESIGN_IDENTITY:--}"
ENTITLEMENTS="$SCRIPT_DIR/macos/entitlements.plist"
INFO_PLIST_TEMPLATE="$SCRIPT_DIR/macos/Info.plist.in"
ICON_ICNS="$SCRIPT_DIR/macos/rommulus.icns"

[ "$(uname -s)" = "Darwin" ] || die "this packager must run on macOS"
[ -x "$PLAYER_BUILD_DIR/RomMulus" ] \
  || die "native launcher not found: $PLAYER_BUILD_DIR/RomMulus — build native/player first"
[ -x "$PLAYER_BUILD_DIR/rommulus_player" ] \
  || die "player binary not found: $PLAYER_BUILD_DIR/rommulus_player — build native/player first"
[ -f "$APP_JAR" ] \
  || die "desktop app jar not found: $APP_JAR — run './gradlew -c settings-desktop-only.gradle.kts :desktop:jar' first"
[ -d "$APP_LIB_DIR" ] \
  || die "desktop runtime libs not found: $APP_LIB_DIR — run './gradlew -c settings-desktop-only.gradle.kts :desktop:copyRuntimeClasspath' first"
[ -x "$RUNTIME_DIR/bin/java" ] \
  || die "jlink JVM runtime not found at $RUNTIME_DIR (missing bin/java)"
[ -f "$ICON_ICNS" ] || die "macOS icon not found: $ICON_ICNS"
[ -f "$INFO_PLIST_TEMPLATE" ] || die "Info.plist template not found: $INFO_PLIST_TEMPLATE"
[ -f "$ENTITLEMENTS" ] || die "entitlements.plist not found: $ENTITLEMENTS"

# Verify self-contained linking (no Homebrew or external non-system dylibs).
for bin in "$PLAYER_BUILD_DIR/RomMulus" "$PLAYER_BUILD_DIR/rommulus_player" "$PLAYER_BUILD_DIR"/lib*_core.dylib; do
  [ -f "$bin" ] || continue
  bad_deps="$(otool -L "$bin" | tail -n +2 | awk '{print $1}' | grep -vE '^(/usr/lib/|/System/Library/|@rpath/|@loader_path/|@executable_path/)' || true)"
  # Ignore a dylib's own install-name header line if otool repeated it without a path prefix.
  bad_deps="$(printf '%s\n' "$bad_deps" | grep -vE '^[^/]+\.dylib$' || true)"
  [ -z "$bad_deps" ] || die "non-system dylib dependency in $bin: $bad_deps"
done

STAGE="$(mktemp -d "${TMPDIR:-/tmp}/rommulus-macos-stage.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

APP_BUNDLE="$STAGE/RomMulus.app"
CONTENTS="$APP_BUNDLE/Contents"
mkdir -p \
  "$CONTENTS/MacOS" \
  "$CONTENTS/Resources/share/rommulus/controllers" \
  "$CONTENTS/runtime" \
  "$CONTENTS/app/lib" \
  "$CONTENTS/app/cores"

# --- Info.plist & icon ------------------------------------------------------
sed "s|@VERSION@|$VERSION|g" "$INFO_PLIST_TEMPLATE" > "$CONTENTS/Info.plist"
install -m 0644 "$ICON_ICNS" "$CONTENTS/Resources/rommulus.icns"

# --- Contents/MacOS/ --------------------------------------------------------
install -m 0755 "$PLAYER_BUILD_DIR/RomMulus" "$CONTENTS/MacOS/RomMulus"
install -m 0755 "$PLAYER_BUILD_DIR/rommulus_player" "$CONTENTS/MacOS/rommulus-player"
ln -s rommulus-player "$CONTENTS/MacOS/rommulus_player"

# --- Contents/runtime/ (jlink Java 17 arm64 runtime) ------------------------
cp -R "$RUNTIME_DIR"/. "$CONTENTS/runtime/"

# --- Contents/app/ (app.jar, runtime jars, macOS gamepad bridge, cores) -----
install -m 0644 "$APP_JAR" "$CONTENTS/app/app.jar"
if [ -f "$PLAYER_BUILD_DIR/librommulus_macos_gamepad.dylib" ]; then
  install -m 0644 "$PLAYER_BUILD_DIR/librommulus_macos_gamepad.dylib" \
    "$CONTENTS/app/librommulus_macos_gamepad.dylib"
else
  die "macOS gamepad bridge not found: $PLAYER_BUILD_DIR/librommulus_macos_gamepad.dylib"
fi
jar_count=0
for f in "$APP_LIB_DIR"/*.jar; do
  [ -f "$f" ] || continue
  install -m 0644 "$f" "$CONTENTS/app/lib/"
  jar_count=$((jar_count + 1))
done
[ "$jar_count" -gt 0 ] || die "no desktop runtime jars found in $APP_LIB_DIR"

core_count=0
for f in "$PLAYER_BUILD_DIR"/lib*_core.dylib; do
  [ -f "$f" ] || continue
  base="$(basename "$f")"
  # GameCube (dolphin) and PS2 (lrps2) are streaming-only on macOS due to
  # macOS's OpenGL 4.1 Core ceiling.
  if [ "$base" = "libdolphin_core.dylib" ] || [ "$base" = "liblrps2_core.dylib" ]; then
    continue
  fi
  install -m 0644 "$f" "$CONTENTS/app/cores/"
  core_count=$((core_count + 1))
done
[ "$core_count" -gt 0 ] || die "no core libraries (lib*_core.dylib) found in $PLAYER_BUILD_DIR"

# --- Contents/Resources/share/ (fonts, controller art) ----------------------
cp -R "$SCRIPT_DIR/share"/. "$CONTENTS/Resources/share/"
install -m 0644 \
  "$REPO_ROOT/third_party/cores/mupen64plus_next/mupen64plus-core/data/font.ttf" \
  "$CONTENTS/Resources/share/rommulus/font.ttf"
for art in "$REPO_ROOT"/assets/controllers/*.png; do
  [ -f "$art" ] || continue
  install -m 0644 "$art" "$CONTENTS/Resources/share/rommulus/controllers/"
done

# --- Checksum manifest over shipped files (excluding PACKAGE.sha256 & sigs) -
( cd "$CONTENTS" \
  && find . -type f ! -path './Resources/share/rommulus/PACKAGE.sha256' -print0 \
    | LC_ALL=C sort -z \
    | xargs -0 shasum -a 256 \
    | sed 's|  \./|  |' ) > "$CONTENTS/Resources/share/rommulus/PACKAGE.sha256"

# --- Codesign (ad-hoc by default, with JIT entitlements for Apple Silicon) --
# Sign nested Mach-O binaries/dylibs first, then the outer .app bundle.
codesign --force --sign "$CODESIGN_IDENTITY" \
  "$CONTENTS/app/librommulus_macos_gamepad.dylib"
find "$CONTENTS/app/cores" -type f -name '*.dylib' -exec \
  codesign --force --sign "$CODESIGN_IDENTITY" {} +
find "$CONTENTS/runtime" -type f \( -name '*.dylib' -o -perm -111 \) -exec \
  sh -c 'for f; do file "$f" | grep -q "Mach-O" && codesign --force --sign "$0" --entitlements "$1" "$f"; done' \
  "$CODESIGN_IDENTITY" "$ENTITLEMENTS" {} +
codesign --force --sign "$CODESIGN_IDENTITY" --entitlements "$ENTITLEMENTS" \
  "$CONTENTS/MacOS/rommulus-player"
codesign --force --sign "$CODESIGN_IDENTITY" --entitlements "$ENTITLEMENTS" \
  "$CONTENTS/MacOS/RomMulus"
codesign --force --sign "$CODESIGN_IDENTITY" --entitlements "$ENTITLEMENTS" \
  "$APP_BUNDLE"
codesign --verify --deep --strict "$APP_BUNDLE"

# --- Assemble DMG with Applications symlink ---------------------------------
mkdir -p "$OUT_DIR"
rm -rf "$OUT_DIR/RomMulus.app"
cp -R "$APP_BUNDLE" "$OUT_DIR/RomMulus.app"

DMG_STAGE="$STAGE/dmg-root"
mkdir -p "$DMG_STAGE"
cp -R "$APP_BUNDLE" "$DMG_STAGE/RomMulus.app"
ln -s /Applications "$DMG_STAGE/Applications"
install -m 0644 "$ICON_ICNS" "$DMG_STAGE/.VolumeIcon.icns"

DMG_NAME="rommulus-$VERSION-macos-arm64.dmg"
DMG_PATH="$OUT_DIR/$DMG_NAME"
RW_DMG="$STAGE/rw.dmg"
MOUNT_POINT="$STAGE/mnt"
mkdir -p "$MOUNT_POINT"
rm -f "$DMG_PATH" "$DMG_PATH.sha256" "$RW_DMG"

# Create a writable HFS+ image so we can set the volume's custom-icon Finder
# flag (kHasCustomIcon = 0x0400) for .VolumeIcon.icns, then convert to UDZO.
hdiutil create \
  -volname "Install RomMulus $VERSION" \
  -srcfolder "$DMG_STAGE" \
  -fs HFS+ \
  -ov \
  -format UDRW \
  "$RW_DMG"
hdiutil attach "$RW_DMG" -mountpoint "$MOUNT_POINT" -readwrite -noverify -noautoopen -nobrowse >/dev/null
xattr -wx com.apple.FinderInfo \
  0000000000000000040000000000000000000000000000000000000000000000 \
  "$MOUNT_POINT"
sync
hdiutil detach "$MOUNT_POINT" -quiet
hdiutil convert "$RW_DMG" -format UDZO -ov -o "$DMG_PATH"

# Best-effort: also assign the RomMulus logo as the local .dmg file's Finder icon.
if command -v swift >/dev/null 2>&1; then
  swift - "$ICON_ICNS" "$DMG_PATH" >/dev/null 2>&1 <<'SWIFT' || true
import AppKit
let args = CommandLine.arguments
if args.count >= 3, let icon = NSImage(contentsOfFile: args[1]) {
    _ = NSWorkspace.shared.setIcon(icon, forFile: args[2], options: [])
}
SWIFT
fi

( cd "$OUT_DIR" && shasum -a 256 "$DMG_NAME" > "$DMG_NAME.sha256" )

echo "✓ Built $OUT_DIR/RomMulus.app and $DMG_PATH ($(du -h "$DMG_PATH" | awk '{print $1}'))"
echo "✓ Cores bundled: $core_count"
cat "$DMG_PATH.sha256"
