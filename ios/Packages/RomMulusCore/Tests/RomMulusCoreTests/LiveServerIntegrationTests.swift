import XCTest
@testable import RomMulusCore

final class LiveServerIntegrationTests: XCTestCase {

    func testLiveRomMServerEndToEndFlow() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, and ROMM_LIVE_PASS to run live integration tests")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_live_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_live_\(UUID().uuidString)")!
        )
        let client = RommHttpClient()
        let tokenStore = InMemoryTokenStore()
        let authRepo = AuthRepository(client: client, storage: storage, tokenStore: tokenStore)

        // 1. Heartbeat
        let hbResult = await authRepo.checkHeartbeat(origin: origin)
        guard case .success(let hb) = hbResult else {
            XCTFail("Heartbeat failed: \(hbResult)")
            return
        }
        XCTAssertTrue(hb.setupComplete)

        // 1b. QR / Device Auth initiation
        let qrInit = await DeviceAuthService.initiate(
            client: client,
            origin: origin,
            request: DeviceAuthInitRequest(clientDeviceIdentifier: storage.clientDeviceIdentifier, name: "RomMulus iOS Test")
        )
        switch qrInit {
        case .success(let info):
            XCTAssertFalse(info.deviceCode.isEmpty)
            XCTAssertFalse(info.userCode.isEmpty)
            XCTAssertTrue(info.verificationUrl.hasPrefix(origin))
        case .unsupported:
            break
        case .failure:
            XCTFail("QR device auth init failed unexpectedly")
        }

        // 2. Login
        let loginResult = await authRepo.login(origin: origin, username: username, password: password)
        guard case .success(let session) = loginResult else {
            XCTFail("Login failed: \(loginResult)")
            return
        }
        XCTAssertEqual(session.username.lowercased(), username.lowercased())

        // 3. Platforms
        let platformsResult = await LibraryApi.fetchPlatforms(client: client, origin: origin)
        guard case .success(let platforms) = platformsResult else {
            XCTFail("Fetch platforms failed: \(platformsResult)")
            return
        }
        XCTAssertFalse(platforms.isEmpty, "Expected non-empty platforms from live RomM server")

        // 4. Recently added ROMs
        let romsResult = await LibraryApi.fetchRoms(client: client, origin: origin, query: .recentlyAdded, limit: 10, offset: 0)
        guard case .success(let page) = romsResult else {
            XCTFail("Fetch ROMs failed: \(romsResult)")
            return
        }
        XCTAssertFalse(page.roms.isEmpty, "Expected non-empty ROMs list")

        // 5. ROM Detail + Saves + Streaming config
        if let firstRom = page.roms.first {
            let detailRes = await LibraryApi.fetchRomDetail(client: client, origin: origin, romId: firstRom.id)
            guard case .success(let detail) = detailRes else {
                XCTFail("Fetch ROM detail failed: \(detailRes)")
                return
            }
            XCTAssertEqual(detail.id, firstRom.id)

            let savesRes = await RommSyncApi.listSaves(client: client, origin: origin, romId: firstRom.id)
            if case .failure(let err) = savesRes {
                XCTFail("List saves failed: \(err)")
            }
        }

        let streamCfgRes = await RommStreamingApi.fetchConfig(client: client, origin: origin)
        if case .failure(let err) = streamCfgRes {
            XCTFail("Fetch streaming config failed: \(err)")
        }

        let joinableRes = await RommStreamingApi.fetchJoinableSessions(client: client, origin: origin)
        if case .failure(let err) = joinableRes {
            XCTFail("Fetch joinable sessions failed: \(err)")
        }

        // Clean up any acquired token/session
        authRepo.logout()
    }

    @MainActor
    func testLiveDownloadQueueBatchAndRemoval() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, and ROMM_LIVE_PASS to run live download queue tests")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_live_dl_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_live_dl_\(UUID().uuidString)")!
        )
        let client = RommHttpClient()
        let tokenStore = InMemoryTokenStore()
        let container = AppContainer(storage: storage, tokenStore: tokenStore, httpClient: client)

        guard case .success(let session) = await container.authRepository.login(origin: origin, username: username, password: password) else {
            XCTFail("Login failed")
            return
        }
        await container.didSignIn(session)
        defer { container.logout() }

        guard case .success(let platforms) = await LibraryApi.fetchPlatforms(client: client, origin: origin),
              let gb = platforms.first(where: { $0.slug == "gb" }) else {
            XCTFail("Expected Game Boy platform on live server")
            return
        }

        guard case .success(let page) = await LibraryApi.fetchRoms(client: client, origin: origin, query: .byPlatform(gb.id), limit: 5, offset: 0),
              page.roms.count >= 2 else {
            XCTFail("Expected at least 2 Game Boy ROMs")
            return
        }

        let batch = Array(page.roms.prefix(2))
        let added = container.downloadQueue.enqueueAll(batch.map { RomDownloadRequest(rom: $0) })
        XCTAssertEqual(added, 2)

        let deadline = DispatchTime.now().uptimeNanoseconds + 30_000_000_000
        while DispatchTime.now().uptimeNanoseconds < deadline {
            if container.downloadQueue.items.isEmpty && container.downloadQueue.completedVersion >= 2 {
                break
            }
            for item in container.downloadQueue.items {
                if case .failed(let msg) = item.status {
                    XCTFail("Batch download failed for \(item.request.title): \(msg)")
                    return
                }
            }
            try? await Task.sleep(nanoseconds: 50_000_000)
        }

        XCTAssertEqual(container.downloadQueue.completedVersion, 2)
        XCTAssertNotNil(container.contentCache.cachedRom(romId: batch[0].id))
        XCTAssertNotNil(container.contentCache.cachedRom(romId: batch[1].id))
        XCTAssertGreaterThan(container.contentCache.totalCacheSizeBytes(), 0)

        // Remove first ROM via Detail VM and verify isolation
        let detailVM = RomDetailViewModel(container: container, romId: batch[0].id)
        await detailVM.load()
        XCTAssertTrue(detailVM.isCachedLocally)
        detailVM.deleteCachedRom()
        XCTAssertFalse(detailVM.isCachedLocally)
        XCTAssertNil(container.contentCache.cachedRom(romId: batch[0].id))
        XCTAssertNotNil(container.contentCache.cachedRom(romId: batch[1].id))

        // Re-download single ROM via Detail VM -> AppContainer.downloadQueue
        await detailVM.downloadOnly()
        let deadline2 = DispatchTime.now().uptimeNanoseconds + 30_000_000_000
        while DispatchTime.now().uptimeNanoseconds < deadline2 {
            if container.downloadQueue.items.isEmpty && container.downloadQueue.completedVersion >= 3 {
                break
            }
            try? await Task.sleep(nanoseconds: 50_000_000)
        }
        detailVM.refreshCachedStatus()
        XCTAssertTrue(detailVM.isCachedLocally)
        XCTAssertNotNil(container.contentCache.cachedRom(romId: batch[0].id))

        // Clear all cached ROMs
        container.contentCache.clearAllCachedRoms()
        XCTAssertTrue(container.contentCache.allCachedRoms().isEmpty)
    }

    func testLivePublicDemoKioskModeSignInAndLibraryRead() async throws {
        guard ProcessInfo.processInfo.environment["ROMM_LIVE_TEST"] == "1" else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1 to test live https://demo.romm.app kiosk mode")
        }

        let origin = "https://demo.romm.app"
        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_demo_kiosk_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_demo_kiosk_\(UUID().uuidString)")!
        )
        let client = RommHttpClient(cookieStorage: URLSessionConfiguration.ephemeral.httpCookieStorage!)
        let authRepo = AuthRepository(client: client, storage: storage, tokenStore: InMemoryTokenStore())

        let isKiosk = await authRepo.probeKioskAvailable(origin: origin)
        XCTAssertTrue(isKiosk, "Expected https://demo.romm.app to advertise Kiosk mode")

        guard case .success(let session) = await authRepo.signInKiosk(origin: origin) else {
            XCTFail("Expected kiosk sign-in to succeed on https://demo.romm.app")
            return
        }
        XCTAssertEqual(session.origin, origin)

        guard case .success(let platforms) = await LibraryApi.fetchPlatforms(client: client, origin: origin) else {
            XCTFail("Expected platforms from https://demo.romm.app")
            return
        }
        XCTAssertGreaterThan(platforms.count, 0)
    }

    func testLiveSelkiesWebRTCSignalingReceivesRealSDPOffer() async throws {
        let env = ProcessInfo.processInfo.environment
        guard env["ROMM_LIVE_TEST"] == "1",
              let origin = env["ROMM_LIVE_ORIGIN"], !origin.isEmpty,
              let username = env["ROMM_LIVE_USER"], !username.isEmpty,
              let password = env["ROMM_LIVE_PASS"], !password.isEmpty,
              let romIdStr = env["ROMM_LIVE_STREAM_ROM_ID"], let romId = Int64(romIdStr) else {
            throw XCTSkip("Set ROMM_LIVE_TEST=1, ROMM_LIVE_ORIGIN, ROMM_LIVE_USER, ROMM_LIVE_PASS, and ROMM_LIVE_STREAM_ROM_ID to test live Selkies WebRTC signaling")
        }

        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_live_rtc_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let storage = try RommStorage(
            paths: AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true)),
            defaults: UserDefaults(suiteName: "romm_live_rtc_\(UUID().uuidString)")!
        )
        let client = RommHttpClient()
        let authRepo = AuthRepository(client: client, storage: storage, tokenStore: InMemoryTokenStore())

        guard case .success = await authRepo.login(origin: origin, username: username, password: password) else {
            XCTFail("Login failed")
            return
        }
        defer { authRepo.logout() }

        let slug = env["ROMM_LIVE_STREAM_PLATFORM"] ?? "3ds"
        let claimRes = await RommStreamingApi.claimSession(client: client, origin: origin, romId: romId)
        guard case .claimed(let claim) = claimRes else {
            throw XCTSkip("Container busy or unavailable for live stream test: \(claimRes)")
        }

        let plat = claim.platform.isEmpty ? slug : claim.platform
        var resolvedRoomURL: URL?
        for _ in 0..<25 {
            if case .success(let st) = await RommStreamingApi.fetchStatus(client: client, origin: origin, platform: plat, claimedAt: claim.claimedAt),
               let rawHost = st.host, !rawHost.isEmpty,
               let resolved = RommStreamingApi.resolveRoomUrl(origin: origin, rawHost: rawHost),
               let url = URL(string: resolved) {
                resolvedRoomURL = url
                break
            }
            try? await Task.sleep(nanoseconds: 1_200_000_000)
        }

        // Verify streaming heartbeat succeeds (200 OK) with strict RFC 3986 encoded container & claimed_at
        let hbRes = await RommStreamingApi.heartbeat(
            client: client,
            origin: origin,
            platform: plat,
            container: claim.container,
            claimedAt: claim.claimedAt
        )
        if case .failure(let hbErr) = hbRes {
            _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "hb_failed", container: claim.container, claimedAt: claim.claimedAt)
            XCTFail("RommStreamingApi.heartbeat failed: \(hbErr)")
            return
        }

        final class OfferBox: @unchecked Sendable {
            private let lock = NSLock()
            var sdp: SelkiesRemoteSDP?
            var fulfilled = false
            func store(_ offer: SelkiesRemoteSDP) -> Bool {
                lock.withLock {
                    sdp = offer
                    guard !fulfilled else { return false }
                    fulfilled = true
                    return true
                }
            }
        }

        let signaling = SelkiesWebRTCSignalingClient(httpClient: client)
        let offerExp = expectation(description: "Receive real WebRTC SDP offer from Selkies")
        let box = OfferBox()

        signaling.onRemoteSDP = { sdp in
            if sdp.type == "offer", box.store(sdp) {
                offerExp.fulfill()
            }
        }

        do {
            guard let roomURL = resolvedRoomURL else {
                XCTFail("Timed out getting room URL")
                _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "test_cleanup", container: nil, claimedAt: nil)
                return
            }
            let (ctx, turn) = try await signaling.connect(roomURL: roomURL)
            XCTAssertFalse(ctx.userToken.isEmpty)
            XCTAssertFalse(turn.iceServers.isEmpty)

            await fulfillment(of: [offerExp], timeout: 15.0)
            signaling.disconnect()
            _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "test_done", container: nil, claimedAt: nil)
            XCTAssertTrue(box.sdp?.sdp.contains("m=video") == true)
        } catch {
            signaling.disconnect()
            _ = await RommStreamingApi.releaseSession(client: client, origin: origin, platform: plat, save: false, reason: "test_error", container: nil, claimedAt: nil)
            XCTFail("Selkies WebRTC signaling failed: \(error)")
        }
    }
}
