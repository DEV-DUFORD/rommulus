import Foundation

public struct SelkiesIceServerConfig: Equatable, Sendable {
    public let urls: [String]
    public let username: String?
    public let credential: String?

    public init(urls: [String], username: String? = nil, credential: String? = nil) {
        self.urls = urls
        self.username = username
        self.credential = credential
    }
}

public struct SelkiesTurnResponse: Equatable, Sendable {
    public let iceServers: [SelkiesIceServerConfig]

    public init(iceServers: [SelkiesIceServerConfig]) {
        self.iceServers = iceServers
    }
}

public struct SelkiesRemoteSDP: Equatable, Sendable {
    public let type: String
    public let sdp: String

    public init(type: String, sdp: String) {
        self.type = type
        self.sdp = sdp
    }
}

public struct SelkiesRemoteIceCandidate: Equatable, Sendable {
    public let candidate: String
    public let sdpMLineIndex: Int32
    public let sdpMid: String?

    public init(candidate: String, sdpMLineIndex: Int32, sdpMid: String?) {
        self.candidate = candidate
        self.sdpMLineIndex = sdpMLineIndex
        self.sdpMid = sdpMid
    }
}

/// Pure-Foundation Selkies WebRTC signaling client (`api/webrtc/signaling/`, `/api/turn`, and `ws/room`).
/// Drives `RTCPeerConnection` on tvOS (and testable on macOS via `swift test`).
public final class SelkiesWebRTCSignalingClient: NSObject, URLSessionWebSocketDelegate, @unchecked Sendable {
    public var onRemoteSDP: (@Sendable (SelkiesRemoteSDP) -> Void)?
    public var onRemoteICE: (@Sendable (SelkiesRemoteIceCandidate) -> Void)?
    public var onParticipantsChanged: (@Sendable ([StreamRoomParticipant]) -> Void)?
    public var onStatus: (@Sendable (String) -> Void)?
    public var onError: (@Sendable (String) -> Void)?

    private let httpClient: RommHttpClient
    private let lock = NSLock()
    private var wsSession: URLSession?
    private var sigTask: URLSessionWebSocketTask?
    private var roomTask: URLSessionWebSocketTask?
    private var serverPeerId: String?
    private var isClosed: Bool = false

    public init(httpClient: RommHttpClient) {
        self.httpClient = httpClient
        super.init()
    }

    deinit {
        disconnect()
    }

    public static func turnURL(roomURL: URL, iframeSrc: String = "stream/") -> URL? {
        guard var comps = URLComponents(url: roomURL, resolvingAgainstBaseURL: true) else { return nil }
        var basePath = comps.path
        if !basePath.hasSuffix("/") { basePath += "/" }
        let cleanIframe = (iframeSrc.split(separator: "#").first?.split(separator: "?").first).map(String.init) ?? "stream/"
        let trimmed = cleanIframe.hasPrefix("/") ? String(cleanIframe.dropFirst()) : cleanIframe
        let iframeDir = trimmed.hasSuffix("/") ? trimmed : (trimmed + "/")
        comps.path = basePath + iframeDir + "api/turn"
        comps.queryItems = nil
        comps.fragment = nil
        return comps.url
    }

    public static func signalingWSURL(roomURL: URL, iframeSrc: String = "stream/") -> URL? {
        guard var comps = URLComponents(url: roomURL, resolvingAgainstBaseURL: true) else { return nil }
        comps.scheme = (comps.scheme?.lowercased() == "http") ? "ws" : "wss"
        var basePath = comps.path
        if !basePath.hasSuffix("/") { basePath += "/" }
        let cleanIframe = (iframeSrc.split(separator: "#").first?.split(separator: "?").first).map(String.init) ?? "stream/"
        let trimmed = cleanIframe.hasPrefix("/") ? String(cleanIframe.dropFirst()) : cleanIframe
        let iframeDir = trimmed.hasSuffix("/") ? trimmed : (trimmed + "/")
        comps.path = basePath + iframeDir + "api/webrtc/signaling/"
        comps.queryItems = nil
        comps.fragment = nil
        return comps.url
    }

    public static func parseTurnResponse(_ data: Data) -> SelkiesTurnResponse {
        guard let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let rawServers = obj["iceServers"] as? [[String: Any]] else {
            return SelkiesTurnResponse(iceServers: [
                SelkiesIceServerConfig(urls: ["stun:stun.l.google.com:19302"]),
            ])
        }
        let servers: [SelkiesIceServerConfig] = rawServers.compactMap { entry in
            var urls: [String] = []
            if let arr = entry["urls"] as? [String] { urls = arr }
            else if let single = entry["urls"] as? String { urls = [single] }
            guard !urls.isEmpty else { return nil }
            return SelkiesIceServerConfig(
                urls: urls,
                username: entry["username"] as? String,
                credential: entry["credential"] as? String
            )
        }
        return SelkiesTurnResponse(iceServers: servers.isEmpty ? [SelkiesIceServerConfig(urls: ["stun:stun.l.google.com:19302"])] : servers)
    }

    /// Step 1: Fetches Webstation context and TURN/STUN ICE servers so callers can initialize
    /// `RTCPeerConnection` *before* opening the WebRTC signaling WebSocket (preventing early SDP drops).
    public func fetchBootstrap(roomURL: URL) async throws -> (context: WebstationSessionContext, turn: SelkiesTurnResponse) {
        guard let ctxURL = SelkiesProtocol.sessionContextURL(from: roomURL) else {
            throw RommApiError.originNotConfigured
        }
        let ctxReq = httpClient.prepareRequest(url: ctxURL, method: "GET")
        let (ctxData, ctxResp) = try await httpClient.execute(ctxReq)
        if let err = RommHttpClient.classifyResponse(ctxResp, body: ctxData) { throw err }
        guard let context = SelkiesProtocol.parseSessionContext(ctxData) else { throw RommApiError.parseError }

        var turnConfig = SelkiesTurnResponse(iceServers: [SelkiesIceServerConfig(urls: ["stun:stun.l.google.com:19302"])])
        if let turnURL = Self.turnURL(roomURL: roomURL, iframeSrc: context.iframeSrc) {
            let turnReq = httpClient.prepareRequest(
                url: turnURL,
                method: "GET",
                explicitAuthorization: "Bearer \(context.userToken)",
                includeBearer: false
            )
            if let (tData, tResp) = try? await httpClient.execute(turnReq), (200...299).contains(tResp.statusCode) {
                turnConfig = Self.parseTurnResponse(tData)
            }
        }
        return (context, turnConfig)
    }

    /// Step 2: Opens `ws/room` and Selkies `api/webrtc/signaling/` and sends `HELLO client`.
    public func startSignaling(
        roomURL: URL,
        context: WebstationSessionContext,
        isJoiner: Bool = false,
        pageWidth: Int = 1920,
        pageHeight: Int = 1080
    ) throws {
        guard let sigURL = Self.signalingWSURL(roomURL: roomURL, iframeSrc: context.iframeSrc) else {
            throw RommApiError.originNotConfigured
        }
        let (roomWSURL, _) = SelkiesProtocol.resolveEndpoints(roomURL: roomURL, userToken: context.userToken, iframeSrc: context.iframeSrc)

        let config = URLSessionConfiguration.default
        config.httpCookieStorage = httpClient.cookieStorage
        config.httpShouldSetCookies = true
        if let origin = RommServerAddress.webOrigin(from: roomURL.absoluteString) {
            config.httpAdditionalHeaders = ["Origin": origin]
        }
        let session = URLSession(configuration: config, delegate: self, delegateQueue: nil)
        let rTask = roomWSURL.map { session.webSocketTask(with: $0) }
        let sTask = session.webSocketTask(with: sigURL)

        lock.withLock {
            isClosed = false
            serverPeerId = nil
            wsSession = session
            roomTask = rTask
            sigTask = sTask
        }

        if let rTask {
            rTask.resume()
            startRoomReceiveLoop(rTask)
        }
        sTask.resume()

        let clientType = isJoiner ? "viewer" : "controller"
        let clientSlot = isJoiner ? -1 : 1
        let helloObj: [String: Any] = [
            "client_type": clientType,
            "client_slot": clientSlot,
            "client_strict_viewer": isJoiner,
            "client_token": context.userToken,
            "display_id": "primary",
            "display_position": "right",
            "page_size": [pageWidth, pageHeight],
        ]
        if let hData = try? JSONSerialization.data(withJSONObject: helloObj),
           let hJson = String(data: hData, encoding: .utf8) {
            sendSignalingText("HELLO client \(hJson)")
        }

        startSignalingReceiveLoop(sTask)
    }

    /// Convenience wrapper running `fetchBootstrap` followed by `startSignaling`.
    public func connect(
        roomURL: URL,
        isJoiner: Bool = false,
        pageWidth: Int = 1920,
        pageHeight: Int = 1080
    ) async throws -> (context: WebstationSessionContext, turn: SelkiesTurnResponse) {
        let (context, turnConfig) = try await fetchBootstrap(roomURL: roomURL)
        try startSignaling(roomURL: roomURL, context: context, isJoiner: isJoiner, pageWidth: pageWidth, pageHeight: pageHeight)
        return (context, turnConfig)
    }

    public func sendAnswerSDP(_ sdp: String) {
        let peer = lock.withLock { serverPeerId } ?? "server"
        let obj: [String: Any] = ["sdp": ["type": "answer", "sdp": sdp]]
        if let data = try? JSONSerialization.data(withJSONObject: obj),
           let json = String(data: data, encoding: .utf8) {
            sendSignalingText("\(peer) \(json)")
        }
    }

    public func sendLocalICE(candidate: String, sdpMLineIndex: Int32, sdpMid: String?) {
        let peer = lock.withLock { serverPeerId } ?? "server"
        var ice: [String: Any] = [
            "candidate": candidate,
            "sdpMLineIndex": sdpMLineIndex,
        ]
        if let sdpMid { ice["sdpMid"] = sdpMid }
        let obj: [String: Any] = ["ice": ice]
        if let data = try? JSONSerialization.data(withJSONObject: obj),
           let json = String(data: data, encoding: .utf8) {
            sendSignalingText("\(peer) \(json)")
        }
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

    public func disconnect() {
        let (sTask, rTask, session) = lock.withLock { () -> (URLSessionWebSocketTask?, URLSessionWebSocketTask?, URLSession?) in
            isClosed = true
            let s = sigTask; sigTask = nil
            let r = roomTask; roomTask = nil
            let sess = wsSession; wsSession = nil
            serverPeerId = nil
            return (s, r, sess)
        }
        sTask?.cancel(with: .goingAway, reason: nil)
        rTask?.cancel(with: .goingAway, reason: nil)
        session?.invalidateAndCancel()
    }

    // MARK: - Private

    private func sendSignalingText(_ text: String) {
        let task = lock.withLock { isClosed ? nil : sigTask }
        task?.send(.string(text)) { _ in }
    }

    private func sendRoomText(_ text: String) {
        let task = lock.withLock { isClosed ? nil : roomTask }
        task?.send(.string(text)) { _ in }
    }

    private func startSignalingReceiveLoop(_ task: URLSessionWebSocketTask) {
        task.receive { [weak self] result in
            guard let self else { return }
            if self.lock.withLock({ self.isClosed }) { return }
            switch result {
            case .success(let msg):
                if case .string(let text) = msg {
                    self.handleSignalingText(text)
                }
                self.startSignalingReceiveLoop(task)
            case .failure(let err):
                if !self.lock.withLock({ self.isClosed }) {
                    self.onError?(err.localizedDescription)
                }
            }
        }
    }

    private func handleSignalingText(_ text: String) {
        if text == "HELLO" {
            onStatus?("Registered with streaming server…")
            sendSignalingText("SESSION server")
            return
        }
        if text.hasPrefix("SESSION_OK ") {
            let peer = String(text.dropFirst("SESSION_OK ".count)).trimmingCharacters(in: .whitespacesAndNewlines)
            lock.withLock { serverPeerId = peer }
            onStatus?("Negotiating WebRTC media…")
            return
        }
        if text.hasPrefix("ERROR ") {
            let msg = String(text.dropFirst("ERROR ".count))
            if msg == "peer server not found" {
                DispatchQueue.global().asyncAfter(deadline: .now() + 1.0) { [weak self] in
                    self?.sendSignalingText("SESSION server")
                }
            } else {
                onError?(msg)
            }
            return
        }

        // Format: `<peerId> {"sdp":...}` or `<peerId> {"ice":...}`
        guard let spaceIdx = text.firstIndex(of: " ") else { return }
        let jsonStr = String(text[text.index(after: spaceIdx)...])
        guard let data = jsonStr.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return }

        if let sdpDict = obj["sdp"] as? [String: Any],
           let type = sdpDict["type"] as? String,
           let sdp = sdpDict["sdp"] as? String {
            onRemoteSDP?(SelkiesRemoteSDP(type: type, sdp: sdp))
        } else if let iceDict = obj["ice"] as? [String: Any],
                  let candidate = iceDict["candidate"] as? String {
            let idx = (iceDict["sdpMLineIndex"] as? NSNumber)?.int32Value ?? 0
            let mid = iceDict["sdpMid"] as? String
            onRemoteICE?(SelkiesRemoteIceCandidate(candidate: candidate, sdpMLineIndex: idx, sdpMid: mid))
        }
    }

    private func startRoomReceiveLoop(_ task: URLSessionWebSocketTask) {
        task.receive { [weak self] result in
            guard let self else { return }
            if self.lock.withLock({ self.isClosed }) { return }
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
}
