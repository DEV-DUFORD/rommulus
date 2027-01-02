# RomMulus for Nintendo 3DS

Native Nintendo 3DS / 2DS (`Old 3DS / 2DS` & `New 3DS / New 2DS XL`) client for [RomM](https://github.com/rommapp/romm) built in C++17 with `devkitARM`, `libctru`, `citro3d`, `citro2d`, `http:C` + `ssl:C` hardware TLS, `libcurl` + `mbedtls`, `libarchive`, `libopus`, and 13 statically linked vendored libretro cores — packaged as a **single universal `RomMulus.cia`** (plus `.3dsx`) for all 3DS models.

## Highlights

- **Dual-Screen Native Design**:
  - **Top Screen (`400×240` Stereoscopic 3D / `800×240` Wide Mode)**: PICA200 stereoscopic 3D Cover-Flow shelf across Home, Platforms, Collections, and Search; interactive **360° 3D Game Case Viewer** (using RomM `box2d_path`, `box2d_back_path`, and `box2d_side_path` with procedural platform-specific molded case spines, backs, and edges when box art isn't present, driven by the physical 3D slider via `osGet3DSliderState()`); live scannable **QR Code** for RomM 5.1+ OIDC/Phone Sign-In; and GPU-tiled `60 FPS` retro emulation.
  - **Bottom Screen (`320×240` Touch + D-Pad)**: Vector-icon bottom tab bar (`Home`, `Platforms`, `Collections`, `Search`, `Local`, `Settings`), Game Detail action deck, Save Picker, Save Conflict modal, BIOS Manager, and an **In-Game Companion Deck + Full Pause Menu** (Save States Slots 0–3, Sync Save Now, Video Options, per-console Controls Remap, Fast Forward, Dim Bottom LCD) while gameplay remains frozen on the Top Screen.
  - **Instant Cover Art Cache**: Persistent HTTP/1.1 Keep-Alive + pre-swizzled `.p3d` PICA200 texture cache on SD (`sdmc:/3ds/rommulus/cache/covers/`) with Game Detail priority loading.
- **First-Class Nintendo 3DS Support (`3ds`)**:
  - **Automatic Installed-Title & Game Card Detection**: Scans all SD-installed 3DS titles (`AM_GetTitleList`) and any inserted physical 3DS cartridge (`MEDIATYPE_GAME_CARD`), matching your RomM library by Title ID, product code (`AM_GetTitleProductCode`), and SMDH game title — unlocking **Launch** and **Save Sync** immediately even for titles installed outside RomMulus.
  - **Direct Install to 3DS** via `AM_StartCiaInstall`: uses Nintendo 3DS's native `http:C` + `ssl:C` hardware-TLS stack (Core 1 + hardware AES/SHA with 256 KB buffered I/O, matching FBI/hShop speeds, with automatic `libcurl` fallback) to stream `.cia` files directly over HTTPS, or convert decrypted `.3ds` (NCSD/CCI) files on the fly via HTTP `Range` requests (skipping update partition 7, patching `ExHeader` `SDApplication = 1`, extracting the real ExeFS `SMDH` icon, synthesizing valid Ticket/TMD/Meta, and streaming straight into `AM`). Also supports `.zip` and `.7z` archives.
  - **Direct Launch 3DS Game** via `APT_PrepareToDoApplicationJump`.
  - **Native Save Sync** via `ARCHIVE_USER_SAVEDATA` (recursive export, RomM 5.4+ `/api/sync/negotiate` with `"autosave"` slot + conflict prompts + automatic local backups, journal commit via `ARCHIVE_ACTION_COMMIT_SAVE_DATA`, anti-tamper secure value deletion via `SECURESAVE_ACTION_DELETE`, automatic Azahar `.saves.zip` ingestion, and an opt-in **Settings → 3DS Save Format: Azahar Compat** toggle for 3DS → streaming container handoff).
- **First-Class Nintendo DS Support (`nds`)**:
  - **Direct Install to DS (TWiLight Menu++)**: downloads & extracts `.nds` ROMs into `sdmc:/roms/nds/` with 256 KB buffered I/O.
  - **One-Click Direct Boot**: auto-syncs cloud `.sav`, configures `sdmc:/_nds/nds-bootstrap.ini` + one-shot `softResetParams.bin` (keeping `AUTORUNGAME = 0` so opening TWiLight Menu++ from HOME Menu always opens its normal menu), and boots straight into the DS title (`0x0004800453524C41`).
  - **Save Sync**: negotiates and syncs standard `nds-bootstrap` `.sav` files under `sdmc:/roms/nds/saves/`.
- **Native WebRTC Game Streaming (All 3DS & 2DS Models)**:
  - Stream GameCube, PS2, Wii, PS1, N64, Dreamcast, PSP, Saturn, Xbox, PS3, Wii U, Xbox 360, DOS, and Vita directly from unmodified RomM 5.1+ / 5.4+ Selkies WebRTC (or WebSockets) containers without a browser.
  - Full native 3DS WebRTC stack (Signaling WS, SDP Offer/Answer, STUN/ICE, DTLS 1.2 + `use_srtp` via `mbedtls`, pre-expanded AES-128-CTR SRTP, 64-slot RTP reorder buffer with RFC 4585 Generic NACK retransmission, unordered SCTP + DCEP DataChannel controls).
  - **New 3DS / New 2DS XL**: Launches New 3DS's `mvd` hardware H.264 decoder (`0x0004013020004102`) on-demand via `pm:app`, decodes on dedicated Core 2 (`mvdstd`, `MVD_OUTPUT_BGR565`), plays `libopus` 48 kHz stereo audio via `ndsp`, and switches the Top Screen into **native `800×240` physical Wide Mode (`gfxSetWide(true)`)** with presets up to `720×416 @ 60 FPS` (`0.75–2.0 Mbps`).
  - **Old 3DS / Old 2DS**: Automatically switches to OpenCORE AVC (`pvavc`) Constrained Baseline H.264 decoding (`use_cpu: true`, `cpu_encode_threading: false`) with **`y2r:u` hardware YUV420→RGB565 8×8 Morton-tiled DMA**, offloads 24 kHz mono Opus onto Core 1's 30% time slice (`APT_SetAppCpuTimeLimit(30)`), stays in crisp `400×240` 2D mode at a locked **30 FPS** cap, and exposes a bottom-screen companion deck (`ZL`/`ZR` triggers, `L3`/`R3`, lock latches, and stylus Right Stick) with presets for **`400×240` (Native)**, **`384×224` (16:9)**, **`320×240` (4:3)**, and **`256×144` (16:9 Fast)** (`250–550 kbps`).
  - Bottom-screen **Stream Pause Menu** (`L+R+START` or tap `PAUSE`): Live Save States, Bitrate, Resolution, Target FPS (`30 / 60 FPS`), per-button Controls Remap, Save & Exit, and Exit Without Saving.
- **13 Statically Linked Vendored Libretro Cores** (zero `dlopen` needed, works identically in `.3dsx` and `.cia`):
  - **Gambatte** (GB / GBC), **FCEUmm** (NES / Famicom), **mGBA** (GBA — New 3DS) & **gpSP** (GBA with ARM11 Dynarec JIT — auto-selected on Old 3DS/2DS), **Snes9x** (SNES / SFC — New 3DS) & **Snes9x 2002** (SNES / SFC — auto-selected on Old 3DS/2DS), **Genesis Plus GX** (Genesis / Mega Drive / SMS / Game Gear / Sega CD), **Beetle PCE Fast** (TG-16 / PC Engine), **Stella** (Atari 2600), **ProSystem** (Atari 7800), **Handy** (Atari Lynx), **Beetle NeoPop** (Neo Geo Pocket / Color), **Beetle WonderSwan** (WonderSwan / Color).
- **RomMulus Parity**:
  - All 6 themes (`RomMulus`, `RomM`, `Crimson`, `Monochrome`, `Light`, `Olive Drab`)
  - Username/Password & RomM 5.1+ QR / OIDC device-code sign-in
  - HTTP `Date:` UTC clock sync (keeps Continue Playing & save timestamps accurate even when the 3DS hardware RTC is off)
  - BIOS / Firmware download manager from RomM (`sdmc:/3ds/rommulus/bios/`)
  - `.zip` and `.7z` archive extraction via `libarchive`
  - New 3DS `804 MHz` + L2 cache + `124 MB` extended memory, with automatic Old 3DS `64 MB` heap/cache scaling

## Installing on a Modded 3DS (Luma3DS)

1. **HOME Menu (`.cia`, Recommended — full `AM` 3DS title installation & launch permissions)**:
   - Copy `RomMulus.cia` to your 3DS SD card and install it with **FBI**, or beam it over LAN with FBI → *Remote Install → Receive URLs over the network*:
     ```bash
     ./3ds/scripts/push-cia.py <3DS_IP> 3ds/dist/RomMulus.cia
     ```
   - Make sure `sdmc:/3ds/dspfirm.cdc` is dumped (via Rosalina Menu → Miscellaneous options → Dump DSP firmware) for native `ndsp` audio.
2. **Homebrew Launcher (`.3dsx`)**:
   - Copy `RomMulus.3dsx` to `sdmc:/3ds/RomMulus.3dsx` and launch via the Homebrew Launcher.

## Controls

| Screen | Controls |
| :--- | :--- |
| **Library / Tabs** | `D-Pad` / Touch: Navigate · `A`: Select · `B`: Back · `L`/`R`: Switch Tabs (or paginate Platform ROMs) · `X`: Cycle Home shelf / Clear Cache · `Y`: Search · `START`: Exit |
| **Game Detail (3D Box)** | `Circle Pad` / `C-Stick` / Touch drag: Spin 3D game box 360° · `X`: Zoom (or next screenshot) · `Y`: Toggle auto-spin / screenshots · `D-Pad` + `A` or Touch: Trigger action |
| **In-Game Emulation** | `ZL` / `ZR` / `L+R+START` / Touch bottom screen: Open Bottom-Screen Pause Menu |
| **Remote Streaming (N3DS)** | Full dual-stick + `ZL`/`ZR` W3C gamepad · Bottom Screen `L3` / `L3+R3` / `R3` touch deck (hold or lock) + per-button remap · `L+R+START` / tap `PAUSE`: Open Stream Pause Menu |
| **Remote Streaming (O3DS/2DS)** | Circle Pad + D-Pad + face/shoulder buttons · Bottom Screen `ZL`/`ZR` + `L3`/`R3` touch pads (with lock latches) + stylus `R-STICK` analog pad · `L+R+START` / tap `PAUSE`: Open Stream Pause Menu |

## Building from Source

On Linux x86_64, you can bootstrap the complete `devkitARM` + `3ds-mbedtls` (DTLS-SRTP) + `libwebpdecoder` + `makerom` + `bannertool` toolchain automatically with:

```bash
sudo ./3ds/scripts/setup-3ds-toolchain.sh
./3ds/scripts/build-3ds.sh
```

Manual prerequisites: `devkitARM`, `libctru`, `citro2d`, `citro3d`, `3ds-curl`, `3ds-mbedtls` 2.28.8 (with devkitPro's 3DS patch plus `MBEDTLS_ENTROPY_HARDWARE_ALT`, `MBEDTLS_NO_PLATFORM_ENTROPY`, `MBEDTLS_CMAC_C`, `MBEDTLS_SSL_DTLS_SRTP`, `MBEDTLS_X509_CRT_WRITE_C`, `MBEDTLS_X509_CREATE_C`, `MBEDTLS_PK_WRITE_C`, `MBEDTLS_ASN1_WRITE_C`), `libwebpdecoder` 1.4.0 (`-lwebpdecoder`), `3ds-libopus`, `3ds-libarchive`, `3ds-libpng`, `3ds-libjpeg-turbo`, `3ds-zlib`, `cmake`, `ninja`, `python3`, plus `bannertool` and `makerom` for `.cia` packaging.

Outputs:
- `3ds/dist/RomMulus.3dsx`
- `3ds/dist/RomMulus.cia` (Universal Old 3DS / Old 2DS / New 3DS / New 2DS XL)

To run the fast native host unit tests for `3ds/core/` only:

```bash
cmake -G Ninja -S 3ds/core -B 3ds/build/host-tests
cmake --build 3ds/build/host-tests
ctest --test-dir 3ds/build/host-tests --output-on-failure
```

### Standalone Old 3DS / 2DS H.264 Streaming Benchmark

To measure software H.264 (`pvavc`), `y2r:u` vs. CPU RGB conversion, Opus, and real SRTP + Opus Core 0 vs. Core 1 performance offline on Old 3DS/2DS hardware (no RomM server or Wi-Fi required):

```bash
make -C 3ds/benchmark -j"$(nproc)"
./3ds/scripts/push-cia.py <3DS_IP> 3ds/dist/RomMulusBench.cia
```

Requires `devkitARM` + `bannertool` / `makerom`, host `libopus`, and either `ffmpeg` (with `libx264`) or `gst-launch-1.0` (with `x264enc` + `avdec_h264`). Launch **RomMulus Bench** from HOME Menu; results append to `sdmc:/RomMulus3DSBench.csv`.
