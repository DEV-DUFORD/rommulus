import SwiftUI
import UIKit
import WebKit
import RomMulusCore

/// Tracks whether a claimed host streaming session has been released so teardown
/// (`exitStream`, cancel, error, or `.onDisappear`) releases it reliably once.
final class StreamReleaseGuard {
    private let lock = NSLock()
    var hasClaimed: Bool = false
    var isReleased: Bool = false

    func markClaimed() {
        lock.lock()
        hasClaimed = true
        isReleased = false
        lock.unlock()
    }

    func beginRelease() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard hasClaimed && !isReleased else { return false }
        isReleased = true
        return true
    }
}

struct StreamingView: View {
    let container: AppContainer
    let launchRequest: StreamLaunchRequest

    @Environment(\.dismiss) private var dismiss
    @Environment(\.rommPalette) private var palette
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @EnvironmentObject private var watchHost: WatchControllerHost

    @StateObject private var gamepadManager = PhysicalGamepadManager()
    @StateObject private var touchInput = TouchInputState()
    @State private var navSuspendToken = UUID()

    @State private var phase: StreamPhase = .claiming("Claiming streaming container…")
    @State private var roomURL: URL?
    @State private var claimedPlatform: String
    @State private var claimedContainer: String?
    @State private var claimedAt: String?
    @State private var isHostSession: Bool

    @State private var isPaused = false
    @State private var pauseFocusIndex = 0
    @State private var lastPauseNavState = (up: false, down: false, a: false, b: false)
    @State private var showTouchEditor = false
    @State private var videoOptions: EmulationVideoOptions
    @State private var touchLayout: ConsoleTouchLayout
    @State private var isLandscape = true
    @State private var selectedBitrateKbps: Int?
    @State private var selectedResolution: StreamResolutionOption = StreamResolutionOption.presets[0]
    @State private var selectedPacingMode: StreamPacingMode
    @State private var rumbleEnabled: Bool
    @State private var participants: [StreamRoomParticipant] = []
    @State private var lastAutoAssignedHostPortCount: Int = 1
    @State private var toastMessage: String?
    @State private var isExiting = false

    @State private var webViewCoordinator = StreamingWebViewBridge()
    @State private var releaseGuard = StreamReleaseGuard()
    @State private var heartbeatTask: Task<Void, Never>?
    @State private var gamepadTimer: Timer?

    private static let streamTouchCoreId = "streaming_xbox360"

    enum StreamPhase: Equatable {
        case claiming(String)
        case streaming
        case error(String)
    }

    init(container: AppContainer, launchRequest: StreamLaunchRequest) {
        self.container = container
        self.launchRequest = launchRequest
        _claimedPlatform = State(initialValue: launchRequest.platform)
        _claimedContainer = State(initialValue: launchRequest.joinContainer)
        _isHostSession = State(initialValue: launchRequest.joinContainer == nil)
        _videoOptions = State(initialValue: container.videoOptions)
        let defaults = DefaultTouchLayouts.layout(forCoreId: Self.streamTouchCoreId, landscape: true)
        let saved = container.storage.touchLayoutOverride(layoutId: defaults.layoutId)
        _touchLayout = State(initialValue: TouchLayoutMigration.applyOrReset(defaults: defaults, saved: saved))
        _selectedBitrateKbps = State(initialValue: container.storage.streamBitrateKbps)
        _selectedPacingMode = State(initialValue: container.storage.streamPacingMode)
        _rumbleEnabled = State(initialValue: container.storage.streamRumbleEnabled)
    }

    private var localControllerCount: Int {
        min(4, max(1, gamepadManager.connectedControllers.count + (watchHost.isConnected ? 1 : 0)))
    }

    private func autoAssignHostLocalPortsIfNeeded(list: [StreamRoomParticipant]) {
        guard isHostSession else { return }
        let count = localControllerCount
        guard count > 1, count > lastAutoAssignedHostPortCount else { return }
        guard let host = list.first(where: { $0.isHost }) else { return }
        let (missing, script) = StreamMultiplayerRoom.assignHostLocalPortsJS(
            host: host,
            controllerCount: count,
            participants: list
        )
        lastAutoAssignedHostPortCount = count
        if !script.isEmpty {
            webViewCoordinator.evaluate(script)
            showToast("Enabled Ports 1–\(count) for local controllers")
        } else if missing.isEmpty {
            // Host already holds all required local ports.
        }
    }

    private var shouldShowTouchOverlay: Bool {
        switch videoOptions.touchControlsVisibility {
        case .alwaysOn:
            return true
        case .off:
            return false
        case .autoHideWithGamepad:
            return (!gamepadManager.hasPhysicalGamepad && !watchHost.isConnected)
                || videoOptions.showTouchControlsWhenGamepadConnected
        }
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            switch phase {
            case .claiming(let message):
                VStack(spacing: 16) {
                    ProgressView()
                        .scaleEffect(1.3)
                        .tint(palette.romm400)
                    Text(launchRequest.romTitle)
                        .font(.title3.bold())
                        .foregroundStyle(.white)
                    Text(message)
                        .font(.subheadline)
                        .foregroundStyle(.white.opacity(0.75))
                    Button("Cancel", role: .cancel) {
                        exitStream(saveAndExit: false)
                    }
                    .buttonStyle(.bordered)
                    .padding(.top, 12)
                }
                .padding(24)

            case .streaming:
                if let url = roomURL {
                    GeometryReader { geo in
                        let nowLandscape = geo.size.width >= geo.size.height
                        let fullScreenStream = nowLandscape || !shouldShowTouchOverlay
                        ZStack {
                            VStack(spacing: 0) {
                                StreamingWebView(
                                    url: url,
                                    allowedOrigin: RommServerAddress.webOrigin(from: url.absoluteString) ?? "",
                                    cookies: container.httpClient.cookies(for: url),
                                    initialPacingMode: selectedPacingMode,
                                    bridge: webViewCoordinator,
                                    onParticipantsUpdated: { list in
                                        participants = list
                                        autoAssignHostLocalPortsIfNeeded(list: list)
                                    }
                                )
                                .frame(
                                    width: geo.size.width,
                                    height: fullScreenStream ? geo.size.height : geo.size.height * 0.46
                                )
                                if !fullScreenStream {
                                    Spacer(minLength: 0)
                                }
                            }
                            .frame(width: geo.size.width, height: geo.size.height, alignment: .top)

                            if shouldShowTouchOverlay && !isPaused {
                                TouchControllerOverlayView(
                                    layout: touchLayout,
                                    inputState: touchInput,
                                    hapticsEnabled: videoOptions.touchHapticsEnabled
                                ) {
                                    touchInput.resetAll()
                                    isPaused = true
                                }
                                .frame(width: geo.size.width, height: geo.size.height)
                            } else if !isPaused {
                                // Compact floating menu button when touch controls are hidden
                                VStack {
                                    HStack {
                                        Spacer()
                                        Button {
                                            isPaused = true
                                        } label: {
                                            Image(systemName: "line.3.horizontal")
                                                .font(.system(size: 16, weight: .bold))
                                                .foregroundStyle(.white)
                                                .padding(10)
                                                .background(Color.black.opacity(0.55))
                                                .clipShape(Circle())
                                                .overlay(Circle().stroke(Color.white.opacity(0.35), lineWidth: 1))
                                        }
                                        .padding(14)
                                        .accessibilityLabel("Stream Pause Menu")
                                    }
                                    Spacer()
                                }
                                .frame(width: geo.size.width, height: geo.size.height)
                            }
                        }
                        .onAppear {
                            isLandscape = nowLandscape
                            reloadTouchLayout(landscape: nowLandscape)
                        }
                        .onChange(of: nowLandscape) { landscape in
                            isLandscape = landscape
                            reloadTouchLayout(landscape: landscape)
                        }
                    }
                    .ignoresSafeArea()
                }

            case .error(let msg):
                VStack(spacing: 16) {
                    Image(systemName: "antenna.radiowaves.left.and.right.slash")
                        .font(.system(size: 44))
                        .foregroundStyle(.orange)
                    Text("Streaming Unavailable")
                        .font(.title3.bold())
                        .foregroundStyle(.white)
                    Text(msg)
                        .font(.footnote)
                        .foregroundStyle(.white.opacity(0.8))
                        .multilineTextAlignment(.center)
                    Button("Back to Library") {
                        exitStream(saveAndExit: false)
                    }
                    .buttonStyle(.borderedProminent)
                }
                .padding(24)
            }

            if let toast = toastMessage {
                VStack {
                    Text(toast)
                        .font(.caption.bold())
                        .foregroundStyle(.white)
                        .padding(.horizontal, 14)
                        .padding(.vertical, 8)
                        .background(Color.black.opacity(0.8))
                        .clipShape(Capsule())
                        .padding(.top, 24)
                    Spacer()
                }
            }

            if isPaused && phase == .streaming {
                streamPauseOverlay
            }
        }
        .statusBarHidden(true)
        .persistentSystemOverlays(.hidden)
        .watchPairBanner(watchHost)
        .onAppear {
            gamepadNavigator.suspend(token: navSuspendToken)
            UIApplication.shared.isIdleTimerDisabled = true
            watchHost.setActiveGame(
                WatchGameContext(
                    title: launchRequest.romTitle,
                    platformSlug: launchRequest.platform,
                    layoutKind: .streaming
                )
            )
        }
        .task {
            await startStreamingSession()
        }
        .onChange(of: watchHost.isConnected) { _ in
            autoAssignHostLocalPortsIfNeeded(list: participants)
        }
        .onChange(of: gamepadManager.connectedControllers.count) { _ in
            autoAssignHostLocalPortsIfNeeded(list: participants)
        }
        .onDisappear {
            watchHost.setActiveGame(nil)
            UIApplication.shared.isIdleTimerDisabled = false
            gamepadNavigator.resume(token: navSuspendToken)
            cleanupTimers()
            webViewCoordinator.disconnect()
            // Guaranteed fallback release if the view disappears (e.g. swipe/back/system dismissal)
            // while a host claim is still open on the RomM server.
            if isHostSession && releaseGuard.beginRelease() {
                let client = container.httpClient
                let origin = container.origin
                let plat = claimedPlatform
                let cont = claimedContainer
                let cat = claimedAt
                Task.detached(priority: .userInitiated) {
                    await Self.performServerRelease(
                        client: client,
                        origin: origin,
                        platform: plat,
                        container: cont,
                        claimedAt: cat,
                        saveAndExit: false
                    )
                }
            }
        }
        .fullScreenCover(isPresented: $showTouchEditor) {
            let lDefaults = DefaultTouchLayouts.layout(forCoreId: Self.streamTouchCoreId, landscape: true)
            let lCurrent = TouchLayoutMigration.applyOrReset(
                defaults: lDefaults,
                saved: container.storage.touchLayoutOverride(layoutId: lDefaults.layoutId)
            )
            let pDefaults = DefaultTouchLayouts.layout(forCoreId: Self.streamTouchCoreId, landscape: false)
            let pCurrent = TouchLayoutMigration.applyOrReset(
                defaults: pDefaults,
                saved: container.storage.touchLayoutOverride(layoutId: pDefaults.layoutId)
            )
            TouchLayoutEditorView(
                coreId: Self.streamTouchCoreId,
                initialLandscape: isLandscape,
                landscapeDefaults: lDefaults,
                landscapeCurrent: lCurrent,
                portraitDefaults: pDefaults,
                portraitCurrent: pCurrent,
                onSave: { landscapeDoc, portraitDoc in
                    container.storage.saveTouchLayoutOverride(landscapeDoc)
                    container.storage.saveTouchLayoutOverride(portraitDoc)
                    reloadTouchLayout(landscape: isLandscape)
                },
                onResetOrientation: { resetLandscape in
                    let targetId = resetLandscape ? lDefaults.layoutId : pDefaults.layoutId
                    container.storage.resetTouchLayoutOverride(layoutId: targetId)
                    reloadTouchLayout(landscape: isLandscape)
                }
            )
        }
    }

    private func reloadTouchLayout(landscape: Bool) {
        let defaults = DefaultTouchLayouts.layout(forCoreId: Self.streamTouchCoreId, landscape: landscape)
        let saved = container.storage.touchLayoutOverride(layoutId: defaults.layoutId)
        touchLayout = TouchLayoutMigration.applyOrReset(defaults: defaults, saved: saved)
    }

    // MARK: - In-Stream Pause Menu

    private var streamPauseOverlay: some View {
        ZStack {
            Color.black.opacity(0.75).ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(alignment: .leading, spacing: 14) {
                        HStack {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(launchRequest.romTitle)
                                    .font(.headline)
                                    .foregroundStyle(.white)
                                Text(isHostSession ? "Remote Stream · \(claimedPlatform.uppercased())" : "Joined Multiplayer Stream")
                                    .font(.caption)
                                    .foregroundStyle(.white.opacity(0.7))
                            }
                            Spacer()
                            Button("Resume") { isPaused = false }
                                .buttonStyle(.borderedProminent)
                                .tint(palette.romm500)
                                .overlay(streamPauseFocusRing(0))
                        }
                        .id("spause-0")

                    Divider().overlay(Color.white.opacity(0.2))

                    // Video Bitrate
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Video Bitrate").font(.caption.bold()).foregroundStyle(.white.opacity(0.8))
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 8) {
                                ForEach(StreamBitrateOption.presets) { opt in
                                    Button(opt.label) {
                                        selectedBitrateKbps = opt.kbps
                                        container.storage.streamBitrateKbps = opt.kbps
                                        webViewCoordinator.evaluate(GamepadInjectionScript.setStreamBitrateJS(kbps: opt.kbps))
                                        showToast("Bitrate set to \(opt.label)")
                                    }
                                    .buttonStyle(.borderedProminent)
                                    .tint(selectedBitrateKbps == opt.kbps ? palette.romm500 : Color.white.opacity(0.15))
                                    .font(.caption2.bold())
                                }
                            }
                        }
                    }

                    // Stream Resolution (4:3 & 16:9 presets)
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Stream Resolution").font(.caption.bold()).foregroundStyle(.white.opacity(0.8))
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 8) {
                                ForEach(StreamResolutionOption.presets) { res in
                                    Button(res.label) {
                                        selectedResolution = res
                                        webViewCoordinator.evaluate(GamepadInjectionScript.setStreamResolutionJS(width: res.width, height: res.height))
                                        showToast("Resolution set to \(res.label)")
                                    }
                                    .buttonStyle(.borderedProminent)
                                    .tint(selectedResolution == res ? palette.romm500 : Color.white.opacity(0.15))
                                    .font(.caption2.bold())
                                }
                            }
                        }
                    }

                    // Wi-Fi Stutter Smoothing (WebRTC frame pacing for iPad/iOS AWDL Wi-Fi blackouts)
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Wi-Fi Stutter Smoothing").font(.caption.bold()).foregroundStyle(.white.opacity(0.8))
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 8) {
                                ForEach(StreamPacingMode.allCases) { mode in
                                    Button(mode.label) {
                                        selectedPacingMode = mode
                                        container.storage.streamPacingMode = mode
                                        webViewCoordinator.evaluate(StreamPacingScript.setPacingModeJS(mode))
                                        showToast("Stutter smoothing: \(mode.label)")
                                    }
                                    .buttonStyle(.borderedProminent)
                                    .tint(selectedPacingMode == mode ? palette.romm500 : Color.white.opacity(0.15))
                                    .font(.caption2.bold())
                                }
                            }
                        }
                    }

                    // Live Save States (host only when container supports live states)
                    if isHostSession && (launchRequest.containerConfig?.supportsLiveStates ?? true) {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Live Save States").font(.caption.bold()).foregroundStyle(.white.opacity(0.8))
                            HStack(spacing: 8) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Save \(slot)") {
                                        Task { await triggerLiveState(save: true, slot: slot) }
                                    }
                                    .buttonStyle(.bordered)
                                    .font(.caption2.bold())
                                }
                            }
                            HStack(spacing: 8) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Load \(slot)") {
                                        Task { await triggerLiveState(save: false, slot: slot) }
                                    }
                                    .buttonStyle(.bordered)
                                    .font(.caption2.bold())
                                }
                            }
                        }
                    }

                    // Host Controller Ports 1-4 assignment (multiplayer sessions or >1 local controllers)
                    if isHostSession && !participants.isEmpty && (launchRequest.multiplayer || participants.count > 1 || localControllerCount > 1) {
                        VStack(alignment: .leading, spacing: 8) {
                            Text("Controller Ports (1–4)")
                                .font(.caption.bold())
                                .foregroundStyle(.white.opacity(0.8))

                            if localControllerCount > 1, let host = participants.first(where: { $0.isHost }) {
                                Button("Assign Ports 1–\(localControllerCount) to Host") {
                                    let (missing, script) = StreamMultiplayerRoom.assignHostLocalPortsJS(
                                        host: host,
                                        controllerCount: localControllerCount,
                                        participants: participants
                                    )
                                    if !script.isEmpty {
                                        webViewCoordinator.evaluate(script)
                                        showToast("Assigned Ports 1–\(localControllerCount) to \(host.username)")
                                    } else if missing.isEmpty {
                                        showToast("Ports 1–\(localControllerCount) already assigned to \(host.username)")
                                    }
                                }
                                .buttonStyle(.borderedProminent)
                                .tint(palette.romm500)
                                .font(.caption2.bold())
                            }

                            ForEach(participants) { player in
                                VStack(alignment: .leading, spacing: 6) {
                                    HStack {
                                        Text(player.username + (player.isHost ? " (Host)" : ""))
                                            .font(.caption.weight(.semibold))
                                            .foregroundStyle(.white)
                                        Spacer()
                                        Text(player.slots.isEmpty ? "Spectating" : "Ports: \(player.slots.map(String.init).joined(separator: ", "))")
                                            .font(.caption2)
                                            .foregroundStyle(palette.romm300)
                                    }
                                    HStack(spacing: 6) {
                                        ForEach(1...4, id: \.self) { port in
                                            let holds = player.holdsPort(port)
                                            Button("P\(port)") {
                                                let js = holds
                                                    ? StreamMultiplayerRoom.unassignPortJS(holder: player, port: port)
                                                    : StreamMultiplayerRoom.assignSlotJS(publicId: player.publicId, slot: port)
                                                webViewCoordinator.evaluate(js)
                                            }
                                            .buttonStyle(.borderedProminent)
                                            .tint(holds ? Color.green : Color.white.opacity(0.15))
                                            .font(.caption2.bold())
                                        }
                                    }
                                }
                                .padding(10)
                                .background(Color.white.opacity(0.08))
                                .clipShape(RoundedRectangle(cornerRadius: 10))
                            }
                        }
                    }

                    Toggle("On-Screen Xbox 360 Controls", isOn: Binding(
                        get: { shouldShowTouchOverlay },
                        set: { enabled in
                            videoOptions.touchControlsVisibility = enabled ? .alwaysOn : .off
                            videoOptions.showTouchControlsWhenGamepadConnected = enabled
                            container.setVideoOptions(videoOptions)
                        }
                    ))
                    .foregroundStyle(.white)
                    .font(.subheadline)
                    .tint(palette.romm500)

                    if TouchHaptics.supportsDeviceHaptics {
                        Toggle("Vibrate on Touch Press", isOn: Binding(
                            get: { videoOptions.touchHapticsEnabled },
                            set: { enabled in
                                videoOptions.touchHapticsEnabled = enabled
                                container.setVideoOptions(videoOptions)
                            }
                        ))
                        .foregroundStyle(.white)
                        .font(.subheadline)
                        .tint(palette.romm500)
                    }

                    Button {
                        showTouchEditor = true
                    } label: {
                        Label("Customize On-Screen Layout", systemImage: "hand.tap")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.bordered)

                    Toggle("Controller Rumble", isOn: $rumbleEnabled)
                        .foregroundStyle(.white)
                        .font(.subheadline)
                        .onChange(of: rumbleEnabled) { val in
                            container.storage.streamRumbleEnabled = val
                        }

                    Divider().overlay(Color.white.opacity(0.2))

                    if isHostSession {
                        Button {
                            exitStream(saveAndExit: true)
                        } label: {
                            if isExiting {
                                ProgressView().tint(.white).frame(maxWidth: .infinity).padding(.vertical, 8)
                            } else {
                                Label("Save & Exit", systemImage: "square.and.arrow.up")
                                    .frame(maxWidth: .infinity)
                                    .padding(.vertical, 8)
                            }
                        }
                        .buttonStyle(.borderedProminent)
                        .tint(.green)
                        .disabled(isExiting)
                        .overlay(streamPauseFocusRing(1))
                        .id("spause-1")

                        Button(role: .destructive) {
                            exitStream(saveAndExit: false)
                        } label: {
                            Text("Exit Without Save State")
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 6)
                        }
                        .buttonStyle(.bordered)
                        .disabled(isExiting)
                        .overlay(streamPauseFocusRing(2))
                        .id("spause-2")
                    } else {
                        Button(role: .destructive) {
                            dismiss()
                        } label: {
                            Text("Leave Multiplayer Session")
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 8)
                        }
                        .buttonStyle(.borderedProminent)
                        .overlay(streamPauseFocusRing(1))
                        .id("spause-1")
                    }

                    if gamepadManager.hasPhysicalGamepad {
                        Text("D-Pad: Navigate · A: Select · B: Resume")
                            .font(.caption2)
                            .foregroundStyle(.white.opacity(0.6))
                    }
                }
                .padding(20)
                .frame(maxWidth: 420)
                .background(palette.ink.opacity(0.95))
                .overlay(RoundedRectangle(cornerRadius: 20).stroke(palette.romm400.opacity(0.45), lineWidth: 1))
                .clipShape(RoundedRectangle(cornerRadius: 20))
                .padding(20)
            }
            .onChange(of: pauseFocusIndex) { idx in
                withAnimation(.easeOut(duration: 0.16)) {
                    proxy.scrollTo("spause-\(idx)", anchor: .center)
                }
            }
            }
        }
    }

    // MARK: - Session Lifecycle

    private func startStreamingSession() async {
        let origin = container.origin

        if let joinContainer = launchRequest.joinContainer {
            phase = .claiming("Joining live multiplayer session…")
            switch await RommStreamingApi.joinSession(
                client: container.httpClient,
                origin: origin,
                platform: launchRequest.platform,
                container: joinContainer
            ) {
            case .success(let joined):
                guard let resolved = RommStreamingApi.resolveRoomUrl(origin: origin, rawHost: joined.host),
                      let url = URL(string: resolved) else {
                    phase = .error("Server returned an invalid room URL.")
                    return
                }
                roomURL = url
                phase = .streaming
                startGamepadLoop()
            case .failure(let err):
                phase = .error("Could not join multiplayer session: \(err)")
            }
            return
        }

        // Host session: resolve resume target -> claim -> poll status until ready
        phase = .claiming("Resolving save / state…")
        var stateId: Int64? = nil
        var saveId: Int64? = nil
        if let cfg = launchRequest.containerConfig {
            let targets = await RommStreamingApi.resolveClaimTargets(
                client: container.httpClient,
                origin: origin,
                romId: launchRequest.romId,
                container: cfg,
                choice: launchRequest.resumeChoice
            )
            stateId = targets.stateId
            saveId = targets.saveId
        }

        phase = .claiming("Claiming remote container…")
        let claimRes = await RommStreamingApi.claimSession(
            client: container.httpClient,
            origin: origin,
            romId: launchRequest.romId,
            stateId: stateId,
            saveId: saveId,
            multiplayer: launchRequest.multiplayer
        )

        switch claimRes {
        case .claimed(let claim):
            claimedPlatform = claim.platform.isEmpty ? launchRequest.platform : claim.platform
            claimedContainer = claim.container
            claimedAt = claim.claimedAt
            releaseGuard.markClaimed()
        case .containerBusy(let msg, let romName):
            phase = .error(romName.map { "\(msg) (Currently running: \($0))" } ?? msg)
            return
        case .forbidden(let detail):
            phase = .error(detail ?? "You do not have permission to start a streaming session.")
            return
        case .memoryCardImportRequired(_, let summary, let reason):
            phase = .error(summary ?? reason ?? "Memory card import confirmation required on the RomM web UI.")
            return
        case .failure(let err):
            phase = .error("Failed to claim container: \(err)")
            return
        }

        // Poll status up to 90s for room URL (matches Android StreamingActivity.pollUntilReady:
        // RomM emits status="active" once host is ready, so launch as soon as host resolves).
        let deadline = Date().addingTimeInterval(90)
        while !Task.isCancelled && Date() < deadline {
            switch await RommStreamingApi.fetchStatus(
                client: container.httpClient,
                origin: origin,
                platform: claimedPlatform,
                claimedAt: claimedAt
            ) {
            case .success(let status):
                if status.status.lowercased() == "ended" {
                    phase = .error(status.terminationReason ?? "Streaming session ended before launch completed.")
                    return
                }
                if let rawHost = status.host, !rawHost.isEmpty,
                   let resolved = RommStreamingApi.resolveRoomUrl(origin: origin, rawHost: rawHost),
                   let url = URL(string: resolved) {
                    roomURL = url
                    phase = .streaming
                    startHeartbeatLoop()
                    startGamepadLoop()
                    return
                }
                if let reason = status.terminationReason, !reason.isEmpty {
                    phase = .error("Stream ended: \(reason)")
                    return
                }
                if let ext = status.extractionPhase, !ext.isEmpty {
                    phase = .claiming("Preparing game: \(ext)…")
                } else {
                    let st = status.status.isEmpty ? "starting" : status.status
                    phase = .claiming("Starting \(claimedPlatform.uppercased()) container (\(st))…")
                }
            case .failure(.authExpired):
                container.logout()
                dismiss()
                return
            case .failure:
                break
            }
            try? await Task.sleep(nanoseconds: 1_200_000_000)
        }
        phase = .error("Timed out waiting for streaming container to become ready.")
    }

    private func startHeartbeatLoop() {
        heartbeatTask?.cancel()
        heartbeatTask = Task {
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 25_000_000_000)
                if Task.isCancelled { return }
                let res = await RommStreamingApi.heartbeat(
                    client: container.httpClient,
                    origin: container.origin,
                    platform: claimedPlatform,
                    container: claimedContainer,
                    claimedAt: claimedAt
                )
                if case .success(let status) = res, status.status.lowercased() == "ended" {
                    let reason = status.terminationReason ?? "Streaming session ended on the server."
                    await MainActor.run {
                        if !isExiting {
                            cleanupTimers()
                            webViewCoordinator.disconnect()
                            phase = .error(reason)
                        }
                    }
                    return
                }
            }
        }
    }

    private func startGamepadLoop() {
        gamepadTimer?.invalidate()
        let shortcut = container.storage.streamPauseShortcut
        let loopStartedAt = Date().timeIntervalSinceReferenceDate
        var lastSentJson: String?
        var lastSentAt: TimeInterval = 0

        gamepadTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { _ in
            Task { @MainActor in
                var snaps = gamepadManager.pollSnapshots()
                if gamepadManager.consumePauseShortcut(shortcut: shortcut, snapshots: snaps)
                    || watchHost.consumePauseRequest() {
                    touchInput.resetAll()
                    isPaused.toggle()
                    if isPaused {
                        pauseFocusIndex = 0
                        lastPauseNavState = (false, false, true, true)
                    }
                    return
                }
                if isPaused {
                    handleStreamPauseGamepad(snapshots: snaps)
                    return
                }

                // Assign distinct ports 0..<4 across physical gamepads and connected Apple Watch.
                let activePhysical = snaps.compactMap { ($0?.connected == true) ? $0 : nil }
                if watchHost.isConnected {
                    let watchPort = min(max(0, watchHost.assignedPort - 1), 3)
                    let watchButtons = WatchRetroPadBit.w3cButtons(fromRetroPadMask: watchHost.currentRetroPadMask)
                    var reassigned: [GamepadPortSnapshot?] = [nil, nil, nil, nil]
                    var physIdx = 0
                    for port in 0..<4 {
                        if port == watchPort {
                            reassigned[port] = GamepadPortSnapshot(
                                port: port,
                                id: "RomMulus Apple Watch Controller",
                                connected: true,
                                buttons: watchButtons,
                                axes: [0, 0, 0, 0],
                                pressedCodes: []
                            )
                        } else if physIdx < activePhysical.count {
                            let phys = activePhysical[physIdx]
                            physIdx += 1
                            reassigned[port] = GamepadPortSnapshot(
                                port: port,
                                id: phys.id,
                                connected: true,
                                buttons: phys.buttons,
                                axes: phys.axes,
                                pressedCodes: phys.pressedCodes
                            )
                        }
                    }
                    snaps = reassigned
                }

                // Merge virtual Xbox 360 touch controller into Port 0 when on-screen controls are active.
                if shouldShowTouchOverlay {
                    let touchSnap = touchInput.w3cGamepadSnapshot(port: 0)
                    if let existing = snaps[0], existing.connected {
                        let mergedButtons = zip(existing.buttons, touchSnap.buttons).map { max($0, $1) }
                        let mergedAxes = zip(existing.axes, touchSnap.axes).map { abs($1) > abs($0) ? $1 : $0 }
                        snaps[0] = GamepadPortSnapshot(
                            port: 0,
                            id: existing.id,
                            connected: true,
                            buttons: mergedButtons,
                            axes: mergedAxes,
                            pressedCodes: existing.pressedCodes
                        )
                    } else {
                        snaps[0] = touchSnap
                    }
                }

                let json = GamepadInjectionScript.serializeSnapshots(snaps)
                let now = Date().timeIntervalSinceReferenceDate
                // Refresh every 0.5s during the first 6s while Selkies's iframe boots, then only
                // cross WKWebView XPC when controller state actually changes (or a 2s keepalive).
                let keepaliveInterval = (now - loopStartedAt < 6.0) ? 0.5 : 2.0
                if json == lastSentJson && (now - lastSentAt) < keepaliveInterval {
                    return
                }
                lastSentJson = json
                lastSentAt = now
                let escaped = json.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "'", with: "\\'")
                webViewCoordinator.evaluate("window.__rommUpdateGamepads && window.__rommUpdateGamepads('\(escaped)');")
            }
        }
    }

    private func triggerLiveState(save: Bool, slot: Int) async {
        let res = save
            ? await RommStreamingApi.saveState(client: container.httpClient, origin: container.origin, platform: claimedPlatform, slot: slot, container: claimedContainer, claimedAt: claimedAt)
            : await RommStreamingApi.loadState(client: container.httpClient, origin: container.origin, platform: claimedPlatform, slot: slot, container: claimedContainer, claimedAt: claimedAt)
        switch res {
        case .success:
            showToast(save ? "Saved live state to Slot \(slot)" : "Loaded live state from Slot \(slot)")
            isPaused = false
        case .failure(let err):
            showToast("State action failed: \(err)")
        }
    }

    private func exitStream(saveAndExit: Bool) {
        guard !isExiting else { return }
        isExiting = true
        cleanupTimers()
        webViewCoordinator.disconnect()

        guard isHostSession, releaseGuard.beginRelease() else {
            dismiss()
            return
        }

        let client = container.httpClient
        let origin = container.origin
        let plat = claimedPlatform
        let cont = claimedContainer
        let cat = claimedAt

        Task.detached(priority: .userInitiated) {
            await Self.performServerRelease(
                client: client,
                origin: origin,
                platform: plat,
                container: cont,
                claimedAt: cat,
                saveAndExit: saveAndExit
            )
            await MainActor.run {
                dismiss()
            }
        }
    }

    /// Reliably releases a claimed streaming session on the RomM server.
    /// If `saveAndExit` is requested but fails or reports `released == false`,
    /// always falls back to `DELETE /api/streaming/sessions/{platform}` (and retries
    /// without container/claimed_at if needed) so containers are never left stuck.
    private static func performServerRelease(
        client: RommHttpClient,
        origin: String,
        platform: String,
        container: String?,
        claimedAt: String?,
        saveAndExit: Bool
    ) async {
        if saveAndExit {
            let res = await RommStreamingApi.saveAndExit(
                client: client,
                origin: origin,
                platform: platform,
                slot: 0,
                wait: true,
                container: container,
                claimedAt: claimedAt
            )
            if case .success(let info) = res, info.released {
                return
            }
        }

        let released = await RommStreamingApi.releaseSession(
            client: client,
            origin: origin,
            platform: platform,
            save: false,
            reason: "user_exit",
            container: container,
            claimedAt: claimedAt
        )
        if !released {
            _ = await RommStreamingApi.releaseSession(
                client: client,
                origin: origin,
                platform: platform,
                save: false,
                reason: "user_exit",
                container: nil,
                claimedAt: nil
            )
        }
    }

    private func cleanupTimers() {
        heartbeatTask?.cancel()
        heartbeatTask = nil
        gamepadTimer?.invalidate()
        gamepadTimer = nil
    }

    @ViewBuilder
    private func streamPauseFocusRing(_ idx: Int) -> some View {
        if gamepadManager.hasPhysicalGamepad && pauseFocusIndex == idx {
            RoundedRectangle(cornerRadius: 10)
                .stroke(Color.cyan, lineWidth: 2.5)
        }
    }

    private func handleStreamPauseGamepad(snapshots: [GamepadPortSnapshot?]) {
        guard !showTouchEditor else { return }
        guard let gp = snapshots.compactMap({ $0 }).first else { return }
        let up = gp.pressedCodes.contains(.dpadUp) || gp.axes[1] < -0.55
        let down = gp.pressedCodes.contains(.dpadDown) || gp.axes[1] > 0.55
        let a = gp.pressedCodes.contains(.a)
        let b = gp.pressedCodes.contains(.b)
        let count = isHostSession ? 3 : 2

        if up && !lastPauseNavState.up {
            pauseFocusIndex = (pauseFocusIndex - 1 + count) % count
        } else if down && !lastPauseNavState.down {
            pauseFocusIndex = (pauseFocusIndex + 1) % count
        } else if b && !lastPauseNavState.b {
            isPaused = false
        } else if a && !lastPauseNavState.a {
            switch pauseFocusIndex {
            case 0: isPaused = false
            case 1:
                if isHostSession { exitStream(saveAndExit: true) } else { dismiss() }
            case 2:
                exitStream(saveAndExit: false)
            default: break
            }
        }
        lastPauseNavState = (up, down, a, b)
    }

    private func showToast(_ text: String) {
        toastMessage = text
        Task {
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            if toastMessage == text { toastMessage = nil }
        }
    }
}

// MARK: - WKWebView Wrapper

final class StreamingWebViewBridge {
    weak var webView: WKWebView?

    func evaluate(_ js: String) {
        webView?.evaluateJavaScript(js, completionHandler: nil)
    }

    func disconnect() {
        guard let wv = webView else { return }
        wv.stopLoading()
        wv.loadHTMLString("", baseURL: nil)
    }
}

private struct StreamingWebView: UIViewRepresentable {
    let url: URL
    let allowedOrigin: String
    let cookies: [HTTPCookie]
    let initialPacingMode: StreamPacingMode
    let bridge: StreamingWebViewBridge
    let onParticipantsUpdated: ([StreamRoomParticipant]) -> Void

    func makeCoordinator() -> Coordinator {
        Coordinator(onParticipantsUpdated: onParticipantsUpdated)
    }

    func makeUIView(context: Context) -> WKWebView {
        let controller = WKUserContentController()
        controller.addUserScript(WKUserScript(
            source: GamepadInjectionScript.buildGamepadOverride(allowedOrigin: allowedOrigin),
            injectionTime: .atDocumentStart,
            forMainFrameOnly: false
        ))
        controller.addUserScript(WKUserScript(
            source: StreamPacingScript.buildWebRTCPacer(
                allowedOrigin: allowedOrigin,
                initialMode: initialPacingMode
            ),
            injectionTime: .atDocumentStart,
            forMainFrameOnly: false
        ))
        controller.addUserScript(WKUserScript(
            source: StreamMultiplayerRoom.roomHookJS,
            injectionTime: .atDocumentStart,
            forMainFrameOnly: true
        ))
        controller.addUserScript(WKUserScript(
            source: GamepadInjectionScript.hideSelkiesUIJS,
            injectionTime: .atDocumentEnd,
            forMainFrameOnly: false
        ))
        controller.add(context.coordinator, name: "rommMultiplayer")

        let config = WKWebViewConfiguration()
        config.userContentController = controller
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []
        config.defaultWebpagePreferences.preferredContentMode = .mobile

        let webView = WKWebView(frame: .zero, configuration: config)
        webView.backgroundColor = .black
        webView.isOpaque = false
        webView.scrollView.isScrollEnabled = false
        webView.scrollView.bouncesZoom = false
        webView.scrollView.minimumZoomScale = 1.0
        webView.scrollView.maximumZoomScale = 1.0
        webView.scrollView.contentInsetAdjustmentBehavior = .never
        bridge.webView = webView

        let store = webView.configuration.websiteDataStore.httpCookieStore
        let group = DispatchGroup()
        for cookie in cookies {
            group.enter()
            store.setCookie(cookie) { group.leave() }
        }
        group.notify(queue: .main) {
            webView.load(URLRequest(url: url))
        }
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}

    final class Coordinator: NSObject, WKScriptMessageHandler {
        let onParticipantsUpdated: ([StreamRoomParticipant]) -> Void

        init(onParticipantsUpdated: @escaping ([StreamRoomParticipant]) -> Void) {
            self.onParticipantsUpdated = onParticipantsUpdated
        }

        func userContentController(_ userContentController: WKUserContentController, didReceive message: WKScriptMessage) {
            if message.name == "rommMultiplayer", let json = message.body as? String {
                let list = StreamMultiplayerRoom.parseParticipants(json)
                Task { @MainActor in
                    onParticipantsUpdated(list)
                }
            }
        }
    }
}
