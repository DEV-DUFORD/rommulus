import Foundation
import SwiftUI
import AVFoundation
import MetalKit
import os.log
import WebRTC
import RomMulusCore

private let rtcLog = Logger(subsystem: "com.devduford.rommulus.tv", category: "WebRTC")

private let webrtcYuvMetalShaderSource = """
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 position [[position]];
    float2 texCoord;
};

vertex VertexOut rtcVertex(uint vertexID [[vertex_id]],
                           constant float4 *quadVertices [[buffer(0)]]) {
    VertexOut out;
    float4 v = quadVertices[vertexID];
    out.position = float4(v.xy, 0.0, 1.0);
    out.texCoord = v.zw;
    return out;
}

fragment float4 rtcYuvFragment(VertexOut in [[stage_in]],
                               texture2d<float> yTex [[texture(0)]],
                               texture2d<float> uTex [[texture(1)]],
                               texture2d<float> vTex [[texture(2)]]) {
    constexpr sampler s(address::clamp_to_edge, filter::linear);
    float y = yTex.sample(s, in.texCoord).r;
    float u = uTex.sample(s, in.texCoord).r - 0.5;
    float v = vTex.sample(s, in.texCoord).r - 0.5;

    // BT.709 video-range (studio swing) YUV -> RGB
    float yf = (y - 16.0 / 255.0) * (255.0 / 219.0);
    float uf = u * (255.0 / 224.0);
    float vf = v * (255.0 / 224.0);

    float r = clamp(yf + 1.5748 * vf, 0.0, 1.0);
    float g = clamp(yf - 0.1873 * uf - 0.4681 * vf, 0.0, 1.0);
    float b = clamp(yf + 1.8556 * uf, 0.0, 1.0);
    return float4(r, g, b, 1.0);
}
"""

/// Hardware-accelerated Metal I420 YUV->RGB `RTCVideoRenderer` + `MTKViewDelegate`.
/// Works reliably on both Apple TV 4K hardware and tvOS Simulator (avoiding `RTCMTLVideoView`'s
/// `CVMetalTextureCache` / SwiftUI bounds bugs).
final class WebRTCMetalRenderer: NSObject, MTKViewDelegate, RTCVideoRenderer {
    private let device: MTLDevice?
    private let commandQueue: MTLCommandQueue?
    private var pipelineState: MTLRenderPipelineState?
    private var yTex: MTLTexture?
    private var uTex: MTLTexture?
    private var vTex: MTLTexture?

    private let lock = NSLock()
    private var yPlane: [UInt8] = []
    private var uPlane: [UInt8] = []
    private var vPlane: [UInt8] = []
    private var frameWidth: Int = 0
    private var frameHeight: Int = 0
    private var chromaWidth: Int = 0
    private var chromaHeight: Int = 0
    private var hasNewFrame: Bool = false

    var onFrameStats: (@Sendable (_ width: Int, _ height: Int, _ hasVisiblePixels: Bool) -> Void)?
    var onDrawableStats: (@Sendable (_ drawableW: Int, _ drawableH: Int, _ viewW: Int, _ viewH: Int) -> Void)?
    private var lastReportedDrawable: (Int, Int, Int, Int) = (0, 0, 0, 0)

    override init() {
        let dev = MTLCreateSystemDefaultDevice()
        self.device = dev
        self.commandQueue = dev?.makeCommandQueue()
        super.init()
        buildPipeline()
    }

    private func buildPipeline() {
        guard let device,
              let library = try? device.makeLibrary(source: webrtcYuvMetalShaderSource, options: nil),
              let vfn = library.makeFunction(name: "rtcVertex"),
              let ffn = library.makeFunction(name: "rtcYuvFragment") else {
            rtcLog.error("Failed to build WebRTC Metal YUV pipeline")
            return
        }
        let desc = MTLRenderPipelineDescriptor()
        desc.vertexFunction = vfn
        desc.fragmentFunction = ffn
        desc.colorAttachments[0].pixelFormat = .bgra8Unorm
        pipelineState = try? device.makeRenderPipelineState(descriptor: desc)
    }

    func reset() {
        lock.lock()
        frameWidth = 0
        frameHeight = 0
        chromaWidth = 0
        chromaHeight = 0
        hasNewFrame = false
        lock.unlock()
    }

    /// Snapshots the latest decoded I420 frame as an RGB CGImage for diagnostics/testing.
    func snapshotLatestCGImage() -> CGImage? {
        lock.lock()
        let w = frameWidth, h = frameHeight, cw = chromaWidth, ch = chromaHeight
        guard w > 0, h > 0, cw > 0, ch > 0,
              yPlane.count == w * h, uPlane.count == cw * ch, vPlane.count == cw * ch else {
            lock.unlock()
            return nil
        }
        let yCopy = yPlane, uCopy = uPlane, vCopy = vPlane
        lock.unlock()

        var rgba = [UInt8](repeating: 255, count: w * h * 4)
        for row in 0..<h {
            let crow = min(ch - 1, row >> 1)
            for col in 0..<w {
                let ccol = min(cw - 1, col >> 1)
                let yf = (Float(yCopy[row * w + col]) - 16.0) * (255.0 / 219.0)
                let uf = (Float(uCopy[crow * cw + ccol]) - 128.0) * (255.0 / 224.0)
                let vf = (Float(vCopy[crow * cw + ccol]) - 128.0) * (255.0 / 224.0)
                let r = max(0, min(255, Int(yf + 1.5748 * vf)))
                let g = max(0, min(255, Int(yf - 0.1873 * uf - 0.4681 * vf)))
                let b = max(0, min(255, Int(yf + 1.8556 * uf)))
                let idx = (row * w + col) * 4
                rgba[idx] = UInt8(r); rgba[idx + 1] = UInt8(g); rgba[idx + 2] = UInt8(b); rgba[idx + 3] = 255
            }
        }
        let cs = CGColorSpaceCreateDeviceRGB()
        guard let provider = CGDataProvider(data: Data(rgba) as CFData) else { return nil }
        return CGImage(
            width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
            space: cs, bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
            provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent
        )
    }

    // MARK: - RTCVideoRenderer

    func setSize(_ size: CGSize) {}

    func renderFrame(_ frame: RTCVideoFrame?) {
        guard let frame else { return }
        let i420 = frame.buffer.toI420()
        let w = Int(i420.width)
        let h = Int(i420.height)
        let cw = Int(i420.chromaWidth)
        let ch = Int(i420.chromaHeight)
        guard w > 0, h > 0, cw > 0, ch > 0 else { return }

        let yBytes = w * h
        let cBytes = cw * ch
        let strideY = Int(i420.strideY)
        let strideU = Int(i420.strideU)
        let strideV = Int(i420.strideV)

        // Sample 64 luma points to detect whether the frame contains visible non-black content
        var maxLuma: UInt8 = 0
        let srcY = i420.dataY
        let stepY = max(1, h / 8)
        let stepX = max(1, w / 8)
        for row in stride(from: stepY / 2, to: h, by: stepY) {
            let rowPtr = srcY.advanced(by: row * strideY)
            for col in stride(from: stepX / 2, to: w, by: stepX) {
                let lum = rowPtr[col]
                if lum > maxLuma { maxLuma = lum }
            }
        }
        let visible = maxLuma > 24

        lock.lock()
        if yPlane.count != yBytes { yPlane = [UInt8](repeating: 16, count: yBytes) }
        if uPlane.count != cBytes { uPlane = [UInt8](repeating: 128, count: cBytes) }
        if vPlane.count != cBytes { vPlane = [UInt8](repeating: 128, count: cBytes) }

        yPlane.withUnsafeMutableBufferPointer { dst in
            guard let base = dst.baseAddress else { return }
            if strideY == w {
                memcpy(base, i420.dataY, yBytes)
            } else {
                for row in 0..<h {
                    memcpy(base.advanced(by: row * w), i420.dataY.advanced(by: row * strideY), w)
                }
            }
        }
        uPlane.withUnsafeMutableBufferPointer { dst in
            guard let base = dst.baseAddress else { return }
            if strideU == cw {
                memcpy(base, i420.dataU, cBytes)
            } else {
                for row in 0..<ch {
                    memcpy(base.advanced(by: row * cw), i420.dataU.advanced(by: row * strideU), cw)
                }
            }
        }
        vPlane.withUnsafeMutableBufferPointer { dst in
            guard let base = dst.baseAddress else { return }
            if strideV == cw {
                memcpy(base, i420.dataV, cBytes)
            } else {
                for row in 0..<ch {
                    memcpy(base.advanced(by: row * cw), i420.dataV.advanced(by: row * strideV), cw)
                }
            }
        }

        frameWidth = w
        frameHeight = h
        chromaWidth = cw
        chromaHeight = ch
        hasNewFrame = true
        lock.unlock()

        onFrameStats?(w, h, visible)
    }

    // MARK: - MTKViewDelegate

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    private func ensureTexture(_ existing: inout MTLTexture?, width: Int, height: Int, device: MTLDevice) -> MTLTexture? {
        if let tex = existing, tex.width == width, tex.height == height {
            return tex
        }
        let desc = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .r8Unorm,
            width: width,
            height: height,
            mipmapped: false
        )
        desc.usage = [.shaderRead]
        let created = device.makeTexture(descriptor: desc)
        existing = created
        return created
    }

    func draw(in view: MTKView) {
        guard let device,
              let commandQueue,
              let pipelineState,
              let drawable = view.currentDrawable,
              let passDesc = view.currentRenderPassDescriptor else { return }

        lock.lock()
        let w = frameWidth
        let h = frameHeight
        let cw = chromaWidth
        let ch = chromaHeight
        if hasNewFrame && w > 0 && h > 0 && cw > 0 && ch > 0 {
            if let yt = ensureTexture(&yTex, width: w, height: h, device: device) {
                yPlane.withUnsafeBytes { ptr in
                    if let base = ptr.baseAddress {
                        yt.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: base, bytesPerRow: w)
                    }
                }
            }
            if let ut = ensureTexture(&uTex, width: cw, height: ch, device: device) {
                uPlane.withUnsafeBytes { ptr in
                    if let base = ptr.baseAddress {
                        ut.replace(region: MTLRegionMake2D(0, 0, cw, ch), mipmapLevel: 0, withBytes: base, bytesPerRow: cw)
                    }
                }
            }
            if let vt = ensureTexture(&vTex, width: cw, height: ch, device: device) {
                vPlane.withUnsafeBytes { ptr in
                    if let base = ptr.baseAddress {
                        vt.replace(region: MTLRegionMake2D(0, 0, cw, ch), mipmapLevel: 0, withBytes: base, bytesPerRow: cw)
                    }
                }
            }
            hasNewFrame = false
        }
        lock.unlock()

        passDesc.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1)
        passDesc.colorAttachments[0].loadAction = .clear

        guard let cmdBuf = commandQueue.makeCommandBuffer(),
              let enc = cmdBuf.makeRenderCommandEncoder(descriptor: passDesc) else { return }

        if let yTex, let uTex, let vTex, w > 0, h > 0 {
            let dw = max(1, drawable.texture.width)
            let dh = max(1, drawable.texture.height)
            let bw = Int(view.bounds.width.rounded())
            let bh = Int(view.bounds.height.rounded())
            if lastReportedDrawable != (dw, dh, bw, bh) {
                lastReportedDrawable = (dw, dh, bw, bh)
                onDrawableStats?(dw, dh, bw, bh)
            }
            let vpW = Double(dw)
            let vpH = Double(dh)
            enc.setViewport(MTLViewport(originX: 0, originY: 0, width: vpW, height: vpH, znear: 0.0, zfar: 1.0))

            let frameAspect = Double(w) / Double(h)
            let vpAspect = vpW / vpH

            let scaleX: Float
            let scaleY: Float
            if frameAspect > vpAspect {
                scaleX = 1.0
                scaleY = Float(vpAspect / frameAspect)
            } else {
                scaleX = Float(frameAspect / vpAspect)
                scaleY = 1.0
            }

            let vertices: [SIMD4<Float>] = [
                SIMD4(-scaleX,  scaleY, 0.0, 0.0),
                SIMD4(-scaleX, -scaleY, 0.0, 1.0),
                SIMD4( scaleX,  scaleY, 1.0, 0.0),
                SIMD4( scaleX, -scaleY, 1.0, 1.0),
            ]

            enc.setRenderPipelineState(pipelineState)
            enc.setVertexBytes(vertices, length: MemoryLayout<SIMD4<Float>>.stride * vertices.count, index: 0)
            enc.setFragmentTexture(yTex, index: 0)
            enc.setFragmentTexture(uTex, index: 1)
            enc.setFragmentTexture(vTex, index: 2)
            enc.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        }

        enc.endEncoding()
        cmdBuf.present(drawable)
        cmdBuf.commit()
    }
}

/// Native Apple TV WebRTC streaming engine for RomM Webstation / Selkies containers.
/// Connects `SelkiesWebRTCSignalingClient` -> `RTCPeerConnection` -> custom Metal YUV `MTKView`
/// + WebRTC audio + `RTCDataChannel` gamepad input (`js,c/b/a/h/d`) + `ws/room` multiplayer.
@MainActor
final class TvWebRTCStreamController: NSObject, ObservableObject {
    @Published private(set) var remoteVideoTrack: RTCVideoTrack?
    @Published private(set) var decodedFrameCount: Int = 0
    @Published private(set) var visibleFrameCount: Int = 0
    @Published private(set) var videoWidth: Int = 0
    @Published private(set) var videoHeight: Int = 0
    @Published private(set) var drawableWidth: Int = 0
    @Published private(set) var drawableHeight: Int = 0
    @Published private(set) var viewWidth: Int = 0
    @Published private(set) var viewHeight: Int = 0
    @Published private(set) var statusText: String = "Connecting WebRTC…"
    @Published private(set) var isConnected: Bool = false
    @Published private(set) var errorMessage: String?
    @Published private(set) var participants: [StreamRoomParticipant] = []

    let videoRenderer = WebRTCMetalRenderer()

    private static let factory: RTCPeerConnectionFactory = {
        // Configure WebRTC audio strictly for playback-only on Apple TV (never request microphone input).
        let rtcAudioCfg = RTCAudioSessionConfiguration.webRTC()
        rtcAudioCfg.category = AVAudioSession.Category.playback.rawValue
        rtcAudioCfg.categoryOptions = [.mixWithOthers]
        rtcAudioCfg.mode = AVAudioSession.Mode.default.rawValue
        RTCAudioSessionConfiguration.setWebRTC(rtcAudioCfg)

        RTCInitializeSSL()
        let videoEncoderFactory = RTCDefaultVideoEncoderFactory()
        let videoDecoderFactory = RTCDefaultVideoDecoderFactory()
        let factory = RTCPeerConnectionFactory(
            audioDeviceModuleType: .audioEngine,
            bypassVoiceProcessing: true,
            encoderFactory: videoEncoderFactory,
            decoderFactory: videoDecoderFactory,
            audioProcessingModule: nil
        )
        factory.audioDeviceModule.setEngineAvailability(
            RTCAudioEngineAvailability(isInputAvailable: false, isOutputAvailable: true)
        )
        return factory
    }()

    private let httpClient: RommHttpClient
    private let signaling: SelkiesWebRTCSignalingClient
    private var peerConnection: RTCPeerConnection?
    private var dataChannel: RTCDataChannel?
    private var pendingRemoteCandidates: [RTCIceCandidate] = []
    private var hasSetRemoteDescription = false

    // Differential gamepad state for ports 0..3
    private var connectedSlots: [Int: String] = [:]
    private var lastButtons: [Int: [Double]] = [:]
    private var lastAxes: [Int: [Double]] = [:]
    private var lastHeartbeatAt: TimeInterval = 0

    init(httpClient: RommHttpClient) {
        self.httpClient = httpClient
        self.signaling = SelkiesWebRTCSignalingClient(httpClient: httpClient)
        super.init()
    }

    deinit {
        signaling.disconnect()
        peerConnection?.close()
    }

    func connect(roomURL: URL, isJoiner: Bool, bitrateKbps: Int?) async {
        configureAudioSession()

        signaling.onStatus = { [weak self] msg in
            Task { @MainActor in self?.statusText = msg }
        }
        signaling.onError = { [weak self] err in
            Task { @MainActor in self?.errorMessage = err }
        }
        signaling.onParticipantsChanged = { [weak self] list in
            Task { @MainActor in self?.participants = list }
        }
        signaling.onRemoteSDP = { [weak self] remote in
            Task { @MainActor in self?.handleRemoteSDP(remote, bitrateKbps: bitrateKbps) }
        }
        signaling.onRemoteICE = { [weak self] ice in
            Task { @MainActor in self?.handleRemoteICE(ice) }
        }

        do {
            statusText = "Fetching stream session & ICE servers…"
            let (context, turn) = try await signaling.fetchBootstrap(roomURL: roomURL)
            // Create RTCPeerConnection BEFORE starting signaling so early SDP offers are never dropped!
            setupPeerConnection(iceServers: turn.iceServers)
            statusText = "Connecting to WebRTC signaling…"
            try signaling.startSignaling(
                roomURL: roomURL,
                context: context,
                isJoiner: isJoiner,
                pageWidth: 1920,
                pageHeight: 1080
            )
        } catch {
            errorMessage = "WebRTC bootstrap failed: \(error.localizedDescription)"
        }
    }

    func disconnect() {
        signaling.disconnect()
        if let old = remoteVideoTrack {
            old.remove(videoRenderer)
        }
        videoRenderer.reset()
        dataChannel?.close()
        dataChannel = nil
        peerConnection?.close()
        peerConnection = nil
        remoteVideoTrack = nil
        decodedFrameCount = 0
        visibleFrameCount = 0
        isConnected = false
        connectedSlots.removeAll()
        lastButtons.removeAll()
        lastAxes.removeAll()
    }

    func updateBitrate(_ kbps: Int?) {
        guard let kbps, kbps > 0 else { return }
        sendDataChannelText("SETTINGS,{\"video_bitrate\":\(kbps)}")
    }

    func updateResolution(width: Int?, height: Int?) {
        if let w = width, let h = height {
            sendDataChannelText("r,\(w)x\(h)")
        } else {
            sendDataChannelText("r,1920x1080")
        }
    }

    func assignSlot(publicId: String, slot: Int?) {
        signaling.assignMultiplayerSlot(viewerPublicId: publicId, slot: slot)
    }

    func releaseSlot(_ slot: Int) {
        signaling.releaseMultiplayerSlot(slot)
    }

    func pushGamepads(_ snapshots: [GamepadPortSnapshot?]) {
        guard let dc = dataChannel, dc.readyState == .open else { return }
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

        for cmd in commands {
            sendDataChannelText(cmd)
        }
    }

    // MARK: - PeerConnection Setup

    private func configureAudioSession() {
        Task.detached(priority: .userInitiated) {
            let session = AVAudioSession.sharedInstance()
            try? session.setCategory(.playback, mode: .default, options: [.mixWithOthers])
            try? session.setActive(true)
        }
    }

    private func setupPeerConnection(iceServers: [SelkiesIceServerConfig]) {
        let rtcServers = iceServers.map { cfg -> RTCIceServer in
            if let user = cfg.username, let cred = cfg.credential {
                return RTCIceServer(urlStrings: cfg.urls, username: user, credential: cred)
            }
            return RTCIceServer(urlStrings: cfg.urls)
        }
        let config = RTCConfiguration()
        config.iceServers = rtcServers
        config.sdpSemantics = .unifiedPlan
        config.continualGatheringPolicy = .gatherContinually

        let constraints = RTCMediaConstraints(mandatoryConstraints: nil, optionalConstraints: nil)
        peerConnection = Self.factory.peerConnection(with: config, constraints: constraints, delegate: self)
    }

    private func handleRemoteSDP(_ remote: SelkiesRemoteSDP, bitrateKbps: Int?) {
        guard let pc = peerConnection else { return }
        let sdpType: RTCSdpType = (remote.type.lowercased() == "offer") ? .offer : .answer
        let desc = RTCSessionDescription(type: sdpType, sdp: remote.sdp)

        pc.setRemoteDescription(desc) { [weak self] err in
            Task { @MainActor [weak self] in
                guard let self else { return }
                if let err {
                    self.errorMessage = "SDP error: \(err.localizedDescription)"
                    return
                }
                self.hasSetRemoteDescription = true
                for cand in self.pendingRemoteCandidates {
                    pc.add(cand) { _ in }
                }
                self.pendingRemoteCandidates.removeAll()

                if sdpType == .offer {
                    for transceiver in pc.transceivers {
                        transceiver.setDirection(.recvOnly, error: nil)
                    }
                    let answerConstraints = RTCMediaConstraints(mandatoryConstraints: nil, optionalConstraints: nil)
                    pc.answer(for: answerConstraints) { answer, ansErr in
                        Task { @MainActor [weak self] in
                            guard let self, let answer, ansErr == nil else {
                                self?.errorMessage = ansErr?.localizedDescription ?? "Failed to create WebRTC answer"
                                return
                            }
                            pc.setLocalDescription(answer) { setErr in
                                Task { @MainActor [weak self] in
                                    if let setErr {
                                        self?.errorMessage = setErr.localizedDescription
                                        return
                                    }
                                    self?.signaling.sendAnswerSDP(answer.sdp)
                                    self?.statusText = "Establishing media stream…"
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    private func handleRemoteICE(_ ice: SelkiesRemoteIceCandidate) {
        let candidate = RTCIceCandidate(sdp: ice.candidate, sdpMLineIndex: ice.sdpMLineIndex, sdpMid: ice.sdpMid)
        if hasSetRemoteDescription, let pc = peerConnection {
            pc.add(candidate) { _ in }
        } else {
            pendingRemoteCandidates.append(candidate)
        }
    }

    private func sendDataChannelText(_ text: String) {
        guard let dc = dataChannel, dc.readyState == .open,
              let data = text.data(using: .utf8) else { return }
        dc.sendData(RTCDataBuffer(data: data, isBinary: false))
    }
}

extension TvWebRTCStreamController: RTCPeerConnectionDelegate {
    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didChange stateChanged: RTCSignalingState) {}

    private func attachRemoteVideoTrack(_ track: RTCVideoTrack) {
        if remoteVideoTrack === track { return }
        if let old = remoteVideoTrack {
            old.remove(videoRenderer)
        }
        track.isEnabled = true
        videoRenderer.onFrameStats = { [weak self] width, height, visible in
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.decodedFrameCount += 1
                if visible { self.visibleFrameCount += 1 }
                if self.videoWidth != width || self.videoHeight != height {
                    self.videoWidth = width
                    self.videoHeight = height
                    rtcLog.info("WebRTC video frame received: \(width)x\(height), visible=\(visible)")
                }
                if !self.isConnected { self.isConnected = true }
            }
        }
        videoRenderer.onDrawableStats = { [weak self] dw, dh, bw, bh in
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.drawableWidth = dw
                self.drawableHeight = dh
                self.viewWidth = bw
                self.viewHeight = bh
                rtcLog.info("WebRTC Metal viewport: drawable=\(dw)x\(dh), bounds=\(bw)x\(bh)")
            }
        }
        track.add(videoRenderer)
        remoteVideoTrack = track
        statusText = "Waiting for video frames…"
        rtcLog.info("Attached remote RTCVideoTrack \(track.trackId)")
    }

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didAdd stream: RTCMediaStream) {
        if let track = stream.videoTracks.first {
            Task { @MainActor [weak self] in
                self?.attachRemoteVideoTrack(track)
            }
        }
    }

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didRemove stream: RTCMediaStream) {}
    nonisolated func peerConnectionShouldNegotiate(_ peerConnection: RTCPeerConnection) {}

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didChange newState: RTCIceConnectionState) {
        Task { @MainActor [weak self] in
            switch newState {
            case .connected, .completed:
                self?.isConnected = true
                self?.statusText = "Streaming"
            case .failed:
                self?.errorMessage = "WebRTC connection failed. Check network or TURN server."
            case .disconnected:
                self?.statusText = "Reconnecting…"
            default:
                break
            }
        }
    }

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didChange newState: RTCIceGatheringState) {}

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didGenerate candidate: RTCIceCandidate) {
        Task { @MainActor [weak self] in
            self?.signaling.sendLocalICE(
                candidate: candidate.sdp,
                sdpMLineIndex: candidate.sdpMLineIndex,
                sdpMid: candidate.sdpMid
            )
        }
    }

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didRemove candidates: [RTCIceCandidate]) {}

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didOpen dataChannel: RTCDataChannel) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            self.dataChannel = dataChannel
            dataChannel.delegate = self
            if dataChannel.readyState == .open {
                self.sendInitialSettings()
            }
        }
    }

    nonisolated func peerConnection(_ peerConnection: RTCPeerConnection, didAdd rtpReceiver: RTCRtpReceiver, streams mediaStreams: [RTCMediaStream]) {
        if let videoTrack = rtpReceiver.track as? RTCVideoTrack {
            Task { @MainActor [weak self] in
                self?.attachRemoteVideoTrack(videoTrack)
            }
        }
    }

    @MainActor
    private func sendInitialSettings() {
        sendDataChannelText("SETTINGS,{\"framerate\":60,\"scaling_dpi\":96,\"displayScale\":1,\"useCssScaling\":true,\"color_scheme\":\"dark\"}")
    }
}

extension TvWebRTCStreamController: RTCDataChannelDelegate {
    nonisolated func dataChannelDidChangeState(_ dataChannel: RTCDataChannel) {
        if dataChannel.readyState == .open {
            Task { @MainActor [weak self] in
                self?.sendInitialSettings()
            }
        }
    }

    nonisolated func dataChannel(_ dataChannel: RTCDataChannel, didReceiveMessageWith buffer: RTCDataBuffer) {
        guard !buffer.isBinary, let text = String(data: buffer.data, encoding: .utf8) else { return }
        if text.hasPrefix("ping,") || text.contains("\"type\":\"ping\"") {
            let ts = String(format: "%.3f", Date().timeIntervalSince1970)
            Task { @MainActor [weak self] in
                self?.sendDataChannelText("pong,\(ts)")
            }
        }
    }
}

/// `MTKView` subclass that keeps `layer.contentsScale` and `drawableSize` strictly synchronized
/// with `bounds` and screen scale on 4K Apple TV hardware.
final class FullscreenMTKView: MTKView {
    override func layoutSubviews() {
        super.layoutSubviews()
        let scale = window?.screen.scale ?? UIScreen.main.scale
        if contentScaleFactor != scale {
            contentScaleFactor = scale
        }
        if layer.contentsScale != scale {
            layer.contentsScale = scale
        }
        let targetW = max(1, (bounds.width * scale).rounded())
        let targetH = max(1, (bounds.height * scale).rounded())
        if drawableSize.width != targetW || drawableSize.height != targetH {
            drawableSize = CGSize(width: targetW, height: targetH)
        }
    }
}

/// Hardware-accelerated Metal video view rendering frames from `WebRTCMetalRenderer`.
struct WebRTCVideoView: UIViewRepresentable {
    let renderer: WebRTCMetalRenderer

    func makeUIView(context: Context) -> FullscreenMTKView {
        let view = FullscreenMTKView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        view.colorPixelFormat = .bgra8Unorm
        view.framebufferOnly = true
        view.autoResizeDrawable = false
        view.contentMode = .scaleAspectFit
        view.preferredFramesPerSecond = 60
        view.enableSetNeedsDisplay = false
        view.isPaused = false
        view.clearColor = MTLClearColorMake(0, 0, 0, 1)
        view.backgroundColor = .black
        view.delegate = renderer
        return view
    }

    func updateUIView(_ uiView: FullscreenMTKView, context: Context) {
        if uiView.delegate !== renderer {
            uiView.delegate = renderer
        }
        uiView.isPaused = false
    }
}
