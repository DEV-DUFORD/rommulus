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
- **Experimental Selkies WebRTC streaming**: Requests 192x144 at 24-30 FPS and 300 kbps, with ARM9 H.264 Baseline decoding, top-screen hardware scaling and mono Opus playback. The bottom screen hosts a 3-mode touch deck, Stream Menu (with a toggleable Debug HUD), bottom-LCD dimming, and PSP-style physical button/`SELECT`-chord remapping. The requested rate is not guaranteed.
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
| **Game Detail** | `D-Pad` + `A` or Touch: Trigger action (`Play`, `Download/Delete`, `Sync Save`, `Save Picker`, `Favorite`) · `X`: Stream when available · `B`: Back |
| **Streaming** | `B`: Cancel while connecting · `L` + `R` + `START` or tap **MENU**: Open Stream Menu (Resume, Audio, Debug HUD `Off`/`Mini`/`Full`, Touch Deck `Std`/`Aim`/`Min`, Controls Remap, Dim LCD, Save & Exit, Exit w/o Saving) · Default chords: `SELECT` + `L`/`R` = `LT`/`RT`, `SELECT` + `Y`/`X` = `L3`/`R3`, `SELECT` + `D-Pad` = D-Pad, `D-Pad` = Left Stick (all remappable via **Settings → Stream Controls** or Stream Menu) · Touch shoulders automatically switch to `LB`/`RB` if `L`/`R` are remapped to `LT`/`RT` and leave `LB`/`RB` unbound |
| **Touch Keyboard** | Tap keys or `D-Pad` + `A` · `B`: Backspace · `X`: Shift · `Y`: Symbols · `START`: Confirm |

## Streaming requirements

Launch the client in DSi mode with fast CPU and NWRAM available. Sign into a RomM
server with streaming enabled (toggle **Settings → Show Streamable** to show or
hide streamable-only platforms and games in the library). Choose **Stream Game**
for a streaming-only title or **X: Stream** alongside the existing local actions.
Streaming does not download the ROM or invoke the local save-sync workflow.
Press `L` + `R` + `START` or tap **MENU** during playback to open the bottom-screen
**Stream Menu**, where **Save & Exit** asks RomM to save a state on exit.
**Exit (No Save)** and all other exits (including lid close, cancellation,
disconnect, and timeout) release the session without creating a save state.

### Stream Controls, Touch Decks & Stream Menu

- **Physical remapping (`SELECT` chords)**: Open **Settings → Stream Controls**
  before launching or **Stream Menu → Controls** mid-stream to remap all 18 Xbox
  360 actions (16 buttons + Left/Right Stick) to single DSi keys or `SELECT + key`
  chords (persisted to `sd:/_nds/rommulus/controls_stream.json`). When chords are
  configured, tapping `SELECT` alone fires `Back` on release, and releasing
  `SELECT` before a chorded key does not trigger the unshifted binding.
- **3 switchable bottom-screen Touch Decks** (tap the top-right deck pill or
  switch in **Stream Menu → Touch Deck**):
  - **Standard (`Std`)**: `LT`/`RT` and `L3`/`R3` pads with individual `LOCK`
    latches for single-touch combos, a central analog touch stick with a
    `Stick: L` / `Stick: R` toggle, `Audio`, `UNLOCK`, and `DIM`.
  - **Aim (`Aim`)**: Large stylus **Right Stick** aiming pad alongside stacked
    shoulder pads with `LOCK` latches, plus `L3`, `R3`, `Audio`, `UNLOCK`, and
    `DIM`.
  - **Minimal (`Min`)**: Uncluttered title/status card with `Audio` and `Dim Screen`.
  - While dragging a stick in Standard or Aim, only the stick marker moves.
    The client redraws the deck on touch-down and release, not on every axis change.
- **Adaptive touch shoulders**: By default the touch shoulder pads send `LT` and
  `RT`. If you remap physical `L` or `R` to `LT` and/or `RT` and leave `LB`
  and/or `RB` unbound, the corresponding touch pad automatically switches to
  `LB` and/or `RB` so bumper actions remain reachable on screen (especially useful
  in `Aim` mode).
- **Bottom LCD Dim**: Tap **DIM** (or choose **Dim Bottom LCD** in the Stream
  Menu) to turn off the bottom backlight while keeping gameplay and physical
  controls active; tap the bottom screen to wake it.

This client supports a single controller, same-origin Webstation rooms and
direct IPv4 UDP connectivity. Use Selkies WebRTC mode, not WebSocket video.
The DSi requests server-side software encoding (`use_cpu: true`) because
Selkies can route `x264enc` to hardware that emits H.264 Main or High.
It also requests a single encoder thread (`cpu_encode_threading: false`)
to avoid multi-slice keyframes that the DSi decoder can fail to decode.
The encoder must honor the 192x144 resize and deliver H.264 Baseline.
Unsupported startup frames are ignored while the client requests a matching
keyframe. Audio starts only after the first picture. If setup reports
`H.264 profile 77` (Main) or `H.264 profile 100` (High), check that the
container allows CPU encoding and isn't locked to a hardware encoder.
There is no relay, transcoding proxy or custom server requirement.

The input and network loop runs at higher priority than the separate video and
audio workers. It hands off one frame at a time and still sends controls during
H.264 decoding and display waits. When Selkies offers generic NACK feedback,
the client requests missing video packets and allows 12 ms for retransmission
(8 ms for reordering without NACK) before falling back to keyframe recovery.

With audio on, the DSi requests 24 FPS from the first Selkies settings
message rather than relying on a live rate change to relieve startup load.
It returns to 24 FPS when video queue delay averages at least 12 ms
over eight frames (each sample
capped at 33 ms). Reducing the source rate avoids decoding as many reference
pictures that won't be displayed. After 12 consecutive low-delay windows
(average at most 6 ms and out of audio catch-up at each check), it steps
back up to 27, then 30 FPS. Rate changes use both the live FPS command and
the full settings message. Muting immediately requests 30 FPS.

At 100 ms of queue delay the client requests a keyframe at most once per
second to catch up. It keeps decoding until a newer complete, independently
decodable Baseline keyframe with its own SPS/PPS is queued, then jumps to it.

The **Debug HUD** is **Off** by default (zero periodic bottom-screen redraws)
and can be switched between `Off`, `Mini` (FPS + audio status), and `Full Debug`
in **Stream Menu → Debug HUD**. When `Mini` or `Full Debug` is enabled, the top
strip updates every two seconds. In `Full Debug`, `F` shows presented/requested
frames per second and `RX` counts incoming video frame markers per second.
`G` counts unresolved video sequence gaps, `R` counts gaps recovered after a
retransmission request (including late arrivals), `E` counts rejected SRTP
packets and decode failures, and `W` counts frame ends discarded while waiting
for a keyframe. `Sk` counts pictures bypassed in a keyframe jump and pictures
decoded for reference but not drawn. Outside a jump, only pictures at least
33 ms late with a newer frame queued can be skipped, never two in a row.
`Q` shows average/maximum milliseconds from receiving a video frame's last
packet to handing that frame to the decoder. It excludes network transit,
decoding and display time. `V` and `S` show percentages of elapsed time in video
processing (including display waits and preemption) and SRTP processing. `P` is
the longest interval in milliseconds between controller polls, not a network
round-trip time. `AD` shows discarded audio packets versus packets received in
the interval. `PCM` shows decoded audio plus estimated replacement audio in
milliseconds. `Dry` counts times the playback buffer ran out.

The DSi requests 32 kbps mono Opus with a 16 kHz playback rate. Selkies may
override those preferences. The ARM9 audio worker shares priority with video
and yields after each packet. It skips packets waiting over 100 ms to start
decoding but keeps completed PCM for the ARM7. Playback starts with 100 ms
buffered. When the buffer runs low, the client uses RTP timestamps to fill
gaps of up to 40 ms by crossfading neighboring audio. To free CPU time when
video backs up, the client checks for a complete waiting frame before submitting
audio. At 16 ms of queueing it can replace one in three short Opus packets;
at 33 ms, at most one in two. These count toward `ADrop`.
Audio quality may dip until the queue clears; full decoding resumes after
300 ms without a backlog. Tap **Audio** to stop or restart
local decoding without changing the server's stream. Allow two updates before
comparing the counters.

If **Connecting to Selkies** times out after 15 seconds, the DSi retries the
WebSocket handshake once for up to 30 seconds on the same game session.
Press `B` to cancel. A `Selkies` timeout indicates the last connection stage
(DNS/connect, TCP, TLS, or WS upgrade). For `WS upgrade`, check that the
reverse proxy forwards WebSocket upgrades to the room's
`stream/api/webrtc/signaling/` endpoint. These steps precede UDP negotiation;
`No direct WebRTC UDP path` means signaling succeeded but ICE could not
establish a direct path.

If setup reports `DTLS timeout`, note the entire message. `C`/`S` identifies
the DSi's DTLS client/server role. `+` means ICE nominated a path; `-` means
the client used a reachable path while waiting for nomination. `TX` and `RX`
count handshake datagrams sent and received on the selected path, and `ALT`
counts DTLS datagrams seen on other paths during setup.

## Building from Source

On Linux (x86_64 or aarch64), build from the repository checkout including
`3ds/core` (shared WebRTC and Selkies protocol code). The first build fetches
checksum-pinned OpenCORE AVC, Opus and mbedTLS sources into `build/`. The
DTLS-SRTP library uses BlocksDS mbedTLS 3.6.4 headers and separate symbols so
the SDK's libcurl and HTTPS implementation remain unchanged.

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

### Standalone H.264 benchmark

Run `make -C dsi/benchmark -j4` from the repository root with BlocksDS, a host C
compiler, Python 3, and FFmpeg with libx264 (`FFMPEG=/path/to/ffmpeg` if needed).
The build downloads a checksum-pinned [Miraclient](https://github.com/i4M1k0SU/miraclient-3ds)
OpenCORE AVC decoder and verifies the portable decoder's output against FFmpeg.
The test clips and license notices are inside `dsi/dist/RomMulusBench.nds`.

Copy just that file to the SD card and launch it in **DSi mode** via TWiLight
Menu++. Leave the lid open until **Safe to power off** appears. Each completed
test appends a row to `sd:/RomMulusBench.csv`. No RomM login or Wi-Fi is needed.

Each run plays 300 synthetic Constrained Baseline frames per size (160x120,
192x144, 256x144, 256x192), encoded at 30 FPS and about 300 kbps. Playback runs
as fast as possible without skipping frames. `display_fps` includes VBlank
presentation; `over_budget` counts frames whose decode and RGB conversion alone
exceed 33.33 ms. Loading, checking the last YUV frame and writing the CSV are
outside the timed interval. `avg_30fps` is a video-only average, not proof of
sustained Selkies performance: this ARM9 test excludes WebRTC, audio and DSP work.

### Standalone DSi DSP and Opus benchmark

Build with `make -C dsi/benchmark/dsp -j4`. In addition to the video benchmark
requirements, install host `libopus` and Wonderful's `toolchain-llvm-teak-llvm`
(`LLVM_TEAK_PATH` can point to its `bin` directory). The firmware is embedded
in `dsi/dist/RomMulusDSP.nds`. Copy only that ROM to the SD root, launch it
in fast DSi mode, keep the lid open, and wait for **Safe to power off**.
Results append to `sd:/RomMulusDSP.csv`; no network or login is needed.

The three passes compare ARM9 with NWRAM, ARM9 with ordinary RAM, and ARM9
with ordinary RAM plus the Teak DSP. The default BlocksDS DSP loader needs
both NWRAM banks. Comparing the last two isolates the cost or benefit of
offloading the 60- and 240-point CELT FFTs. The rest of Opus stays on ARM9.
The streaming client does not load this firmware.

The ARM9 asks Teak for its buffer address and moves samples through the DSP
data FIFO in 16-word bursts, draining writes before starting the transform.
Only the FFT length goes through command register 0 during decoding.
Before timing, Teak checks both FFT lengths locally without FIFO transfers.
The two processors then check distinct 960-word patterns in each direction
without FFTs, followed by five end-to-end impulse transforms. On failure,
`FFT60` and `FFT240` give the first incorrect local bin; `TX` and `RX` give
the first incorrect word to and from Teak. Indices start at zero; `-1` means
the check passed. `Probe` reports an end-to-end mismatch with the received
real and imaginary values. Failed rows are not timing results.

Each pass decodes 1,000 synthetic 10 ms mono Opus packets (24 kHz output,
48 kbps CBR) unpaced, then repeats them alongside 300 frames of 192x144 AVC
at 30 FPS with ARM7 playback. No packets or pictures are intentionally skipped.
The benchmark compares every PCM sample with the first ARM9 run and checks
the last video frame. Only `verified` rows passed both checks.

- `audio_1000_us`, `fft_total_us` and `dsp_wait_us` are unpaced totals.
  FFT time includes transfers and waiting. The screen shows per-packet averages.
  `packet_p95_us` and `over_10ms` describe complete packet decode times.
- `mixed_us` measures the concurrent run through the last flip and audio
  worker completion. `audio_late` counts packets not ready by their nominal
  playback time with a 100 ms prebuffer. `video_late` counts frames submitted
  past their 33.33 ms deadlines. This excludes network and WebRTC processing.
