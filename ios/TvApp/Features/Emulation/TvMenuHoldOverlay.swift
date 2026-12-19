import SwiftUI
import UIKit
import UIKit.UIGestureRecognizerSubclass
import GameController
import os.log

private let menuHoldLog = Logger(subsystem: "com.devduford.rommulus.tv", category: "MenuHold")

/// Root-view `UIGestureRecognizer` for Apple TV Remote Back/Menu (`UIPress.PressType.menu`).
/// Paired with a no-op SwiftUI `.onExitCommand {}` on the full-screen game overlay (which tells
/// tvOS PineBoard that `.menu` is handled so the system NEVER exits to the Apple TV Home Screen)
/// and NEVER disabling SwiftUI's own Select/Button gesture recognizers:
/// - During gameplay (`!isPaused`), `.menu` presses synthesized by a physical extended game
///   controller's `B` / `Start` / `Options` button are consumed silently (so they go strictly to
///   the game and never pop open the Pause Menu or exit to the Apple TV Home Screen).
/// - Quick tap on Siri Remote Back (< 1.2s) — or `B` while the Pause Menu is open — toggles Pause.
/// - Hold Siri Remote Back to completion (1.2s): fills the circular progress ring and Saves & Exits.
fileprivate final class TvMenuHoldGestureRecognizer: UIGestureRecognizer, UIGestureRecognizerDelegate {
    var isPaused: Bool = false
    var holdDuration: TimeInterval = 1.2
    var onProgressChanged: ((Double) -> Void)?
    var onTapMenu: (() -> Void)?
    var onHoldComplete: (() -> Void)?

    private var holdStartDate: Date?
    private var displayLink: CADisplayLink?
    private var completedHold = false
    private var swallowedGamepadPress = false

    override init(target: Any?, action: Selector?) {
        super.init(target: target, action: action)
        allowedPressTypes = [NSNumber(value: UIPress.PressType.menu.rawValue)]
        allowedTouchTypes = []
        // Crucial on tvOS: cancelling press delivery to UIResponder/UIApplication prevents
        // UIApplication.pressesEnded(.menu) from exiting to the Apple TV Home Screen,
        // while `allowedPressTypes = [.menu]` ensures `.select`/D-Pad buttons are untouched.
        cancelsTouchesInView = true
        delaysTouchesBegan = false
        delaysTouchesEnded = true
        delegate = self
    }

    override func canPrevent(_ preventedGestureRecognizer: UIGestureRecognizer) -> Bool {
        let menuRaw = NSNumber(value: UIPress.PressType.menu.rawValue)
        return preventedGestureRecognizer.allowedPressTypes == [menuRaw]
    }

    func gestureRecognizer(
        _ gestureRecognizer: UIGestureRecognizer,
        shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
    ) -> Bool {
        let menuRaw = NSNumber(value: UIPress.PressType.menu.rawValue)
        // Do NOT run simultaneously with other `.menu`-only recognizers (e.g. UINavigationController back),
        // but never block SwiftUI's `.select` / button gesture recognizers.
        return otherGestureRecognizer.allowedPressTypes != [menuRaw]
    }

    private static func isExtendedGamepadBackOrMenuPressed() -> Bool {
        for controller in GCController.controllers() {
            guard let gp = controller.extendedGamepad else { continue }
            let vendor = (controller.vendorName ?? "").lowercased()
            if vendor.contains("keyboard") || vendor.contains("virtual") { continue }
            if gp.buttonB.isPressed || gp.buttonB.value > 0.1
                || gp.buttonMenu.isPressed || gp.buttonMenu.value > 0.1
                || (gp.buttonOptions?.isPressed == true) {
                return true
            }
        }
        return false
    }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent) {
        guard presses.contains(where: { $0.type == .menu }) else {
            state = .failed
            return
        }
        // On tvOS with GCSupportsControllerUserInteraction, pressing B (or Start/Menu) on a
        // physical extended gamepad synthesizes UIPress.PressType.menu. During active gameplay,
        // consume it silently so PineBoard does not exit to the Apple TV Home Screen and the game
        // receives B/Start cleanly without opening the Pause Menu.
        if !isPaused && Self.isExtendedGamepadBackOrMenuPressed() {
            swallowedGamepadPress = true
            state = .began
            return
        }
        swallowedGamepadPress = false
        menuHoldLog.info("Menu press began")
        state = .began
        beginHold()
    }

    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent) {
        guard presses.contains(where: { $0.type == .menu }) else { return }
        if swallowedGamepadPress {
            swallowedGamepadPress = false
            state = .ended
            return
        }
        let wasHolding = holdStartDate != nil
        let didComplete = completedHold
        stopTimer()
        holdStartDate = nil
        onProgressChanged?(0.0)
        state = .ended
        if wasHolding && !didComplete {
            menuHoldLog.info("Menu quick tap -> toggle Pause Menu")
            onTapMenu?()
        }
    }

    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent) {
        guard presses.contains(where: { $0.type == .menu }) else { return }
        swallowedGamepadPress = false
        stopTimer()
        holdStartDate = nil
        onProgressChanged?(0.0)
        state = .cancelled
    }

    override func reset() {
        super.reset()
        stopTimer()
        holdStartDate = nil
        completedHold = false
        swallowedGamepadPress = false
    }

    private func beginHold() {
        stopTimer()
        completedHold = false
        holdStartDate = Date()
        let link = CADisplayLink(target: self, selector: #selector(tick))
        link.add(to: .main, forMode: .common)
        displayLink = link
    }

    @objc private func tick() {
        guard let start = holdStartDate else { return }
        let elapsed = Date().timeIntervalSince(start)
        // Small grace delay (180ms) before showing ring so quick taps feel instant.
        if elapsed < 0.18 { return }
        let progress = min(1.0, (elapsed - 0.18) / max(0.2, holdDuration - 0.18))
        onProgressChanged?(progress)
        if progress >= 1.0 && !completedHold {
            completedHold = true
            stopTimer()
            onProgressChanged?(0.0)
            state = .ended
            menuHoldLog.info("Menu hold complete -> Save & Exit")
            onHoldComplete?()
        }
    }

    private func stopTimer() {
        displayLink?.invalidate()
        displayLink = nil
    }

    deinit {
        stopTimer()
    }
}

/// Installs `TvMenuHoldGestureRecognizer` on `window.rootViewController.view` while mounted and
/// serves as the active focus target during gameplay (`!isPaused`).
struct TvMenuHoldDetector: UIViewRepresentable {
    let isPaused: Bool
    let holdDuration: TimeInterval
    @Binding var holdProgress: Double
    let onTapMenu: () -> Void
    let onHoldComplete: () -> Void

    func makeUIView(context: Context) -> MenuHoldHostView {
        let view = MenuHoldHostView()
        view.backgroundColor = .clear
        configure(view)
        return view
    }

    func updateUIView(_ uiView: MenuHoldHostView, context: Context) {
        configure(uiView)
    }

    static func dismantleUIView(_ uiView: MenuHoldHostView, coordinator: ()) {
        uiView.detachRecognizer()
    }

    private func configure(_ view: MenuHoldHostView) {
        view.setGameplayFocused(!isPaused)
        view.recognizer.isPaused = isPaused
        view.recognizer.holdDuration = holdDuration
        view.recognizer.onProgressChanged = { p in
            DispatchQueue.main.async {
                holdProgress = p
            }
        }
        view.recognizer.onTapMenu = {
            DispatchQueue.main.async {
                onTapMenu()
            }
        }
        view.recognizer.onHoldComplete = {
            DispatchQueue.main.async {
                onHoldComplete()
            }
        }
    }

    final class MenuHoldHostView: UIView {
        fileprivate let recognizer = TvMenuHoldGestureRecognizer()
        private weak var attachedHostView: UIView?
        private var gameplayFocused: Bool = true

        override var canBecomeFocused: Bool { gameplayFocused }

        override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            if presses.contains(where: { $0.type == .menu }) { return }
            super.pressesBegan(presses, with: event)
        }

        override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            if presses.contains(where: { $0.type == .menu }) { return }
            super.pressesEnded(presses, with: event)
        }

        override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            if presses.contains(where: { $0.type == .menu }) { return }
            super.pressesCancelled(presses, with: event)
        }

        func setGameplayFocused(_ focused: Bool) {
            let changed = (gameplayFocused != focused)
            gameplayFocused = focused
            if changed {
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    let target: UIFocusEnvironment = self.window ?? self
                    target.setNeedsFocusUpdate()
                    target.updateFocusIfNeeded()
                }
            }
        }

        override func didMoveToWindow() {
            super.didMoveToWindow()
            detachRecognizer()
            if let window {
                // Attach to rootViewController.view (NOT window directly) so tvOS PineBoard
                // recognizes that the view hierarchy handles `.menu` and stays in the app.
                let target = window.rootViewController?.view ?? self
                target.addGestureRecognizer(recognizer)
                attachedHostView = target
                if gameplayFocused {
                    DispatchQueue.main.async { [weak self] in
                        self?.setNeedsFocusUpdate()
                        self?.updateFocusIfNeeded()
                    }
                }
            }
        }

        func detachRecognizer() {
            if let host = attachedHostView {
                host.removeGestureRecognizer(recognizer)
                attachedHostView = nil
            }
        }

        deinit {
            detachRecognizer()
        }
    }
}

/// Visual circular progress ring HUD shown while holding Back/Menu on Apple TV Remote.
struct TvBackHoldHUD: View {
    let progress: Double
    let accentColor: Color

    var body: some View {
        if progress > 0.01 {
            VStack {
                HStack(spacing: 18) {
                    ZStack {
                        Circle()
                            .stroke(Color.white.opacity(0.25), lineWidth: 5)
                        Circle()
                            .trim(from: 0, to: CGFloat(min(1.0, progress)))
                            .stroke(accentColor, style: StrokeStyle(lineWidth: 5, lineCap: .round))
                            .rotationEffect(.degrees(-90))
                    }
                    .frame(width: 38, height: 38)

                    Text("Hold Back to Save & Exit…")
                        .font(.headline)
                        .foregroundStyle(.white)
                }
                .padding(.horizontal, 28)
                .padding(.vertical, 16)
                .background(Color.black.opacity(0.84))
                .overlay(Capsule().stroke(accentColor.opacity(0.65), lineWidth: 1.5))
                .clipShape(Capsule())
                .padding(.top, 52)
                Spacer()
            }
            .transition(.opacity)
        }
    }
}
