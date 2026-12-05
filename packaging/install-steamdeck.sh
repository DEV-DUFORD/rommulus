#!/usr/bin/env bash
# ============================================================================
# RomMulus — Steam Deck installer and updater
#
# Downloads the latest tagged RomMulus Linux x86_64 AppImage release from
# GitHub, verifies its SHA-256 checksum, installs it under ~/Applications with
# a stable symlink, installs Steam Game Mode artwork + Desktop Mode icon, and
# adds or updates the Non-Steam Game shortcut in Steam's shortcuts.vdf.
#
# Quick install / update on Steam Deck:
#   - Desktop Mode (no terminal): download this file, enable "Is executable"
#     in Properties -> Permissions, and double-click -> Execute. Native GUI
#     progress and completion dialogs are shown automatically.
#   - Konsole or SSH:
#       curl -fsSL https://raw.githubusercontent.com/DEV-DUFORD/rommulus/main/packaging/install-steamdeck.sh | bash
# ============================================================================
set -euo pipefail

REPO="${ROMMULUS_REPO:-DEV-DUFORD/rommulus}"
RELEASE_TAG="${ROMMULUS_TAG:-latest}"
INSTALL_DIR="${ROMMULUS_INSTALL_DIR:-$HOME/Applications}"
STEAM_DIR="${STEAM_DIR:-}"
NO_RESTART=0
GUI_MODE="auto"
[ "${ROMMULUS_NO_GUI:-0}" = "1" ] && GUI_MODE="off"

usage() {
  cat <<'EOF'
Usage: install-steamdeck.sh [OPTIONS]

Installs or updates RomMulus on Steam Deck (and Linux Steam) from GitHub
Releases, configures a Non-Steam Game shortcut for Game Mode, and installs
the app icon and Steam grid/banner artwork.

When launched without a terminal in a graphical session (e.g. double-clicked
in SteamOS Desktop Mode), native progress and completion dialogs are shown
automatically.

Options:
  --tag <tag>           Install a specific release tag (default: latest)
  --install-dir <dir>   AppImage directory (default: ~/Applications)
  --steam-dir <dir>     Steam root directory (auto-detected by default)
  --no-restart          Do not restart Steam automatically
  --gui                 Force graphical progress/status dialogs
  --no-gui              Disable graphical dialogs (terminal output only)
  -h, --help            Show this help message
EOF
}

GUI_BACKEND="none"
GUI_FIFO=""
GUI_FIFO_OPEN=0
GUI_PROGRESS_PID=""
GUI_KDIALOG_REF=""
GUI_ERROR_SHOWN=0
INSTALL_LOG=""

init_gui() {
  if [ "$GUI_MODE" = "off" ]; then
    return 0
  fi
  if [ "$GUI_MODE" = "auto" ]; then
    # Only enable GUI dialogs automatically when neither stdout nor stderr is
    # attached to a terminal (e.g. double-clicked in Dolphin / file manager).
    if [ -t 1 ] || [ -t 2 ]; then
      return 0
    fi
  fi
  if [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    return 0
  fi
  if command -v zenity >/dev/null 2>&1; then
    GUI_BACKEND="zenity"
  elif command -v kdialog >/dev/null 2>&1; then
    GUI_BACKEND="kdialog"
  fi
  if [ "$GUI_BACKEND" != "none" ]; then
    local log_dir="${XDG_STATE_HOME:-$HOME/.local/state}/rommulus"
    if mkdir -p "$log_dir" 2>/dev/null; then
      INSTALL_LOG="${log_dir}/install-steamdeck.log"
      : > "$INSTALL_LOG" 2>/dev/null || INSTALL_LOG=""
    fi
  fi
}

append_log() {
  if [ -n "$INSTALL_LOG" ]; then
    printf '%s\n' "$1" >> "$INSTALL_LOG" 2>/dev/null || true
  fi
}

gui_start_progress() {
  local text="$1"
  case "$GUI_BACKEND" in
    zenity)
      GUI_FIFO="$WORK_DIR/gui.fifo"
      mkfifo "$GUI_FIFO"
      exec 3<>"$GUI_FIFO"
      GUI_FIFO_OPEN=1
      zenity --progress \
        --title="RomMulus Installer" \
        --text="$text" \
        --pulsate \
        --auto-close \
        --no-cancel \
        --width=440 \
        < "$GUI_FIFO" 3>&- >/dev/null 2>&1 &
      GUI_PROGRESS_PID=$!
      ;;
    kdialog)
      GUI_KDIALOG_REF="$(kdialog --title "RomMulus Installer" --progressbar "$text" 0 2>/dev/null || true)"
      ;;
  esac
}

gui_update() {
  local text="$1"
  case "$GUI_BACKEND" in
    zenity)
      if [ "$GUI_FIFO_OPEN" -eq 1 ] && [ -n "$GUI_PROGRESS_PID" ] && kill -0 "$GUI_PROGRESS_PID" 2>/dev/null; then
        printf '# %s\n' "$text" >&3 2>/dev/null || true
      fi
      ;;
    kdialog)
      if [ -n "$GUI_KDIALOG_REF" ]; then
        local qdbus_bin=""
        if command -v qdbus6 >/dev/null 2>&1; then
          qdbus_bin="qdbus6"
        elif command -v qdbus >/dev/null 2>&1; then
          qdbus_bin="qdbus"
        fi
        if [ -n "$qdbus_bin" ]; then
          # shellcheck disable=SC2086
          "$qdbus_bin" $GUI_KDIALOG_REF setLabelText "$text" >/dev/null 2>&1 || true
        fi
      fi
      ;;
  esac
}

gui_close_progress() {
  local mode="${1:-ok}"
  case "$GUI_BACKEND" in
    zenity)
      if [ "$GUI_FIFO_OPEN" -eq 1 ]; then
        if [ "$mode" = "ok" ]; then
          printf '100\n' >&3 2>/dev/null || true
        fi
        exec 3>&- 2>/dev/null || true
        GUI_FIFO_OPEN=0
      fi
      if [ -n "$GUI_PROGRESS_PID" ]; then
        if [ "$mode" != "ok" ] && kill -0 "$GUI_PROGRESS_PID" 2>/dev/null; then
          kill "$GUI_PROGRESS_PID" 2>/dev/null || true
        fi
        wait "$GUI_PROGRESS_PID" 2>/dev/null || true
        GUI_PROGRESS_PID=""
      fi
      ;;
    kdialog)
      if [ -n "$GUI_KDIALOG_REF" ]; then
        local qdbus_bin=""
        if command -v qdbus6 >/dev/null 2>&1; then
          qdbus_bin="qdbus6"
        elif command -v qdbus >/dev/null 2>&1; then
          qdbus_bin="qdbus"
        fi
        if [ -n "$qdbus_bin" ]; then
          # shellcheck disable=SC2086
          "$qdbus_bin" $GUI_KDIALOG_REF close >/dev/null 2>&1 || true
        fi
        GUI_KDIALOG_REF=""
      fi
      ;;
  esac
}

gui_show_info() {
  local text="$1"
  gui_close_progress ok
  case "$GUI_BACKEND" in
    zenity)
      zenity --info \
        --title="RomMulus Installer" \
        --no-markup \
        --width=440 \
        --text="$text" >/dev/null 2>&1 || true
      ;;
    kdialog)
      kdialog --title "RomMulus Installer" --msgbox "$text" >/dev/null 2>&1 || true
      ;;
  esac
}

gui_show_error() {
  local text="$1"
  GUI_ERROR_SHOWN=1
  gui_close_progress err
  if [ -n "$INSTALL_LOG" ]; then
    text="${text}"$'\n\n'"Log: ${INSTALL_LOG}"
  fi
  case "$GUI_BACKEND" in
    zenity)
      zenity --error \
        --title="RomMulus Installer — Error" \
        --no-markup \
        --width=440 \
        --text="$text" >/dev/null 2>&1 || true
      ;;
    kdialog)
      kdialog --title "RomMulus Installer — Error" --error "$text" >/dev/null 2>&1 || true
      ;;
  esac
}

log() {
  printf '[rommulus] %s\n' "$*"
  append_log "[rommulus] $*"
  gui_update "$*"
}

warn() {
  printf '[rommulus] warning: %s\n' "$*" >&2
  append_log "[rommulus] warning: $*"
}

die() {
  printf '[rommulus] error: %s\n' "$*" >&2
  append_log "[rommulus] error: $*"
  gui_show_error "$*"
  exit 1
}

while [ $# -gt 0 ]; do
  case "$1" in
    --tag|--version)
      [ $# -ge 2 ] || die "$1 requires a value"
      RELEASE_TAG="$2"
      shift 2
      ;;
    --tag=*|--version=*)
      RELEASE_TAG="${1#*=}"
      shift
      ;;
    --install-dir)
      [ $# -ge 2 ] || die "$1 requires a value"
      INSTALL_DIR="$2"
      shift 2
      ;;
    --install-dir=*)
      INSTALL_DIR="${1#*=}"
      shift
      ;;
    --steam-dir)
      [ $# -ge 2 ] || die "$1 requires a value"
      STEAM_DIR="$2"
      shift 2
      ;;
    --steam-dir=*)
      STEAM_DIR="${1#*=}"
      shift
      ;;
    --no-restart)
      NO_RESTART=1
      shift
      ;;
    --gui)
      GUI_MODE="force"
      shift
      ;;
    --no-gui)
      GUI_MODE="off"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      die "unknown option: $1 (run with --help for usage)"
      ;;
  esac
done

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/rommulus-install.XXXXXX")"
PART_FILE=""
STAGED_VDFS=()
cleanup() {
  local rc=$?
  local pair src
  if [ "$rc" -ne 0 ] && [ "$GUI_BACKEND" != "none" ] && [ "$GUI_ERROR_SHOWN" -eq 0 ]; then
    gui_show_error "Installation failed unexpectedly (exit code ${rc})."
  else
    gui_close_progress ok
  fi
  [ -n "$PART_FILE" ] && rm -f "$PART_FILE"
  for pair in "${STAGED_VDFS[@]:-}"; do
    [ -n "$pair" ] || continue
    src="${pair%%|*}"
    rm -f "$src"
  done
  rm -rf "$WORK_DIR"
}
trap cleanup EXIT

init_gui
gui_start_progress "Preparing RomMulus installation..."

for cmd in curl python3 sha256sum; do
  command -v "$cmd" >/dev/null 2>&1 || die "required command not found: $cmd"
done

case "$(uname -m)" in
  x86_64|amd64) ;;
  *) die "RomMulus AppImage requires an x86_64 Linux system (detected: $(uname -m))" ;;
esac

SCRIPT_DIR=""
if [ -n "${BASH_SOURCE[0]:-}" ] && [ -f "${BASH_SOURCE[0]}" ]; then
  SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
fi

curl_download() {
  local url="$1"
  local dest="$2"
  if [ -t 2 ]; then
    curl -fL --progress-bar -A "rommulus-steamdeck-installer" "$url" -o "$dest"
  else
    curl -fsSL -A "rommulus-steamdeck-installer" "$url" -o "$dest"
  fi
}

# --- 1. Resolve release metadata from GitHub --------------------------------
if [ "$RELEASE_TAG" = "latest" ]; then
  API_URL="https://api.github.com/repos/${REPO}/releases/latest"
else
  API_URL="https://api.github.com/repos/${REPO}/releases/tags/${RELEASE_TAG}"
fi

log "Checking GitHub release (${RELEASE_TAG}) for ${REPO}..."
RELEASE_JSON="$WORK_DIR/release.json"
curl -fsSL \
  -H "Accept: application/vnd.github+json" \
  -A "rommulus-steamdeck-installer" \
  "$API_URL" -o "$RELEASE_JSON" \
  || die "failed to fetch release metadata from ${API_URL}"

IFS=$'\t' read -r TAG_NAME APPIMAGE_NAME APPIMAGE_URL SHA_URL < <(
  python3 - "$RELEASE_JSON" <<'PYEOF'
import json, sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
tag = data.get("tag_name") or ""
assets = data.get("assets") or []

appimage = next(
    (a for a in assets if a.get("name", "").endswith("-linux-x86_64.AppImage")),
    None,
)
if appimage is None:
    appimage = next(
        (a for a in assets if a.get("name", "").endswith(".AppImage")),
        None,
    )
if not tag or appimage is None:
    sys.stderr.write("No Linux x86_64 AppImage asset found in release.\n")
    sys.exit(1)

expected_sha_name = appimage["name"] + ".sha256"
sha_asset = next(
    (a for a in assets if a.get("name") == expected_sha_name),
    None,
)
sha_url = sha_asset["browser_download_url"] if sha_asset else ""
print(f"{tag}\t{appimage['name']}\t{appimage['browser_download_url']}\t{sha_url}")
PYEOF
)

VERSION_LABEL="${TAG_NAME#v}"
log "Found RomMulus ${TAG_NAME} (${APPIMAGE_NAME})."

# --- 2. Download and verify AppImage ----------------------------------------
mkdir -p "$INSTALL_DIR"
INSTALL_DIR="$(cd -- "$INSTALL_DIR" && pwd -P)"
TARGET_APPIMAGE="${INSTALL_DIR}/RomMulus-${VERSION_LABEL}-x86_64.AppImage"
SYMLINK_APPIMAGE="${INSTALL_DIR}/RomMulus.AppImage"

if [ -x "$TARGET_APPIMAGE" ] && [ -n "$SHA_URL" ]; then
  SHA_FILE="$WORK_DIR/appimage.sha256"
  if curl -fsSL -A "rommulus-steamdeck-installer" "$SHA_URL" -o "$SHA_FILE"; then
    EXPECTED_SHA="$(awk '{print $1; exit}' "$SHA_FILE")"
    ACTUAL_SHA="$(sha256sum "$TARGET_APPIMAGE" | awk '{print $1}')"
    if [ -n "$EXPECTED_SHA" ] && [ "$EXPECTED_SHA" = "$ACTUAL_SHA" ]; then
      log "RomMulus ${TAG_NAME} is already downloaded and verified."
    else
      rm -f "$TARGET_APPIMAGE"
    fi
  fi
fi

if [ ! -x "$TARGET_APPIMAGE" ]; then
  PART_FILE="${TARGET_APPIMAGE}.part.$$"
  log "Downloading ${APPIMAGE_NAME}..."
  curl_download "$APPIMAGE_URL" "$PART_FILE" \
    || die "failed to download ${APPIMAGE_URL}"

  if [ -n "$SHA_URL" ]; then
    SHA_FILE="$WORK_DIR/appimage.sha256"
    curl -fsSL -A "rommulus-steamdeck-installer" "$SHA_URL" -o "$SHA_FILE" \
      || die "failed to download checksum file ${SHA_URL}"
    EXPECTED_SHA="$(awk '{print $1; exit}' "$SHA_FILE")"
    ACTUAL_SHA="$(sha256sum "$PART_FILE" | awk '{print $1}')"
    [ -n "$EXPECTED_SHA" ] || die "checksum file was empty"
    if [ "$EXPECTED_SHA" != "$ACTUAL_SHA" ]; then
      die "SHA-256 mismatch! expected=${EXPECTED_SHA} actual=${ACTUAL_SHA}"
    fi
    log "SHA-256 verified (${ACTUAL_SHA:0:12}...)."
  else
    warn "release has no .sha256 asset; skipping checksum verification."
  fi

  chmod 0755 "$PART_FILE"
  mv -f "$PART_FILE" "$TARGET_APPIMAGE"
  PART_FILE=""
fi

ln -sfn "$TARGET_APPIMAGE" "$SYMLINK_APPIMAGE"
log "Installed ${TARGET_APPIMAGE} (linked at ${SYMLINK_APPIMAGE})."

# Clean up superseded RomMulus AppImage versions in INSTALL_DIR to save space.
for old in "${INSTALL_DIR}"/RomMulus-*-x86_64.AppImage; do
  [ -e "$old" ] || continue
  if [ "$old" != "$TARGET_APPIMAGE" ]; then
    rm -f "$old"
    log "Removed previous version: $(basename -- "$old")"
  fi
done

# --- 3. Obtain Steam & Desktop artwork assets -------------------------------
ART_DIR="$WORK_DIR/artwork"
mkdir -p "$ART_DIR"
ART_FILES=(icon.png logo.png grid.png grid_portrait.png hero.png)

is_valid_png() {
  python3 - "$1" <<'PYEOF'
import sys
with open(sys.argv[1], "rb") as f:
    sys.exit(0 if f.read(8) == b"\x89PNG\r\n\x1a\n" else 1)
PYEOF
}

LOCAL_ART_DIR=""
if [ -n "$SCRIPT_DIR" ] && [ -d "$SCRIPT_DIR/../artwork/steam" ]; then
  LOCAL_ART_DIR="$(cd -- "$SCRIPT_DIR/../artwork/steam" && pwd -P)"
fi

log "Fetching RomMulus icon and Steam banner artwork..."
for fname in "${ART_FILES[@]}"; do
  dest="$ART_DIR/$fname"
  if [ -n "$LOCAL_ART_DIR" ] && [ -f "$LOCAL_ART_DIR/$fname" ]; then
    cp "$LOCAL_ART_DIR/$fname" "$dest"
  else
    tag_url="https://raw.githubusercontent.com/${REPO}/${TAG_NAME}/artwork/steam/${fname}"
    main_url="https://raw.githubusercontent.com/${REPO}/main/artwork/steam/${fname}"
    if ! curl -fsSL -A "rommulus-steamdeck-installer" "$tag_url" -o "$dest" 2>/dev/null; then
      curl -fsSL -A "rommulus-steamdeck-installer" "$main_url" -o "$dest" \
        || die "failed to download artwork asset ${fname} from ${tag_url} or ${main_url}"
    fi
  fi
  is_valid_png "$dest" || die "downloaded artwork asset is not a valid PNG: ${fname}"
done

# --- 4. Install Desktop Mode icon and .desktop launcher ---------------------
ICON_DEST="$HOME/.local/share/icons/rommulus.png"
HICOLOR_ICON_DEST="$HOME/.local/share/icons/hicolor/512x512/apps/com.devduford.rommulus.png"
DESKTOP_DEST="$HOME/.local/share/applications/rommulus.desktop"

mkdir -p "$(dirname -- "$ICON_DEST")" "$(dirname -- "$HICOLOR_ICON_DEST")" "$(dirname -- "$DESKTOP_DEST")"
install -m 0644 "$ART_DIR/icon.png" "$ICON_DEST"
install -m 0644 "$ART_DIR/icon.png" "$HICOLOR_ICON_DEST"

cat > "$DESKTOP_DEST" <<EOF
[Desktop Entry]
Version=1.0
Type=Application
Name=RomMulus
GenericName=ROM Collection Player
Comment=Browse and play your ROM collections from a RomM server
Exec=${SYMLINK_APPIMAGE}
Icon=${ICON_DEST}
Terminal=false
Categories=Game;Emulator;
Keywords=rom;retro;emulation;romm;libretro;
StartupNotify=true
EOF
chmod 0755 "$DESKTOP_DEST"
log "Installed Desktop Mode entry at ${DESKTOP_DEST}."

# --- 5. Detect Steam installation and configure shortcut + artwork ----------
if [ -z "$STEAM_DIR" ]; then
  for candidate in \
    "$HOME/.local/share/Steam" \
    "$HOME/.steam/steam" \
    "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    if [ -d "$candidate/userdata" ]; then
      STEAM_DIR="$candidate"
      break
    fi
  done
fi

if [ -z "$STEAM_DIR" ] || [ ! -d "$STEAM_DIR/userdata" ]; then
  warn "Steam userdata directory not found; skipping Non-Steam Game shortcut setup."
  log "Done! Launch RomMulus from ${SYMLINK_APPIMAGE} or Desktop Mode applications."
  gui_show_info "RomMulus ${TAG_NAME} has been installed to:
${SYMLINK_APPIMAGE}

Steam userdata was not detected, so the Steam shortcut step was skipped. You can still launch RomMulus from the Applications menu or add ${SYMLINK_APPIMAGE} as a Non-Steam Game."
  exit 0
fi

USER_DIRS=()
for d in "$STEAM_DIR"/userdata/*; do
  [ -d "$d" ] || continue
  uid="$(basename -- "$d")"
  if [[ "$uid" =~ ^[0-9]+$ ]] && [ "$uid" != "0" ]; then
    USER_DIRS+=("$d")
  fi
done

if [ "${#USER_DIRS[@]}" -eq 0 ]; then
  warn "No Steam user profiles found under ${STEAM_DIR}/userdata; skipping shortcut setup."
  gui_show_info "RomMulus ${TAG_NAME} has been installed to:
${SYMLINK_APPIMAGE}

No Steam user profile was found yet. Sign into Steam once and re-run this installer to add the Game Mode shortcut automatically."
  exit 0
fi

APPID="$(
  python3 - "$SYMLINK_APPIMAGE" <<'PYEOF'
import sys, zlib
exe = f'"{sys.argv[1]}"'
name = "RomMulus"
print((zlib.crc32((exe + name).encode("utf-8")) | 0x80000000) & 0xFFFFFFFF)
PYEOF
)"

STAGED_VDFS=()
for udir in "${USER_DIRS[@]}"; do
  uid="$(basename -- "$udir")"
  cfg_dir="${udir}/config"
  grid_dir="${cfg_dir}/grid"
  mkdir -p "$grid_dir"

  install -m 0644 "$ART_DIR/grid.png"          "${grid_dir}/${APPID}.png"
  install -m 0644 "$ART_DIR/grid_portrait.png" "${grid_dir}/${APPID}p.png"
  install -m 0644 "$ART_DIR/hero.png"          "${grid_dir}/${APPID}_hero.png"
  install -m 0644 "$ART_DIR/logo.png"          "${grid_dir}/${APPID}_logo.png"
  install -m 0644 "$ART_DIR/icon.png"          "${grid_dir}/${APPID}_icon.png"

  vdf_path="${cfg_dir}/shortcuts.vdf"
  staged_path="${cfg_dir}/shortcuts.vdf.new.$$"

  status="$(
    python3 - "$vdf_path" "$staged_path" "$SYMLINK_APPIMAGE" "$INSTALL_DIR" "$ICON_DEST" "$APPID" <<'PYEOF'
import os, shutil, struct, sys, time

vdf_path, staged_path, symlink_exe, start_dir, icon_path, appid_str = sys.argv[1:7]
appid = int(appid_str)
quoted_exe = f'"{symlink_exe}"'
start_dir_slash = start_dir.rstrip("/") + "/"
appname = "RomMulus"


def parse_bvdf(buf: bytes, pos: int = 0):
    items = []
    while pos < len(buf):
        t = buf[pos]
        pos += 1
        if t == 0x08:
            break
        end = buf.index(0x00, pos)
        key = buf[pos:end].decode("utf-8", errors="replace")
        pos = end + 1
        if t == 0x00:
            val, pos = parse_bvdf(buf, pos)
            items.append((t, key, val))
        elif t == 0x01:
            end = buf.index(0x00, pos)
            val = buf[pos:end].decode("utf-8", errors="replace")
            pos = end + 1
            items.append((t, key, val))
        elif t == 0x02:
            val = struct.unpack("<I", buf[pos:pos + 4])[0]
            pos += 4
            items.append((t, key, val))
        else:
            raise ValueError(f"Unsupported binary VDF type byte 0x{t:02x} at offset {pos - 1}")
    return items, pos


def dump_bvdf(items) -> bytes:
    out = bytearray()
    for t, key, val in items:
        out.append(t)
        out.extend(key.encode("utf-8"))
        out.append(0x00)
        if t == 0x00:
            out.extend(dump_bvdf(val))
        elif t == 0x01:
            out.extend(val.encode("utf-8"))
            out.append(0x00)
        elif t == 0x02:
            out.extend(struct.pack("<I", val & 0xFFFFFFFF))
    out.append(0x08)
    return bytes(out)


def field_map(entry):
    return {k.lower(): (t, k, v) for t, k, v in entry}


def is_rommulus_entry(entry) -> bool:
    fm = field_map(entry)
    name = (fm.get("appname", (None, None, ""))[2] or "").strip().lower()
    exe = (fm.get("exe", (None, None, ""))[2] or "").strip().strip('"').lower()
    if name == "rommulus":
        return True
    if "rommulus" in exe and exe.endswith(".appimage"):
        return True
    if name.startswith("rommulus") and name.endswith(".appimage"):
        return True
    return False


def build_new_entry():
    return [
        (0x02, "appid", appid),
        (0x01, "AppName", appname),
        (0x01, "Exe", quoted_exe),
        (0x01, "StartDir", start_dir_slash),
        (0x01, "icon", icon_path),
        (0x01, "ShortcutPath", ""),
        (0x01, "LaunchOptions", ""),
        (0x02, "IsHidden", 0),
        (0x02, "AllowDesktopConfig", 1),
        (0x02, "AllowOverlay", 1),
        (0x02, "OpenVR", 0),
        (0x02, "Devkit", 0),
        (0x01, "DevkitGameID", ""),
        (0x02, "DevkitOverrideAppID", 0),
        (0x02, "LastPlayTime", 0),
        (0x01, "FlatpakAppID", ""),
        (0x01, "sortas", ""),
        (0x00, "tags", []),
    ]


if os.path.isfile(vdf_path) and os.path.getsize(vdf_path) > 0:
    raw = open(vdf_path, "rb").read()
    root, endpos = parse_bvdf(raw)
    if endpos != len(raw) or dump_bvdf(root) != raw:
        raise RuntimeError(f"Refusing to modify {vdf_path}: binary VDF round-trip check failed")
else:
    raw = b""
    root = [(0x00, "shortcuts", [])]

shortcuts_idx = next(
    (i for i, (t, k, _) in enumerate(root) if t == 0x00 and k.lower() == "shortcuts"),
    None,
)
if shortcuts_idx is None:
    shortcuts_idx = len(root)
    root.append((0x00, "shortcuts", []))

_, sc_key, entries = root[shortcuts_idx]

match_idx = None
for idx, (et, ek, ev) in enumerate(entries):
    if et == 0x00 and is_rommulus_entry(ev):
        match_idx = idx
        break

if match_idx is not None:
    et, ek, ev = entries[match_idx]
    updates = {
        "appid": (0x02, appid),
        "appname": (0x01, appname),
        "exe": (0x01, quoted_exe),
        "startdir": (0x01, start_dir_slash),
        "icon": (0x01, icon_path),
    }
    seen = set()
    updated_fields = []
    for ft, fk, fv in ev:
        lk = fk.lower()
        if lk in updates:
            nt, nv = updates[lk]
            updated_fields.append((nt, fk, nv))
            seen.add(lk)
        else:
            updated_fields.append((ft, fk, fv))
    for lk, (nt, nv) in updates.items():
        if lk not in seen:
            canon = {"appid": "appid", "appname": "AppName", "exe": "Exe", "startdir": "StartDir", "icon": "icon"}[lk]
            updated_fields.insert(0, (nt, canon, nv))
    entries[match_idx] = (et, ek, updated_fields)
else:
    numeric_keys = [int(ek) for _, ek, _ in entries if ek.isdigit()]
    next_key = str(max(numeric_keys) + 1) if numeric_keys else "0"
    entries.append((0x00, next_key, build_new_entry()))

root[shortcuts_idx] = (0x00, sc_key, entries)
new_raw = dump_bvdf(root)

# Verify the newly serialized file parses cleanly.
_, verify_end = parse_bvdf(new_raw)
if verify_end != len(new_raw):
    raise RuntimeError("Serialized shortcuts.vdf failed self-check")

if new_raw == raw:
    print("unchanged")
else:
    if raw:
        backup_path = f"{vdf_path}.bak.{int(time.time())}"
        shutil.copy2(vdf_path, backup_path)
    with open(staged_path, "wb") as f:
        f.write(new_raw)
    if os.path.exists(vdf_path):
        shutil.copymode(vdf_path, staged_path)
    else:
        os.chmod(staged_path, 0o644)
    print("changed")
PYEOF
  )"

  if [ "$status" = "changed" ]; then
    STAGED_VDFS+=("${staged_path}|${vdf_path}")
    log "Prepared updated Steam shortcut for user ${uid} (AppID ${APPID})."
  else
    log "Steam shortcut for user ${uid} (AppID ${APPID}) is already up to date."
  fi
done

commit_staged_vdfs() {
  local pair src dst
  for pair in "${STAGED_VDFS[@]}"; do
    src="${pair%%|*}"
    dst="${pair#*|}"
    mv -f "$src" "$dst"
  done
  STAGED_VDFS=()
}

# --- 6. Apply shortcuts.vdf safely around Steam -----------------------------
if [ "${#STAGED_VDFS[@]}" -gt 0 ]; then
  steam_service_active=0
  steam_proc_running=0

  if command -v systemctl >/dev/null 2>&1 \
     && systemctl --user is-active --quiet steam-launcher.service 2>/dev/null; then
    steam_service_active=1
  elif pgrep -x steam >/dev/null 2>&1; then
    steam_proc_running=1
  fi

  if [ "$NO_RESTART" -eq 1 ]; then
    commit_staged_vdfs
    if [ "$steam_service_active" -eq 1 ] || [ "$steam_proc_running" -eq 1 ]; then
      warn "Steam is running (--no-restart set). Restart Steam to load the updated shortcut."
    fi
  elif [ "$steam_service_active" -eq 1 ]; then
    # In SteamOS Game Mode, gamescope-session.target Upholds steam-launcher.service,
    # so stopping it shuts Steam down cleanly and systemd starts it right back up.
    # Commit the staged shortcuts.vdf immediately once stop completes so the newly
    # launched Steam client reads the updated shortcut.
    log "Restarting Steam Game Mode (steam-launcher.service) to load shortcut..."
    systemctl --user stop steam-launcher.service
    commit_staged_vdfs
  elif [ "$steam_proc_running" -eq 1 ]; then
    log "Stopping Steam to safely apply shortcuts.vdf..."
    steam -shutdown >/dev/null 2>&1 || true
    for _ in $(seq 1 30); do
      pgrep -x steam >/dev/null 2>&1 || break
      sleep 1
    done
    if pgrep -x steam >/dev/null 2>&1; then
      warn "Steam did not exit within 30s; writing shortcuts.vdf anyway. Please restart Steam."
      commit_staged_vdfs
    else
      commit_staged_vdfs
      log "Starting Steam..."
      nohup steam 3>&- >/dev/null 2>&1 &
    fi
  else
    commit_staged_vdfs
  fi
fi

log "RomMulus ${TAG_NAME} is installed! Open Steam -> Library -> Non-Steam -> RomMulus."
gui_show_info "RomMulus ${TAG_NAME} is installed and ready!

Return to Gaming Mode (or open Steam → Library → Non-Steam → RomMulus) to play.

Re-run this installer anytime to update to the latest release."
