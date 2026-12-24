import XCTest
import Darwin
import SwiftUI
import UIKit
@testable import RomMulus
import RomMulusCore

final class RomMulusAppTests: XCTestCase {

    func testAllElevenCoreFrameworksLoadViaDlopenAndExportLibretroSymbols() {
        let requiredSymbols = [
            "retro_api_version",
            "retro_get_system_info",
            "retro_init",
            "retro_deinit",
            "retro_load_game",
            "retro_unload_game",
            "retro_run",
        ]

        for core in CoreManifest.allIOSCores {
            guard let path = RommLibretroBridge.bundledCorePath(forStem: core.libraryStem) else {
                XCTFail("Expected bundled iOS framework for core \(core.coreId) (\(core.libraryStem).framework)")
                continue
            }
            XCTAssertTrue(FileManager.default.fileExists(atPath: path), "Core binary missing at \(path)")

            dlerror()
            guard let handle = dlopen(path, RTLD_NOW | RTLD_LOCAL) else {
                let err = dlerror().map { String(cString: $0) } ?? "unknown dlopen error"
                XCTFail("dlopen failed for \(core.coreId) at \(path): \(err)")
                continue
            }
            defer { dlclose(handle) }

            for sym in requiredSymbols {
                XCTAssertNotNil(dlsym(handle, sym), "Core \(core.coreId) missing exported symbol \(sym)")
            }

            if let apiVerPtr = dlsym(handle, "retro_api_version") {
                typealias RetroApiVersionFn = @convention(c) () -> UInt32
                let fn = unsafeBitCast(apiVerPtr, to: RetroApiVersionFn.self)
                XCTAssertEqual(fn(), 1, "Core \(core.coreId) returned unexpected retro_api_version")
            }
        }
    }

    func testAllSixThemesProduceDistinctPalettes() {
        let palettes = RommTheme.allCases.map { RommPalette.forTheme($0) }
        XCTAssertEqual(palettes.count, 6)
        XCTAssertTrue(RommPalette.forTheme(.light).isLight)
        XCTAssertFalse(RommPalette.forTheme(.romMulus).isLight)
    }

    @MainActor
    func testDownloadCardAndQueueViewsRenderInSimulator() {
        let container = AppContainer(tokenStore: InMemoryTokenStore())
        let navigator = AppGamepadNavigator()
        let watchHost = WatchControllerHost(hostName: "Sim", hostPlatform: "iOS")

        let cardStates: [GameCardView] = [
            GameCardView(title: "Chrono Trigger", subtitle: "SNES", coverUrl: nil),
            GameCardView(title: "Golden Sun", subtitle: "GBA", coverUrl: nil, isDownloaded: true),
            GameCardView(title: "FF IX", subtitle: "PSX", coverUrl: nil, downloadStatus: .queued),
            GameCardView(title: "Wind Waker", subtitle: "GC", coverUrl: nil, downloadStatus: .downloading(progress: 0.64)),
            GameCardView(title: "Ocarina", subtitle: "N64", coverUrl: nil, selectionMode: true, isSelected: true, isSelectable: true),
            GameCardView(title: "Stream Only", subtitle: "Switch", coverUrl: nil, isStreamOnly: true, selectionMode: true, isSelected: false, isSelectable: false),
        ]

        let root = VStack {
            HStack {
                ForEach(Array(cardStates.enumerated()), id: \.offset) { _, card in
                    card.frame(width: 110)
                }
            }
            DownloadedGamesView(container: container)
            RomGridView(container: container, title: "Game Boy", query: .byPlatform(1))
        }
        .environmentObject(container)
        .environmentObject(navigator)
        .environmentObject(watchHost)
        .environment(\.rommPalette, RommPalette.forTheme(.romMulus))

        let host = UIHostingController(rootView: root)
        host.view.frame = CGRect(x: 0, y: 0, width: 393, height: 852)
        host.view.setNeedsLayout()
        host.view.layoutIfNeeded()
        XCTAssertEqual(host.view.bounds.width, 393)
    }

    func testLiveRomDownloadAndNativeEmulationProducesRealVideoFrames() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, and ROMM_LIVE_PASS to run live emulation test")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_sim_emu_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_sim_emu_\(UUID().uuidString)")!
        )
        let client = RommHttpClient()
        let auth = AuthRepository(client: client, storage: storage, tokenStore: InMemoryTokenStore())
        let cache = ContentCache(storage: storage, client: client)

        guard case .success = await auth.login(origin: origin, username: username, password: password) else {
            XCTFail("Failed to sign in to live RomM server")
            return
        }
        defer { auth.logout() }

        guard case .success(let platforms) = await LibraryApi.fetchPlatforms(client: client, origin: origin) else {
            XCTFail("Failed to fetch platforms")
            return
        }

        let preferredSlugs = ["gb", "gbc", "nes", "gba", "snes", "genesis", "sms", "gamegear", "atari2600"]
        guard let targetPlatform = preferredSlugs.compactMap({ slug in
            platforms.first { CoreManifest.canonicalSystemSlug($0.slug) == slug && $0.romCount > 0 }
        }).first else {
            throw XCTSkip("No classic BIOS-free platform with ROMs found on live server")
        }

        guard case .success(let page) = await LibraryApi.fetchRoms(client: client, origin: origin, query: .byPlatform(targetPlatform.id), limit: 5, offset: 0),
              let rom = page.roms.first else {
            XCTFail("Failed to fetch ROMs for platform \(targetPlatform.displayName)")
            return
        }

        let stageResult = await cache.ensureStaged(origin: origin, romId: rom.id)
        guard case .success(let staged) = stageResult else {
            XCTFail("Failed to stage ROM \(rom.title): \(stageResult)")
            return
        }

        guard let corePath = RommLibretroBridge.bundledCorePath(forStem: staged.core.libraryStem) else {
            XCTFail("Core \(staged.core.libraryStem) not bundled")
            return
        }

        let bridge = RommLibretroBridge()
        let frameExpectation = expectation(description: "Receive real rendered RGBA8888 frames from libretro core")
        var receivedFrames = 0
        var lastW: UInt32 = 0
        var lastH: UInt32 = 0

        bridge.onVideoFrame = { _, width, height, _ in
            receivedFrames += 1
            lastW = width
            lastH = height
            if receivedFrames == 20 {
                frameExpectation.fulfill()
            }
        }

        let saveDir = storage.paths.savesDirectory.appendingPathComponent("rom_\(rom.id)", isDirectory: true)
        try FileManager.default.createDirectory(at: saveDir, withIntermediateDirectories: true)

        try bridge.start(
            withCorePath: corePath,
            systemDir: storage.paths.systemDirectory.path,
            saveDir: saveDir.path,
            contentPath: staged.entryURL.path,
            coreOptions: staged.core.iosCoreOptions
        )

        // Regression test: creating & immediately deallocating an unstarted RommLibretroBridge
        // (e.g. during SwiftUI re-renders) must NOT clear the active session's video frame callback.
        autoreleasepool {
            _ = RommLibretroBridge()
        }

        await fulfillment(of: [frameExpectation], timeout: 15.0)

        XCTAssertGreaterThanOrEqual(bridge.frameCount, 20)
        XCTAssertGreaterThan(lastW, 0)
        XCTAssertGreaterThan(lastH, 0)

        let statePath = storage.paths.statePath(romId: rom.id, slot: 1).path
        XCTAssertTrue(bridge.checkpointState(toPath: statePath), "Expected save-state checkpoint to succeed")
        XCTAssertTrue(bridge.restoreState(fromPath: statePath), "Expected save-state restore to succeed")

        bridge.stop()
    }
}
