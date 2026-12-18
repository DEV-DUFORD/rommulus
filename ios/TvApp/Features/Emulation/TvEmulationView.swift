import SwiftUI
import RomMulusCore

@MainActor
final class TvEmulationRuntime: ObservableObject {
    let bridge = RommLibretroBridge()
    let renderer = MetalEmulatorRenderer()
}

/// Full-screen 60 FPS Apple TV native emulation view with Metal shaders, GCController ports 1-4,
/// Siri Remote Menu / custom shortcut Pause Menu, quick save states, and cloud save sync.
struct TvEmulationView: View {
    let container: AppContainer
    let launchRequest: NativeLaunchRequest
    let onClose: () -> Void

    @Environment(\.scenePhase) private var scenePhase
    @Environment(\.rommPalette) private var palette

    @StateObject private var gamepadManager = PhysicalGamepadManager()
    @StateObject private var runtime = TvEmulationRuntime()

    @State private var inputTimer: Timer?
    @State private var startedAt = Date()
    @State private var isPaused = false
    @FocusState private var pauseResumeFocused: Bool
    @State private var backHoldProgress: Double = 0.0
    @State private var fatalError: String?
    @State private var toastMessage: String?
    @State private var isExiting = false
    @State private var videoOptions: EmulationVideoOptions

    private var bridge: RommLibretroBridge { runtime.bridge }
    private var renderer: MetalEmulatorRenderer { runtime.renderer }

    init(
        container: AppContainer,
        launchRequest: NativeLaunchRequest,
        onClose: @escaping () -> Void = {}
    ) {
        self.container = container
        self.launchRequest = launchRequest
        self.onClose = onClose
        _videoOptions = State(initialValue: container.videoOptions)
    }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()

            MetalEmulatorView(renderer: renderer, videoOptions: videoOptions)
                .ignoresSafeArea()

            // Captures tap vs hold on Apple TV Remote Back/Menu button & holds gameplay focus when unpaused
            TvMenuHoldDetector(
                isPaused: isPaused || fatalError != nil,
                holdDuration: 1.2,
                holdProgress: $backHoldProgress,
                onTapMenu: {
                    if fatalError != nil {
                        exitSession(saveToCloud: false)
                    } else {
                        togglePause(!isPaused)
                    }
                },
                onHoldComplete: {
                    exitSession(saveToCloud: true)
                }
            )
            .ignoresSafeArea()

            if let toast = toastMessage {
                VStack {
                    Text(toast)
                        .font(.headline)
                        .foregroundStyle(.white)
                        .padding(.horizontal, 24)
                        .padding(.vertical, 12)
                        .background(Color.black.opacity(0.8))
                        .clipShape(Capsule())
                        .padding(.top, 40)
                    Spacer()
                }
            }

            if isPaused {
                pauseMenuOverlay
            }

            TvBackHoldHUD(progress: backHoldProgress, accentColor: palette.romm400)

            if let err = fatalError {
                VStack(spacing: 24) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(.system(size: 64))
                        .foregroundStyle(.orange)
                    Text("Emulation Error").font(.title2.bold()).foregroundStyle(.white)
                    Text(err).font(.headline).foregroundStyle(.white.opacity(0.85))
                    Button("Return to Library") { exitSession(saveToCloud: false) }
                        .buttonStyle(TvActionButtonStyle(variant: .primary))
                }
                .padding(44)
                .background(Color.black.opacity(0.9))
                .clipShape(RoundedRectangle(cornerRadius: 24))
            }
        }
        .onExitCommand {
            // Intentionally consumed so tvOS PineBoard never exits to the Apple TV Home Screen;
            // tap vs hold is handled by TvMenuHoldDetector.
        }
        .onAppear { startCore() }
        .onDisappear {
            inputTimer?.invalidate()
            inputTimer = nil
            bridge.stop()
        }
        .onChange(of: scenePhase) { phase in
            if phase == .background || phase == .inactive {
                bridge.setPaused(true)
                _ = bridge.checkpointSaveRam(toPath: launchRequest.saveURL.path)
            } else if phase == .active && !isPaused {
                bridge.setPaused(false)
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
                            Text(launchRequest.stagedRom.title)
                                .font(.title2.bold())
                                .foregroundStyle(.white)
                            Text("\(launchRequest.stagedRom.core.displayName) · Slot: \(launchRequest.saveSlot)")
                                .font(.callout)
                                .foregroundStyle(.white.opacity(0.75))
                        }
                        Spacer()
                        Button {
                            togglePause(false)
                        } label: {
                            Label("Resume Game", systemImage: "play.fill")
                        }
                        .buttonStyle(TvActionButtonStyle(variant: .primary))
                        .focused($pauseResumeFocused)
                    }

                    Divider()

                    // Quick Save & Load States (Slots 1-3)
                    VStack(alignment: .leading, spacing: 12) {
                        Text("Quick Save States").font(.headline).foregroundStyle(.white)
                        HStack(spacing: 18) {
                            ForEach(1...3, id: \.self) { slot in
                                Button("Save Slot \(slot)") { saveState(slot: slot) }
                                    .buttonStyle(TvActionButtonStyle(variant: .secondary))
                            }
                        }
                        HStack(spacing: 18) {
                            ForEach(1...3, id: \.self) { slot in
                                Button("Load Slot \(slot)") { loadState(slot: slot) }
                                    .buttonStyle(TvActionButtonStyle(variant: .secondary))
                            }
                        }
                    }

                    // Video Options right in the 10-foot Pause Menu (high-contrast buttons)
                    VStack(alignment: .leading, spacing: 14) {
                        Text("Video Options").font(.headline).foregroundStyle(.white)
                        tvPauseToggleRow(title: "Sharp Pixel Filter (Nearest Neighbor)", isOn: $videoOptions.sharpFilter)
                        tvPauseToggleRow(title: "Integer Scaling", isOn: $videoOptions.integerScaling)
                        tvPauseToggleRow(title: "CRT Scanlines", isOn: $videoOptions.scanlinesEnabled)
                    }
                    .onChange(of: videoOptions) { updated in
                        container.setVideoOptions(updated)
                    }

                    Divider()

                    HStack(spacing: 24) {
                        Button {
                            exitSession(saveToCloud: true)
                        } label: {
                            if isExiting { ProgressView() }
                            else { Label("Save & Exit", systemImage: "square.and.arrow.up") }
                        }
                        .buttonStyle(TvActionButtonStyle(variant: .primary))
                        .disabled(isExiting)

                        Button(role: .destructive) {
                            exitSession(saveToCloud: false)
                        } label: {
                            Text("Exit Without Syncing Save")
                        }
                        .buttonStyle(TvActionButtonStyle(variant: .destructive))
                        .disabled(isExiting)
                    }
                }
                .padding(44)
                .frame(maxWidth: 920)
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

    private func tvPauseToggleRow(title: String, isOn: Binding<Bool>) -> some View {
        Button {
            isOn.wrappedValue.toggle()
        } label: {
            HStack {
                Text(title)
                Spacer()
                Text(isOn.wrappedValue ? "ON" : "OFF")
                    .font(.callout.bold())
                    .padding(.horizontal, 14)
                    .padding(.vertical, 4)
                    .background(isOn.wrappedValue ? palette.romm500 : Color.white.opacity(0.18))
                    .foregroundStyle(.white)
                    .clipShape(Capsule())
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(TvActionButtonStyle(variant: .secondary))
    }

    private func startCore() {
        startedAt = Date()
        let core = launchRequest.stagedRom.core
        guard let corePath = RommLibretroBridge.bundledCorePath(forStem: core.libraryStem) else {
            fatalError = "Core '\(core.libraryStem).framework' is not bundled in this build."
            return
        }

        bridge.onVideoFrame = { [renderer] rgbaBytes, width, height, aspect in
            renderer.updateFrame(rgbaBytes: rgbaBytes, width: width, height: height, aspectRatio: aspect)
        }

        let saveDir = launchRequest.saveURL.deletingLastPathComponent().path
        do {
            try bridge.start(
                withCorePath: corePath,
                systemDir: launchRequest.systemDirectory.path,
                saveDir: saveDir,
                contentPath: launchRequest.stagedRom.entryURL.path,
                coreOptions: core.iosCoreOptions
            )
        } catch {
            fatalError = error.localizedDescription
            return
        }

        if FileManager.default.fileExists(atPath: launchRequest.saveURL.path) {
            _ = bridge.restoreSaveRam(fromPath: launchRequest.saveURL.path)
        }
        bridge.configureAutosave(atPath: launchRequest.saveURL.path, intervalSeconds: 30)

        let origin = container.origin
        let romId = launchRequest.stagedRom.romId
        let slot = launchRequest.saveSlot
        let syncCoord = container.saveSyncCoordinator
        Task.detached(priority: .utility) {
            await syncCoord.recordLaunch(origin: origin, romId: romId, slot: slot)
            await MainActor.run { container.notifyLibraryChanged() }
        }

        let mapping = container.storage.controllerMapping(forCoreId: core.coreId)
        let shortcut = container.storage.streamPauseShortcut

        inputTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { _ in
            Task { @MainActor in
                let snapshots = gamepadManager.pollSnapshots()
                if gamepadManager.consumePauseShortcut(shortcut: shortcut, snapshots: snapshots) {
                    togglePause(!isPaused)
                    return
                }
                guard !isPaused else { return }

                for port in 0..<4 {
                    var mask: Int32 = 0
                    var lx: Int16 = 0, ly: Int16 = 0, rx: Int16 = 0, ry: Int16 = 0
                    var lt: Int16 = 0, rt: Int16 = 0
                    if let gp = snapshots[port], gp.connected {
                        mask = mapping.joypadBitmask(pressedPhysical: gp.pressedCodes)
                        lx = Int16(max(-32767, min(32767, Int(gp.axes[0] * 32767))))
                        ly = Int16(max(-32767, min(32767, Int(gp.axes[1] * 32767))))
                        rx = Int16(max(-32767, min(32767, Int(gp.axes[2] * 32767))))
                        ry = Int16(max(-32767, min(32767, Int(gp.axes[3] * 32767))))
                        lt = Int16(max(0, min(32767, Int(gp.buttons[6] * 32767))))
                        rt = Int16(max(0, min(32767, Int(gp.buttons[7] * 32767))))
                    }
                    bridge.updateInput(
                        forPort: Int32(port),
                        buttonsMask: mask,
                        leftX: lx, leftY: ly,
                        rightX: rx, rightY: ry,
                        leftTrigger: lt, rightTrigger: rt
                    )
                }
            }
        }
    }

    private func togglePause(_ pause: Bool) {
        isPaused = pause
        bridge.setPaused(pause)
    }

    private func saveState(slot: Int) {
        let path = container.storage.paths.statePath(romId: launchRequest.stagedRom.romId, slot: slot).path
        let ok = bridge.checkpointState(toPath: path)
        showToast(ok ? "Saved state to Slot \(slot)" : "Core does not support save states")
        if ok { togglePause(false) }
    }

    private func loadState(slot: Int) {
        let path = container.storage.paths.statePath(romId: launchRequest.stagedRom.romId, slot: slot).path
        let ok = bridge.restoreState(fromPath: path)
        showToast(ok ? "Loaded state from Slot \(slot)" : "No compatible state in Slot \(slot)")
        if ok { togglePause(false) }
    }

    private func exitSession(saveToCloud: Bool) {
        guard !isExiting else { return }
        isExiting = true
        inputTimer?.invalidate()
        inputTimer = nil

        if saveToCloud {
            _ = bridge.checkpointSaveRam(toPath: launchRequest.saveURL.path)
        }
        bridge.stop()

        let endedAt = Date()
        let origin = container.origin
        let romId = launchRequest.stagedRom.romId
        let coreId = launchRequest.stagedRom.core.coreId
        let slot = launchRequest.saveSlot
        let saveURL = launchRequest.saveURL
        let syncCoord = container.saveSyncCoordinator
        let start = startedAt

        if saveToCloud {
            Task {
                await syncCoord.syncAfterSession(
                    origin: origin,
                    romId: romId,
                    coreId: coreId,
                    slot: slot,
                    saveURL: saveURL,
                    startedAt: start,
                    endedAt: endedAt
                )
                container.notifyLibraryChanged()
                onClose()
            }
        } else {
            Task.detached(priority: .utility) {
                await syncCoord.recordPlaySession(origin: origin, romId: romId, slot: slot, startedAt: start, endedAt: endedAt)
                await MainActor.run { container.notifyLibraryChanged() }
            }
            onClose()
        }
    }

    private func showToast(_ text: String) {
        toastMessage = text
        Task {
            try? await Task.sleep(nanoseconds: 2_500_000_000)
            if toastMessage == text { toastMessage = nil }
        }
    }
}
