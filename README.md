# RomMulus — RomM Client for Android & Linux / Steam Deck

RomMulus is an open-source companion app for [RomM](https://github.com/rommapp/romm), a
self-hosted game library and ROM manager. It browses your RomM library, plays supported systems
locally on-device through vendored libretro emulator cores, and streams games directly from
RomM 5.1+ / 5.4+ remote containers (single-player and live multiplayer).

> [!NOTE]
> RomMulus supports ARM-based Android TV devices, Android phones/foldables (`armeabi-v7a` and
> `arm64-v8a`), and x86_64 Linux desktop / Steam Deck (Desktop Mode and Steam Game Mode via a
> self-contained AppImage). See [`packaging/docs/linux-support.md`](packaging/docs/linux-support.md)
> for Linux distribution and GPU notes.

![RomMulus home screen](docs/images/home-page.png)

## Features

- **Library browsing & previews**: Browse your RomM library by **Platforms**, **Collections**,
  **Search**, and **Downloaded Games**, with cover art, platform icons, and full-screen **Gameplay
  Video Previews** (YouTube and direct video) on Game Detail.
- **Play natively on-device**: Download, extract (including `.7z` and disc archives), and play
  supported systems locally via vendored libretro cores (see [Supported systems](#supported-systems))
  with **BIOS management** for systems that require it (e.g. Sega CD, PlayStation, PlayStation 2).
- **Remote Container Streaming (RomM 5.1+ / 5.4+)**: Stream games directly from RomM containers on
  Android TV, Android phones/foldables, Linux desktop, and Steam Deck Game Mode (`gamescope` with
  Flatpak browser support). Includes a controller-driven in-stream **Pause Menu** (default
  `L3 + R3`, or `F9` on desktop) with live **Video Bitrate**, `4:3` & `16:9` **Stream Resolution**
  presets, **Live Save States**, an Android **Controller Rumble** toggle (with an Android 14
  safeguard), **Save & Exit**, and **Exit Without Save State**, plus a **Show streamable games**
  toggle in Settings.
- **Live Multiplayer Streaming**: Automatically surfaces joinable multiplayer sessions hosted on
  your RomM server in a **Live Multiplayer** shelf on Home, with one-click / D-pad joining and host
  **Controller Ports 1–4** assignment right from the in-stream Pause Menu.
- **Save Slots, Stream States & Sync**: Durable, retryable save and autosave sync back to your RomM
  server with RomM 5.4+ **Save Slots** (`All`, `autosave`, server slots, `slot-1`–`slot-3`), a
  unified **Choose Save / Stream States** picker (**Latest Save**, **Start Fresh**, or individual
  save files and states), MD5 deduplication, and backward-compatible sync for older RomM servers.
- **Controllers & Multi-Player**: Per-console controller remapping with a D-pad-first capture flow,
  persisted multi-controller port assignments across sessions, and Android TV remote protection so
  remotes do not steal Controller 1.
- **Flexible Sign-In**: Phone-assisted QR / OIDC sign-in with device-bound tokens on RomM 5.1+
  (including **Open in Browser** / QR support for OIDC-only servers), username/password sign-in for
  older servers, and user-installed HTTPS CA certificate support for self-hosted servers.
- **Cache management**: View total cached ROM size and **Clear Cache** in **Downloaded Games** while
  preserving all game saves and BIOS files.
- **Minimal Android permissions**: Only `INTERNET` and `ACCESS_NETWORK_STATE`.

## Supported systems

Local emulation is handled by the vendored cores under [`third_party/cores/`](third_party/cores),
each with its own `VENDORING.md` and license record in
[`CoreManifest.kt`](shared/domain/src/main/kotlin/com/romm/androidtv/emulation/model/CoreManifest.kt)
(and Linux enablement details in [`docs/linux-support-manifest.md`](docs/linux-support-manifest.md)):

- **Android (`armeabi-v7a`, `arm64-v8a`) & Linux x86_64 / Steam Deck**:
  Game Boy / Game Boy Color (Gambatte) · Game Boy Advance (mGBA) · NES/Famicom (FCEUmm) · SNES
  (Snes9x) · Master System / Game Gear / Mega Drive / Genesis / Sega CD (Genesis Plus GX) · Atari
  2600 (Stella) · Atari 7800 (ProSystem) · Atari Lynx (Handy) · TurboGrafx-16/PC Engine (Beetle PCE
  Fast) · Neo Geo Pocket·Color (Beetle NeoPop) · WonderSwan·Color (Beetle WonderSwan) · Nintendo 64
  (Mupen64Plus-Next) · PlayStation (PCSX-ReARMed).
- **Linux x86_64 / Steam Deck (additional hardware-accelerated cores)**:
  GameCube (Dolphin) · PlayStation 2 (LRPS2 — requires user-supplied PS2 BIOS).
- **Additional systems via Remote Container Streaming**:
  Any system configured for container streaming on your RomM 5.1+ / 5.4+ server can be streamed
  directly inside RomMulus (enable **Show streamable games** in Settings).

## Installation

Pre-built binaries are published on [GitHub Releases](https://github.com/DEV-DUFORD/rommulus/releases):

- **Android TV / Android**: Install `rommulus-X.Y.Z-arm.apk` directly (or install via Google Play).
- **Linux x86_64**: Download `rommulus-X.Y.Z-linux-x86_64.AppImage`, make it executable (`chmod +x`),
  and run it.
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
> **Remote Container Streaming on Linux / Steam Deck requires a Chromium-based browser** (such as
> **Google Chrome**, Chromium, Brave, Microsoft Edge, or Vivaldi — native or Flatpak). On Steam
> Deck, install **Google Chrome** from the **Discover** store in Desktop Mode (or run
> `flatpak install flathub com.google.Chrome`). Without a Chromium-based browser installed,
> RomMulus falls back to Firefox, which may get stuck on a **"Play Stream"** screen with audio
> but no video.

## Building

- **Android**: `./gradlew assembleRelease` (NDK r27.2.12479018, CMake 3.22.1; the libretro cores
  build as pinned shared libraries for `armeabi-v7a` and `arm64-v8a`).
- **Linux desktop**: Build the native SDL3 player and cores under `native/player`, build the desktop
  JVM app with `./gradlew :desktop:jar :desktop:copyRuntimeClasspath`, and package via
  `packaging/build-tarball.sh` / `packaging/build-appimage.sh` (see
  [`.github/workflows/release.yml`](.github/workflows/release.yml)).
- **Tests**: `./gradlew test` (JVM unit tests across shared, Android, and desktop modules),
  `./gradlew :desktop:test`, and `./gradlew connectedAndroidTest` (Android instrumented).

A RomM server URL is read from `local.properties` (`romm.origin`) for local debug only; release
builds always use an empty origin and connect via the in-app onboarding flow.

## Releases

Maintainers can run the **Release builds** workflow
([`.github/workflows/release.yml`](.github/workflows/release.yml)) from the repository's Actions tab
with a new `X.Y.Z` version. The workflow validates the version, builds the signed Android APK/AAB
and the self-contained Linux x86_64 AppImage (with SHA-256 checksum), commits and tags `vX.Y.Z`,
and publishes `rommulus-X.Y.Z-arm.apk`, `rommulus-X.Y.Z-arm.aab`,
`rommulus-X.Y.Z-linux-x86_64.AppImage`, and `rommulus-X.Y.Z-linux-x86_64.AppImage.sha256` to GitHub
Releases. Upload the AAB to Google Play and use the APK for direct Android installation.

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

- `app/` — Android application (Compose + Leanback), including Android remote streaming and native libretro host.
- `desktop/` — Linux x86_64 desktop application (Compose for Desktop), including desktop remote streaming and Steam Deck support.
- `shared/` — Cross-platform Kotlin modules (`domain`, `network`, `presentation`, `storage-api`) shared by Android and Linux desktop.
- `native/` — Shared native CMake configuration and Linux SDL3 player (`native/player/`).
- `packaging/` — Linux tarball/AppImage packaging scripts, Steam Deck installer (`install-steamdeck.sh`), and Linux support docs.
- `third_party/cores/` — Vendored libretro emulator cores (each with `VENDORING.md`).
- `third_party/libretro/` — Canonical `libretro.h` API header.
- `third_party/oboe/` — Oboe C++ audio backend for low-latency Android emulator audio.
- `artwork/` & `tools/` — Android TV banner, Steam Game Mode grid/hero/logo artwork, and artwork generation scripts.

## Disclaimer

RomMulus is an independent open-source client and is not affiliated with or endorsed by the
creators of RomM or any console/emulator trademark holders. Game software is not distributed by
this app; you are responsible for owning the titles you play.