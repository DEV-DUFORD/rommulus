import SwiftUI
import UIKit
import RomMulusCore

/// Typed navigation routes so physical gamepad `A` (push) and `B` (pop) work identically
/// alongside touch navigation across every tab on iPhone and iPad.
enum AppNavRoute: Hashable {
    case gameDetail(romId: Int64)
    case romGridPlatform(platformId: Int64, title: String)
    case romGridCollection(collectionId: Int64, title: String)
    case settings
    case biosConfiguration
    case controllerSettings
    case saveQuarantine
    case licenses
}

/// Spatial 2D physical controller navigation coordinator for the iOS (iPhone & iPad) app shell.
/// Automatically suspends while native emulation or remote streaming is active.
@MainActor
final class AppGamepadNavigator: ObservableObject {
    struct FocusTarget {
        let id: String
        let screenId: String
        let frame: CGRect
        let action: () -> Void
    }

    @Published private(set) var isActive: Bool = false
    @Published private(set) var focusedId: String?
    @Published var activeTab: AppTab = .home {
        didSet {
            if oldValue != activeTab {
                manuallyMovedScreens.remove("tab.\(activeTab.rawValue)")
                reconcileFocusForActiveScreen()
            }
        }
    }

    var onSwitchTab: ((Int) -> Void)?
    var onOpenSettings: (() -> Void)?
    var onGlobalBack: (() -> Bool)?

    private let gamepadManager = PhysicalGamepadManager()
    private var pollTimer: Timer?
    private var targets: [String: FocusTarget] = [:]
    private var pushedScreens: [String] = []
    private var backHandlers: [String: () -> Void] = [:]
    private var scrollHandlers: [String: [String: (String) -> Void]] = [:]
    private var preferredInitialIds: [String: [String]] = [:]
    private var manuallyMovedScreens = Set<String>()
    private var suspensionTokens = Set<UUID>()
    private var isStarted = false

    private var prevA = false
    private var prevB = false
    private var prevL1 = false
    private var prevR1 = false
    private var prevStart = false
    private var activeDirection: Direction? = nil
    private var lastRepeatAt: TimeInterval = 0
    private var hasInitialRepeated = false

    private let haptic = UIImpactFeedbackGenerator(style: .light)

    enum Direction: Equatable {
        case up, down, left, right
    }

    var activeScreenId: String {
        pushedScreens.last ?? "tab.\(activeTab.rawValue)"
    }

    var isSuspended: Bool {
        !suspensionTokens.isEmpty
    }

    func start() {
        isStarted = true
        guard !isSuspended else { return }
        startTimerIfNeeded()
    }

    func stop() {
        isStarted = false
        pollTimer?.invalidate()
        pollTimer = nil
    }

    private func startTimerIfNeeded() {
        guard isStarted, !isSuspended, pollTimer == nil else { return }
        haptic.prepare()
        pollTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.pollTick()
            }
        }
    }

    func suspend(token: UUID) {
        suspensionTokens.insert(token)
        pollTimer?.invalidate()
        pollTimer = nil
        resetInputEdges()
    }

    func resume(token: UUID) {
        suspensionTokens.remove(token)
        resetInputEdges()
        startTimerIfNeeded()
    }

    func pushScreen(_ screenId: String, preferredInitialIds: [String] = [], onBack: (() -> Void)? = nil) {
        pushedScreens.removeAll { $0 == screenId }
        pushedScreens.append(screenId)
        manuallyMovedScreens.remove(screenId)
        if !preferredInitialIds.isEmpty {
            self.preferredInitialIds[screenId] = preferredInitialIds
        }
        if let onBack { backHandlers[screenId] = onBack }
        reconcileFocusForActiveScreen()
    }

    func popScreen(_ screenId: String) {
        pushedScreens.removeAll { $0 == screenId }
        manuallyMovedScreens.remove(screenId)
        preferredInitialIds.removeValue(forKey: screenId)
        backHandlers.removeValue(forKey: screenId)
        scrollHandlers.removeValue(forKey: screenId)
        targets = targets.filter { $0.value.screenId != screenId }
        reconcileFocusForActiveScreen()
    }

    func registerScrollHandler(screenId: String, key: String = "default", handler: @escaping (String) -> Void) {
        var map = scrollHandlers[screenId] ?? [:]
        map[key] = handler
        scrollHandlers[screenId] = map
    }

    private func notifyScrollHandlers(screenId: String, targetId: String) {
        guard let map = scrollHandlers[screenId] else { return }
        for handler in map.values {
            handler(targetId)
        }
    }

    func registerTarget(id: String, screenId: String, frame: CGRect, action: @escaping () -> Void) {
        guard frame.width > 1 && frame.height > 1 else { return }
        let key = "\(screenId)::\(id)"
        targets[key] = FocusTarget(id: id, screenId: screenId, frame: frame, action: action)
        guard isActive && screenId == activeScreenId else { return }
        if !manuallyMovedScreens.contains(screenId) {
            if let prefs = preferredInitialIds[screenId] {
                for pref in prefs {
                    if targets["\(screenId)::\(pref)"] != nil {
                        if focusedId != pref {
                            focusedId = pref
                            notifyScrollHandlers(screenId: screenId, targetId: pref)
                        }
                        return
                    }
                }
            }
            // SwiftUI fires .onAppear bottom-up, so re-evaluate top-leftmost target as rows
            // finish registering (without scrolling the page to the bottom during initial mount).
            selectInitialTarget(on: screenId, scroll: false)
        } else if focusedId == nil {
            selectInitialTarget(on: screenId)
        }
    }

    func unregisterTarget(id: String, screenId: String) {
        let key = "\(screenId)::\(id)"
        targets.removeValue(forKey: key)
        if focusedId == id && screenId == activeScreenId {
            focusedId = nil
        }
    }

    func isFocused(_ id: String, on screenId: String) -> Bool {
        isActive && screenId == activeScreenId && focusedId == id
    }

    func deactivateFocusRing() {
        if isActive { isActive = false }
    }

    // MARK: - Polling

    private func resetInputEdges() {
        prevA = true
        prevB = true
        prevL1 = true
        prevR1 = true
        prevStart = true
        activeDirection = nil
    }

    private func pollTick() {
        guard !isSuspended else { return }
        guard let gp = gamepadManager.pollSnapshots().compactMap({ $0 }).first else {
            if isActive { isActive = false }
            return
        }

        let lx = gp.axes.count > 0 ? gp.axes[0] : 0
        let ly = gp.axes.count > 1 ? gp.axes[1] : 0
        let dpadUp = gp.pressedCodes.contains(.dpadUp)
        let dpadDown = gp.pressedCodes.contains(.dpadDown)
        let dpadLeft = gp.pressedCodes.contains(.dpadLeft)
        let dpadRight = gp.pressedCodes.contains(.dpadRight)

        let dir: Direction?
        if dpadUp {
            dir = .up
        } else if dpadDown {
            dir = .down
        } else if dpadLeft {
            dir = .left
        } else if dpadRight {
            dir = .right
        } else if max(abs(lx), abs(ly)) > 0.55 {
            // Dominant analog axis wins so slight diagonal drift while pushing left/right never jumps vertically.
            if abs(lx) >= abs(ly) {
                dir = lx > 0 ? .right : .left
            } else {
                dir = ly > 0 ? .down : .up
            }
        } else {
            dir = nil
        }
        let a = gp.pressedCodes.contains(.a)
        let b = gp.pressedCodes.contains(.b)
        let l1 = gp.pressedCodes.contains(.leftShoulder)
        let r1 = gp.pressedCodes.contains(.rightShoulder)
        let start = gp.pressedCodes.contains(.menu)

        let now = Date().timeIntervalSinceReferenceDate
        if let dir {
            if !isActive { isActive = true }
            if dir != activeDirection {
                activeDirection = dir
                lastRepeatAt = now
                hasInitialRepeated = false
                moveFocus(dir)
            } else {
                let threshold = hasInitialRepeated ? 0.14 : 0.28
                if now - lastRepeatAt >= threshold {
                    lastRepeatAt = now
                    hasInitialRepeated = true
                    moveFocus(dir)
                }
            }
        } else {
            activeDirection = nil
        }

        if a && !prevA {
            if !isActive {
                isActive = true
                selectInitialTarget(on: activeScreenId)
            } else {
                activateFocused()
            }
        }
        if b && !prevB {
            isActive = true
            triggerBack()
        }
        if l1 && !prevL1 {
            isActive = true
            onSwitchTab?(-1)
        } else if r1 && !prevR1 {
            isActive = true
            onSwitchTab?(1)
        }
        if start && !prevStart {
            isActive = true
            onOpenSettings?()
        }

        prevA = a
        prevB = b
        prevL1 = l1
        prevR1 = r1
        prevStart = start
    }

    // MARK: - Spatial Focus Navigation

    private func targetsOnActiveScreen() -> [FocusTarget] {
        let screen = activeScreenId
        return targets.values.filter { $0.screenId == screen && $0.frame.width > 1 && $0.frame.height > 1 }
    }

    private func reconcileFocusForActiveScreen() {
        let list = targetsOnActiveScreen()
        if let cur = focusedId, list.contains(where: { $0.id == cur }) {
            return
        }
        if isActive {
            selectInitialTarget(on: activeScreenId)
        } else {
            focusedId = nil
        }
    }

    private func selectInitialTarget(on screenId: String, scroll: Bool = true) {
        if let prefs = preferredInitialIds[screenId] {
            for pref in prefs {
                if targets["\(screenId)::\(pref)"] != nil {
                    focusedId = pref
                    if scroll {
                        notifyScrollHandlers(screenId: screenId, targetId: pref)
                    }
                    return
                }
            }
        }
        let list = targets.values.filter { $0.screenId == screenId && $0.frame.maxY > 0 }
        guard let first = list.min(by: { a, b in
            if abs(a.frame.minY - b.frame.minY) > 36 {
                return a.frame.minY < b.frame.minY
            }
            return a.frame.minX < b.frame.minX
        }) else {
            focusedId = nil
            return
        }
        focusedId = first.id
        if scroll {
            notifyScrollHandlers(screenId: screenId, targetId: first.id)
        }
    }

    private func moveFocus(_ dir: Direction) {
        let screen = activeScreenId
        let list = targetsOnActiveScreen()
        guard !list.isEmpty else { return }

        guard let curId = focusedId, let cur = list.first(where: { $0.id == curId }) else {
            selectInitialTarget(on: screen)
            haptic.impactOccurred(intensity: 0.5)
            return
        }

        let curCenter = CGPoint(x: cur.frame.midX, y: cur.frame.midY)
        var best: (target: FocusTarget, score: CGFloat)? = nil

        for cand in list where cand.id != cur.id {
            let c = CGPoint(x: cand.frame.midX, y: cand.frame.midY)
            let dx = c.x - curCenter.x
            let dy = c.y - curCenter.y

            let primary: CGFloat
            let secondary: CGFloat
            switch dir {
            case .right:
                guard dx > 8 else { continue }
                primary = dx
                secondary = abs(dy)
            case .left:
                guard dx < -8 else { continue }
                primary = -dx
                secondary = abs(dy)
            case .down:
                guard dy > 8 else { continue }
                primary = dy
                secondary = abs(dx)
            case .up:
                guard dy < -8 else { continue }
                primary = -dy
                secondary = abs(dx)
            }

            // Left/Right strictly stay on the same horizontal row so reaching the end of a shelf
            // or scrolling fast never jumps up or down onto another row/shelf.
            let sameRowPenalty: CGFloat
            if dir == .left || dir == .right {
                let rowTolerance = max(cur.frame.height, cand.frame.height) * 0.75
                guard secondary <= rowTolerance else { continue }
                sameRowPenalty = secondary * 1.2
            } else {
                sameRowPenalty = secondary * 2.2
            }

            let score = primary + sameRowPenalty
            if best == nil || score < best!.score {
                best = (cand, score)
            }
        }

        if let next = best?.target {
            manuallyMovedScreens.insert(screen)
            focusedId = next.id
            notifyScrollHandlers(screenId: screen, targetId: next.id)
            haptic.impactOccurred(intensity: 0.5)
            haptic.prepare()
        }
    }

    private func activateFocused() {
        let screen = activeScreenId
        guard let curId = focusedId,
              let target = targets["\(screen)::\(curId)"] else {
            selectInitialTarget(on: screen)
            return
        }
        haptic.impactOccurred(intensity: 0.85)
        haptic.prepare()
        target.action()
    }

    private func triggerBack() {
        let screen = activeScreenId
        if let handler = backHandlers[screen] {
            handler()
            return
        }
        _ = onGlobalBack?()
    }
}

// MARK: - SwiftUI View Modifiers

enum GamepadFocusShape {
    case roundedRectangle(CGFloat)
    case capsule
}

private struct GamepadFocusableModifier: ViewModifier {
    let id: String
    let screenId: String
    let shape: GamepadFocusShape
    let action: () -> Void

    @EnvironmentObject private var navigator: AppGamepadNavigator

    @ViewBuilder
    private func focusOverlay(focused: Bool) -> some View {
        switch shape {
        case .roundedRectangle(let cornerRadius):
            RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                .stroke(focused ? Color.cyan : Color.clear, lineWidth: 3)
                .shadow(color: focused ? Color.cyan.opacity(0.65) : .clear, radius: 8)
                .allowsHitTesting(false)
        case .capsule:
            Capsule(style: .continuous)
                .stroke(focused ? Color.cyan : Color.clear, lineWidth: 3)
                .shadow(color: focused ? Color.cyan.opacity(0.65) : .clear, radius: 8)
                .allowsHitTesting(false)
        }
    }

    func body(content: Content) -> some View {
        let focused = navigator.isFocused(id, on: screenId)
        content
            .id(id)
            .background(
                GeometryReader { geo in
                    let frame = geo.frame(in: .global)
                    Color.clear
                        .onAppear {
                            navigator.registerTarget(id: id, screenId: screenId, frame: frame, action: action)
                        }
                        .onChange(of: frame) { newFrame in
                            navigator.registerTarget(id: id, screenId: screenId, frame: newFrame, action: action)
                        }
                }
            )
            .overlay(focusOverlay(focused: focused))
            .scaleEffect(focused ? 1.03 : 1.0)
            .animation(.easeOut(duration: 0.12), value: focused)
            .onDisappear {
                navigator.unregisterTarget(id: id, screenId: screenId)
            }
    }
}

extension View {
    /// Registers a SwiftUI view as a spatial gamepad focus target on the given screen.
    func gamepadFocusable(
        id: String,
        screenId: String,
        cornerRadius: CGFloat = 14,
        action: @escaping () -> Void
    ) -> some View {
        modifier(GamepadFocusableModifier(
            id: id,
            screenId: screenId,
            shape: .roundedRectangle(cornerRadius),
            action: action
        ))
    }

    /// Registers a SwiftUI view as a spatial gamepad focus target with an explicit focus ring shape.
    func gamepadFocusable(
        id: String,
        screenId: String,
        shape: GamepadFocusShape,
        action: @escaping () -> Void
    ) -> some View {
        modifier(GamepadFocusableModifier(
            id: id,
            screenId: screenId,
            shape: shape,
            action: action
        ))
    }
}
