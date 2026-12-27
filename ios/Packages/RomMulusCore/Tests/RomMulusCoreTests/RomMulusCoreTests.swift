import XCTest
@testable import RomMulusCore
import JavaScriptCore
import zlib

final class RomMulusCoreTests: XCTestCase {

    // MARK: - RommServerAddress

    func testServerAddressNormalizationAndPolicy() {
        // Bare DNS infers HTTPS
        if case .valid(let addr) = RommServerAddress.parseAndNormalize("romm.example.com/") {
            XCTAssertEqual(addr.origin, "https://romm.example.com")
            XCTAssertEqual(addr.scheme, "https")
            XCTAssertNil(addr.port)
            XCTAssertFalse(addr.isPrivateLanHttp)
        } else {
            XCTFail("Expected valid HTTPS origin")
        }

        // Bare private IP infers HTTP
        if case .valid(let addr) = RommServerAddress.parseAndNormalize("192.168.1.50:8080/romm/") {
            XCTAssertEqual(addr.origin, "http://192.168.1.50:8080/romm")
            XCTAssertTrue(addr.isPrivateLanHttp)
            XCTAssertEqual(addr.port, 8080)
            XCTAssertEqual(addr.basePath, "/romm")
        } else {
            XCTFail("Expected valid private-LAN HTTP origin")
        }

        // Public HTTP rejected
        XCTAssertEqual(
            RommServerAddress.parseAndNormalize("http://romm.example.com"),
            .invalid(.insecurePublicHttp)
        )

        // Credentials & query rejected
        XCTAssertEqual(
            RommServerAddress.parseAndNormalize("https://user:pass@romm.example.com"),
            .invalid(.credentialsPresent)
        )

        // Query parameters must strictly RFC 3986 percent-encode ':', '/', and '+' (matching OkHttp)
        let hbURL = RommServerAddress.apiURL(
            origin: "https://romm.example.com",
            path: "streaming/sessions/wii/heartbeat",
            queryItems: [
                URLQueryItem(name: "container", value: "http://webstation-4:3000"),
                URLQueryItem(name: "claimed_at", value: "2026-12-18T02:33:53.554573+00:00"),
            ]
        )
        XCTAssertEqual(
            hbURL?.absoluteString,
            "https://romm.example.com/api/streaming/sessions/wii/heartbeat?container=http%3A%2F%2Fwebstation-4%3A3000&claimed_at=2026-12-18T02%3A33%3A53.554573%2B00%3A00"
        )
        XCTAssertEqual(
            RommServerAddress.parseAndNormalize("https://romm.example.com?foo=bar"),
            .invalid(.queryOrFragment)
        )

        // Localhost and .local allowed over HTTP
        XCTAssertNotNil(RommServerAddress.parseAndNormalize("http://localhost:8080").validAddress)
        XCTAssertNotNil(RommServerAddress.parseAndNormalize("http://nas.local").validAddress)
        XCTAssertNotNil(RommServerAddress.parseAndNormalize("http://[::1]:8080").validAddress)

        // '+' in query values (e.g. ISO-8601 +00:00 claimed_at) must be encoded as %2B
        let statusURL = RommServerAddress.apiURL(
            origin: "https://romm.example.com",
            path: "streaming/sessions/3ds/status",
            queryItems: [URLQueryItem(name: "claimed_at", value: "2026-12-17T20:33:41.520377+00:00")]
        )
        XCTAssertEqual(
            statusURL?.absoluteString,
            "https://romm.example.com/api/streaming/sessions/3ds/status?claimed_at=2026-12-17T20%3A33%3A41.520377%2B00%3A00"
        )
        XCTAssertEqual(
            RommStreamingApi.resolveRoomUrl(origin: "https://romm.example.com", rawHost: "/streaming-4/?token=abc123"),
            "https://romm.example.com/streaming-4/?token=abc123"
        )
    }

    // MARK: - CoreManifest

    func testCoreManifestCoverageAndNonJitOptions() {
        XCTAssertEqual(CoreManifest.allIOSCores.count, 11)
        XCTAssertEqual(CoreManifest.core(forPlatformSlug: "gba")?.coreId, "mgba")
        XCTAssertEqual(CoreManifest.core(forPlatformSlug: "megadrive")?.coreId, "genesis_plus_gx")
        // PS1 & N64 route to RomM Container Streaming on iOS (no native core)
        XCTAssertNil(CoreManifest.core(forPlatformSlug: "psx"))
        XCTAssertNil(CoreManifest.core(forPlatformSlug: "n64"))
        XCTAssertNotNil(CoreManifest.core(forPlatformSlug: "snes"))
    }

    // MARK: - API Parsing

    func testHeartbeatParsingRomM5AndLegacy() {
        let romm5Json = """
        {
          "SYSTEM": { "VERSION": "5.4.0", "SHOW_SETUP_WIZARD": false },
          "EMULATION": { "DISABLE_EMULATOR_JS": false },
          "FRONTEND": { "DISABLE_USERPASS_LOGIN": false },
          "OIDC": { "ENABLED": true, "PROVIDER": "Authentik" }
        }
        """.data(using: .utf8)!
        if case .success(let hb) = HeartbeatService.parse(romm5Json) {
            XCTAssertEqual(hb.version, "5.4.0")
            XCTAssertTrue(hb.setupComplete)
            XCTAssertTrue(hb.userpassEnabled)
            XCTAssertTrue(hb.oidcEnabled)
            XCTAssertEqual(hb.oidcProvider, "Authentik")
        } else {
            XCTFail("Failed to parse RomM 5 heartbeat")
        }
    }

    func testLibraryAndRomDetailParsing() {
        let detailJson = """
        {
          "id": 42,
          "name": "Super Metroid",
          "fs_name_no_tags": "Super Metroid",
          "fs_name_no_ext": "Super Metroid (USA)",
          "platform_display_name": "Super Nintendo",
          "platform_slug": "snes",
          "path_cover_large": "/assets/romm/cover.png",
          "fs_size_bytes": 3145728,
          "sibling_roms": [
            { "id": 43, "name": "Super Metroid", "fs_name_no_ext": "Super Metroid (Japan)", "is_main_sibling": false }
          ],
          "igdb_metadata": { "youtube_video_id": "dQw4w9WgXcQ" }
        }
        """.data(using: .utf8)!
        let detail = LibraryApi.parseRomDetail(detailJson, origin: "https://romm.example.com")
        XCTAssertEqual(detail?.id, 42)
        XCTAssertEqual(detail?.coverUrl, "https://romm.example.com/assets/romm/cover.png")
        XCTAssertEqual(detail?.siblingRoms.count, 1)
        XCTAssertEqual(detail?.youtubeVideoId, "dQw4w9WgXcQ")
        XCTAssertEqual(detail?.hasVideoPreview, true)
    }

    // MARK: - Storage & ZIP Extraction

    func testSQLiteStorageRoundTrips() throws {
        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_test_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }
        let paths = AppPaths(baseDirectory: tmpDir, cacheDirectory: tmpDir.appendingPathComponent("cache", isDirectory: true))
        let suite = UserDefaults(suiteName: "romm_test_\(UUID().uuidString)")!
        let storage = try RommStorage(paths: paths, defaults: suite)

        let cached = CachedRomRecord(
            romId: 99,
            title: "Tetris",
            platformSlug: "gb",
            platformDisplayName: "Game Boy",
            coverUrl: nil,
            entryPath: "/tmp/tetris.gb",
            directoryPath: "/tmp/rom_99",
            sizeBytes: 32768,
            cachedAtMillis: 123456
        )
        try storage.upsertCachedRom(cached)
        XCTAssertEqual(storage.cachedRom(romId: 99), cached)

        let opId = try storage.enqueuePendingOperation(
            type: .uploadSave,
            romId: 99,
            slot: "autosave",
            localPath: "/tmp/99.srm",
            fileName: "99_autosave.srm",
            coreId: "gambatte"
        )
        XCTAssertEqual(storage.pendingOperations().count, 1)
        storage.markPendingOperation(id: opId, status: .completed)
        XCTAssertTrue(storage.pendingOperations().isEmpty)

        var mapping = storage.controllerMapping(forCoreId: "gambatte")
        mapping.bindings[.buttonA] = .x
        storage.saveControllerMapping(mapping)
        XCTAssertEqual(storage.controllerMapping(forCoreId: "gambatte").bindings[.buttonA], .x)
    }

    func testZipExtractionAndZipSlipProtection() throws {
        let tmpDir = FileManager.default.temporaryDirectory.appendingPathComponent("romm_zip_\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tmpDir) }

        let payload = "HELLO ROMMULUS IOS".data(using: .utf8)!
        let goodZip = makeStoredZip(fileName: "game.gb", content: payload)
        let extracted = try ZipArchiveExtractor.extract(data: goodZip, to: tmpDir)
        XCTAssertEqual(extracted.count, 1)
        XCTAssertEqual(try Data(contentsOf: extracted[0]), payload)

        let evilZip = makeStoredZip(fileName: "../../evil.bin", content: payload)
        XCTAssertThrowsError(try ZipArchiveExtractor.extract(data: evilZip, to: tmpDir)) { err in
            XCTAssertEqual(err as? ArchiveExtractionError, .unsafePath("../../evil.bin"))
        }
    }

    // MARK: - Streaming & Multiplayer & Touch Layouts

    func testMultiplayerParticipantParsingSingleAndMultiSlot() {
        let json = """
        [
          { "publicId": "host-1", "username": "alice", "permission": "controller", "online": true, "slot": [1, 2] },
          { "publicId": "guest-2", "username": "bob", "permission": "participant", "online": true, "slot": 3 },
          { "publicId": "spec-3", "username": "carol", "permission": "readonly", "online": true, "slot": null },
          { "publicId": "offline-4", "username": "dave", "permission": "participant", "online": false, "slot": 4 }
        ]
        """
        let list = StreamMultiplayerRoom.parseParticipants(json)
        XCTAssertEqual(list.count, 2)
        XCTAssertEqual(list[0].slots, [1, 2])
        XCTAssertTrue(list[0].isHost)
        XCTAssertEqual(list[1].slots, [3])
        XCTAssertFalse(list[1].isHost)
    }

    func testTouchLayoutMigrationAndShortcut() {
        let defaults = DefaultTouchLayouts.layout(forCoreId: "gba", landscape: true)
        let overrideDoc = TouchLayoutOverrideDocument(
            layoutId: defaults.layoutId,
            coreId: defaults.coreId,
            controls: ["dpad": TouchLayoutOverride(center: NormalizedPoint(x: 0.2, y: 0.6), opacity: 0.5)]
        )
        let migrated = TouchLayoutMigration.applyOrReset(defaults: defaults, saved: overrideDoc)
        let dpad = migrated.controls.first { $0.visualId == "dpad" }
        XCTAssertEqual(dpad?.center, NormalizedPoint(x: 0.2, y: 0.6))
        XCTAssertEqual(dpad?.opacity, 0.5)

        let shortcut = StreamPauseShortcut.default
        XCTAssertFalse(shortcut.isPressed(in: [.leftThumbstickButton]))
        XCTAssertTrue(shortcut.isPressed(in: [.leftThumbstickButton, .rightThumbstickButton]))

        // Verify Xbox 360 streaming layouts exist for both landscape and portrait with dual sticks + triggers + bumpers + face buttons
        let x360Land = DefaultTouchLayouts.layout(forCoreId: "streaming_xbox360", landscape: true)
        let x360Port = DefaultTouchLayouts.layout(forCoreId: "streaming_xbox360", landscape: false)
        XCTAssertEqual(x360Land.controls.count, 16)
        XCTAssertEqual(x360Port.controls.count, 16)
        XCTAssertTrue(x360Land.controls.contains { $0.visualId == "stick.left" })
        XCTAssertTrue(x360Land.controls.contains { $0.visualId == "stick.right" })
        XCTAssertTrue(x360Land.controls.contains { $0.visualId == "btn.lt" })
        // Verify Selkies WebSocket protocol helpers
        let subprotos = SelkiesProtocol.subprotocols(for: "abc+123")
        XCTAssertEqual(subprotos.first, "selkies")
        XCTAssertTrue(subprotos.last?.hasPrefix("selkies.token.") == true)

        let roomURL = URL(string: "https://romm.example.com/streaming-4/?token=tok123")!
        let endpoints = SelkiesProtocol.resolveEndpoints(roomURL: roomURL, userToken: "tok123", iframeSrc: "stream/#token=tok123")
        XCTAssertEqual(endpoints.roomWS?.absoluteString, "wss://romm.example.com/streaming-4/ws/room?token=tok123")
        XCTAssertEqual(endpoints.mediaWS?.absoluteString, "wss://romm.example.com/streaming-4/stream/api/websockets")

        // Verify 0x04 video packet and 0x01 Opus audio packet parsing
        var videoBytes = Data([0x04, 0x01, 0x00, 0x2A, 0x00, 0x00, 0x07, 0x80, 0x04, 0x38, 0x00, 0x00])
        videoBytes.append(Data([0x00, 0x00, 0x00, 0x01, 0x67, 0x42]))
        let vp = SelkiesProtocol.parseVideoPacket(videoBytes)
        XCTAssertEqual(vp?.frameId, 42)
        if case .encodedFrame(_, let w, let h, _) = vp?.kind {
            XCTAssertEqual(w, 1920)
            XCTAssertEqual(h, 1080)
        } else {
            XCTFail("Expected encodedFrame")
        }

        let audioBytes = Data([0x01, 0x00, 0xAA, 0xBB, 0xCC])
        let opusPackets = SelkiesProtocol.unpackOpusPackets(audioBytes)
        XCTAssertEqual(opusPackets, [Data([0xAA, 0xBB, 0xCC])])

        // Verify per-console controller catalog parity (NES 2-button, Genesis 6-button)
        XCTAssertEqual(CoreControllerCatalog.controls(forCoreId: "fceumm").count, 8)
        XCTAssertEqual(CoreControllerCatalog.controls(forCoreId: "genesis_plus_gx").map(\.label),
                       ["D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "A", "B", "C", "X", "Y", "Z", "Mode", "Start"])
        let genTouch = DefaultTouchLayouts.layout(forCoreId: "genesis_plus_gx", landscape: true)
        XCTAssertEqual(genTouch.controls.filter { $0.visualId.hasPrefix("btn.") }.count, 8) // A,B,C,X,Y,Z + Mode,Start
        XCTAssertTrue(genTouch.layoutId.hasSuffix("_v2"))
    }

    func testAllDefaultTouchLayoutsHaveZeroOverlapAndStayInBounds() {
        let allCoreIds = CoreManifest.allIOSCores.map(\.coreId) + ["streaming_xbox360"]
        let viewports: [(name: String, landscape: Bool, w: Double, h: Double)] = [
            ("iPhone Portrait", false, 393.0, 852.0),
            ("iPhone Landscape", true, 852.0, 393.0),
        ]

        for coreId in allCoreIds {
            for vp in viewports {
                let layout = DefaultTouchLayouts.layout(forCoreId: coreId, landscape: vp.landscape)
                let visible = layout.controls.filter(\.visible)

                struct ShapeBounds { let id: String; let isCircle: Bool; let cx, cy, r, minX, maxX, minY, maxY: Double }
                var rects: [ShapeBounds] = []
                for c in visible {
                    let rawW = max(36.0, c.size.width * vp.w)
                    let rawH = max(32.0, c.size.height * vp.h)
                    let isCircle: Bool
                    let effW: Double
                    let effH: Double
                    switch c.kind {
                    case .dpad, .stick:
                        isCircle = true
                        let side = min(rawW, rawH)
                        effW = side; effH = side
                    case .button(_, _, .circle):
                        isCircle = true
                        let side = min(rawW, rawH)
                        effW = side; effH = side
                    case .button(_, _, .roundedRect), .menu:
                        isCircle = false
                        effW = rawW; effH = rawH
                    }
                    let cx = c.center.x * vp.w
                    let cy = c.center.y * vp.h
                    let r = ShapeBounds(id: c.visualId, isCircle: isCircle, cx: cx, cy: cy, r: effW / 2.0,
                                        minX: cx - effW / 2, maxX: cx + effW / 2, minY: cy - effH / 2, maxY: cy + effH / 2)
                    XCTAssertGreaterThanOrEqual(r.minX, -1.0, "\(coreId) \(vp.name) \(c.visualId) clips left (\(r.minX))")
                    XCTAssertLessThanOrEqual(r.maxX, vp.w + 1.0, "\(coreId) \(vp.name) \(c.visualId) clips right (\(r.maxX) > \(vp.w))")
                    XCTAssertGreaterThanOrEqual(r.minY, -1.0, "\(coreId) \(vp.name) \(c.visualId) clips top (\(r.minY))")
                    XCTAssertLessThanOrEqual(r.maxY, vp.h + 1.0, "\(coreId) \(vp.name) \(c.visualId) clips bottom (\(r.maxY) > \(vp.h))")
                    rects.append(r)
                }

                for i in 0..<rects.count {
                    for j in (i + 1)..<rects.count {
                        let a = rects[i], b = rects[j]
                        if a.isCircle && b.isCircle {
                            let dist = hypot(a.cx - b.cx, a.cy - b.cy)
                            XCTAssertGreaterThanOrEqual(
                                dist, a.r + b.r + 3.0,
                                "\(coreId) \(vp.name): circles \(a.id) and \(b.id) too close (dist=\(String(format: "%.1f", dist)), sumR=\(String(format: "%.1f", a.r + b.r)))"
                            )
                        } else {
                            let overlapX = min(a.maxX, b.maxX) - max(a.minX, b.minX)
                            let overlapY = min(a.maxY, b.maxY) - max(a.minY, b.minY)
                            let overlaps = overlapX > 2.0 && overlapY > 2.0
                            XCTAssertFalse(
                                overlaps,
                                "\(coreId) \(vp.name): \(a.id) overlaps \(b.id) by \(String(format: "%.1f", overlapX))x\(String(format: "%.1f", overlapY)) pt"
                            )
                        }
                    }
                }
            }
        }
    }

    // Minimal valid uncompressed ZIP builder for unit testing ZipArchiveExtractor.
    private func makeStoredZip(fileName: String, content: Data) -> Data {
        let nameData = fileName.data(using: .utf8)!
        let crc = UInt32(zlib.crc32(0, [UInt8](content), uInt(content.count)))
        let size = UInt32(content.count)
        let nameLen = UInt16(nameData.count)

        var out = Data()
        func appendU16(_ v: UInt16) { var le = v.littleEndian; out.append(Data(bytes: &le, count: 2)) }
        func appendU32(_ v: UInt32) { var le = v.littleEndian; out.append(Data(bytes: &le, count: 4)) }

        // Local file header
        appendU32(0x04034B50); appendU16(20); appendU16(0); appendU16(0)
        appendU16(0); appendU16(0); appendU32(crc); appendU32(size); appendU32(size)
        appendU16(nameLen); appendU16(0)
        out.append(nameData)
        out.append(content)

        let cdOffset = UInt32(out.count)
        // Central directory header
        appendU32(0x02014B50); appendU16(20); appendU16(20); appendU16(0); appendU16(0)
        appendU16(0); appendU16(0); appendU32(crc); appendU32(size); appendU32(size)
        appendU16(nameLen); appendU16(0); appendU16(0); appendU16(0); appendU16(0)
        appendU32(0); appendU32(0)
        out.append(nameData)

        let cdSize = UInt32(out.count) - cdOffset
        // End of central directory
        appendU32(0x06054B50); appendU16(0); appendU16(0); appendU16(1); appendU16(1)
        appendU32(cdSize); appendU32(cdOffset); appendU16(0)
        return out
    }

    // MARK: - StreamPacingScript & Storage

    func testStreamPacingModeStoragePersistence() throws {
        let suiteName = "com.devduford.rommulus.tests.pacing.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suiteName)!
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("romm-pacing-test-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tempDir) }

        let storage = try RommStorage(paths: AppPaths(baseDirectory: tempDir, cacheDirectory: tempDir), defaults: defaults)
        XCTAssertEqual(storage.streamPacingMode, .auto)

        storage.streamPacingMode = .smooth
        XCTAssertEqual(storage.streamPacingMode, .smooth)

        storage.streamPacingMode = .off
        XCTAssertEqual(storage.streamPacingMode, .off)
    }

    func testStreamPacingScriptCompilesAndAttachesWorkerWithoutSyntaxErrors() throws {
        let js = StreamPacingScript.buildWebRTCPacer(
            allowedOrigin: "https://romm.example.com",
            initialMode: .auto
        )
        let ctx = JSContext()!
        var jsException: String?
        ctx.exceptionHandler = { _, exc in
            jsException = exc?.toString()
        }

        // Stub browser/WebRTC environment so both the outer wrapper and the Blob worker source
        // are executed and syntax-checked inside JavaScriptCore.
        ctx.evaluateScript("""
        var window = this;
        var document = {
          location: { origin: 'https://romm.example.com' },
          querySelectorAll: function() { return []; }
        };
        window.addEventListener = function() {};
        var __capturedWorkerSource = null;
        var __workerMessages = [];
        var __revokedUrls = [];
        function Blob(parts) { this.parts = parts; }
        var URL = {
          createObjectURL: function(b) { __capturedWorkerSource = b.parts.join(''); return 'blob:test-worker'; },
          revokeObjectURL: function(u) { __revokedUrls.push(u); }
        };
        function Worker() {
          this.postMessage = function(m) { __workerMessages.push(m); };
          this.terminate = function() {};
        }
        function RTCRtpScriptTransform(worker, options) {
          this.worker = worker;
          this.options = options;
        }
        function RTCPeerConnection() {
          this._listeners = {};
          this.connectionState = 'connected';
          this.addEventListener = function(name, fn) { this._listeners[name] = fn; };
        }
        window.RTCPeerConnection = RTCPeerConnection;
        window.RTCRtpScriptTransform = RTCRtpScriptTransform;
        window.Worker = Worker;
        window.Blob = Blob;
        """)
        XCTAssertNil(jsException)

        ctx.evaluateScript(js)
        XCTAssertNil(jsException, "Outer StreamPacingScript failed to execute: \(jsException ?? "")")

        // Trigger a video track event on the wrapped RTCPeerConnection and verify worker + transform attach.
        ctx.evaluateScript("""
        var pc = new window.RTCPeerConnection();
        var receiver = { transform: null };
        pc._listeners.track({ track: { kind: 'video' }, receiver: receiver });
        """)
        XCTAssertNil(jsException)
        XCTAssertEqual(ctx.evaluateScript("receiver.transform instanceof RTCRtpScriptTransform")?.toBool(), true)
        XCTAssertEqual(ctx.evaluateScript("receiver.transform.options.mode")?.toString(), "auto")
        XCTAssertEqual(ctx.evaluateScript("__revokedUrls.length")?.toInt32(), 1)

        // Verify the generated Blob worker JS parses cleanly with zero syntax errors.
        let workerSrc = ctx.evaluateScript("__capturedWorkerSource")?.toString() ?? ""
        XCTAssertFalse(workerSrc.isEmpty)
        let workerCtx = JSContext()!
        var workerException: String?
        workerCtx.exceptionHandler = { _, exc in
            workerException = exc?.toString()
        }
        workerCtx.evaluateScript("var self = this;")
        workerCtx.evaluateScript(workerSrc)
        XCTAssertNil(workerException, "Pacer worker JS failed to compile: \(workerException ?? "")")
        XCTAssertEqual(workerCtx.evaluateScript("typeof self.onrtctransform")?.toString(), "function")
        XCTAssertEqual(workerCtx.evaluateScript("typeof self.onmessage")?.toString(), "function")

        // Verify live mode switching relays config into the worker.
        ctx.evaluateScript(StreamPacingScript.setPacingModeJS(.smooth))
        XCTAssertNil(jsException)
        XCTAssertEqual(ctx.evaluateScript("__workerMessages[__workerMessages.length - 1].mode")?.toString(), "fixed")
        XCTAssertEqual(ctx.evaluateScript("__workerMessages[__workerMessages.length - 1].targetMs")?.toInt32(), 140)
    }
}
