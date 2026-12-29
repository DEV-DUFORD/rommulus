# RomMulus for Nintendo DSi

<p align="center">
  <img src="../docs/images/nintendo-dsi.webp" alt="RomMulus for Nintendo DSi & DSi XL — Dual-Screen Library, First-Class DS & Cloud Saves, and 16 Bundled Retro Emulators" width="100%" />
</p>

Native Nintendo DSi / DSi XL client for [RomM](https://github.com/rommapp/romm) built in C++17 with **BlocksDS**, `libnds`, `dswifi` (native DSi **WPA2** Wi-Fi + lwIP), `libcurl`, `mbedTLS 3.6`, `zlib`, `stb_image`, and an embedded ARM7/ARM9 `nds-bootloader` chainloader — designed around the same dual-screen philosophy as the [Nintendo 3DS port](../3ds/README.md).

## Highlights

- **Dual-Screen Native Design (`256×192` × 2)**:
  - **Top Screen (Crisp 2D Cover Showcase)**: Framed `90×120` aspect-preserving cover art card (using RomM's fast `coverSmall` thumbnails) paired with wrapped proportional UTF-8 title, compact console slug badge, SD/Cloud status, file size/year, and full wrapped ROM filename; live scannable **QR Code** for RomM 5.1+ Phone/OIDC Sign-In; and live Wi-Fi / Clock / DSi Battery status bar.
  - **Bottom Screen (Double-Buffered RGB555 Touch + D-Pad UI)**: 6-tab navigation bar (`Home`, `Platforms`, `Collections`, `Search`, `Local SD`, `Settings`), Game Detail action deck, Save Picker, Save Conflict modal, in-app **DSi Emulator Manager**, **BIOS / Firmware Manager**, and a full resistive-touchscreen + D-Pad **QWERTY On-Screen Keyboard** (with URL quick pills `https://`, `http://`, `.net`, `.com`).
  - **Fast Debounced Cover Cache**: Fetches only the single focused game's tiny `coverSmall` (~45 KB) after scrolling settles (~0.3 s), caching pre-converted ABGR1555 `.dtex` bitmaps on SD (`sd:/_nds/rommulus/cache/covers/`) with a 24-entry RAM LRU for zero-stutter 60 FPS browsing.
- **Native DSi WPA2 Wi-Fi, Lid Sleep/Wake & TLS 1.2/1.3**:
  - Uses BlocksDS `dswifi` (`INIT_ONLY | WIFI_ATTEMPT_DSI_MODE`) so your DSi connects directly to modern **WPA2** home Wi-Fi networks configured in DSi System Settings (Connections 4–6), with bundled `nitro:/cacert.pem` HTTPS verification (plus an opt-in Insecure TLS toggle scoped strictly to your RomM origin) and coordinated Wi-Fi-safe lid-close hardware sleep/wake.
- **First-Class Nintendo DS Support (`nds-bootstrap`)**:
  - Downloads `.nds` ROMs (or stream-extracts `.nds` from `.zip` / `.7z` archives using low-RAM streaming + hybrid paged LZMA/LZMA2 decoding so even 16–128 MB ROMs unpack safely inside DSi's 16 MB RAM) into `sd:/roms/nds/`.
  - Auto-scans pre-existing `.nds` games on your SD card and matches them to your RomM library.
  - **One-Click Play + Save Sync**: pre-allocates new DS `.sav` files automatically when no save exists yet, syncs `sd:/roms/nds/saves/<game>.sav` with RomM (`/api/sync/negotiate`, uploading raw SRAM saves under canonical `.srm` filenames so RomM's web streaming containers and RetroArch clients pick them up automatically), writes `sd:/_nds/nds-bootstrap.ini` with `QUIT_PATH` pointing **directly back to `RomMulus.nds`**, and chainloads `nds-bootstrap-release.nds` directly from DSi mode.
  - **Automatic Return Save Sync**: When you exit back to RomMulus (`L + Down + Select` → Quit Game in `nds-bootstrap`, or `exit(0)` in any third-party emulator via our return-to-RomMulus `bootstub`, or after rebooting), RomMulus detects modified saves via `pending_sync.json` and automatically uploads them back to RomM!
- **16 Bundled Third-Party DS/DSi Emulators (+ Optional `GBARunner3`) with One-Click Play & Save Sync**:
  Because the DSi does not support RetroArch, RomMulus integrates directly with third-party DS/DSi emulators (mostly open-source/free software, plus patched freeware `jEnesisDSPlus` and several non-commercial-licensed retro emulators — see `THIRD_PARTY_LICENSES.txt` in the SD Bundle), automatically resolving each emulator binary (checking `sd:/_nds/rommulus/emulators/`, `sd:/_nds/TWiLightMenu/emulators/`, and `sd:/_nds/`), syncing cloud saves to each emulator's exact save directory, creating required data folders, and chainloading with `argv[1] = <rom path>`:

  | Platform | Emulator(s) | Launch Method | Save Path Synced |
  | :--- | :--- | :--- | :--- |
  | **Nintendo DS** | `nds-bootstrap` | `nds-bootstrap.ini` (`QUIT_PATH` → RomMulus) | `sd:/roms/nds/saves/<stem>.sav` |
  | **Game Boy Advance** | `GBARunner3` (pref) / `GBARunner2 (DSi)` | Direct `argv[1]` (GBAR3) / `nds-bootstrap-hb` (GBAR2) | `sd:/roms/gba/<stem>.sav` |
  | **Game Boy / Color** | `GameYob DS` | Direct `argv[1]` | `sd:/roms/gb(c)/<stem>.sav` |
  | **NES / Famicom / FDS** | `nesDS` | Direct `argv[1]` | `sd:/roms/nes/<stem>.sav` |
  | **SNES / SFC** | `snemulds-shim` + `SNEmulDS 0.6d` | Direct `argv[1]` (shim → TGDS TWL) | `sd:/roms/snes/<stem>.srm` |
  | **Genesis / Mega Drive** | `jEnesisDSPlus` (default) / `PicoDriveTWL` (opt-in) | `nds-bootstrap-hb` (`DSI_MODE=1`) / Direct `argv[1]` | `sd:/roms/genesis/<stem>.srm` |
  | **SMS / Game Gear / SG-1000** | `S8DS` | Direct `argv[1]` | `sd:/data/s8ds/<stem>.sav` |
  | **TG-16 / PC Engine** | `NitroGrafx` | Direct `argv[1]` | `sd:/data/NitroGrafx/<stem>.sav` |
  | **WonderSwan / Color** | `NitroSwan` | Direct `argv[1]` | `sd:/data/nitroswan/<stem>.sav` |
  | **Neo Geo Pocket / Color** | `NGPDS` | Direct `argv[1]` | `sd:/data/ngpds/<stem>.sav` |
  | **Atari 2600 / 5200 / 7800** | `StellaDS` / `A5200DS` / `A7800DS` | Direct `argv[1]` | — |
  | **ColecoVision / Intellivision** | `ColecoDS` / `NINTV-DS` | Direct `argv[1]` | — |
  | **Pokemon Mini** | `PokeMini` | Direct `argv[1]` | `sd:/roms/pokemini/<stem>.eep` |

- **RomMulus Parity**: All 6 themes (`RomMulus`, `RomM`, `Crimson`, `Monochrome`, `Light`, `Olive Drab`), RomM 5.1+ QR/OIDC & password sign-in, HTTP `Date:` UTC clock sync, BIOS/Firmware download manager, and Offline Local SD mode.

## Installing on a Modded DSi / DSi XL (Unlaunch / HiyaCFW / TWiLight Menu++)

> Need to mod a stock DSi first? Follow [dsi.cfw.guide](https://dsi.cfw.guide/) to format your SD card as MBR FAT32 (32 KB clusters) and install **Unlaunch** (recommended for unlocked SCFG/DSP hardware and instant power-on boot straight into `RomMulus.nds`).

1. **Recommended (All-in-One SD Bundle)**:
   Extract `rommulus-X.Y.Z-dsi-sd-bundle.zip` directly to the root of your DSi SD card (`sd:/`) — it places `RomMulus.nds` at the root, `nds-bootstrap` under `_nds/`, and all 16 bundled third-party emulators under `_nds/rommulus/emulators/` (without overwriting any existing `BOOT.NDS` or Camera exploit files; optional `GBARunner3` is also auto-detected if installed separately).
2. **Standalone `RomMulus.nds` (Upgrades & Existing TWiLight Menu++ Users)**:
   Copy `rommulus-X.Y.Z-dsi.nds` to your DSi SD card as `sd:/RomMulus.nds` and boot it from Unlaunch or TWiLight Menu++. RomMulus automatically detects existing TWiLight Menu++ emulators under `sd:/_nds/TWiLightMenu/emulators/`, or you can install missing emulators directly over Wi-Fi via **Settings → Emulator Manager**.
3. **Universal-Updater UniStore (Nintendo 3DS / 2DS Over-the-Air Updates)**:
   If you also run RomMulus on a modded Nintendo 3DS/2DS (including `RomMulus.nds` in TWL mode), add our official UniStore URL in Universal-Updater (`Settings → Select UniStore → +`):
   ```
   https://raw.githubusercontent.com/DEV-DUFORD/rommulus/main/dsi/meta/rommulus.unistore
   ```
   *(Universal-Updater is a 3DS/2DS homebrew app; on a standalone DSi, use the SD Bundle or standalone `.nds` from GitHub Releases.)*
4. **Wi-Fi Setup**:
   Configure your 2.4 GHz WPA2 Wi-Fi network in DSi **System Settings → Internet → Advanced Setup (Connections 4–6)**.
5. **Tip — Universal "Return to RomMulus" Button**:
   In Unlaunch (`A + B` on boot → `OPTIONS`), set **`NO BUTTON` → `sdmc:/RomMulus.nds`**. A single short press of the DSi Power button from *any* emulator then reboots straight back into RomMulus and automatically uploads any modified `.sav`/`.srm` back to RomM!

## Controls

| Screen | Controls |
| :--- | :--- |
| **Library / Tabs** | `D-Pad` / Touch: Navigate · `A`: Select · `B`: Back · `L`/`R`: Switch Tabs (or paginate Platform ROMs) · `X`: Cycle Home shelf / Rescan SD · `Y`: Search · `START`: Exit |
| **Game Detail** | `D-Pad` + `A` or Touch: Trigger action (`Play`, `Download/Delete`, `Sync Save`, `Save Picker`, `Favorite`) · `B`: Back |
| **Touch Keyboard** | Tap keys or `D-Pad` + `A` · `B`: Backspace · `X`: Shift · `Y`: Symbols · `START`: Confirm |

## Building from Source

On Linux (x86_64 or aarch64):

```bash
./dsi/scripts/setup-dsi-toolchain.sh
./dsi/scripts/build-dsi.sh
python3 ./dsi/scripts/package-sd-bundle.py
```

Outputs:
- `dsi/dist/RomMulus.nds`
- `dsi/dist/RomMulus-DSi-SD-Bundle.zip`

To run the native host unit tests for `dsi/core/` only:

```bash
cmake -G Ninja -S dsi/core -B dsi/build/host-tests
cmake --build dsi/build/host-tests
ctest --test-dir dsi/build/host-tests --output-on-failure
```
