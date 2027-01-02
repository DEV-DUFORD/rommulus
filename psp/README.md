# RomMulus for PlayStation Portable (PSP)

<p align="center">
  <img src="../docs/images/playstation-portable.webp" alt="RomMulus for PlayStation Portable — Home Library & Cover Showcase, Native Play, Stream & Cloud Saves, and Chord-Based Controls Remapper" width="100%" />
</p>

Native PlayStation Portable (PSP-1000 / 2000 / 3000 / PSP Go) client for [RomM](https://github.com/rommapp/romm) built in C++17 with **pspdev** (`pspsdk`, hardware `sceGu` 2D rendering, `libcurl`, `mbedTLS 2.28` with DTLS-SRTP, `libopus`, `libjpeg`, `libwebp`, `libchdr`, `zlib`) and **ARK-4** CFW integration.

## Highlights

- **Native PSP Games (ISO / CSO / CHD → ISO via ARK-4 Inferno)**:
  - Downloads `.iso`/`.cso`/`.zip`/`.7z` ROMs into `ms0:/ISO/` and converts 2048-byte-sector PSP `.chd` archives to `.iso` on-device while parsing `PARAM.SFO` `DISC_ID`.
  - Syncs `ms0:/PSP/SAVEDATA/<DISC_ID>*` directories with RomM via `/api/sync/negotiate` and boots natively through ARK-4 Inferno with automatic return-to-RomMulus save syncing (`rommulus_return.prx`).
- **Native Hardware PS1 (POPS) — Single-Disc & Multi-Disc EBOOT Builder**:
  - Downloads pre-built `.pbp` files or converts `.chd`/`.bin`/`.img`/`.iso` discs on-device into native Sony POPS `EBOOT.PBP` packages (`ms0:/PSP/GAME/<game>/EBOOT.PBP`) with raw-DEFLATE block compression and our open-source `pops_data.psp` launcher.
  - **Multi-Disc PS1 (`PSTITLEIMG000000`)**: Automatically detects multi-disc sets from RomM `sibling_roms` (matching title, region, and revision while excluding bonus CDs), multi-file RomM folders, or multi-disc archives, streaming Disc 1–5 one at a time into a single multi-disc `EBOOT.PBP` supporting Sony's native **HOME → Switch Discs** and one shared memory card.
  - **XMB Artwork**: Generates `80×80` `ICON0.PNG` from RomM box art and `480×272` `PIC1.PNG` with a blurred ambient backdrop, left-side XMB readability scrim, and crisp uncropped right-framed screenshot.
  - **POPS Cloud Save Sync**: Converts between raw PS1 memory cards (`.srm`/`.mcr`) and signed PSP `SCEVMC0.VMP` cards (deferring first-time imports until POPS initializes the `SAVEDATA` folder).
- **Remote Container Streaming (Media Engine H.264 WebRTC + WebSocket JPEG Fallback)**:
  - Single PSP build shipping `rommulus_avc.prx` beside `EBOOT.PBP` (no permanent plugin needed) for hardware Media Engine H.264 decoding (`480×272` / `368×272` / `400×240` / `320×240`) over WebRTC DTLS-SRTP with Opus audio, generic NACK packet recovery, and live Pause Menu (`L + R + START`).
  - Full 18-action Xbox 360 controller remapping (`SELECT + key` chords, chord-release protection, interactive capture UI persisted to `controls_stream.json`).
- **Retro Console & Handheld Emulation**:
  - Integrates with `TempGBA4PSP-mod`, `PicoDrive`, `DaedalusX64`, and 14 curated RetroArch PSP libretro cores (installed via the Memory Stick Bundle or in-app Emulator Manager) with automatic cloud save sync and BIOS/Firmware Manager.
- **RomMulus Parity**:
  - All 6 themes, RomM 5.1+ Phone/QR & password sign-in, debounced `.ptex` cover cache (with offline Local SD tab cover matching), Save Picker, Save Conflict resolver, and custom gamepad OSK.

## Installing on a Modded PSP (ARK-4 6.61 Recommended)

1. **Recommended (All-in-One Memory Stick Bundle)**:
   Extract `RomMulus-PSP-MS-Bundle.zip` directly to the root of your PSP Memory Stick (`ms0:/` or `ef0:/` on PSP Go). It places `EBOOT.PBP`, `rommulus_avc.prx`, `rommulus_return.prx`, `pops_data.psp`, and `cacert.pem` under `PSP/GAME/RomMulus/`, plus bundled retro emulators and RetroArch cores.
2. **Standalone Upgrade**:
   Copy `EBOOT.PBP`, `rommulus_avc.prx`, `rommulus_return.prx`, and `pops_data.psp` into `ms0:/PSP/GAME/RomMulus/`.
   > Always keep `rommulus_avc.prx`, `rommulus_return.prx`, and `pops_data.psp` beside `EBOOT.PBP` in `PSP/GAME/RomMulus/` rather than installing `rommulus_avc.prx` as a global VSH plugin.

## Controls

| Screen | Controls |
| :--- | :--- |
| **Library / Tabs** | `D-Pad`: Navigate · `Cross`: Select / Details · `Circle`: Back · `L`/`R`: Switch Tabs (or paginate Platform ROMs) · `Triangle`: Switch Home shelf / Rescan SD · `Square`: Search |
| **Game Detail** | `D-Pad` + `Cross`: Play / Download / Stream / Sync Save / Save Picker / Favorite · `Circle`: Back |
| **Streaming** | `L` + `R` + `START` (or `SELECT`): Open Stream Menu (Resume, Resolution, Fit, Controls Remap, Live Save States, HUD Overlay, Reconnect, Save & Exit) · Default chords: `SELECT` + `L`/`R` = `LT`/`RT`, `SELECT` + `Square`/`Triangle` = `L3`/`R3`, `SELECT` + Analog Nub = Right Stick |

## Building from Source

On Linux (`x86_64` or `aarch64`):

```bash
./psp/scripts/setup-psp-toolchain.sh
./psp/scripts/build-psp.sh
python3 ./psp/scripts/package-ms-bundle.py
```

Outputs in `psp/dist/`:
- `EBOOT.PBP`, `rommulus_avc.prx`, `rommulus_return.prx`, `pops_data.psp`
- `RomMulus-PSP-MS-Bundle.zip`

To run only the native host unit tests for `psp/core/`:

```bash
cmake -G Ninja -S psp/core -B psp/build/host-tests
cmake --build psp/build/host-tests
ctest --test-dir psp/build/host-tests --output-on-failure
```
