#!/usr/bin/env python3
"""Packages a reproducible, ready-to-extract Nintendo DSi SD Card Bundle for RomMulus:
  - RomMulus.nds
  - _nds/nds-bootstrap-release.nds + _nds/nds-bootstrap-hb-release.nds
  - _nds/rommulus/emulators/<16 verified third-party DS/DSi emulators>
  - SNEmulDS 0.6d TWL/DSP/SDD1 binaries alongside snemulds-shim.nds + snemulds-shim.ini
  - THIRD_PARTY_LICENSES.txt crediting all bundled third-party projects
  - Pre-created roms/, data/, and _gba/ directory structure

All upstream URLs are pinned to verified release tags / commit SHAs AND checked against
pinned SHA-256 digests for reproducible, tamper-evident CI builds.
Output: dsi/dist/RomMulus-DSi-SD-Bundle.zip
"""

import hashlib
import io
import os
import sys
import time
import urllib.error
import urllib.request
import zipfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DSI_DIR = os.path.dirname(SCRIPT_DIR)
DIST_DIR = os.path.join(DSI_DIR, "dist")
ROM_PATH = os.path.join(DIST_DIR, "RomMulus.nds")
OUT_ZIP = os.path.join(DIST_DIR, "RomMulus-DSi-SD-Bundle.zip")
CACHE_DIR = os.path.join(DSI_DIR, "build", "emu-cache")

HEADERS = {"User-Agent": "RomMulus-DSi-Packager/1.0"}

# Pinned TWiLightMenu++ commit providing DSi-enhanced GameYob & GBARunner2 DSP/No-DSP builds
TWLM_SHA = "f40a056d1af930adbda52850f41ef9fd3f16a059"

# Pinned SHA-256 digests for every downloaded upstream artifact
PINNED_SHA256: dict[str, str] = {
    "nds-bootstrap-v2.17.0.zip": "d4ff8d797787c42e820c6ec599f53e738ad9da7d8c3ce6ab9d86101c2e1cfbf8",
    "GBARunner2_arm7dldi_dsi.nds": "fc08371d8d124181cc06a78cb2b628b982ca9e3ecd351de4201d7fdf38b16201",
    "GBARunner2_arm7dldi_nodsp_dsi.nds": "ebdecf773fc211fe054a414734ae252b3a9846827f7780bce15e507d96ad8b3f",
    "gameyob.nds": "357d1dfaed138240f78076efce1bda11e5ac43926a8d773ac129b4e1632fc1ac",
    "nesDS.nds": "746bd85d0cd040e37e44438f06f9027a3221c57df0f8135abd46e6e2a6864da8",
    "snemulds-shim.nds": "6a0b2e3003f43c016a417ec3eb183b4714a5db846aaae30f0b4fa05d5de97f63",
    "snemulds-shim.ini": "68b7748a541bec1eba9be25074fb70261dd63a577c2daadb6a81905ff67c4dfc",
    "jEnesisDSPlus.nds": "1416b68c09ccf7e4c5dd6bbca8ec70c6f5499f0b3470b0ab2b3803aa1f2628a0",
    "PicoDriveTWL.nds": "e03f6ec0bac4d755615cd7810475f14ea60386b28e691e910a848872cb2c0840",
    "StellaDS.nds": "541523ed405f5b7dd59cfc867cfbacc2042cd6420a414d7168abb39ac16a3e6d",
    "A5200DS.nds": "e05929835683978623ae32f1f5ac87298b9a638dc2e8b5d8fe01bb5793cfc865",
    "A7800DS.nds": "8a93662b257e1d82f675337878c98d70350e856a104397112bcb948516cfcd38",
    "ColecoDS.nds": "565ea5cc6dbfd4651519d34199f62128fb8471366be870cfe0e11abe2a9a3fad",
    "NINTV-DS.nds": "da1bb1640211fe892d0c92147c7ff6e15ae5134b9f41be5796d5f4d27e028865",
    "PokeMini.nds": "a8cacbcda68c23dec8d23254d31afb36bbc13af7638ebc2f70079e8aab07bd64",
    "S8DS-v1.1.9.zip": "48ee068ba0e146edaef597f5d52cae4f8ff0ab18963ea6e017d28ace68092f57",
    "NitroGrafx-v0.9.2.zip": "2876cbe6b34a8e5f154f9be88c1e1e22260fafb7fa02af9ef79018563065fe3f",
    "NitroSwan-v0.7.8.zip": "858e01adb3f341389877f65124c6c0cd644dfdfd036f16ede98a05d7dfad9d3a",
    "NGPDS-v0.6.0.zip": "7e8981155fa6ed01657334127a013cdb8d910d4747cf0ce0ea70a1281010711d",
    "SNEmulDS_AIO.zip": "c724b062aa209ec7c01688effaf761104befb42056f3bc6ce491d6bf6b42cabb",
}

THIRD_PARTY_LICENSES = f"""RomMulus for Nintendo DSi — Third-Party Software & Licenses
==========================================================

RomMulus is licensed under GNU GPL v3.0 (https://github.com/DEV-DUFORD/rommulus).
This SD Bundle packages the following independent third-party DS/DSi emulator binaries
(launched as separate executables via nds-bootloader) so every supported system works
out of the box on original Nintendo DSi hardware:

- nds-bootstrap v2.17.0 (GPL-3.0)
  https://github.com/DS-Homebrew/nds-bootstrap
- GBARunner2 (DSi DSP & No-DSP builds, TWiLightMenu {TWLM_SHA[:10]})
  Free software (no explicit OSI license file in upstream repository — see upstream repo):
  https://github.com/Gericom/GBARunner2 / https://github.com/DS-Homebrew/TWiLightMenu
- GameYob DS (DSi-enhanced build, TWiLightMenu {TWLM_SHA[:10]}) (MIT License)
  Copyright (c) 2013 Drenn & contributors.
  Permission is hereby granted, free of charge, to any person obtaining a copy of this
  software and associated documentation files, to deal in the Software without restriction,
  including without limitation the rights to use, copy, modify, merge, publish, distribute,
  sublicense, and/or sell copies of the Software, subject to preserving this notice.
  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
  https://github.com/Drenn1/GameYob / https://github.com/DS-Homebrew/TWiLightMenu
- nesDS v2.1 (Public Domain)
  https://github.com/DS-Homebrew/NesDS
- snemulds-shim v0.16 (GPL-3.0) & SNEmulDS 0.6d TWL/DSP/SDD1 (GPL-2.0)
  https://github.com/Sanrax/snemulds-shim / https://github.com/cotodevel/SnemulDS
- jEnesisDSPlus v0.8.1 (open-source ASM patches applied to closed-source freeware
  jEnesisDS 0.7.4 by Lordus; see upstream repository for terms)
  https://github.com/DS-Homebrew/jEnesisDSPlus
- PicoDriveTWL v2.1.0 (BSD / MAME-like / GPL components; see upstream repository
  and source headers)
  https://github.com/DS-Homebrew/PicoDriveTWL
- S8DS v1.1.9, NitroGrafx v0.9.2, NitroSwan v0.7.8, NGPDS v0.6.0
  By FluBBaOfWard (no explicit OSI license file in upstream repositories — see upstream repos):
  https://github.com/FluBBaOfWard
- StellaDS 8.5 & A7800DS 5.3 (GPL-2.0)
  Copyright (c) Dave Bernazzani (wavemotion-dave) & contributors:
  https://github.com/wavemotion-dave/StellaDS / https://github.com/wavemotion-dave/A7800DS
- A5200DS 4.0, ColecoDS 11.2, NINTV-DS 6.4
  Copyright (c) Dave Bernazzani (wavemotion-dave).
  Upstream credits preserved per redistribution terms: Alekmaul (A5200DS & ColecoDS),
  Marat Fayzullin (ColEM core in ColecoDS), FluBBa / Fredrik Ahlstrom (sound drivers
  in ColecoDS), and Kyle Davis (BLISS core in NINTV-DS).
  A5200DS and ColecoDS carry non-commercial redistribution terms — see upstream repositories:
  https://github.com/wavemotion-dave
- PokeMini 0.60-arg (GPL-3.0)
  https://github.com/DS-Homebrew/PokeMini
- nds-bootloader & bootstub (GPL-2.0+)
  https://github.com/DS-Homebrew/TWiLightMenu / https://github.com/devkitPro/nds-hb-menu
- 7-Zip LZMA/7z ANSI-C SDK (Public Domain)
  https://github.com/ip7z/7zip
- BlocksDS SDK, libnds, dswifi, mbedTLS, libcurl, zlib, stb_image, nlohmann/json
  https://blocksds.skylyrac.net/
"""


def fetch_bytes(url: str, retries: int = 3) -> bytes:
    last_err: Exception | None = None
    for attempt in range(1, retries + 1):
        try:
            req = urllib.request.Request(url, headers=HEADERS)
            with urllib.request.urlopen(req, timeout=90) as resp:
                return resp.read()
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_err = exc
            if attempt < retries:
                delay = 2 * attempt
                print(f"    retry {attempt}/{retries - 1} after {exc} (sleeping {delay}s)...", flush=True)
                time.sleep(delay)
    raise RuntimeError(f"Failed downloading {url}: {last_err}")


def verify_sha256(key: str, data: bytes) -> None:
    expected = PINNED_SHA256.get(key)
    if not expected:
        raise RuntimeError(f"Missing pinned SHA-256 entry for {key}")
    actual = hashlib.sha256(data).hexdigest()
    if actual != expected:
        raise RuntimeError(
            f"SHA-256 mismatch for {key}: expected {expected}, got {actual}"
        )


def download_cached(key: str, url: str) -> bytes:
    os.makedirs(CACHE_DIR, exist_ok=True)
    path = os.path.join(CACHE_DIR, key)
    if os.path.exists(path) and os.path.getsize(path) > 0:
        with open(path, "rb") as f:
            cached = f.read()
        try:
            verify_sha256(key, cached)
            return cached
        except RuntimeError as exc:
            print(f"  cached {key} failed verification ({exc}); re-downloading...", flush=True)
            os.remove(path)

    print(f"  downloading {key} <- {url}", flush=True)
    data = fetch_bytes(url)
    verify_sha256(key, data)
    tmp_path = f"{path}.tmp.{os.getpid()}"
    with open(tmp_path, "wb") as f:
        f.write(data)
    os.replace(tmp_path, path)
    return data


def extract_from_zip_bytes(zip_bytes: bytes, want_names: list[str], label: str) -> dict[str, bytes]:
    found: dict[str, bytes] = {}
    want_lower = {w.lower(): w for w in want_names}
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            norm = info.filename.replace("\\", "/")
            if norm.startswith("__MACOSX/") or "/__MACOSX/" in norm:
                continue
            base = os.path.basename(norm)
            if base.startswith("._"):
                continue
            base_l = base.lower()
            if base_l in want_lower and want_lower[base_l] not in found:
                found[want_lower[base_l]] = zf.read(info)
    missing = [w for w in want_names if w not in found]
    if missing:
        raise RuntimeError(f"Missing expected files in {label}: {', '.join(missing)}")
    return found


def make_zip_info(arc_path: str, is_dir: bool = False) -> zipfile.ZipInfo:
    zi = zipfile.ZipInfo(filename=arc_path, date_time=(2026, 1, 1, 0, 0, 0))
    zi.create_system = 3  # Unix POSIX attributes
    if is_dir:
        zi.compress_type = zipfile.ZIP_STORED
        zi.external_attr = (0o040755 << 16) | 0x10
    else:
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = 0o100644 << 16
    return zi


def main() -> int:
    if not os.path.exists(ROM_PATH):
        print(f"ERROR: {ROM_PATH} not found. Run dsi/scripts/build-dsi.sh first.", file=sys.stderr)
        return 1

    bundle_files: dict[str, bytes] = {}
    with open(ROM_PATH, "rb") as f:
        bundle_files["RomMulus.nds"] = f.read()
    bundle_files["THIRD_PARTY_LICENSES.txt"] = THIRD_PARTY_LICENSES.encode("utf-8")

    # 1. nds-bootstrap v2.17.0 (retail DS + homebrew launcher)
    print("==> Fetching nds-bootstrap v2.17.0...")
    ndsb_zip = download_cached(
        "nds-bootstrap-v2.17.0.zip",
        "https://github.com/DS-Homebrew/nds-bootstrap/releases/download/v2.17.0/nds-bootstrap.zip",
    )
    ndsb_bins = extract_from_zip_bytes(
        ndsb_zip,
        ["nds-bootstrap-release.nds", "nds-bootstrap-hb-release.nds"],
        "nds-bootstrap-v2.17.0.zip",
    )
    for name, data in ndsb_bins.items():
        bundle_files[f"_nds/{name}"] = data

    # 2. Pinned direct single-.nds third-party emulators
    direct_emus = [
        ("GBARunner2_arm7dldi_dsi.nds", f"https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/{TWLM_SHA}/7zfile/DSi%20-%20SD%20card%20users/_nds/GBARunner2_arm7dldi_dsi.nds"),
        ("GBARunner2_arm7dldi_nodsp_dsi.nds", f"https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/{TWLM_SHA}/7zfile/DSi%20-%20SD%20card%20users/_nds/GBARunner2_arm7dldi_nodsp_dsi.nds"),
        ("gameyob.nds", f"https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/{TWLM_SHA}/7zfile/Virtual%20Console%20(DSi%20or%20Flashcard)/_nds/TWiLightMenu/emulators/gameyob.nds"),
        ("nesDS.nds", "https://github.com/DS-Homebrew/NesDS/releases/download/v2.1/nesDS.nds"),
        ("snemulds-shim.nds", "https://github.com/Sanrax/snemulds-shim/releases/download/v0.16/snemulds-shim.nds"),
        ("jEnesisDSPlus.nds", "https://github.com/DS-Homebrew/jEnesisDSPlus/releases/download/v0.8.1/jEnesisDSPlus.nds"),
        ("PicoDriveTWL.nds", "https://github.com/DS-Homebrew/PicoDriveTWL/releases/download/v2.1.0/PicoDriveTWL.nds"),
        ("StellaDS.nds", "https://github.com/wavemotion-dave/StellaDS/releases/download/8.5/StellaDS.nds"),
        ("A5200DS.nds", "https://github.com/wavemotion-dave/A5200DS/releases/download/4.0/A5200DS.nds"),
        ("A7800DS.nds", "https://github.com/wavemotion-dave/A7800DS/releases/download/5.3/A7800DS.nds"),
        ("ColecoDS.nds", "https://github.com/wavemotion-dave/ColecoDS/releases/download/11.2/ColecoDS.nds"),
        ("NINTV-DS.nds", "https://github.com/wavemotion-dave/NINTV-DS/releases/download/6.4/NINTV-DS.nds"),
        ("PokeMini.nds", "https://github.com/DS-Homebrew/PokeMini/releases/download/0.60-arg/PokeMini.nds"),
    ]

    print("==> Fetching pinned direct .nds third-party emulators...")
    for fname, url in direct_emus:
        bundle_files[f"_nds/rommulus/emulators/{fname}"] = download_cached(fname, url)

    # 3. Pinned ZIP-packaged third-party emulators
    zip_emus = [
        ("S8DS-v1.1.9.zip", "https://github.com/FluBBaOfWard/S8DS/releases/download/v1.1.9/S8DS.zip", ["S8DS.nds"]),
        ("NitroGrafx-v0.9.2.zip", "https://github.com/FluBBaOfWard/NitroGrafx/releases/download/v0.9.2/NitroGrafx0_9_2.zip", ["NitroGrafx.nds"]),
        ("NitroSwan-v0.7.8.zip", "https://github.com/FluBBaOfWard/NitroSwan/releases/download/v0.7.8/NitroSwan.zip", ["NitroSwan.nds"]),
        ("NGPDS-v0.6.0.zip", "https://github.com/FluBBaOfWard/NGPDS/releases/download/v0.6.0/NGPDS.zip", ["NGPDS.nds"]),
        ("SNEmulDS_AIO.zip", "https://sanrax.github.io/flashcart-guides/assets/SNEmulDS_0.6a_0.6d_Stable_DSP1_SDD1.zip",
         ["SNEmulDS.srl", "SNEmulDS.nds", "SNEmulDS_dsp.srl", "SNEmulDS_dsp.nds", "SNEmulDS_sdd1.srl", "SNEmulDS_sdd1.nds"]),
    ]

    print("==> Fetching pinned ZIP-packaged third-party emulators...")
    for zkey, url, want in zip_emus:
        zb = download_cached(zkey, url)
        extracted = extract_from_zip_bytes(zb, want, zkey)
        for name, data in extracted.items():
            bundle_files[f"_nds/rommulus/emulators/{name}"] = data

    # Include pinned snemulds-shim.ini so SNEmulDS 0.6d TWL boots cleanly on DSi SD
    shim_ini = download_cached(
        "snemulds-shim.ini",
        f"https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/{TWLM_SHA}/7zfile/Virtual%20Console%20(DSi%20or%20Flashcard)/_nds/TWiLightMenu/emulators/snemulds-shim.ini",
    )
    bundle_files["_nds/rommulus/emulators/snemulds-shim.ini"] = shim_ini

    # Write final SD Bundle ZIP atomically with proper POSIX permissions
    os.makedirs(DIST_DIR, exist_ok=True)
    tmp_zip = f"{OUT_ZIP}.tmp.{os.getpid()}"
    with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as out:
        for arc_path in sorted(bundle_files.keys()):
            out.writestr(make_zip_info(arc_path, is_dir=False), bundle_files[arc_path])
        # Pre-create standard ROM & emulator data folders
        for d in [
            "_nds/nds-bootstrap/",
            "_nds/rommulus/cache/covers/",
            "_gba/",
            "data/s8ds/",
            "data/NitroGrafx/",
            "data/nitroswan/",
            "data/ngpds/",
            "roms/nds/saves/",
            "roms/gba/",
            "roms/gb/",
            "roms/gbc/",
            "roms/nes/",
            "roms/snes/",
            "roms/genesis/",
            "roms/sms/",
            "roms/gg/",
            "roms/tg16/",
            "roms/ws/",
            "roms/ngp/",
            "roms/a26/",
            "roms/a52/",
            "roms/a78/",
            "roms/col/",
            "roms/int/",
            "roms/pokemini/",
        ]:
            out.writestr(make_zip_info(d, is_dir=True), b"")
    os.replace(tmp_zip, OUT_ZIP)

    size_mb = os.path.getsize(OUT_ZIP) / (1024 * 1024)
    print(f"==> Packaged {len(bundle_files)} files into {OUT_ZIP} ({size_mb:.2f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
