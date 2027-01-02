<p align="center">
  <img src="docs/images/hero-banner.webp" alt="RomMulus — Your RomM Library, Playable Anywhere" width="100%" />
</p>

<h1 align="center">RomMulus</h1>

<p align="center">
  <strong>Play &amp; stream your self-hosted <a href="https://github.com/rommapp/romm">RomM</a> library on iPhone, iPad, Apple TV, Nintendo 3DS &amp; 2DS, Nintendo DSi, PlayStation Portable (PSP), Android TV, Android phones &amp; tablets, macOS, Windows, Linux, and Steam Deck.</strong>
</p>

<p align="center">
  <a href="https://play.google.com/store/apps/details?id=com.devduford.tv.rommulus">
    <img src="https://img.shields.io/badge/Google_Play-RomMulus-414141?style=flat-square&logo=google-play&logoColor=white" alt="Get it on Google Play" />
  </a>
  <a href="https://github.com/DEV-DUFORD/rommulus/releases">
    <img src="https://img.shields.io/github/v/release/DEV-DUFORD/rommulus?style=flat-square&color=4FA3B0&label=Release" alt="Latest GitHub Release" />
  </a>
  <a href="LICENSE">
    <img src="https://img.shields.io/github/license/DEV-DUFORD/rommulus?style=flat-square&color=2E6F7A" alt="GPL-3.0 License" />
  </a>
</p>

<p align="center">
  <a href="#screenshots">Screenshots</a> ·
  <a href="#ports">Ports</a> ·
  <a href="#features">Features</a> ·
  <a href="#supported-systems">Supported Systems</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#building">Building</a> ·
  <a href="#security">Security</a>
</p>

---

**RomMulus** is an open-source companion app for [RomM](https://github.com/rommapp/romm), the
self-hosted game library and ROM manager. Browse your library by platform or collection, watch
gameplay video previews, play classic retro consoles and handhelds **natively on-device** through
vendored libretro cores, or **stream modern consoles** (PS2, GameCube, Wii, Dreamcast, PSP, and
more) directly from RomM 5.1+ / 5.4+ remote containers — solo or in **Live Multiplayer**.

> [!NOTE]
> RomMulus supports **iPhone &amp; iPad** (`iOS 16+` / `iPadOS 16+` Universal `arm64`, with an
> optional **Apple Watch** `watchOS 10+` companion controller), **Apple TV** (`tvOS 17+`, `arm64`),
> **Nintendo 3DS &amp; 2DS** (modded Old 3DS, Old 2DS, New 3DS, and New 2DS XL via a single
> universal `.cia` / `.3dsx`), **Nintendo DSi &amp; DSi XL** (modded DSi via BlocksDS native
> `.nds` + SD Emulator Bundle with WPA2 Wi-Fi, `nds-bootstrap`, and 16 bundled third-party retro
> emulators), **PlayStation Portable (PSP)** (modded PSP-1000/2000/3000/Go via `pspdev` native
> `EBOOT.PBP` + Memory Stick Bundle with ARK-4 Inferno PSP/CHD launch, on-device single- &amp;
> multi-disc PS1 POPS conversion, Media Engine H.264 WebRTC streaming, and retro cores), ARM-based
> **Android TV** devices and **Android
> phones/tablets/foldables** (`armeabi-v7a` and `arm64-v8a`), **macOS Apple Silicon (`arm64`)**
> (self-contained `.dmg` / `RomMulus.app`), **Windows x86_64** (self-contained installer `.exe` and
> portable `.zip`), and **Linux x86_64 / Steam Deck** (Desktop Mode and Steam Game Mode via a
> self-contained AppImage). See [`ios/README.md`](ios/README.md) for Apple platform details,
> [`3ds/README.md`](3ds/README.md) for Nintendo 3DS/2DS details, [`dsi/README.md`](dsi/README.md)
> for Nintendo DSi/DSi XL details, [`psp/README.md`](psp/README.md) for PlayStation Portable
> details, and
> [`packaging/docs/linux-support.md`](packaging/docs/linux-support.md) for Linux distribution and GPU
> notes.

> [!IMPORTANT]
> **Apple (`iPhone`, `iPad`, `Apple TV`, `Apple Watch`), Nintendo 3DS / 2DS, Nintendo DSi, and
> PlayStation Portable (PSP) builds are currently in Preview**:
> Because these platforms run on brand-new native codebases (Swift/Metal for Apple, C++17 /
> PICA200 `citro3d` for Nintendo 3DS, C++17 / BlocksDS for Nintendo DSi, and C++17 / `pspdev` for
> PlayStation Portable), preview builds are published under the
> [**`v0.5.2-beta-5` beta pre-release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5)
> rather than `Latest` while we gather testing feedback ahead of graduating them out of preview in
> `v0.6.0`. Please grab the Apple `.ipa`, Nintendo 3DS `.cia` / `.3dsx`, Nintendo DSi `.nds` /
> SD Bundle `.zip`, and PSP standalone / Memory Stick Bundle `.zip` artifacts from that beta
> release and report any issues you hit!

## Screenshots

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/images/home-library.webp" alt="RomMulus Home Library" /><br />
      <strong>Home Library</strong> — Continue Playing, Recently Added, and Live Multiplayer shelves
    </td>
    <td width="50%" align="center">
      <img src="docs/images/game-detail.webp" alt="Game Details with Play, Stream, Choose Save, and Video Preview" /><br />
      <strong>Play or Stream</strong> — Native Play, remote Stream, Save picker, and Video Previews
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <img src="docs/images/platforms.webp" alt="Platforms Browser" /><br />
      <strong>Platforms Browser</strong> — Browse every console and handheld in your RomM library
    </td>
    <td width="50%" align="center">
      <img src="docs/images/cloud-saves.webp" alt="Choose Stream State and Cloud Saves" /><br />
      <strong>Cloud Save States &amp; Slots</strong> — Pick Latest Save, Start Fresh, or individual RomM 5.4+ saves &amp; states
    </td>
  </tr>
  <tr>
    <td colspan="2" align="center">
      <img src="docs/images/watch-controller.webp" alt="Apple Watch Companion Controller — Connect, 90-degree Landscape Strap-Grip, and Floating D-Pad" /><br />
      <strong>Apple Watch Companion Controller</strong> — Optional standalone Bluetooth LE remote controller for iPhone &amp; iPad with 90° strap-grip layouts, Floating D-Pad, and live Player 1–4 port selection
    </td>
  </tr>
</table>

<details>
  <summary>More screenshots — Full-art platform library grid</summary>
  <p align="center">
    <img src="docs/images/game-grid.webp" alt="Nintendo 64 Full-Art Game Grid" width="90%" />
  </p>
</details>

## Ports

Beyond the main cross-platform app (iOS, iPadOS, Apple TV, Android, macOS, Windows, Linux &amp; Steam Deck), RomMulus includes dedicated native C++ ports built from the ground up for classic handheld consoles:

<table>
  <tr>
    <td align="center">
      <a href="3ds/README.md"><img src="docs/images/nintendo-3ds.webp" alt="Nintendo 3DS and 2DS Native Port — Stereoscopic 3D Carousel, Direct 3DS/DS Install, and Dual-Screen Pause Menu" /></a><br />
      <strong><a href="3ds/README.md">Nintendo 3DS &amp; 2DS Native Port</a> (Preview)</strong> — Stereoscopic 3D box art, direct 3DS/DS installation &amp; cloud save sync, 13 built-in ARM11 cores, native WebRTC H.264 streaming (New 3DS `mvd` + Old 3DS/2DS `pvavc` + `y2r:u`), and dual-screen gameplay pause deck
    </td>
  </tr>
  <tr>
    <td align="center">
      <a href="dsi/README.md"><img src="docs/images/nintendo-dsi.webp" alt="Nintendo DSi and DSi XL Native Port — Dual-Screen Library, First-Class DS nds-bootstrap Launch, and 16 Bundled Third-Party Retro Emulators" /></a><br />
      <strong><a href="dsi/README.md">Nintendo DSi &amp; DSi XL Native Port</a> (Preview)</strong> — Native WPA2 Wi-Fi, debounced 2D cover showcase, first-class <code>nds-bootstrap</code> DS support, 16 bundled third-party retro emulators, and automatic <code>.srm</code> cloud save sync
    </td>
  </tr>
  <tr>
    <td align="center">
      <a href="psp/README.md"><img src="docs/images/playstation-portable.webp" alt="PlayStation Portable Native Port — Home Library & Cover Showcase, Native Play, Stream & Cloud Saves, and Chord-Based Controls Remapper" /></a><br />
      <strong><a href="psp/README.md">PlayStation Portable (PSP) Native Port</a> (Preview)</strong> — Native <code>sceGu</code> UI, ARK-4 Inferno PSP/CHD launch, on-device single- &amp; multi-disc PS1 POPS conversion, Media Engine H.264 WebRTC streaming with <code>SELECT</code>-chord controls remapping, and 17 retro emulators &amp; cores
    </td>
  </tr>
</table>

## Features

### Play Natively &amp; Stream Modern Consoles
- **Native on-device emulation**: Download, extract (including `.7z` and multi-disc archives), and
  play supported systems locally via vendored libretro cores (see
  [Supported systems](#supported-systems)) with customizable multi-touch on-screen controls on
  mobile (including true button chording, per-orientation layout editing, and Taptic haptics on
  iPhone), physical gamepad and keyboard support, **Video Options** (Scanlines, Integer Scaling,
  Sharp Filter, and a live **Fullscreen / Windowed** toggle on desktop), and **BIOS management** for
  systems that require it (e.g. Sega CD, PlayStation, PlayStation 2).
- **Remote Container Streaming (RomM 5.1+ / 5.4+)**: Stream games directly from RomM containers on
  iPhone, iPad, **Apple TV (native hardware-accelerated Metal WebRTC — no browser required)**,
  Android TV, Android phones/tablets/foldables, macOS, Windows desktop, Linux desktop, and Steam
  Deck Game Mode (`gamescope` with Flatpak browser support). Includes a controller-driven in-stream
  **Pause Menu** (customizable controller shortcut — default `L3 + R3`, tap Back on Apple TV /
  Android TV or hold Back to Save &amp; Exit, compact mobile menu icon, or `F9` / `Shift+Esc` on
  desktop) with a live **Display Mode (Fullscreen / Windowed)** toggle on desktop, **Video
  Bitrate**, `4:3` &amp; `16:9` **Stream Resolution** presets, **Live Save States**, Xbox 360
  virtual touch controls on mobile, a **Controller Rumble** toggle, **Save &amp; Exit**, and **Exit
  Without Save State**, plus a **Show streamable games** toggle in Settings.
- **Live Multiplayer Streaming**: Automatically surfaces joinable multiplayer sessions hosted on
  your RomM server in a **Live Multiplayer** shelf on Home, with one-click / D-pad joining and host
  **Controller Ports 1–4** assignment (including multi-slot controller ports on
  `romm-broker >= 0.16`) right from the in-stream Pause Menu — no drag-and-drop required.

### Apple Watch Companion Controller (iPhone &amp; iPad)
- **Standalone Direct Bluetooth LE**: Connects directly from Apple Watch (`watchOS 10+`) to
  RomMulus on iPhone or iPad over low-latency `CoreBluetooth` — no Wi-Fi, router, or relay required.
- **Privacy-first opt-in**: Disabled by default on iPhone and iPad so Bluetooth permissions are never
  requested on first launch. Toggle **Settings → Configuration → Apple Watch Controller** ON, tap
  **Connect** on your Watch, and approve the non-blocking floating top banner right over the library
  or an active game.
- **90° Landscape strap-grip &amp; custom layouts**: Automatically switches to a console-specific
  controller (`2-Button`, `GBA`, `4-Button SNES`, `6-Button Genesis`, or `Streaming Xbox`) rotated
  90° so you can hold the Watch sideways by the straps. Includes a mid-game **Layout** override
  picker, orientation toggle (`90°` / `270°` / `Portrait`), center dead-zone moat + inset
  face-button hitboxes, an optional **Floating D-Pad**, and Taptic **Vibrate on Press**.
- **Seamless co-op &amp; clean screens**: Automatically hides the iPhone/iPad virtual touch overlay
  when connected (`On-Screen Controls: Auto`) and supports live **Player 1–N** port selection
  (up to 4 total controllers across physical gamepads + Watch) for both native on-device 2-player
  games and multi-controller remote streaming.

> [!TIP]
> **Best off-wrist Apple Watch experience**: If you take your Apple Watch off your wrist to hold it
> sideways by the straps, temporarily disable **Wrist Detection** (**Watch Settings → Passcode →
> Wrist Detection → OFF**) and set **Display &amp; Brightness → Wake Duration → 70 Seconds** so
> watchOS does not auto-lock the screen while you play.

### Nintendo 3DS &amp; 2DS Native Port (Preview)
- **Built for Dual Screens &amp; Stereoscopic 3D**: Top screen renders a hardware PICA200
  (`citro3d`) **3D box-art showcase** with real stereoscopic depth driven by the physical 3D slider
  and authentic North American retail case styling, while the bottom touchscreen hosts library
  navigation, search, multi-select batch downloads, and an in-game **Pause / Quick Save / Fast
  Forward / Dim Bottom LCD** companion deck.
- **First-Class 3DS &amp; DS Support**: Install `.cia` and decrypted `.3ds` (on-the-fly NCSD→CIA)
  games directly to your 3DS HOME Menu with automatic `ARCHIVE_USER_SAVEDATA` cloud save sync
  (including opt-in Azahar `.saves.zip` compatibility), and install &amp; one-shot direct-boot
  Nintendo DS ROMs via **TWiLight Menu++ / `nds-bootstrap`** with automatic `.sav` cloud sync.
- **13 Built-in ARM11 Cores + Native WebRTC Streaming (All 3DS &amp; 2DS Models)**: Plays classic
  handheld and 8/16-bit consoles natively at full speed on both Old 2DS/3DS (`gpSP` ARM JIT &amp;
  `Snes9x 2002`) and New 3DS/2DS XL (with optional `mGBA` / `Snes9x` toggles), plus native Selkies
  H.264 WebRTC container streaming across every model — `mvd:STD` hardware H.264 + `800×240` Wide
  Mode up to 60 FPS on New 3DS/2DS XL, and OpenCORE AVC (`pvavc`) + `y2r:u` hardware
  YUV420→RGB565 DMA + Core 1 mono Opus at up to `400×240` / 30 FPS (with a `ZL`/`ZR` + `L3`/`R3` +
  stylus `R-STICK` companion deck) on Old 3DS / Old 2DS. See [`3ds/README.md`](3ds/README.md) for
  full details.

### Nintendo DSi &amp; DSi XL Native Port (Preview)
- **Built for DSi Hardware &amp; WPA2 Wi-Fi**: Built in C++17 with **BlocksDS** (`dswifi` TWL WPA2
  Wi-Fi, `libcurl`, `mbedTLS 3.6`, `zlib`, Wi-Fi-safe lid-close hardware sleep/wake, and a low-RAM
  streaming `.zip` &amp; paged `.7z` LZMA/LZMA2 extractor capable of unpacking 16 MB GBA `.7z`
  archives inside the DSi's 16 MB RAM). Top screen presents a fast debounced 2D cover showcase with
  proportional UTF-8 text and full ROM filenames, while the bottom touchscreen provides 6-tab
  navigation, hold-to-repeat D-Pad scrolling, and a built-in QWERTY touch keyboard alongside RomM
  5.1+ QR Code sign-in.
- **First-Class Nintendo DS Support (`nds-bootstrap`)**: Downloads/extracts `.nds` ROMs into
  `sd:/roms/nds/`, pre-allocates new DS `.sav` files automatically, syncs saves via RomM 5.4+
  `/api/sync/negotiate` using RetroArch-compatible `.srm` cloud filenames (interoperable with RomM's
  `RA melonDS` streaming container, Android, Desktop, iOS, and 3DS), sets `QUIT_PATH` back to
  `RomMulus.nds`, and chainloads `nds-bootstrap-release.nds` directly from DSi mode.
- **Experimental Selkies WebRTC Streaming**: Stream remote RomM 5.1+ / 5.4+ containers at `192×144`
  (24 FPS with mono Opus audio / 30 FPS muted) using ARM9 OpenCORE H.264 Baseline decoding with top-screen
  hardware scaling, a bottom-screen **Stream Menu** (toggleable Debug HUD, Bottom LCD Dim, Save &amp; Exit),
  3 switchable touch decks (**Standard**, **Aim** stylus Right Stick, **Minimal**) with latch locks and
  adaptive `LB`/`RB` touch shoulders, PSP-style `SELECT`-chord remapping, and a **Show Streamable** toggle
  in Settings.
- **16 Bundled Third-Party Retro Emulators (+ Optional `GBARunner3`) with Automatic Cloud Save Sync**:
  Because the DSi does not support RetroArch, RomMulus integrates directly with third-party DS/DSi
  emulators (`GBARunner2`/`3`, `GameYob DS`, `nesDS`, `snemulds-shim` + `SNEmulDS 0.6d`,
  `jEnesisDSPlus`, `PicoDriveTWL`, `S8DS`, `NitroGrafx`, `NitroSwan`, `NGPDS`, `StellaDS`,
  `A5200DS`, `A7800DS`, `ColecoDS`, `NINTV-DS`, `PokeMini` — see `THIRD_PARTY_LICENSES.txt` in the
  SD Bundle for individual open-source, patched-freeware, and non-commercial terms) via an embedded
  ARM7/ARM9 `nds-bootloader` chainloader + return `bootstub` and `pending_sync.json` post-session
  return save syncing. See [`dsi/README.md`](dsi/README.md) for full details.

### PlayStation Portable (PSP) Native Port (Preview)
- **Native PSP &amp; Hardware PS1 (POPS) Support**: Built in C++17 with **pspdev** (`sceGu`,
  `libcurl`, `mbedTLS 2.28` DTLS-SRTP, `libopus`, `libwebp`, `libchdr`) and **ARK-4** CFW. Launches
  PSP `.iso`/`.cso` (plus on-device `.chd` → `.iso` conversion) via ARK-4 Inferno with directory
  `SAVEDATA` cloud sync and `rommulus_return.prx` auto-return syncing, and converts single-disc and
  **multi-disc** (`PSTITLEIMG000000`, up to 5 discs with **HOME → Switch Discs**) PS1 games on-device
  into native Sony POPS `EBOOT.PBP` packages with `SCEVMC0.VMP` cloud save sync and custom XMB artwork.
- **Media Engine H.264 WebRTC Streaming + Retro Emulators**: Single PSP build shipping
  `rommulus_avc.prx` beside `EBOOT.PBP` for hardware H.264 WebRTC streaming (with WebSocket JPEG
  fallback, Opus audio, Pause Menu, and 18-action `SELECT`-chord Xbox controller remapping), plus
  Memory Stick Bundle integration for `TempGBA4PSP-mod`, `PicoDrive`, `DaedalusX64`, and 14 curated
  RetroArch PSP libretro cores. See [`psp/README.md`](psp/README.md) for full details.

### Cloud Saves, Controllers &amp; Library Browsing
- **RomM 5.4+ Save Slots, Stream States &amp; Sync**: Durable, retryable save and autosave sync
  back to your RomM server with RomM 5.4+ **Save Slots** (`All`, `autosave`, server slots,
  `slot-1`–`slot-3`), a unified **Choose Save / Stream States** picker (**Latest Save**, **Start
  Fresh**, or individual save files and states), MD5 deduplication, and backward-compatible sync
  for older RomM servers.
- **Controllers &amp; Local Multi-Player**: Per-console controller remapping with a D-pad-first
  capture flow, persisted multi-controller port assignments across sessions, and Android TV remote
  protection so remotes do not steal Controller 1.
- **Rich library browsing &amp; previews**: Browse your RomM library by **Platforms**,
  **Collections**, **Search**, and **Downloaded Games**, with cover art, platform icons, and
  full-screen **Gameplay Video Previews** (YouTube and direct video) on Game Detail.
- **Cache management**: View total cached ROM size and **Clear Cache** in **Downloaded Games**
  while preserving all game saves and BIOS files.

### Self-Hosted Auth &amp; Privacy
- **Flexible Sign-In**: Phone-assisted QR / OIDC sign-in with device-bound tokens on RomM 5.1+
  (including **Open in Browser** / QR support for OIDC-only servers), username/password sign-in for
  older servers, user-installed HTTPS CA certificate trust for self-hosted servers, and explicit
  in-app Log Out.
- **Minimal Android permissions**: Only `INTERNET` and `ACCESS_NETWORK_STATE`.

## Supported systems

Local emulation is handled by the vendored cores under [`third_party/cores/`](third_party/cores),
each with its own `VENDORING.md` and license record in
[`CoreManifest.kt`](shared/domain/src/main/kotlin/com/romm/androidtv/emulation/model/CoreManifest.kt)
(and Linux enablement details in
[`docs/linux-support-manifest.md`](docs/linux-support-manifest.md)):

| System | Core / Runtime | iOS, iPadOS &amp; Apple TV (`arm64`) | Nintendo 3DS / 2DS (`ARM11`) | Nintendo DSi / DSi XL (`ARM9`) | PlayStation Portable (`MIPS`) | Android (`armeabi-v7a`, `arm64-v8a`) &amp; macOS (`arm64`) | Windows &amp; Linux x86_64 / Steam Deck |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| Atari 2600 | Stella *(StellaDS on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Atari 7800 | ProSystem *(A7800DS on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Atari Lynx | Handy | ✅ | ✅ | Stream *(Exp.)* | ✅ | ✅ | ✅ |
| Game Boy / Game Boy Color | Gambatte *(GameYob DS on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Game Boy Advance | mGBA *(gpSP on 3DS, GBARunner2/3 on DSi, TempGBA4PSP on PSP)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| NES / Famicom | FCEUmm *(nesDS on DSi, QuickNES on PSP)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Super Nintendo (SNES) | Snes9x *(Snes9x 2002 on 3DS, SNEmulDS on DSi, Snes9x 2005 on PSP)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Nintendo 64 | Mupen64Plus-Next *(DaedalusX64 on PSP)* | Stream | Stream | Stream *(Exp.)* | ✅ *(+ Stream)* | ✅ | ✅ |
| Master System / Game Gear / Genesis / Mega Drive / Sega CD | Genesis Plus GX *(S8DS / jEnesisDSPlus on DSi, PicoDrive on PSP)* | ✅ | ✅ | ✅ *(excl. Sega CD)* | ✅ *(+ 32X)* | ✅ | ✅ |
| PlayStation | PCSX-ReARMed *(Native POPS on PSP)* | Stream | Stream | Stream *(Exp.)* | ✅ Native *(POPS)* | ✅ | ✅ |
| TurboGrafx-16 / PC Engine | Beetle PCE Fast *(NitroGrafx on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Neo Geo Pocket / Color | Beetle NeoPop *(NGPDS on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| WonderSwan / Color | Beetle WonderSwan *(NitroSwan on DSi)* | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Nintendo DS | TWiLight Menu++ (`nds-bootstrap`) | Stream | Install + Sync | Install + Sync | Stream | Stream | Stream |
| Nintendo 3DS | Native HOME Menu (`AM` + Save Sync) | Stream | Install + Sync | Stream *(Exp.)* | Stream | Stream | Stream |
| PlayStation Portable (PSP) | Native CFW (`ARK-4 Inferno` + Save Sync) | Stream | Stream | Stream *(Exp.)* | Install + Sync | Stream | Stream |
| GameCube | Dolphin | Stream | Stream | Stream *(Exp.)* | Stream | Stream | ✅ *(Native + Stream)* |
| PlayStation 2 *(requires user-supplied PS2 BIOS)* | LRPS2 | Stream | Stream | Stream *(Exp.)* | Stream | Stream | ✅ *(Native + Stream)* |
| **Wii, Dreamcast &amp; more** | **RomM Container Streaming** | **Stream** | **Stream** | **Stream *(Exp.)*** | **Stream** | **Stream** | **Stream** |

> [!TIP]
> Any system configured for remote container streaming on your RomM 5.1+ / 5.4+ server can be
> streamed directly inside RomMulus — enable **Show streamable games** in Settings to browse and
> launch streamable titles alongside your native library. **Nintendo DSi / DSi XL** also bundles
> third-party emulators for **Atari 5200**, **ColecoVision**, **Intellivision**, **SG-1000**, and
> **Pokémon Mini** plus experimental `192×144` Selkies WebRTC streaming (see
> [`dsi/README.md`](dsi/README.md)). **PlayStation Portable (PSP)** also supports **Sega 32X** via
> PicoDrive, single- &amp; multi-disc **PS1 POPS** (`PSTITLEIMG000000`), on-device **PSP CHD →
> ISO** conversion, and hardware **Media Engine H.264** WebRTC streaming (see
> [`psp/README.md`](psp/README.md)).

## Installation

Pre-built binaries are published on
[Google Play](https://play.google.com/store/apps/details?id=com.devduford.tv.rommulus) and
[GitHub Releases](https://github.com/DEV-DUFORD/rommulus/releases):

- **iPhone &amp; iPad (`iOS 16+` / `iPadOS 16+`, Universal `arm64` — *Preview*)**: Download
  `rommulus-0.5.2-ios-arm64.ipa` from the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5)
  and sideload with AltStore, SideStore, Sideloadly, or Xcode (bundles all 11 App Store-compliant
  non-JIT libretro cores, Metal rendering, multi-touch chording controls, full-app controller
  navigation, and `WKWebView` container streaming).
- **Apple TV (`tvOS 17+`, `arm64` — *Preview*)**: Download `rommulus-0.5.2-tvos-arm64.ipa` from the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5)
  and sideload with Sideloadly or Xcode (bundles all 11 tvOS libretro cores plus native
  hardware-accelerated Metal WebRTC remote container streaming).
- **Apple Watch Companion Controller (`watchOS 10+`, `arm64` — *Preview*)**: Embedded automatically
  inside the iOS/iPadOS build (and also published standalone as `rommulus-0.5.2-watchos-arm64.ipa`
  on the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5)).
  Connects directly to RomMulus on iPhone or iPad over Bluetooth Low Energy once **Settings → Apple
  Watch Controller** is enabled, displaying a 90°-rotated landscape console-specific controller when
  a game launches (designed to be held sideways by the watch straps). **Tip for the best off-wrist
  experience:** temporarily disable **Wrist Detection** (**Watch Settings → Passcode → Wrist
  Detection → OFF**) so watchOS doesn't auto-lock the Watch when you take it off your wrist; see
  [`ios/README.md`](ios/README.md) for setup details.
- **Nintendo 3DS &amp; 2DS (Modded Luma3DS, Universal `ARM11` — *Preview*)**: Download
  `rommulus-0.5.2-3ds.cia` (recommended — install via FBI for full HOME Menu &amp; `AM` 3DS
  game installation support) or `rommulus-0.5.2-3ds.3dsx` (Homebrew Launcher) from the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5).
  Works on Old 3DS, Old 2DS, New 3DS, and New 2DS XL; see [`3ds/README.md`](3ds/README.md) for
  TWiLight Menu++ DS setup and DSP audio notes.
- **Nintendo DSi &amp; DSi XL (Modded Unlaunch / Memory Pit, `ARM9` — *Preview*)**: Download
  `rommulus-0.5.2-dsi-sd-bundle.zip` (recommended — includes `RomMulus.nds`, `nds-bootstrap`, and
  all 16 bundled third-party DS/DSi emulators) or standalone `rommulus-0.5.2-dsi.nds` (to update an
  existing install / reuse TWiLight Menu++ emulators) from the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5)
  and extract to the root of your FAT32 (32 KB cluster) DSi SD card. For 3DS/2DS users, our
  official **Universal-Updater UniStore**
  ([`dsi/meta/rommulus.unistore`](dsi/meta/rommulus.unistore)) also serves both `.cia`/`.3dsx` and
  `.nds` releases; see [`dsi/README.md`](dsi/README.md) for setup and Unlaunch notes.
- **PlayStation Portable (Modded PSP-1000 / 2000 / 3000 / Go, ARK-4 6.61 Recommended — *Preview*)**:
  Download `rommulus-0.5.2-psp-ms-bundle.zip` (recommended — extracts `EBOOT.PBP`,
  `rommulus_avc.prx`, `rommulus_return.prx`, `pops_data.psp`, `cacert.pem`, and bundled retro
  emulators directly to `ms0:/` or `ef0:/`) or `rommulus-0.5.2-psp-standalone.zip` (to upgrade an
  existing `PSP/GAME/RomMulus/` folder) from the
  [**`v0.5.2-beta-5` beta release**](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-5);
  see [`psp/README.md`](psp/README.md) for full details.
- **Android TV, Phones &amp; Tablets**: Install from
  [Google Play](https://play.google.com/store/apps/details?id=com.devduford.tv.rommulus) or sideload
  `rommulus-X.Y.Z-arm.apk` from [GitHub Releases](https://github.com/DEV-DUFORD/rommulus/releases).
- **macOS (Apple Silicon `arm64`, macOS 13+)**: Open `rommulus-X.Y.Z-macos-arm64.dmg` and drag
  **RomMulus.app** to **Applications**. The bundle includes a self-contained Java runtime, native
  SDL3 player, and all 13 classic + N64 + PlayStation libretro cores with zero external runtime
  dependencies (GameCube and PS2 are supported via RomM Container Streaming, matching Android);
  credentials are stored in an owner-only (`0600`) per-user credential store under
  `~/Library/Application Support/RomMulus/state/credentials` so sessions survive updates cleanly.
  Because release builds are currently ad-hoc signed rather than Apple-notarized, run
  `xattr -dr com.apple.quarantine /Applications/RomMulus.app` (or right-click → **Open**) on first
  launch if Gatekeeper prompts.
- **Windows x86_64**: Run `rommulus-X.Y.Z-windows-x86_64-setup.exe` for a standard per-user
  installer (Start Menu &amp; optional Desktop shortcut), or extract
  `rommulus-X.Y.Z-windows-x86_64.zip` and launch `RomMulus.exe` directly. Both packages bundle the
  Java runtime, native SDL3 player, and all 15 libretro cores with zero external runtime
  dependencies; credentials are protected per-user with Windows DPAPI.
- **Linux x86_64**: Download `rommulus-X.Y.Z-linux-x86_64.AppImage`, make it executable
  (`chmod +x`), and run it.
- **Steam Deck**: Use the one-line installer below (recommended) or add the AppImage as a Non-Steam
  Game manually.

### Steam Deck installation

The Steam Deck installer downloads the latest tagged Linux AppImage, verifies its SHA-256 checksum,
adds **RomMulus** as a Non-Steam Game, and installs its icon and Steam Game Mode banner artwork.

- **No terminal (Desktop Mode):** Download
  [`install-steamdeck.sh`](https://raw.githubusercontent.com/DEV-DUFORD/rommulus/main/packaging/install-steamdeck.sh),
  right-click → **Properties → Permissions → Is executable**, then double-click → **Execute**.
  Native progress and completion dialogs guide you through the install.
- **Konsole or SSH:**
  ```bash
  curl -fsSL https://raw.githubusercontent.com/DEV-DUFORD/rommulus/main/packaging/install-steamdeck.sh | bash
  ```

Re-run the installer anytime to update to the latest release without losing your Steam shortcut,
artwork, or Steam Input controller layout. See
[`packaging/install-steamdeck.sh`](packaging/install-steamdeck.sh) (`--help`) for options such
as `--tag`, `--install-dir`, `--no-restart`, `--gui`, and `--no-gui`.

> [!NOTE]
> **Remote Container Streaming on macOS, Windows, Linux, and Steam Deck requires a Chromium-based
> browser** (such as **Google Chrome**, Chrome Dev, **Microsoft Edge** / Edge Dev, Chromium, Brave,
> or Vivaldi — native `.app` on macOS, native on Windows/Linux, or Flatpak on Linux). Windows 10/11
> includes Microsoft Edge out of the box; on Steam Deck, install **Google Chrome** from the
> **Discover** store in Desktop Mode (or run `flatpak install flathub com.google.Chrome`). Without a
> Chromium-based browser installed, RomMulus falls back to Firefox, which may get stuck on a
> **"Play Stream"** screen with audio but no video.

## Building

- **iOS, iPadOS &amp; Apple TV**: Requires Xcode, CMake, Ninja, and XcodeGen on macOS. Build the
  native engine and 11 vendored cores via `./ios/scripts/build-ios-cores.sh device` and
  `./ios/scripts/build-tvos-cores.sh device` (plus `./ios/scripts/fetch-tvos-webrtc.sh` for tvOS
  WebRTC streaming), generate the Xcode project with `cd ios && xcodegen generate`, and build/package
  with `xcodebuild` and `./ios/scripts/package-ipa.sh` (see [`ios/README.md`](ios/README.md) and
  [`.github/workflows/ios-tvos.yml`](.github/workflows/ios-tvos.yml)).
- **Nintendo 3DS &amp; 2DS (`ARM11`)**: On Linux x86_64, bootstrap `devkitARM`, DTLS-SRTP
  `3ds-mbedtls`, `libwebpdecoder`, `makerom`, and `bannertool` via
  `sudo ./3ds/scripts/setup-3ds-toolchain.sh`, then run `./3ds/scripts/build-3ds.sh` to run the
  `3ds/core` host unit tests and build `3ds/dist/RomMulus.3dsx` and `3ds/dist/RomMulus.cia` (see
  [`3ds/README.md`](3ds/README.md) and
  [`.github/workflows/3ds-arm11.yml`](.github/workflows/3ds-arm11.yml)).
- **Nintendo DSi &amp; DSi XL (`ARM9`)**: On Linux x86_64/aarch64, install Wonderful Toolchain +
  BlocksDS (`blocksds-toolchain`, `blocksds-mbedtls`, `blocksds-libcurl`, `zlib`) via
  `./dsi/scripts/setup-dsi-toolchain.sh`, then run `./dsi/scripts/build-dsi.sh` and
  `python3 ./dsi/scripts/package-sd-bundle.py` to run the `dsi/core` host unit tests and build
  `dsi/dist/RomMulus.nds` and `dsi/dist/RomMulus-DSi-SD-Bundle.zip` (see
  [`dsi/README.md`](dsi/README.md) and
  [`.github/workflows/dsi-arm9.yml`](.github/workflows/dsi-arm9.yml)).
- **PlayStation Portable (`MIPS`)**: On Linux x86_64/aarch64, bootstrap `pspdev` + DTLS-SRTP
  `mbedtls` + ARK-4 headers via `./psp/scripts/setup-psp-toolchain.sh`, then run
  `./psp/scripts/build-psp.sh` and `python3 ./psp/scripts/package-ms-bundle.py` to run the
  `psp/core` host unit tests and build `psp/dist/EBOOT.PBP`, `rommulus_avc.prx`,
  `rommulus_return.prx`, `pops_data.psp`, and `psp/dist/RomMulus-PSP-MS-Bundle.zip` (see
  [`psp/README.md`](psp/README.md) and
  [`.github/workflows/psp-mips.yml`](.github/workflows/psp-mips.yml)).
- **Android**: `./gradlew assembleRelease` (NDK r27.2.12479018, CMake 3.22.1; the libretro cores
  build as pinned shared libraries for `armeabi-v7a` and `arm64-v8a`).
- **macOS Apple Silicon desktop**: Build static SDL3, `rommulus_player`, `RomMulus` launcher, and
  all vendored cores under `native/player` with Xcode Command Line Tools (AppleClang, CMake, Ninja,
  pkg-config), build the desktop JVM app with `./gradlew -c settings-desktop-only.gradle.kts :desktop:jar :desktop:copyRuntimeClasspath`,
  create a jlink Java 17 arm64 runtime, and package via `packaging/build-macos-dmg.sh` (see
  [`.github/workflows/macos-arm64.yml`](.github/workflows/macos-arm64.yml)).
- **Windows desktop**: Build static SDL3, `rommulus_player.exe`, `RomMulus.exe`, and all vendored
  cores under `native/player` with the MSYS2 UCRT64 toolchain (GCC, CMake, Ninja, NASM), build the
  desktop JVM app with `.\gradlew.bat -c settings-desktop-only.gradle.kts :desktop:jar :desktop:copyRuntimeClasspath`,
  and package via `packaging/build-windows-zip.ps1` / `packaging/build-windows-installer.ps1`
  (Inno Setup 6; see [`.github/workflows/windows-x64.yml`](.github/workflows/windows-x64.yml)).
- **Linux desktop**: Build the native SDL3 player and cores under `native/player`, build the desktop
  JVM app with `./gradlew :desktop:jar :desktop:copyRuntimeClasspath`, and package via
  `packaging/build-tarball.sh` / `packaging/build-appimage.sh` (see
  [`.github/workflows/release.yml`](.github/workflows/release.yml)).
- **Tests**: `./gradlew test` (JVM unit tests across shared, Android, and desktop modules),
  `./gradlew :desktop:test`, `ctest --test-dir build/engine-tests` (native C++ engine/player tests),
  and `./gradlew connectedAndroidTest` (Android instrumented).

A RomM server URL is read from `local.properties` (`romm.origin`) for local debug only; release
builds always use an empty origin and connect via the in-app onboarding flow.

## Releases

Maintainers can run the **Release builds** workflow
([`.github/workflows/release.yml`](.github/workflows/release.yml)) from the repository's Actions tab
with a new `X.Y.Z` version. The workflow validates the version, builds the signed Android APK/AAB,
the self-contained Linux x86_64 AppImage, the Windows x86_64 installer &amp; portable zip, the macOS
Apple Silicon `.dmg`, the Universal iOS/iPadOS `.ipa`, the Apple TV `.ipa`, the Apple Watch `.ipa`,
and the Universal Nintendo 3DS `.cia` &amp; `.3dsx`, plus the Nintendo DSi `.nds` &amp; SD
Emulator Bundle `.zip` (all with SHA-256 checksums), commits and tags `vX.Y.Z`, and publishes
`rommulus-X.Y.Z-arm.apk`, `rommulus-X.Y.Z-arm.aab`, `rommulus-X.Y.Z-linux-x86_64.AppImage`,
`rommulus-X.Y.Z-windows-x86_64-setup.exe`, `rommulus-X.Y.Z-windows-x86_64.zip`,
`rommulus-X.Y.Z-macos-arm64.dmg`, `rommulus-X.Y.Z-ios-arm64.ipa`,
`rommulus-X.Y.Z-tvos-arm64.ipa`, `rommulus-X.Y.Z-watchos-arm64.ipa`,
`rommulus-X.Y.Z-3ds.cia`, `rommulus-X.Y.Z-3ds.3dsx`, `rommulus-X.Y.Z-dsi.nds`,
`rommulus-X.Y.Z-dsi-sd-bundle.zip`, and their `.sha256` checksum files to GitHub Releases. Upload
the AAB to Google Play and use the APK for direct Android installation.

## Permissions

- `android.permission.INTERNET` — communicate with your RomM server and download content.
- `android.permission.ACCESS_NETWORK_STATE` — detect network availability for sync.

No microphone, storage, camera, or location permissions are used or requested.

## Security

- Credentials and the signed-in session are stored via the app's session store (not in plain
  SharedPreferences), and released builds strip the dev origin.
- Network traffic is HTTPS by default; plain HTTP is permitted only for private-network servers,
  with an explicit warning in the onboarding flow.
- **Note on cleartext HTTP**: `app/src/main/res/xml/network_security_config.xml` sets
  `cleartextTrafficPermitted="true"` at the platform layer, because Android's
  `network-security-config` XML cannot express arbitrary private IP ranges (RFC1918, link-local,
  ULA, `.local`). That platform disambiguation is safe only because the real policy is enforced
  in code by `RommServerAddress`: **HTTP to any public/non-local host is rejected outright
  (`INSECURE_PUBLIC_HTTP`)** — only HTTPS, or HTTP to a loopback/private-LAN/.local host, is
  accepted — and HTTPS is never silently downgraded to HTTP. System and user-installed CA
  certificates are trusted so self-hosted servers behind private CAs work cleanly.
  This matters to reviewers: the permissive config alone does not allow public plaintext; the
  host-based guard in `RommServerAddress` is the authoritative boundary.
- `android:allowBackup="false"` and an isolated emulation process (`:emulation`) keep session data
  and native playback sandboxed.

See the [RomMulus Privacy Notice](https://dev-duford.github.io/rommulus/privacy/) for details about
data stored on the device and exchanged with a user-selected RomM server.

## Licensing & attribution

This project is licensed under the **GNU General Public License v3.0** (see
[`LICENSE`](LICENSE)). All third-party software is attributed in the app:

- **In Settings → View Licenses**: a merged list of every Gradle dependency (from Google's
  `oss-licenses-plugin`) together with the vendored libretro core notices
  (`app/src/main/assets/licenses/libretro.txt`).
- Per-core license, vendoring, and provenance detail lives in each
  [`third_party/cores/*/VENDORING.md`](third_party/cores) file and the
  [`CoreManifest.kt`](shared/domain/src/main/kotlin/com/romm/androidtv/emulation/model/CoreManifest.kt)
  review record.

Several vendored cores carry their own copyleft or non-commercial terms; see the individual
`VENDORING.md` files and `CoreManifest.kt` for the authoritative review.

## Project structure

| Path | Description |
| :--- | :--- |
| [`app/`](app) | Android application (Compose + Leanback), including Android remote streaming and native libretro host |
| [`3ds/`](3ds) | Native Nintendo 3DS / 2DS (`ARM11`) C++17 client with stereoscopic 3D boxes, 13 vendored libretro cores, direct 3DS/DS installation, and WebRTC H.264 streaming across New &amp; Old 3DS/2DS |
| [`dsi/`](dsi) | Native Nintendo DSi / DSi XL (`ARM9`, BlocksDS) C++17 client with WPA2 Wi-Fi, `nds-bootstrap` DS support, 16 bundled third-party DS/DSi emulators, paged `.7z`/`.zip` extraction, and SD Bundle packager |
| [`ios/`](ios) | Universal iPhone &amp; iPad (`iOS 16+`), Apple TV (`tvOS 17+`), and Apple Watch (`watchOS 10+`) SwiftUI apps, shared `RomMulusCore` &amp; `RomMulusWatchProtocol` Swift Packages, C++17 libretro bridge, native tvOS Metal WebRTC streaming, and `.ipa` build/packaging scripts |
| [`desktop/`](desktop) | macOS (`arm64`), Windows &amp; Linux x86_64 desktop application (Compose for Desktop), including desktop remote streaming, Keychain/DPAPI/Secret Service storage, and Steam Deck support |
| [`shared/`](shared) | Cross-platform Kotlin modules (`domain`, `network`, `presentation`, `storage-api`) shared by Android and desktop |
| [`native/`](native) | Shared native engine, CMake core definitions, and macOS/Windows/Linux SDL3 player (`native/player/`) |
| [`packaging/`](packaging) | macOS `.app`/`.dmg` packager, Windows portable zip / Inno Setup installer scripts, Linux tarball/AppImage packaging scripts, Steam Deck installer (`install-steamdeck.sh`), and support docs |
| [`third_party/cores/`](third_party/cores) | Vendored libretro emulator cores (each with `VENDORING.md`) |
| [`third_party/libretro/`](third_party/libretro) | Canonical `libretro.h` API header |
| [`third_party/oboe/`](third_party/oboe) | Oboe C++ audio backend for low-latency Android emulator audio |
| [`artwork/`](artwork) &amp; [`tools/`](tools) | Android TV banner, Steam Game Mode grid/hero/logo artwork, and artwork generation scripts |

## Disclaimer

RomMulus is an independent open-source client and is not affiliated with or endorsed by the
creators of RomM or any console/emulator trademark holders. Game software is not distributed by
this app; you are responsible for owning the titles you play.