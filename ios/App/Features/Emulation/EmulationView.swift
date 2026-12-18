import SwiftUI
import UIKit
import RomMulusCore

@MainActor
final class EmulationRuntime: ObservableObject {
    let bridge = RommLibretroBridge()
    let renderer = MetalEmulatorRenderer()
}

struct EmulationView: View {
    let container: AppContainer
    let launchRequest: NativeLaunchRequest
    let onDismissComplete: () -> Void

    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var scenePhase
    @Environment(\.rommPalette) private var palette
    @EnvironmentObject private var gamepadNavigator: AppGamepadNavigator
    @EnvironmentObject private var watchHost: WatchControllerHost

    @StateObject private var gamepadManager = PhysicalGamepadManager()
    @StateObject private var touchInput = TouchInputState()
    @StateObject private var runtime = EmulationRuntime()
    @State private var navSuspendToken = UUID()

    @State private var inputTimer: Timer?
    @State private var startedAt = Date()

    @State private var isPaused = false
    @State private var pauseFocusIndex = 0
    @State private var lastPauseNavState = (up: false, down: false, a: false, b: false)
    @State private var showVideoOptions = false
    @State private var showTouchEditor = false
    @State private var fatalError: String?
    @State private var toastMessage: String?
    @State private var isExiting = false
    @State private var videoOptions: EmulationVideoOptions
    @State private var touchLayout: ConsoleTouchLayout
    @State private var isLandscape = true

    private var bridge: RommLibretroBridge { runtime.bridge }
    private var renderer: MetalEmulatorRenderer { runtime.renderer }

    init(
        container: AppContainer,
        launchRequest: NativeLaunchRequest,
        onDismissComplete: @escaping () -> Void = {}
    ) {
        self.container = container
        self.launchRequest = launchRequest
        self.onDismissComplete = onDismissComplete
        _videoOptions = State(initialValue: container.videoOptions)
        let defaults = DefaultTouchLayouts.layout(forCoreId: launchRequest.stagedRom.core.coreId, landscape: true)
        let saved = container.storage.touchLayoutOverride(layoutId: defaults.layoutId)
        _touchLayout = State(initialValue: TouchLayoutMigration.applyOrReset(defaults: defaults, saved: saved))
    }

    var body: some View {
        GeometryReader { geo in
            let nowLandscape = geo.size.width >= geo.size.height
            let fullScreenVideo = nowLandscape || !shouldShowTouchOverlay
            ZStack {
                Color.black.ignoresSafeArea()

                // Explicit frame derived strictly from `geo.size` so presenting the Pause Menu
                // or overlays inside the ZStack can never resize or shift the emulator viewport.
                VStack(spacing: 0) {
                    MetalEmulatorView(renderer: renderer, videoOptions: videoOptions)
                        .frame(
                            width: geo.size.width,
                            height: fullScreenVideo ? geo.size.height : geo.size.height * 0.48
                        )
                        .padding(.top, fullScreenVideo ? 0 : 12)
                    if !fullScreenVideo {
                        Spacer(minLength: 0)
                    }
                }
                .frame(width: geo.size.width, height: geo.size.height, alignment: .top)

                if shouldShowTouchOverlay && !isPaused && fatalError == nil {
                    TouchControllerOverlayView(
                        layout: touchLayout,
                        inputState: touchInput,
                        hapticsEnabled: videoOptions.touchHapticsEnabled
                    ) {
                        togglePause(true)
                    }
                    .frame(width: geo.size.width, height: geo.size.height)
                } else if !isPaused && fatalError == nil {
                    // Compact pause pill when physical controller hides touch controls
                    VStack {
                        HStack {
                            Spacer()
                            Button {
                                togglePause(true)
                            } label: {
                                Image(systemName: "pause.circle.fill")
                                    .font(.title2)
                                    .foregroundStyle(.white.opacity(0.65))
                                    .padding(12)
                            }
                        }
                        Spacer()
                    }
                    .frame(width: geo.size.width, height: geo.size.height)
                }

                if let toast = toastMessage {
                    VStack {
                        Text(toast)
                            .font(.caption.bold())
                            .foregroundStyle(.white)
                            .padding(.horizontal, 14)
                            .padding(.vertical, 8)
                            .background(Color.black.opacity(0.75))
                            .clipShape(Capsule())
                            .padding(.top, 24)
                        Spacer()
                    }
                    .frame(width: geo.size.width, height: geo.size.height)
                }

                if isPaused {
                    pauseMenuOverlay(viewportSize: geo.size, isLandscape: nowLandscape)
                }

                if let err = fatalError {
                    VStack(spacing: 16) {
                        Image(systemName: "exclamationmark.triangle.fill")
                            .font(.system(size: 44))
                            .foregroundStyle(.orange)
                        Text("Emulation Error")
                            .font(.title3.bold())
                            .foregroundStyle(.white)
                        Text(err)
                            .font(.footnote)
                            .foregroundStyle(.white.opacity(0.85))
                            .multilineTextAlignment(.center)
                            .padding(.horizontal, 24)
                        Button("Return to Library") {
                            exitSession(saveToCloud: false)
                        }
                        .buttonStyle(.borderedProminent)
                    }
                    .padding(24)
                    .background(Color.black.opacity(0.88))
                    .clipShape(RoundedRectangle(cornerRadius: 18))
                    .padding(24)
                }
            }
            .onChange(of: nowLandscape) { landscape in
                isLandscape = landscape
                reloadTouchLayout(landscape: landscape)
            }
            .onAppear {
                isLandscape = nowLandscape
                reloadTouchLayout(landscape: nowLandscape)
            }
        }
        .statusBarHidden(true)
        .persistentSystemOverlays(.hidden)
        .watchPairBanner(watchHost)
        .onAppear {
            gamepadNavigator.suspend(token: navSuspendToken)
            UIApplication.shared.isIdleTimerDisabled = true
            startCore()
        }
        .onDisappear {
            UIApplication.shared.isIdleTimerDisabled = false
            gamepadNavigator.resume(token: navSuspendToken)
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
        .sheet(isPresented: $showVideoOptions) {
            videoOptionsSheet
        }
        .fullScreenCover(isPresented: $showTouchEditor) {
            let coreId = launchRequest.stagedRom.core.coreId
            let lDefaults = DefaultTouchLayouts.layout(forCoreId: coreId, landscape: true)
            let lCurrent = TouchLayoutMigration.applyOrReset(
                defaults: lDefaults,
                saved: container.storage.touchLayoutOverride(layoutId: lDefaults.layoutId)
            )
            let pDefaults = DefaultTouchLayouts.layout(forCoreId: coreId, landscape: false)
            let pCurrent = TouchLayoutMigration.applyOrReset(
                defaults: pDefaults,
                saved: container.storage.touchLayoutOverride(layoutId: pDefaults.layoutId)
            )
            TouchLayoutEditorView(
                coreId: coreId,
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

    private func pauseMenuOverlay(viewportSize: CGSize, isLandscape: Bool) -> some View {
        ZStack {
            Color.black.opacity(0.72).ignoresSafeArea()
            ScrollViewReader { proxy in
                ScrollView(.vertical, showsIndicators: true) {
                    VStack(spacing: 12) {
                        Text(launchRequest.stagedRom.title)
                            .font(.headline)
                            .foregroundStyle(.white)
                            .lineLimit(1)
                        Text("\(launchRequest.stagedRom.core.displayName) · Slot: \(launchRequest.saveSlot)")
                            .font(.caption)
                            .foregroundStyle(.white.opacity(0.7))

                        Divider().overlay(Color.white.opacity(0.2))

                        Button {
                            togglePause(false)
                        } label: {
                            Label("Resume Game", systemImage: "play.fill")
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 8)
                        }
                        .buttonStyle(.borderedProminent)
                        .tint(palette.romm500)
                        .overlay(pauseFocusRing(0))
                        .id("pause-0")

                        // Direct On-Screen Controls & Haptics toggles right in the Pause Menu
                        Toggle(isOn: Binding(
                            get: { shouldShowTouchOverlay },
                            set: { enabled in
                                videoOptions.touchControlsVisibility = enabled ? .alwaysOn : .off
                                videoOptions.showTouchControlsWhenGamepadConnected = enabled
                                container.setVideoOptions(videoOptions)
                            }
                        )) {
                            Label("On-Screen Controls", systemImage: "hand.tap.fill")
                                .font(.subheadline.weight(.medium))
                                .foregroundStyle(.white)
                        }
                        .tint(palette.romm500)
                        .padding(.horizontal, 6)
                        .padding(.vertical, 4)
                        .overlay(pauseFocusRing(1))
                        .id("pause-1")

                        if TouchHaptics.supportsDeviceHaptics {
                            Toggle(isOn: Binding(
                                get: { videoOptions.touchHapticsEnabled },
                                set: { enabled in
                                    videoOptions.touchHapticsEnabled = enabled
                                    container.setVideoOptions(videoOptions)
                                }
                            )) {
                                Label("Vibrate on Press", systemImage: "iphone.radiowaves.left.and.right")
                                    .font(.subheadline.weight(.medium))
                                    .foregroundStyle(.white)
                            }
                            .tint(palette.romm500)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 4)
                            .overlay(pauseFocusRing(2))
                            .id("pause-2")
                        }

                        // Quick Save / Load States (Slots 1-3)
                        VStack(spacing: 6) {
                            Text("Quick States").font(.caption2.bold()).foregroundStyle(.white.opacity(0.7))
                            HStack(spacing: 8) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Save \(slot)") { saveState(slot: slot) }
                                        .buttonStyle(.bordered)
                                        .font(.caption.bold())
                                }
                            }
                            HStack(spacing: 8) {
                                ForEach(1...3, id: \.self) { slot in
                                    Button("Load \(slot)") { loadState(slot: slot) }
                                        .buttonStyle(.bordered)
                                        .font(.caption.bold())
                                }
                            }
                        }

                        HStack(spacing: 10) {
                            Button {
                                showVideoOptions = true
                            } label: {
                                Label("Video", systemImage: "tv")
                                    .frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.bordered)
                            .overlay(pauseFocusRing(3))
                            .id("pause-3")

                            Button {
                                showTouchEditor = true
                            } label: {
                                Label("Touch Layout", systemImage: "hand.tap")
                                    .frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.bordered)
                            .overlay(pauseFocusRing(4))
                            .id("pause-4")
                        }

                        Divider().overlay(Color.white.opacity(0.2))

                        Button {
                            exitSession(saveToCloud: true)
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
                        .overlay(pauseFocusRing(5))
                        .id("pause-5")

                        Button(role: .destructive) {
                            exitSession(saveToCloud: false)
                        } label: {
                            Text("Exit Without Syncing Save")
                                .font(.caption.weight(.semibold))
                                .frame(maxWidth: .infinity)
                                .padding(.vertical, 6)
                        }
                        .disabled(isExiting)
                        .overlay(pauseFocusRing(6))
                        .id("pause-6")

                        if gamepadManager.hasPhysicalGamepad {
                            Text("D-Pad: Navigate · A: Select · B: Resume")
                                .font(.caption2)
                                .foregroundStyle(.white.opacity(0.6))
                        }
                    }
                    .padding(20)
                    .frame(maxWidth: isLandscape ? 440 : 360)
                    .background(palette.ink.opacity(0.95))
                    .overlay(RoundedRectangle(cornerRadius: 20).stroke(palette.romm400.opacity(0.45), lineWidth: 1))
                    .clipShape(RoundedRectangle(cornerRadius: 20))
                    .padding(.horizontal, 20)
                    .padding(.vertical, 16)
                    .frame(maxWidth: .infinity, minHeight: viewportSize.height)
                }
                .frame(width: viewportSize.width, height: viewportSize.height)
                .onChange(of: pauseFocusIndex) { idx in
                    withAnimation(.easeOut(duration: 0.16)) {
                        proxy.scrollTo("pause-\(idx)", anchor: .center)
                    }
                }
            }
        }
    }

    private var videoOptionsSheet: some View {
        NavigationStack {
            Form {
                Toggle("Sharp Pixel Filter (Nearest Neighbor)", isOn: $videoOptions.sharpFilter)
                Toggle("Integer Scaling", isOn: $videoOptions.integerScaling)
                Toggle("CRT Scanlines", isOn: $videoOptions.scanlinesEnabled)
                Picker("On-Screen Controls", selection: $videoOptions.touchControlsVisibility) {
                    ForEach(TouchControlsVisibility.allCases) { mode in
                        Text(mode.displayName).tag(mode)
                    }
                }
                if TouchHaptics.supportsDeviceHaptics {
                    Toggle("Vibrate on Touch Press", isOn: $videoOptions.touchHapticsEnabled)
                }
            }
            .navigationTitle("Video & Controls")
            .onChange(of: videoOptions) { updated in
                container.setVideoOptions(updated)
            }
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { showVideoOptions = false }
                }
            }
        }
        .presentationDetents([.medium])
    }

    // MARK: - Core Lifecycle

    private func startCore() {
        startedAt = Date()
        let core = launchRequest.stagedRom.core
        guard let corePath = RommLibretroBridge.bundledCorePath(forStem: core.libraryStem) else {
            fatalError = "Native core '\(core.libraryStem).framework' is not bundled in this build. Run ios/scripts/build-ios-cores.sh before building the app."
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

        // Immediately record launch on the RomM server (matches Android GameLaunchRecorder)
        // so the game shows up in Continue Playing even if the user later exits without saving.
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

        watchHost.setActiveGame(
            WatchGameContext(
                title: launchRequest.stagedRom.title,
                platformSlug: launchRequest.stagedRom.platformSlug,
                layoutKind: WatchControllerLayoutKind.resolve(
                    platformSlug: launchRequest.stagedRom.platformSlug,
                    isStreaming: false
                )
            )
        )

        inputTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { _ in
            Task { @MainActor in
                let snapshots = gamepadManager.pollSnapshots()
                if gamepadManager.consumePauseShortcut(shortcut: shortcut, snapshots: snapshots)
                    || watchHost.consumePauseRequest() {
                    togglePause(!isPaused)
                    return
                }
                if isPaused {
                    handlePauseMenuGamepad(snapshots: snapshots)
                    return
                }

                let touchSnap = touchInput.snapshot()
                let watchConnected = watchHost.isConnected
                let watchPort = min(max(0, watchHost.assignedPort - 1), 3)
                let watchMask = Int32(watchHost.currentRetroPadMask)
                let activePhysical = snapshots.compactMap { ($0?.connected == true) ? $0 : nil }
                watchHost.updatePhysicalControllerCount(activePhysical.count)

                var physIdx = 0
                for port in 0..<4 {
                    var mask: Int32 = (port == 0 && shouldShowTouchOverlay) ? touchSnap.mask : 0
                    var lx: Int16 = (port == 0 && shouldShowTouchOverlay) ? touchSnap.leftX : 0
                    var ly: Int16 = (port == 0 && shouldShowTouchOverlay) ? touchSnap.leftY : 0
                    var rx: Int16 = (port == 0 && shouldShowTouchOverlay) ? touchSnap.rightX : 0
                    var ry: Int16 = (port == 0 && shouldShowTouchOverlay) ? touchSnap.rightY : 0
                    var lt: Int16 = 0
                    var rt: Int16 = 0

                    if watchConnected && port == watchPort {
                        mask |= watchMask
                    } else if physIdx < activePhysical.count {
                        let gp = activePhysical[physIdx]
                        physIdx += 1
                        mask |= mapping.joypadBitmask(pressedPhysical: gp.pressedCodes)
                        let gLX = Int16(max(-32767, min(32767, Int(gp.axes[0] * 32767))))
                        let gLY = Int16(max(-32767, min(32767, Int(gp.axes[1] * 32767))))
                        let gRX = Int16(max(-32767, min(32767, Int(gp.axes[2] * 32767))))
                        let gRY = Int16(max(-32767, min(32767, Int(gp.axes[3] * 32767))))
                        if abs(gLX) > abs(lx) { lx = gLX }
                        if abs(gLY) > abs(ly) { ly = gLY }
                        if abs(gRX) > abs(rx) { rx = gRX }
                        if abs(gRY) > abs(ry) { ry = gRY }
                        lt = Int16(max(0, min(32767, Int(gp.buttons[6] * 32767))))
                        rt = Int16(max(0, min(32767, Int(gp.buttons[7] * 32767))))
                    }

                    bridge.updateInput(
                        forPort: Int32(port),
                        buttonsMask: mask,
                        leftX: lx,
                        leftY: ly,
                        rightX: rx,
                        rightY: ry,
                        leftTrigger: lt,
                        rightTrigger: rt
                    )
                }
            }
        }
    }

    private func togglePause(_ pause: Bool) {
        isPaused = pause
        if pause {
            pauseFocusIndex = 0
            lastPauseNavState = (false, false, true, true) // prevent immediate accidental activation on open
            touchInput.resetAll()
        }
        bridge.setPaused(pause)
    }

    @ViewBuilder
    private func pauseFocusRing(_ idx: Int) -> some View {
        if gamepadManager.hasPhysicalGamepad && pauseFocusIndex == idx {
            RoundedRectangle(cornerRadius: 10)
                .stroke(Color.cyan, lineWidth: 2.5)
        }
    }

    private func handlePauseMenuGamepad(snapshots: [GamepadPortSnapshot?]) {
        guard !showVideoOptions && !showTouchEditor else { return }
        guard let gp = snapshots.compactMap({ $0 }).first else { return }
        let up = gp.pressedCodes.contains(.dpadUp) || gp.axes[1] < -0.55
        let down = gp.pressedCodes.contains(.dpadDown) || gp.axes[1] > 0.55
        let a = gp.pressedCodes.contains(.a)
        let b = gp.pressedCodes.contains(.b)

        let validIndices = TouchHaptics.supportsDeviceHaptics ? [0, 1, 2, 3, 4, 5, 6] : [0, 1, 3, 4, 5, 6]
        if up && !lastPauseNavState.up {
            let pos = validIndices.firstIndex(of: pauseFocusIndex) ?? 0
            pauseFocusIndex = validIndices[(pos - 1 + validIndices.count) % validIndices.count]
        } else if down && !lastPauseNavState.down {
            let pos = validIndices.firstIndex(of: pauseFocusIndex) ?? 0
            pauseFocusIndex = validIndices[(pos + 1) % validIndices.count]
        } else if b && !lastPauseNavState.b {
            togglePause(false)
        } else if a && !lastPauseNavState.a {
            activatePauseFocusItem()
        }
        lastPauseNavState = (up, down, a, b)
    }

    private func activatePauseFocusItem() {
        switch pauseFocusIndex {
        case 0:
            togglePause(false)
        case 1:
            let enabled = !shouldShowTouchOverlay
            videoOptions.touchControlsVisibility = enabled ? .alwaysOn : .off
            videoOptions.showTouchControlsWhenGamepadConnected = enabled
            container.setVideoOptions(videoOptions)
        case 2:
            videoOptions.touchHapticsEnabled.toggle()
            container.setVideoOptions(videoOptions)
        case 3:
            showVideoOptions = true
        case 4:
            showTouchEditor = true
        case 5:
            exitSession(saveToCloud: true)
        case 6:
            exitSession(saveToCloud: false)
        default:
            break
        }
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
        watchHost.setActiveGame(nil)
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
                onDismissComplete()
                dismiss()
            }
        } else {
            Task.detached(priority: .utility) {
                await syncCoord.recordPlaySession(
                    origin: origin,
                    romId: romId,
                    slot: slot,
                    startedAt: start,
                    endedAt: endedAt
                )
                await MainActor.run { container.notifyLibraryChanged() }
            }
            onDismissComplete()
            dismiss()
        }
    }

    private func reloadTouchLayout(landscape: Bool) {
        let defaults = DefaultTouchLayouts.layout(forCoreId: launchRequest.stagedRom.core.coreId, landscape: landscape)
        let saved = container.storage.touchLayoutOverride(layoutId: defaults.layoutId)
        touchLayout = TouchLayoutMigration.applyOrReset(defaults: defaults, saved: saved)
    }

    private func showToast(_ text: String) {
        toastMessage = text
        Task {
            try? await Task.sleep(nanoseconds: 2_000_000_000)
            if toastMessage == text { toastMessage = nil }
        }
    }
}
