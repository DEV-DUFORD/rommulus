import XCTest
import Darwin
import SwiftUI
import UIKit
@testable import RomMulusTV
import RomMulusCore

final class RomMulusTVTests: XCTestCase {

    func testAllElevenTvOSCoreFrameworksLoadViaDlopenAndExportLibretroSymbols() {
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
                XCTFail("Expected bundled tvOS framework for core \(core.coreId)")
                continue
            }
            XCTAssertTrue(FileManager.default.fileExists(atPath: path), "Core binary missing at \(path)")

            dlerror()
            guard let handle = dlopen(path, RTLD_NOW | RTLD_LOCAL) else {
                let err = dlerror().map { String(cString: $0) } ?? "unknown dlopen error"
                XCTFail("dlopen failed for tvOS core \(core.coreId): \(err)")
                continue
            }
            defer { dlclose(handle) }

            for sym in requiredSymbols {
                XCTAssertNotNil(dlsym(handle, sym), "tvOS core \(core.coreId) missing symbol \(sym)")
            }

            if let ptr = dlsym(handle, "retro_api_version") {
                typealias Fn = @convention(c) () -> UInt32
                XCTAssertEqual(unsafeBitCast(ptr, to: Fn.self)(), 1)
            }
        }
    }

    @MainActor
    func testTvDownloadCardAndQueueViewsRenderInSimulator() {
        let container = AppContainer(tokenStore: InMemoryTokenStore())
        let presenter = TvSessionPresenter()

        let root = VStack {
            HStack {
                TvGameCardView(title: "Chrono Trigger", subtitle: "SNES", coverUrl: nil, isDownloaded: true)
                TvGameCardView(title: "Super Metroid", subtitle: "SNES", coverUrl: nil, downloadStatus: .downloading(progress: 0.48))
                TvGameCardView(title: "EarthBound", subtitle: "SNES", coverUrl: nil, selectionMode: true, isSelected: true, isSelectable: true)
            }
            TvDownloadedGamesView(container: container)
            TvRomGridView(container: container, title: "SNES", query: .byPlatform(1))
        }
        .environmentObject(container)
        .environmentObject(presenter)
        .environment(\.rommPalette, RommPalette.forTheme(.romMulus))

        let host = UIHostingController(rootView: root)
        host.view.frame = CGRect(x: 0, y: 0, width: 1920, height: 1080)
        host.view.setNeedsLayout()
        host.view.layoutIfNeeded()
        XCTAssertEqual(host.view.bounds.width, 1920)
    }

    func testLiveTvOSRomDownloadAndEmulationProducesRealVideoFrames() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, and ROMM_LIVE_PASS to run live tvOS emulation test")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_tv_emu_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_tv_emu_\(UUID().uuidString)")!
        )
        let client = RommHttpClient(cookieStorage: URLSessionConfiguration.ephemeral.httpCookieStorage!)
        let auth = AuthRepository(client: client, storage: storage, tokenStore: InMemoryTokenStore())
        let cache = ContentCache(storage: storage, client: client)

        guard case .success = await auth.login(origin: origin, username: username, password: password) else {
            XCTFail("Login failed"); return
        }
        defer { auth.logout() }

        guard case .success(let platforms) = await LibraryApi.fetchPlatforms(client: client, origin: origin),
              let gb = platforms.first(where: { CoreManifest.canonicalSystemSlug($0.slug) == "gb" && $0.romCount > 0 }),
              case .success(let page) = await LibraryApi.fetchRoms(client: client, origin: origin, query: .byPlatform(gb.id), limit: 3),
              let rom = page.roms.first,
              case .success(let staged) = await cache.ensureStaged(origin: origin, romId: rom.id),
              let corePath = RommLibretroBridge.bundledCorePath(forStem: staged.core.libraryStem) else {
            XCTFail("Failed to stage Game Boy ROM on tvOS"); return
        }

        let bridge = RommLibretroBridge()
        let exp = expectation(description: "Receive 20 frames on tvOS Simulator")
        var count = 0
        bridge.onVideoFrame = { _, _, _, _ in
            count += 1
            if count == 20 { exp.fulfill() }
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

        await fulfillment(of: [exp], timeout: 15.0)
        XCTAssertGreaterThanOrEqual(bridge.frameCount, 20)
        bridge.stop()
    }

    @MainActor
    func testLiveTvOSWebRTCConnectsAndReceivesRemoteVideoTrack() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty,
              let romIdStr = env["ROMM_LIVE_STREAM_ROM_ID"], let romId = Int64(romIdStr) else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, ROMM_LIVE_PASS, and ROMM_LIVE_STREAM_ROM_ID to run live tvOS WebRTC streaming test")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_tv_rtc_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_tv_rtc_\(UUID().uuidString)")!
        )
        let client = RommHttpClient(cookieStorage: URLSessionConfiguration.ephemeral.httpCookieStorage!)
        let auth = AuthRepository(client: client, storage: storage, tokenStore: InMemoryTokenStore())

        let loginRes = await auth.login(origin: origin, username: username, password: password)
        guard case .success = loginRes else {
            XCTFail("Login failed: \(loginRes)"); return
        }
        defer { auth.logout() }

        let slug = env["ROMM_LIVE_STREAM_PLATFORM"] ?? "3ds"
        let claimRes = await RommStreamingApi.claimSession(client: client, origin: origin, romId: romId)
        guard case .claimed(let claim) = claimRes else {
            throw XCTSkip("Container busy: \(claimRes)")
        }
        let plat = claim.platform.isEmpty ? slug : claim.platform
        var roomURL: URL?
        for _ in 0..<15 {
            if case .success(let st) = await RommStreamingApi.fetchStatus(client: client, origin: origin, platform: plat, claimedAt: claim.claimedAt),
               let host = st.host, !host.isEmpty,
               let resolved = RommStreamingApi.resolveRoomUrl(origin: origin, rawHost: host),
               let u = URL(string: resolved) {
                roomURL = u
                break
            }
            try? await Task.sleep(nanoseconds: 1_200_000_000)
        }
        guard let url = roomURL else {
            _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "tv_rtc_timeout")
            XCTFail("Timed out waiting for room URL")
            return
        }

        let rtc = TvWebRTCStreamController(httpClient: client)
        await rtc.connect(roomURL: url, isJoiner: false, bitrateKbps: nil)

        // Wait up to 15s for WebRTC peer connection to decode real visible (non-black) video frames
        let deadline = Date().addingTimeInterval(15)
        while Date() < deadline && rtc.visibleFrameCount < 3 && rtc.errorMessage == nil {
            try? await Task.sleep(nanoseconds: 250_000_000)
        }

        let gotTrack = rtc.remoteVideoTrack != nil
        let frameCount = rtc.decodedFrameCount
        let visibleCount = rtc.visibleFrameCount
        let width = rtc.videoWidth
        let height = rtc.videoHeight
        let err = rtc.errorMessage
        rtc.disconnect()
        _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "tv_rtc_test_done")

        XCTAssertNil(err, "WebRTC error: \(err ?? "")")
        XCTAssertTrue(gotTrack, "Expected remote WebRTC RTCVideoTrack from live RomM Selkies container")
        XCTAssertGreaterThanOrEqual(frameCount, 3, "Expected >= 3 real decoded WebRTC video frames (got \(frameCount), \(width)x\(height))")
        XCTAssertGreaterThanOrEqual(visibleCount, 1, "Expected >= 1 visible non-black WebRTC frame (got \(visibleCount)/\(frameCount) at \(width)x\(height))")
    }

    @MainActor
    func testTvMenuHoldDetectorAttachesToRootVCWithoutDisablingButtonRecognizers() {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 1920, height: 1080))
        let rootVC = UIViewController()
        window.rootViewController = rootVC
        window.makeKeyAndVisible()
        rootVC.loadViewIfNeeded()

        let swiftUIButtonRecognizer = UITapGestureRecognizer()
        swiftUIButtonRecognizer.allowedPressTypes = [
            NSNumber(value: UIPress.PressType.select.rawValue),
            NSNumber(value: UIPress.PressType.menu.rawValue),
        ]
        rootVC.view.addGestureRecognizer(swiftUIButtonRecognizer)

        let host = TvMenuHoldDetector.MenuHoldHostView()
        host.setGameplayFocused(true)
        XCTAssertTrue(host.canBecomeFocused)

        rootVC.view.addSubview(host)
        XCTAssertEqual(rootVC.view.gestureRecognizers?.count, 2, "Recognizer should attach to rootViewController.view")
        XCTAssertTrue(swiftUIButtonRecognizer.isEnabled, "Must NEVER disable SwiftUI Select/Button recognizers")

        host.setGameplayFocused(false)
        XCTAssertFalse(host.canBecomeFocused, "Pause menu must be free to take focus when paused")

        host.detachRecognizer()
        XCTAssertEqual(rootVC.view.gestureRecognizers?.count, 1, "Recognizer should cleanly detach on exit")
    }
}
