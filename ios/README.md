# RomMulus for iOS, iPadOS & Apple TV (tvOS)

Native Universal iPhone + iPad (`RomMulus`, iOS 16.0+) and Apple TV (`RomMulusTV`, tvOS 17.0+) SwiftUI clients for [RomM](https://github.com/rommapp/romm) targeting Android / Android TV feature parity and App Store (non-JIT) compliance.

## Architecture

- **`Packages/RomMulusCore/`**: Zero-external-dependency Swift Package (compatible with iOS 16+ and macOS 13+ for fast `swift test`) containing:
  - Domain models (`RommServerAddress`, `CoreManifest`, library/save/streaming/controller/touch layout models, 6 selectable themes)
  - RomM REST API clients (`HeartbeatService`, `AuthService`, `DeviceAuthService` QR/OIDC, `LibraryApi`, `RommApi`, `RommSyncApi`, `RommStreamingApi`, `AuthRepository`)
  - Keychain token store, SQLite persistence (`cached_roms`, `save_replicas`, `pending_operations`, `controller_mappings`, `touch_layouts`), ZIP (`zlib`) and native C `.7z` (`CSevenZip`, public-domain 7-Zip LZMA/LZMA2 SDK) archive extraction, BIOS/firmware managers, and negotiated cloud save sync
  - Observable ViewModels for all screens
- **`Native/`**: Reuses the repository's platform-neutral C++17 libretro host engine (`native/engine/`) compiled as `libromm_engine_ios.a`, wrapped by an Objective-C++ bridge (`RommLibretroBridge.mm`) with `AVAudioEngine` (lock-free `AudioRingBuffer`), Metal RGBA8888 frame delivery, `dlopen` framework loading, and `os_log`.
- **Vendored Libretro Cores (11 cores)**: Built as embedded `.framework` bundles under `RomMulus.app/Frameworks/` via `scripts/build-ios-cores.sh` (non-JIT App Store compliant):
  - Atari 2600 (`stella`), Atari 7800 (`prosystem`), Atari Lynx (`handy`), GB/GBC (`gambatte`), GBA (`mgba`), NES (`fceumm`), SNES (`snes9x`), Genesis/SMS/GG/Sega CD (`genesis_plus_gx`), TG16/PCE (`beetle_pce_fast`), Neo Geo Pocket (`mednafen_ngp`), WonderSwan (`mednafen_wswan`).
  - PlayStation (PS1), N64, GameCube, PS2, Wii, Dreamcast, 3DS, PSP, and other modern systems are supported via RomM Remote Container Streaming.
- **`App/`**: Universal iPhone/iPad SwiftUI UI with adaptive `TabView`/`NavigationSplitView`, Metal emulator shader view (Sharp Filter, Integer Scaling, Anti-Aliased CRT Scanlines), multi-touch chording virtual controller overlay + orientation-aware Touch Layout Editor, `GCController` multi-gamepad support (ports 1–4), and `WKWebView` RomM Container Streaming with W3C Gamepad API injection (including Xbox 360 virtual touch controls) and Live Multiplayer port management.
- **`TvApp/`**: 10-foot Apple TV (`tvOS 17.0+`) Focus-Engine SwiftUI app (`com.devduford.rommulus`, unified Universal Purchase bundle ID with iOS/iPadOS) sharing `RomMulusCore`, `RommLibretroBridge`, `MetalEmulatorView`, `PhysicalGamepadManager`, and all 11 tvOS libretro `.framework` cores, plus **native hardware-accelerated Selkies WebRTC streaming** (`WebRTC.xcframework` + custom Metal YUV `WebRTCMetalRenderer` + WebRTC DataChannel `GCController` ports 1–4 + `ws/room` Live Multiplayer — no `WKWebView` needed on tvOS).
- **`WatchApp/`**: Standalone Apple Watch (`watchOS 10.0+`) companion remote controller (`com.devduford.rommulus.watchkitapp`) that connects directly to RomMulus on iPhone or iPad over Bluetooth Low Energy (`CoreBluetooth`) with zero Wi-Fi or relay required. Displays a 90° landscape console-specific on-screen controller automatically when a game launches (rotated so you can hold the watch sideways by the straps), with configurable orientation, Taptic **Vibrate on Press**, and in-game non-blocking pairing banners.

## Installing & Using the Apple Watch Companion App

### Installation
1. **Enable Developer Mode on Apple Watch** (required for sideloaded / Xcode builds): Open **Watch Settings → Privacy & Security → Developer Mode → ON**, tap **Restart**, and confirm after reboot.
2. **Install the Watch app**:
   - **Pre-built `.ipa` (Sideloadly / Xcode)**: Download `rommulus-0.5.2-watchos-arm64.ipa` from the [`v0.5.2-beta-1` pre-release](https://github.com/DEV-DUFORD/rommulus/releases/tag/v0.5.2-beta-1) and install it directly onto your paired Apple Watch using Sideloadly or Xcode (`Devices and Simulators` / `xcrun devicectl device install app`). *(Note: while `RomMulusWatch.app` is also embedded inside `RomMulus.app/Watch/` for App Store & TestFlight automatic delivery, iOS's **Watch** app blocks installing development-signed personal-team companion apps over companion sync — installing the watch `.ipa` directly or running from Xcode avoids that.)*
   - **From source in Xcode**: Open `ios/RomMulus.xcodeproj`, select the **`RomMulusWatch`** scheme, choose your paired Apple Watch as the destination, select your Apple Development Team under **Signing & Capabilities**, and press **Run**.

### Pairing & Off-Wrist Tips
- **Enable on iPhone / iPad first**: Open RomMulus → **Settings → Configuration → Apple Watch Controller** and toggle it **ON** (off by default so Bluetooth permission is never requested until you opt in).
- **Connect**: Open **RomMulus** on your Watch and tap **Connect**, then tap **Connect** on the floating top banner on your iPhone or iPad (works from the library or mid-game without interrupting playback).
- **Best off-wrist strap-grip experience**:
  - **Disable Wrist Detection** while playing (**Watch Settings → Passcode → Wrist Detection → OFF**, or in the iPhone **Watch** app under **Passcode**). Otherwise watchOS will automatically lock the Watch to the passcode screen a few seconds after you take it off your wrist. *(Note: disabling Wrist Detection temporarily pauses Apple Pay and background health tracking until you turn it back on.)*
  - Set **Watch Settings → Display & Brightness → Wake Duration → Wake for 70 Seconds** and **Settings → General → Return to Clock → RomMulus → After 1 Hour**.
- **In-app Watch Settings (gear icon)**: Switch **Layout** mid-game (`Auto`, `2-Button`, `GBA`, `4-Button`, `6-Button`, `Streaming`), toggle **Floating D-Pad**, flip **Orientation** (`Landscape 90°`, `Landscape 270°`, `Portrait`), toggle Taptic **Vibrate on Press**, choose **Player Port (`P1`–`P4`)** for local co-op, or **Disconnect**.

## Prerequisites

- macOS with Xcode (iOS SDK + iOS Simulator runtime)
- Homebrew tools: `brew install cmake ninja xcodegen`

## Build & Test Commands

Run from `ios/`:

```bash
# 1. Run pure Swift unit tests (fast, runs on macOS)
make test-core

# 2. Build native C++ engine + all 12 libretro core frameworks for iOS Simulator (arm64)
make cores-sim

# 3. Build native C++ engine + all 12 libretro core frameworks for physical iPhone/iPad (arm64)
make cores-device

# 4. Generate RomMulus.xcodeproj from project.yml
make project

# 5. Build and run iOS Simulator XCTest suite (verifies dlopen of all 11 cores)
make test-sim

# 6. Build Apple TV (tvOS) cores, fetch WebRTC.xcframework, and test on Apple TV 4K Simulator
make cores-tvos-sim fetch-tvos-webrtc test-tvos-sim

# 7. Build Apple TV device cores (arm64 appletvos)
make cores-tvos-device
```

To run on a physical iPhone, iPad, Apple TV, or Apple Watch, open `ios/RomMulus.xcodeproj` in Xcode, select the `RomMulus`, `RomMulusTV`, or `RomMulusWatch` scheme, select your Apple Development Team under **Signing & Capabilities**, and press **Run**.
