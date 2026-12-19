import Foundation

/// Parsed Webstation room context from `GET <roomBase>/api/session/context?token=<tok>`.
public struct WebstationSessionContext: Equatable, Sendable {
    public let sessionId: String
    public let userRole: String
    public let userToken: String
    public let userPublicId: String
    public let username: String
    public let gameName: String
    public let multiplayer: Bool
    public let emulator: String
    public let phase: String
    public let iframeSrc: String

    public init(
        sessionId: String,
        userRole: String,
        userToken: String,
        userPublicId: String,
        username: String,
        gameName: String,
        multiplayer: Bool,
        emulator: String,
        phase: String,
        iframeSrc: String
    ) {
        self.sessionId = sessionId
        self.userRole = userRole
        self.userToken = userToken
        self.userPublicId = userPublicId
        self.username = username
        self.gameName = gameName
        self.multiplayer = multiplayer
        self.emulator = emulator
        self.phase = phase
        self.iframeSrc = iframeSrc
    }
}

/// Decoded binary video packet received over Selkies `api/websockets` (`0x04` H.264/H.265 or `0x03` JPEG).
public struct SelkiesVideoPacket: Sendable {
    public enum Kind: Sendable {
        case encodedFrame(flags: UInt8, width: Int, height: Int, reference: UInt16)
        case jpegStripe(stripeId: UInt16)
    }
    public let frameId: UInt16
    public let kind: Kind
    public let payload: Data

    public init(frameId: UInt16, kind: Kind, payload: Data) {
        self.frameId = frameId
        self.kind = kind
        self.payload = payload
    }
}

/// Pure wire-protocol parser & encoder for Selkies WebSocket streaming (`0x01` Opus audio,
/// `0x03` JPEG, `0x04` H.264/HEVC video, `js,c/b/a/h/d` gamepad commands, subprotocol auth).
public enum SelkiesProtocol {

    /// Builds Selkies WebSocket subprotocols `["selkies", "selkies.token.<base64url(token)>"]`.
    public static func subprotocols(for token: String) -> [String] {
        guard !token.isEmpty else { return ["selkies"] }
        let b64 = Data(token.utf8)
            .base64EncodedString()
            .replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
        return ["selkies", "selkies.token.\(b64)"]
    }

    /// Resolves the Webstation `api/session/context` URL, room WS URL (`ws/room`),
    /// and Selkies media/input WS URL (`stream/api/websockets`) from a room URL like
    /// `https://romm.example.com/streaming-4/?token=XYZ`.
    public static func resolveEndpoints(
        roomURL: URL,
        userToken: String,
        iframeSrc: String = "stream/"
    ) -> (roomWS: URL?, mediaWS: URL?) {
        guard let baseComps = URLComponents(url: roomURL, resolvingAgainstBaseURL: true) else {
            return (nil, nil)
        }
        let wsScheme = (baseComps.scheme?.lowercased() == "http") ? "ws" : "wss"
        var basePath = baseComps.path
        if !basePath.hasSuffix("/") { basePath += "/" }

        // 1. Webstation collaboration room WS: `<base>/ws/room?token=<tok>`
        var roomComps = baseComps
        roomComps.scheme = wsScheme
        roomComps.path = basePath + "ws/room"
        roomComps.queryItems = [URLQueryItem(name: "token", value: userToken)]
        roomComps.fragment = nil

        // 2. Selkies media/input WS: `<base>/<iframePath>/api/websockets`
        // Token is passed via `Sec-WebSocket-Protocol: selkies, selkies.token.<base64url>`
        // (no duplicate `?token=` query param, matching selkies-core.js `Le.length===0`).
        let iframePathOnly = iframeSrc.split(separator: "#").first.map(String.init) ?? "stream/"
        let cleanIframe = iframePathOnly.split(separator: "?").first.map(String.init) ?? "stream/"
        let trimmedIframe = cleanIframe.hasPrefix("/") ? String(cleanIframe.dropFirst()) : cleanIframe
        let iframeDir = trimmedIframe.hasSuffix("/") ? trimmedIframe : (trimmedIframe + "/")

        var mediaComps = baseComps
        mediaComps.scheme = wsScheme
        mediaComps.path = basePath + iframeDir + "api/websockets"
        mediaComps.queryItems = nil
        mediaComps.fragment = nil

        return (roomComps.url, mediaComps.url)
    }

    public static func sessionContextURL(from roomURL: URL) -> URL? {
        guard var comps = URLComponents(url: roomURL, resolvingAgainstBaseURL: true) else { return nil }
        var basePath = comps.path
        if !basePath.hasSuffix("/") { basePath += "/" }
        comps.path = basePath + "api/session/context"
        comps.fragment = nil
        return comps.url
    }

    public static func parseSessionContext(_ data: Data) -> WebstationSessionContext? {
        struct Payload: Decodable {
            let sessionId: String?
            let userRole: String?
            let userToken: String?
            let userPublicId: String?
            let username: String?
            let gameName: String?
            let multiplayer: Bool?
            let emulator: String?
            let phase: String?
            let iframeSrc: String?
        }
        guard let p = try? JSONDecoder().decode(Payload.self, from: data),
              let token = p.userToken, !token.isEmpty else { return nil }
        return WebstationSessionContext(
            sessionId: p.sessionId ?? "",
            userRole: p.userRole ?? "controller",
            userToken: token,
            userPublicId: p.userPublicId ?? "",
            username: p.username ?? "",
            gameName: p.gameName ?? "",
            multiplayer: p.multiplayer ?? false,
            emulator: p.emulator ?? "",
            phase: p.phase ?? "",
            iframeSrc: p.iframeSrc ?? "stream/"
        )
    }

    /// Parses a binary `0x04` (H.264/HEVC) or `0x03` (JPEG stripe) video packet.
    public static func parseVideoPacket(_ data: Data) -> SelkiesVideoPacket? {
        guard data.count >= 1 else { return nil }
        let type = data[data.startIndex]
        if type == 0x04 {
            guard data.count > 12 else { return nil }
            let flags = data[data.startIndex + 1]
            let frameId = readUInt16BE(data, offset: 2)
            let width = Int(readUInt16BE(data, offset: 6))
            let height = Int(readUInt16BE(data, offset: 8))
            let ref = readUInt16BE(data, offset: 10)
            let payload = data.subdata(in: (data.startIndex + 12)..<data.endIndex)
            return SelkiesVideoPacket(
                frameId: frameId,
                kind: .encodedFrame(flags: flags, width: width, height: height, reference: ref),
                payload: payload
            )
        } else if type == 0x03 {
            guard data.count > 6 else { return nil }
            let frameId = readUInt16BE(data, offset: 2)
            let stripeId = readUInt16BE(data, offset: 4)
            let payload = data.subdata(in: (data.startIndex + 6)..<data.endIndex)
            return SelkiesVideoPacket(
                frameId: frameId,
                kind: .jpegStripe(stripeId: stripeId),
                payload: payload
            )
        }
        return nil
    }

    /// Unpacks raw Opus packet(s) from a Selkies `0x01` audio frame (mirrors `mo(e)` in `selkies-core.js`).
    /// Returns the newest Opus packet(s) in order (or empty if quiet/heartbeat).
    public static func unpackOpusPackets(_ data: Data) -> [Data] {
        guard data.count > 2, data[data.startIndex] == 0x01 else { return [] }
        let header = data[data.startIndex + 1]
        let redundantCount = Int(header & 0x7F)
        if redundantCount == 0 {
            return [data.subdata(in: (data.startIndex + 2)..<data.endIndex)]
        }
        // Redundant framing: [0]=0x01, [1]=flags|count, [2..5]=ts, [6..6+count*4]=headers, [6+count*4]=pad, then packets.
        let headerEnd = 6 + redundantCount * 4 + 1
        guard data.count > headerEnd else { return [] }
        var lengths: [Int] = []
        var idx = 6
        for _ in 0..<redundantCount {
            let word = (Int(data[data.startIndex + idx + 1]) << 16)
                | (Int(data[data.startIndex + idx + 2]) << 8)
                | Int(data[data.startIndex + idx + 3])
            lengths.append(word & 1023)
            idx += 4
        }
        idx += 1 // skip pad byte
        var offset = idx
        for len in lengths { offset += len }
        guard offset <= data.count else { return [] }
        // Return the newest (primary) Opus packet at the end of the redundancy bundle to avoid duplicate playback.
        let primary = data.subdata(in: (data.startIndex + offset)..<data.endIndex)
        return primary.isEmpty ? [] : [primary]
    }

    /// Builds initial `SETTINGS,{...}` handshake payload requesting H.264 video over WebSockets.
    public static func buildSettingsCommand(
        width: Int = 1920,
        height: Int = 1080,
        framerate: Int = 60,
        bitrateKbps: Int? = nil,
        manualResolution: Bool = false
    ) -> String {
        var dict: [String: Any] = [
            "encoder": "x264enc",
            "video_streaming_mode": "websockets",
            "manual_resolution": manualResolution,
            "framerate": framerate,
            "displayId": "primary",
            "displayScale": 1,
            "useCssScaling": false,
            "audioRedundancy": false,
            "color_scheme": "dark",
        ]
        if manualResolution {
            dict["manual_width"] = width
            dict["manual_height"] = height
        } else {
            dict["initialClientWidth"] = width
            dict["initialClientHeight"] = height
        }
        if let bitrateKbps, bitrateKbps > 0 {
            dict["video_bitrate"] = bitrateKbps
        }
        guard let json = try? JSONSerialization.data(withJSONObject: dict),
              let str = String(data: json, encoding: .utf8) else {
            return "SETTINGS,{}"
        }
        return "SETTINGS,\(str)"
    }

    // MARK: - Gamepad Wire Commands (`js,c`, `js,d`, `js,b`, `js,a`, `js,h`)

    public static func gamepadConnectCommand(slot: Int, name: String, axes: Int = 4, buttons: Int = 16) -> String {
        let b64Name = Data(name.utf8).base64EncodedString()
        return "js,c,\(slot),\(b64Name),\(axes),\(buttons)"
    }

    public static func gamepadDisconnectCommand(slot: Int) -> String {
        "js,d,\(slot)"
    }

    public static func gamepadButtonCommand(slot: Int, buttonIndex: Int, value: Double) -> String {
        String(format: "js,b,%d,%d,%.3f", slot, buttonIndex, value)
    }

    public static func gamepadAxisCommand(slot: Int, axisIndex: Int, value: Double) -> String {
        String(format: "js,a,%d,%d,%.4f", slot, axisIndex, value)
    }

    public static func gamepadHeartbeatCommand(slot: Int) -> String {
        "js,h,\(slot)"
    }

    public static func frameAckCommand(frameId: UInt16, decodeMs: Int = 1) -> String {
        let nowMs = Date().timeIntervalSince1970 * 1000.0
        return String(format: "CLIENT_FRAME_ACK %u %d %.1f", frameId, max(0, decodeMs), nowMs)
    }

    private static func readUInt16BE(_ data: Data, offset: Int) -> UInt16 {
        (UInt16(data[data.startIndex + offset]) << 8) | UInt16(data[data.startIndex + offset + 1])
    }
}

/// Live native WebSocket transport for RomM Webstation + Selkies streaming (used on tvOS without WKWebView).
public final class SelkiesStreamClient: NSObject, URLSessionWebSocketDelegate, @unchecked Sendable {
    public var onVideoPacket: (@Sendable (SelkiesVideoPacket) -> Void)?
    public var onOpusAudioPacket: (@Sendable (Data) -> Void)?
    public var onParticipantsChanged: (@Sendable ([StreamRoomParticipant]) -> Void)?
    public var onStatusMessage: (@Sendable (String) -> Void)?
    public var onDisconnected: (@Sendable (String?) -> Void)?

    private let httpClient: RommHttpClient
    private let lock = NSLock()
    private var wsSession: URLSession?
    private var mediaTask: URLSessionWebSocketTask?
    private var roomTask: URLSessionWebSocketTask?
    private var isClosed: Bool = false

    private var targetWidth: Int = 1920
    private var targetHeight: Int = 1080
    private var lastFrameId: UInt16 = 0
    private var hasReceivedFrame: Bool = false
    private var ackTimer: DispatchSourceTimer?

    // Differential gamepad state for ports 0..3 so we only transmit changed buttons/axes.
    private var connectedSlots: [Int: String] = [:]
    private var lastButtons: [Int: [Double]] = [:]
    private var lastAxes: [Int: [Double]] = [:]
    private var lastHeartbeatAt: TimeInterval = 0

    public init(httpClient: RommHttpClient) {
        self.httpClient = httpClient
        super.init()
    }

    deinit {
        disconnect()
    }

    public func connect(
        roomURL: URL,
        width: Int = 1920,
        height: Int = 1080,
        bitrateKbps: Int? = nil
    ) async throws -> WebstationSessionContext {
        guard let ctxURL = SelkiesProtocol.sessionContextURL(from: roomURL) else {
            throw RommApiError.originNotConfigured
        }
        let ctxReq = httpClient.prepareRequest(url: ctxURL, method: "GET")
        let (ctxData, ctxResp) = try await httpClient.execute(ctxReq)
        if let err = RommHttpClient.classifyResponse(ctxResp, body: ctxData) {
            throw err
        }
        guard let context = SelkiesProtocol.parseSessionContext(ctxData) else {
            throw RommApiError.parseError
        }

        let (roomWSURL, mediaWSURL) = SelkiesProtocol.resolveEndpoints(
            roomURL: roomURL,
            userToken: context.userToken,
            iframeSrc: context.iframeSrc
        )
        guard let mediaWSURL else {
            throw RommApiError.originNotConfigured
        }

        let config = URLSessionConfiguration.default
        config.httpCookieStorage = httpClient.cookieStorage
        config.httpShouldSetCookies = true
        if let origin = RommServerAddress.webOrigin(from: roomURL.absoluteString) {
            config.httpAdditionalHeaders = ["Origin": origin]
        }
        let session = URLSession(configuration: config, delegate: self, delegateQueue: nil)
        let subprotos = SelkiesProtocol.subprotocols(for: context.userToken)

        let rTask = roomWSURL.map { session.webSocketTask(with: $0) }
        let mTask = session.webSocketTask(with: mediaWSURL, protocols: subprotos)

        setActiveTasks(session: session, room: rTask, media: mTask, width: width, height: height)

        if let rTask {
            rTask.resume()
            startRoomReceiveLoop(rTask)
        }
        mTask.resume()

        // Send initial Selkies handshake commands
        sendMediaText("_pad,1")
        sendMediaText(SelkiesProtocol.buildSettingsCommand(
            width: width,
            height: height,
            framerate: 60,
            bitrateKbps: bitrateKbps,
            manualResolution: false
        ))
        sendMediaText("r,\(width)x\(height),primary")
        sendMediaText("START_VIDEO")
        sendMediaText("START_AUDIO")
        sendMediaText("REQUEST_KEYFRAME")

        startMediaReceiveLoop(mTask)
        startAckTimer()
        return context
    }

    private func setActiveTasks(session: URLSession, room: URLSessionWebSocketTask?, media: URLSessionWebSocketTask, width: Int, height: Int) {
        lock.withLock {
            isClosed = false
            wsSession = session
            roomTask = room
            mediaTask = media
            targetWidth = width
            targetHeight = height
        }
    }

    public func updateStreamSettings(width: Int?, height: Int?, bitrateKbps: Int?) {
        let manual = (width != nil && height != nil)
        let cmd = SelkiesProtocol.buildSettingsCommand(
            width: width ?? 1920,
            height: height ?? 1080,
            framerate: 60,
            bitrateKbps: bitrateKbps,
            manualResolution: manual
        )
        sendMediaText(cmd)
        sendMediaText("REQUEST_KEYFRAME")
    }

    public func requestKeyframe() {
        sendMediaText("REQUEST_KEYFRAME")
    }

    public func assignMultiplayerSlot(viewerPublicId: String, slot: Int?) {
        var obj: [String: Any] = [
            "action": "assign_slot",
            "viewer_public_id": viewerPublicId,
        ]
        if let slot { obj["slot"] = slot } else { obj["slot"] = NSNull() }
        if let data = try? JSONSerialization.data(withJSONObject: obj),
           let str = String(data: data, encoding: .utf8) {
            sendRoomText(str)
        }
    }

    public func releaseMultiplayerSlot(_ slot: Int) {
        let obj: [String: Any] = ["action": "release_slot", "slot": slot]
        if let data = try? JSONSerialization.data(withJSONObject: obj),
           let str = String(data: data, encoding: .utf8) {
            sendRoomText(str)
        }
    }

    /// Sends differential gamepad state (ports 0..3) over Selkies `js,c/b/a/h/d` commands.
    public func pushGamepads(_ snapshots: [GamepadPortSnapshot?]) {
        lock.lock()
        guard !isClosed, mediaTask != nil else {
            lock.unlock()
            return
        }
        var commands: [String] = []
        var anyHeld = false

        for slot in 0..<4 {
            let snap = slot < snapshots.count ? snapshots[slot] : nil
            if let snap, snap.connected {
                if connectedSlots[slot] != snap.id {
                    connectedSlots[slot] = snap.id
                    lastButtons[slot] = Array(repeating: 0.0, count: 16)
                    lastAxes[slot] = Array(repeating: 0.0, count: 4)
                    commands.append(SelkiesProtocol.gamepadConnectCommand(slot: slot, name: snap.id))
                }
                var prevBtns = lastButtons[slot] ?? Array(repeating: 0.0, count: 16)
                for idx in 0..<min(16, snap.buttons.count) {
                    let v = snap.buttons[idx]
                    if v > 0.5 { anyHeld = true }
                    if abs(v - prevBtns[idx]) > 0.01 {
                        prevBtns[idx] = v
                        commands.append(SelkiesProtocol.gamepadButtonCommand(slot: slot, buttonIndex: idx, value: v))
                    }
                }
                lastButtons[slot] = prevBtns

                var prevAxes = lastAxes[slot] ?? Array(repeating: 0.0, count: 4)
                for idx in 0..<min(4, snap.axes.count) {
                    let raw = snap.axes[idx]
                    let v = abs(raw) < 0.06 ? 0.0 : raw
                    if abs(v) > 0.06 { anyHeld = true }
                    if abs(v - prevAxes[idx]) > 0.015 {
                        prevAxes[idx] = v
                        commands.append(SelkiesProtocol.gamepadAxisCommand(slot: slot, axisIndex: idx, value: v))
                    }
                }
                lastAxes[slot] = prevAxes
            } else if connectedSlots[slot] != nil {
                connectedSlots.removeValue(forKey: slot)
                lastButtons.removeValue(forKey: slot)
                lastAxes.removeValue(forKey: slot)
                commands.append(SelkiesProtocol.gamepadDisconnectCommand(slot: slot))
            }
        }

        let now = Date().timeIntervalSince1970
        if anyHeld && (now - lastHeartbeatAt) >= 0.10 {
            lastHeartbeatAt = now
            for slot in connectedSlots.keys.sorted() {
                commands.append(SelkiesProtocol.gamepadHeartbeatCommand(slot: slot))
            }
        }
        lock.unlock()

        for cmd in commands {
            sendMediaText(cmd)
        }
    }

    public func disconnect() {
        lock.lock()
        isClosed = true
        let timer = ackTimer
        ackTimer = nil
        let mTask = mediaTask
        mediaTask = nil
        let rTask = roomTask
        roomTask = nil
        let session = wsSession
        wsSession = nil
        connectedSlots.removeAll()
        lastButtons.removeAll()
        lastAxes.removeAll()
        lock.unlock()

        timer?.cancel()
        mTask?.cancel(with: .goingAway, reason: nil)
        rTask?.cancel(with: .goingAway, reason: nil)
        session?.invalidateAndCancel()
    }

    // MARK: - Private Transport Loops

    private func sendMediaText(_ text: String) {
        lock.lock()
        let task = isClosed ? nil : mediaTask
        lock.unlock()
        task?.send(.string(text)) { _ in }
    }

    private func sendRoomText(_ text: String) {
        lock.lock()
        let task = isClosed ? nil : roomTask
        lock.unlock()
        task?.send(.string(text)) { _ in }
    }

    private func startAckTimer() {
        let timer = DispatchSource.makeTimerSource(queue: DispatchQueue.global(qos: .userInteractive))
        timer.schedule(deadline: .now() + .milliseconds(50), repeating: .milliseconds(50))
        timer.setEventHandler { [weak self] in
            guard let self else { return }
            self.lock.lock()
            let closed = self.isClosed
            let hasFrame = self.hasReceivedFrame
            let fid = self.lastFrameId
            self.lock.unlock()
            if !closed && hasFrame {
                self.sendMediaText(SelkiesProtocol.frameAckCommand(frameId: fid, decodeMs: 1))
            }
        }
        lock.lock()
        ackTimer?.cancel()
        ackTimer = timer
        lock.unlock()
        timer.resume()
    }

    private func startMediaReceiveLoop(_ task: URLSessionWebSocketTask) {
        task.receive { [weak self] result in
            guard let self else { return }
            self.lock.lock()
            let closed = self.isClosed
            self.lock.unlock()
            if closed { return }

            switch result {
            case .success(let message):
                switch message {
                case .data(let data):
                    self.handleMediaBinary(data)
                case .string(let text):
                    self.handleMediaText(text)
                @unknown default:
                    break
                }
                self.startMediaReceiveLoop(task)

            case .failure(let err):
                self.lock.lock()
                let alreadyClosed = self.isClosed
                self.lock.unlock()
                if !alreadyClosed {
                    self.onDisconnected?(err.localizedDescription)
                }
            }
        }
    }

    private func startRoomReceiveLoop(_ task: URLSessionWebSocketTask) {
        task.receive { [weak self] result in
            guard let self else { return }
            self.lock.lock()
            let closed = self.isClosed
            self.lock.unlock()
            if closed { return }

            switch result {
            case .success(let message):
                if case .string(let text) = message,
                   let data = text.data(using: .utf8),
                   let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                   (obj["type"] as? String) == "state_update",
                   let viewers = obj["viewers"],
                   let vData = try? JSONSerialization.data(withJSONObject: viewers),
                   let vStr = String(data: vData, encoding: .utf8) {
                    let parsed = StreamMultiplayerRoom.parseParticipants(vStr)
                    self.onParticipantsChanged?(parsed)
                }
                self.startRoomReceiveLoop(task)
            case .failure:
                break
            }
        }
    }

    private func handleMediaBinary(_ data: Data) {
        guard let first = data.first else { return }
        switch first {
        case 0x04, 0x03:
            if let pkt = SelkiesProtocol.parseVideoPacket(data) {
                lock.lock()
                lastFrameId = pkt.frameId
                hasReceivedFrame = true
                lock.unlock()
                onVideoPacket?(pkt)
            }
        case 0x01:
            let packets = SelkiesProtocol.unpackOpusPackets(data)
            for opus in packets {
                onOpusAudioPacket?(opus)
            }
        default:
            break
        }
    }

    private func handleMediaText(_ text: String) {
        if text == "MODE websockets" {
            let (w, h) = lock.withLock { (targetWidth, targetHeight) }
            sendMediaText("r,\(w)x\(h),primary")
            sendMediaText("START_VIDEO")
            sendMediaText("START_AUDIO")
            sendMediaText("REQUEST_KEYFRAME")
            onStatusMessage?("Connected (WebSockets H.264 + Opus)")
        } else if text.hasPrefix("ping,") {
            let ts = String(format: "%.3f", Date().timeIntervalSince1970)
            sendMediaText("pong,\(ts)")
        }
    }
}
