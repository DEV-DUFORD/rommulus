import SwiftUI
import RomMulusCore

final class TvStreamReleaseGuard {
    private let lock = NSLock()
    private var hasClaimed = false
    private var isReleased = false

    func markClaimed() {
        lock.withLock { hasClaimed = true; isReleased = false }
    }

    func beginRelease() -> Bool {
        lock.withLock {
            guard hasClaimed && !isReleased else { return false }
            isReleased = true
            return true
        }
    }
}

/// Full-screen native Apple TV Remote Container Streaming view powered by WebRTC + Metal + GCController.
struct TvStreamingView: View {
    let container: AppContainer
    let launchRequest: StreamLaunchRequest
    let onClose: () -> Void

    @Environment(\.rommPalette) private var palette

    @StateObject private var gamepadManager = PhysicalGamepadManager()
    @StateObject private var rtc: TvWebRTCStreamController

    @State private var phase: StreamPhase = .claiming("Claiming streaming container…")
    @State private var claimedPlatform: String
    @State private var claimedContainer: String?
    @State private var claimedAt: String?
    @State private var isHostSession: Bool
    @State private var isPaused = false
    @FocusState private var pauseResumeFocused: Bool
    @State private var backHoldProgress: Double = 0.0
    @State private var selectedBitrateKbps: Int?
    @State private var selectedResolution: StreamResolutionOption = StreamResolutionOption.presets[0]
    @State private var toastMessage: String?
    @State private var isExiting = false

    @State private var releaseGuard = TvStreamReleaseGuard()
    @State private var heartbeatTask: Task<Void, Never>?
    @State private var gamepadTimer: Timer?

    enum StreamPhase: Equatable {
        case claiming(String)
        case streaming
        case error(String)
    }

    init(
        container: AppContainer,
        launchRequest: StreamLaunchRequest,
        onClose: @escaping () -> Void = {}
    ) {
        self.container = container
        self.launchRequest = launchRequest
        self.onClose = onClose
        _rtc = StateObject(wrappedValue: TvWebRTCStreamController(httpClient: container.httpClient))
        _claimedPlatform = State(initialValue: launchRequest.platform)
        _claimedContainer = State(initialValue: launchRequest.joinContainer)
        _isHostSession = State(initialValue: launchRequest.joinContainer == nil)
        _selectedBitrateKbps = State(initialValue: container.storage.streamBitrateKbps)
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            // Captures tap vs hold on Apple TV Remote Back/Menu button & holds gameplay focus when unpaused
            TvMenuHoldDetector(
                isPaused: isPaused || phase != .streaming,
                holdDuration: 1.2,
                holdProgress: $backHoldProgress,
                onTapMenu: {
                    if phase == .streaming {
                        isPaused.toggle()
                    } else {
                        exitStream(saveAndExit: false)
                    }
                },
                onHoldComplete: {
                    exitStream(saveAndExit: true)
                }
            )
            .ignoresSafeArea()

            switch phase {
            case .claiming(let msg):
                VStack(spacing: 24) {
                    ProgressView().scaleEffect(1.6)
                    Text(launchRequest.romTitle)
                        .font(.title2.bold())
                        .foregroundStyle(.white)
                    Text(msg)
                        .font(.headline)
                        .foregroundStyle(.white.opacity(0.75))
                    Button("Cancel") { exitStream(saveAndExit: false) }
                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                        .padding(.top, 16)
                }

            case .streaming:
                GeometryReader { geo in
                    WebRTCVideoView(renderer: rtc.videoRenderer)
                        .frame(width: geo.size.width, height: geo.size.height)
                }
                .ignoresSafeArea()

                if rtc.decodedFrameCount == 0 {
                    VStack(spacing: 20) {
                        ProgressView().scaleEffect(1.4)
                        Text(rtc.statusText)
                            .font(.headline)
                            .foregroundStyle(.white.opacity(0.85))
                    }
                }

            case .error(let msg):
                VStack(spacing: 24) {
                    Image(systemName: "antenna.radiowaves.left.and.right.slash")
                        .font(.system(size: 64))
                        .foregroundStyle(.orange)
                    Text("Streaming Unavailable")
                        .font(.title2.bold())
                        .foregroundStyle(.white)
                    Text(msg)
                        .font(.headline)
                        .foregroundStyle(.white.opacity(0.8))
                        .multilineTextAlignment(.center)
                        .frame(maxWidth: 720)
                    Button("Back to Library") { exitStream(saveAndExit: false) }
                        .buttonStyle(TvActionButtonStyle(variant: .primary))
                }
                .padding(40)
            }

            if let toast = toastMessage {
                VStack {
                    Text(toast)
                        .font(.headline)
                        .foregroundStyle(.white)
                        .padding(.horizontal, 24)
                        .padding(.vertical, 12)
                        .background(Color.black.opacity(0.85))
                        .clipShape(Capsule())
                        .padding(.top, 40)
                    Spacer()
                }
            }

            if isPaused && phase == .streaming {
                pauseMenuOverlay
            }

            TvBackHoldHUD(progress: backHoldProgress, accentColor: palette.romm400)
        }
        .onExitCommand {
            // Intentionally consumed so tvOS PineBoard never exits to the Apple TV Home Screen;
            // tap vs hold is handled by TvMenuHoldDetector.
        }
        .onChange(of: rtc.errorMessage) { err in
            if let err, phase == .streaming && !isExiting {
                phase = .error(err)
            }
        }
        .task {
            await startStreamingSession()
        }
        .onDisappear {
            cleanupTimers()
            rtc.disconnect()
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
    }

    private var pauseMenuOverlay: some View {
        ZStack {
            Color.black.opacity(0.78).ignoresSafeArea()
            ScrollView {
                VStack(alignment: .leading, spacing: 24) {
                    HStack {
                        VStack(alignment: .leading, spacing: 6) {
                            Text(launchRequest.romTitle)
                                .font(.title2.bold())
                                .foregroundStyle(.white)
                            Text(isHostSession ? "Remote Stream · \(claimedPlatform.uppercased())" : "Joined Multiplayer Stream")
                                .font(.callout)
                                .foregroundStyle(.white.opacity(0.75))
                        }
                        Spacer()
                        Button("Resume") { isPaused = false }
                            .buttonStyle(TvActionButtonStyle(variant: .primary))
                            .focused($pauseResumeFocused)
                    }

                    Divider()

                    // Bitrate presets
                    VStack(alignment: .leading, spacing: 12) {
                        Text("Video Bitrate").font(.headline).foregroundStyle(.white)
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 16) {
                                ForEach(StreamBitrateOption.presets) { opt in
                                    Button(opt.label) {
                                        selectedBitrateKbps = opt.kbps
                                        container.storage.streamBitrateKbps = opt.kbps
                                        rtc.updateBitrate(opt.kbps)
                                        showToast("Bitrate: \(opt.label)")
                                    }
                                    .buttonStyle(TvActionButtonStyle(variant: selectedBitrateKbps == opt.kbps ? .primary : .secondary))
                                }
                            }
                            .padding(.vertical, 8)
                        }
                    }

                    // Resolution presets
                    VStack(alignment: .leading, spacing: 12) {
                        Text("Stream Resolution").font(.headline).foregroundStyle(.white)
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 16) {
                                ForEach(StreamResolutionOption.presets) { res in
                                    Button(res.label) {
                                        selectedResolution = res
                                        rtc.updateResolution(width: res.width, height: res.height)
                                        showToast("Resolution: \(res.label)")
                                    }
                                    .buttonStyle(TvActionButtonStyle(variant: selectedResolution == res ? .primary : .secondary))
                                }
                            }
                            .padding(.vertical, 8)
                        }
                    }

                    // Live Save States
                    if isHostSession && (launchRequest.containerConfig?.supportsLiveStates ?? true) {
                        VStack(alignment: .leading, spacing: 12) {
                            Text("Live Save States").font(.headline).foregroundStyle(.white)
                            HStack(spacing: 16) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Save Slot \(slot)") { Task { await triggerLiveState(save: true, slot: slot) } }
                                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                }
                            }
                            HStack(spacing: 16) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Load Slot \(slot)") { Task { await triggerLiveState(save: false, slot: slot) } }
                                        .buttonStyle(TvActionButtonStyle(variant: .secondary))
                                }
                            }
                        }
                    }

                    // Host Multiplayer Controller Ports 1-4 (only in multiplayer sessions)
                    if isHostSession && (launchRequest.multiplayer || rtc.participants.count > 1) {
                        VStack(alignment: .leading, spacing: 14) {
                            Text("Multiplayer Controller Ports (1–4)").font(.headline).foregroundStyle(.white)
                            ForEach(rtc.participants) { player in
                                HStack(spacing: 18) {
                                    Text(player.username + (player.isHost ? " (Host)" : ""))
                                        .font(.callout.bold())
                                        .foregroundStyle(.white)
                                        .frame(width: 220, alignment: .leading)
                                    ForEach(1...4, id: \.self) { port in
                                        let holds = player.holdsPort(port)
                                        Button(holds ? "✓ P\(port)" : "P\(port)") {
                                            if holds { rtc.releaseSlot(port) }
                                            else { rtc.assignSlot(publicId: player.publicId, slot: port) }
                                        }
                                        .buttonStyle(TvActionButtonStyle(variant: holds ? .primary : .secondary))
                                    }
                                }
                            }
                        }
                    }

                    Divider()

                    HStack(spacing: 24) {
                        if isHostSession {
                            Button {
                                exitStream(saveAndExit: true)
                            } label: {
                                if isExiting { ProgressView() }
                                else { Label("Save & Exit", systemImage: "square.and.arrow.up") }
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .primary))
                            .disabled(isExiting)

                            Button(role: .destructive) {
                                exitStream(saveAndExit: false)
                            } label: {
                                Text("Exit Without Save State")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                            .disabled(isExiting)
                        } else {
                            Button(role: .destructive) { onClose() } label: {
                                Text("Leave Multiplayer Session")
                            }
                            .buttonStyle(TvActionButtonStyle(variant: .destructive))
                        }
                    }
                }
                .padding(44)
                .frame(maxWidth: 960)
                .background(palette.ink.opacity(0.95))
                .clipShape(RoundedRectangle(cornerRadius: 28))
                .padding(60)
                .focusSection()
            }
        }
        .onAppear {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) {
                pauseResumeFocused = true
            }
        }
    }

    // MARK: - Lifecycle

    private func startStreamingSession() async {
        let origin = container.origin
        var roomURL: URL?

        if let joinContainer = launchRequest.joinContainer {
            phase = .claiming("Joining live multiplayer session…")
            switch await RommStreamingApi.joinSession(
                client: container.httpClient,
                origin: origin,
                platform: launchRequest.platform,
                container: joinContainer
            ) {
            case .success(let joined):
                roomURL = RommStreamingApi.resolveRoomUrl(origin: origin, rawHost: joined.host).flatMap(URL.init(string:))
            case .failure(let err):
                phase = .error("Could not join multiplayer session: \(err)")
                return
            }
        } else {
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
                phase = .error(detail ?? "Permission denied for streaming.")
                return
            case .memoryCardImportRequired(_, let summary, let reason):
                phase = .error(summary ?? reason ?? "Memory card import required on RomM web UI.")
                return
            case .failure(let err):
                phase = .error("Failed to claim container: \(err)")
                return
            }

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
                        break
                    }
                    if let ext = status.extractionPhase, !ext.isEmpty {
                        phase = .claiming("Preparing game: \(ext)…")
                    } else {
                        phase = .claiming("Starting \(claimedPlatform.uppercased()) container…")
                    }
                case .failure(.authExpired):
                    container.logout()
                    onClose()
                    return
                case .failure:
                    break
                }
                if roomURL != nil { break }
                try? await Task.sleep(nanoseconds: 1_200_000_000)
            }
        }

        guard let url = roomURL else {
            phase = .error("Timed out waiting for streaming container.")
            return
        }

        phase = .streaming
        if isHostSession { startHeartbeatLoop() }
        await rtc.connect(roomURL: url, isJoiner: !isHostSession, bitrateKbps: selectedBitrateKbps)
        startGamepadLoop()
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
                            rtc.disconnect()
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
        gamepadTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { _ in
            Task { @MainActor in
                let snaps = gamepadManager.pollSnapshots()
                if gamepadManager.consumePauseShortcut(shortcut: shortcut, snapshots: snaps) {
                    isPaused.toggle()
                    return
                }
                guard !isPaused else { return }
                rtc.pushGamepads(snaps)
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
        rtc.disconnect()

        guard isHostSession, releaseGuard.beginRelease() else {
            onClose()
            return
        }

        let client = container.httpClient
        let origin = container.origin
        let plat = claimedPlatform
        let cont = claimedContainer
        let cat = claimedAt
        let close = onClose
        Task.detached(priority: .userInitiated) {
            await Self.performServerRelease(
                client: client,
                origin: origin,
                platform: plat,
                container: cont,
                claimedAt: cat,
                saveAndExit: saveAndExit
            )
            await MainActor.run { close() }
        }
    }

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
            if case .success(let info) = res, info.released { return }
        }
        let ok = await RommStreamingApi.releaseSession(
            client: client,
            origin: origin,
            platform: platform,
            save: false,
            reason: "user_exit",
            container: container,
            claimedAt: claimedAt
        )
        if !ok {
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

    private func showToast(_ text: String) {
        toastMessage = text
        Task {
            try? await Task.sleep(nanoseconds: 2_500_000_000)
            if toastMessage == text { toastMessage = nil }
        }
    }
}
