import SwiftUI
import UIKit
import CoreHaptics
import RomMulusCore

/// Pre-warmed Taptic Engine impact helper for crisp, zero-latency touch control haptics.
@MainActor
final class TouchHaptics {
    static let shared = TouchHaptics()
    /// True only on devices with physical haptic hardware (iPhones; false on iPads/Simulators).
    static let supportsDeviceHaptics: Bool = CHHapticEngine.capabilitiesForHardware().supportsHaptics
    private let buttonGenerator = UIImpactFeedbackGenerator(style: .medium)
    private let dpadGenerator = UIImpactFeedbackGenerator(style: .light)

    private init() {
        if Self.supportsDeviceHaptics {
            buttonGenerator.prepare()
            dpadGenerator.prepare()
        }
    }

    func buttonPress(enabled: Bool) {
        guard enabled && Self.supportsDeviceHaptics else { return }
        buttonGenerator.impactOccurred(intensity: 0.85)
        buttonGenerator.prepare()
    }

    func dpadStep(enabled: Bool) {
        guard enabled && Self.supportsDeviceHaptics else { return }
        dpadGenerator.impactOccurred(intensity: 0.75)
        dpadGenerator.prepare()
    }
}

/// Observable real-time touch input state merged with physical gamepad input before sending to libretro.
final class TouchInputState: ObservableObject {
    private let lock = NSLock()
    private var pressedControls = Set<CoreControlId>()
    private var leftStick = CGPoint.zero
    private var rightStick = CGPoint.zero

    func setPressed(_ control: CoreControlId, pressed: Bool) {
        lock.lock()
        if pressed { pressedControls.insert(control) } else { pressedControls.remove(control) }
        lock.unlock()
    }

    func setDpad(up: Bool, down: Bool, left: Bool, right: Bool) {
        lock.lock()
        if up { pressedControls.insert(.dpadUp) } else { pressedControls.remove(.dpadUp) }
        if down { pressedControls.insert(.dpadDown) } else { pressedControls.remove(.dpadDown) }
        if left { pressedControls.insert(.dpadLeft) } else { pressedControls.remove(.dpadLeft) }
        if right { pressedControls.insert(.dpadRight) } else { pressedControls.remove(.dpadRight) }
        lock.unlock()
    }

    func setStick(isRight: Bool, x: CGFloat, y: CGFloat) {
        lock.lock()
        let clamped = CGPoint(x: max(-1, min(1, x)), y: max(-1, min(1, y)))
        if isRight { rightStick = clamped } else { leftStick = clamped }
        lock.unlock()
    }

    func snapshot() -> (mask: Int32, leftX: Int16, leftY: Int16, rightX: Int16, rightY: Int16) {
        lock.lock()
        defer { lock.unlock() }
        var mask: Int32 = 0
        for control in pressedControls {
            if let bit = control.retroJoypadBit {
                mask |= (1 << bit)
            }
        }
        return (
            mask,
            Int16(max(-32767, min(32767, Int(leftStick.x * 32767)))),
            Int16(max(-32767, min(32767, Int(leftStick.y * 32767)))),
            Int16(max(-32767, min(32767, Int(rightStick.x * 32767)))),
            Int16(max(-32767, min(32767, Int(rightStick.y * 32767))))
        )
    }

    func resetAll() {
        lock.lock()
        pressedControls.removeAll()
        leftStick = .zero
        rightStick = .zero
        lock.unlock()
    }

    /// Exports current touch input as a W3C Standard Gamepad API (Xbox 360) snapshot for Selkies streaming.
    func w3cGamepadSnapshot(port: Int = 0) -> GamepadPortSnapshot {
        lock.lock()
        let pressed = pressedControls
        let ls = leftStick
        let rs = rightStick
        lock.unlock()

        var buttons = Array(repeating: 0.0, count: 16)
        func set(_ idx: Int, _ control: CoreControlId) {
            buttons[idx] = pressed.contains(control) ? 1.0 : 0.0
        }
        // W3C Standard Gamepad (Xbox 360):
        // 0=A(South), 1=B(East), 2=X(West), 3=Y(North), 4=LB, 5=RB, 6=LT, 7=RT,
        // 8=Back, 9=Start, 10=L3, 11=R3, 12=Up, 13=Down, 14=Left, 15=Right
        set(0, .buttonB)
        set(1, .buttonA)
        set(2, .buttonY)
        set(3, .buttonX)
        set(4, .buttonL)
        set(5, .buttonR)
        set(6, .buttonL2)
        set(7, .buttonR2)
        set(8, .select)
        set(9, .start)
        set(10, .buttonL3)
        set(11, .buttonR3)
        set(12, .dpadUp)
        set(13, .dpadDown)
        set(14, .dpadLeft)
        set(15, .dpadRight)

        return GamepadPortSnapshot(
            port: port,
            id: "RomMulus Virtual Xbox 360 Controller",
            connected: true,
            buttons: buttons,
            axes: [Double(ls.x), Double(ls.y), Double(rs.x), Double(rs.y)],
            pressedCodes: []
        )
    }
}

/// Visual state mirrored from the native UIKit multi-touch handler so SwiftUI renders
/// instant pressed highlights, active D-pad arms, and analog stick offsets for all fingers.
@MainActor
final class TouchOverlayVisualState: ObservableObject {
    @Published var pressedVisualIds: Set<String> = []
    @Published var dpadUp: Bool = false
    @Published var dpadDown: Bool = false
    @Published var dpadLeft: Bool = false
    @Published var dpadRight: Bool = false
    @Published var leftStickOffset: CGPoint = .zero
    @Published var leftStickActive: Bool = false
    @Published var rightStickOffset: CGPoint = .zero
    @Published var rightStickActive: Bool = false
}

struct TouchControllerOverlayView: View {
    let layout: ConsoleTouchLayout
    let inputState: TouchInputState
    let hapticsEnabled: Bool
    let onPauseTapped: () -> Void

    @Environment(\.rommPalette) private var palette
    @StateObject private var visualState = TouchOverlayVisualState()

    var body: some View {
        GeometryReader { geo in
            let size = geo.size
            ZStack {
                // Visual layer (non-interactive; all touch tracking handled by the UIKit multi-touch layer on top)
                ForEach(layout.controls.filter(\.visible)) { control in
                    let w = max(36, control.size.width * size.width)
                    let h = max(32, control.size.height * size.height)
                    let pos = CGPoint(x: control.center.x * size.width, y: control.center.y * size.height)

                    controlVisual(control, width: w, height: h)
                        .opacity(control.opacity)
                        .position(pos)
                }
                .allowsHitTesting(false)

                // True 10-finger multi-touch & chording capture surface (passes empty-space touches through!)
                MultiTouchControlSurface(
                    layout: layout,
                    inputState: inputState,
                    visualState: visualState,
                    hapticsEnabled: hapticsEnabled,
                    onPauseTapped: onPauseTapped
                )
                .frame(width: size.width, height: size.height)
            }
        }
        .ignoresSafeArea()
    }

    @ViewBuilder
    private func controlVisual(_ def: TouchControlDefinition, width: CGFloat, height: CGFloat) -> some View {
        let isPressed = visualState.pressedVisualIds.contains(def.visualId)
        switch def.kind {
        case .menu:
            HStack(spacing: 4) {
                Image(systemName: "pause.fill")
                Text("MENU").font(.system(size: 11, weight: .bold))
            }
            .foregroundStyle(isPressed ? Color.black : Color.white)
            .frame(width: width, height: height)
            .background(isPressed ? palette.romm400.opacity(0.9) : Color.white.opacity(0.18))
            .overlay(Capsule().stroke(isPressed ? Color.white : Color.white.opacity(0.65), lineWidth: isPressed ? 2.2 : 1.5))
            .clipShape(Capsule())
            .scaleEffect(isPressed ? 0.92 : 1.0)

        case .button(_, let label, let shape):
            TouchButtonVisual(
                label: label,
                shape: shape,
                width: width,
                height: height,
                accentColor: palette.romm400,
                isPressed: isPressed
            )

        case .dpad:
            TouchDpadVisual(
                size: min(width, height),
                accentColor: palette.romm400,
                up: visualState.dpadUp,
                down: visualState.dpadDown,
                left: visualState.dpadLeft,
                right: visualState.dpadRight
            )

        case .stick(let isRight):
            TouchAnalogStickVisual(
                size: min(width, height),
                accentColor: palette.romm400,
                normalizedOffset: isRight ? visualState.rightStickOffset : visualState.leftStickOffset,
                isActive: isRight ? visualState.rightStickActive : visualState.leftStickActive
            )
        }
    }
}

// MARK: - Native UIKit Multi-Touch & Chording Surface

private struct MultiTouchControlSurface: UIViewRepresentable {
    let layout: ConsoleTouchLayout
    let inputState: TouchInputState
    let visualState: TouchOverlayVisualState
    let hapticsEnabled: Bool
    let onPauseTapped: () -> Void

    func makeUIView(context: Context) -> MultiTouchOverlayUIView {
        let view = MultiTouchOverlayUIView()
        view.configure(
            layout: layout,
            inputState: inputState,
            visualState: visualState,
            hapticsEnabled: hapticsEnabled,
            onPauseTapped: onPauseTapped
        )
        return view
    }

    func updateUIView(_ uiView: MultiTouchOverlayUIView, context: Context) {
        uiView.configure(
            layout: layout,
            inputState: inputState,
            visualState: visualState,
            hapticsEnabled: hapticsEnabled,
            onPauseTapped: onPauseTapped
        )
    }
}

private final class MultiTouchOverlayUIView: UIView {
    private enum LockedRole {
        case dpad(visualId: String)
        case stick(visualId: String, isRight: Bool)
        case menu(visualId: String)
        case buttons
    }

    private struct ActiveTouch {
        var role: LockedRole
        var location: CGPoint
    }

    private var layout: ConsoleTouchLayout?
    private var inputState: TouchInputState?
    private var visualState: TouchOverlayVisualState?
    private var hapticsEnabled: Bool = true
    private var onPauseTapped: (() -> Void)?

    private var activeTouches: [ObjectIdentifier: ActiveTouch] = [:]
    private var lastPressedVisualIds: Set<String> = []
    private var lastDpad = (up: false, down: false, left: false, right: false)

    override init(frame: CGRect) {
        super.init(frame: frame)
        isMultipleTouchEnabled = true
        isOpaque = false
        backgroundColor = .clear
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    func configure(
        layout: ConsoleTouchLayout,
        inputState: TouchInputState,
        visualState: TouchOverlayVisualState,
        hapticsEnabled: Bool,
        onPauseTapped: @escaping () -> Void
    ) {
        self.layout = layout
        self.inputState = inputState
        self.visualState = visualState
        self.hapticsEnabled = hapticsEnabled
        self.onPauseTapped = onPauseTapped
    }

    /// Pass through touches on empty video space (e.g. 3DS/DS touchscreens during remote streaming)
    /// while capturing touches on any virtual control.
    override func point(inside point: CGPoint, with event: UIEvent?) -> Bool {
        guard let layout else { return false }
        for control in layout.controls where control.visible {
            if hitRect(for: control, padding: 14).contains(point) {
                return true
            }
        }
        return false
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let layout else { return }
        for touch in touches {
            let loc = touch.location(in: self)
            let role = determineRole(at: loc, layout: layout)
            activeTouches[ObjectIdentifier(touch)] = ActiveTouch(role: role, location: loc)
            if case .stick = role {
                TouchHaptics.shared.dpadStep(enabled: hapticsEnabled)
            }
        }
        recomputeAll()
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches {
            let id = ObjectIdentifier(touch)
            if var entry = activeTouches[id] {
                entry.location = touch.location(in: self)
                activeTouches[id] = entry
            }
        }
        recomputeAll()
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        var triggerMenu = false
        for touch in touches {
            let id = ObjectIdentifier(touch)
            if let entry = activeTouches.removeValue(forKey: id),
               case .menu(let vid) = entry.role,
               let def = layout?.controls.first(where: { $0.visualId == vid }),
               hitRect(for: def, padding: 16).contains(touch.location(in: self)) {
                triggerMenu = true
            }
        }
        recomputeAll()
        if triggerMenu {
            TouchHaptics.shared.buttonPress(enabled: hapticsEnabled)
            onPauseTapped?()
        }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches {
            activeTouches.removeValue(forKey: ObjectIdentifier(touch))
        }
        recomputeAll()
    }

    private func controlFrame(for control: TouchControlDefinition) -> CGRect {
        let size = bounds.size
        let rawW = max(36, control.size.width * size.width)
        let rawH = max(32, control.size.height * size.height)
        let w: CGFloat
        let h: CGFloat
        switch control.kind {
        case .dpad, .stick:
            let side = min(rawW, rawH)
            w = side; h = side
        case .button(_, _, .circle):
            let side = min(rawW, rawH)
            w = side; h = side
        case .button(_, _, .roundedRect), .menu:
            w = rawW; h = rawH
        }
        let cx = control.center.x * size.width
        let cy = control.center.y * size.height
        return CGRect(x: cx - w / 2, y: cy - h / 2, width: w, height: h)
    }

    private func hitRect(for control: TouchControlDefinition, padding: CGFloat) -> CGRect {
        controlFrame(for: control).insetBy(dx: -padding, dy: -padding)
    }

    private func determineRole(at point: CGPoint, layout: ConsoleTouchLayout) -> LockedRole {
        // Priority: Menu -> Sticks -> D-Pad -> Buttons (multi-touch / thumb-roll chordable)
        for control in layout.controls where control.visible {
            if case .menu = control.kind, hitRect(for: control, padding: 10).contains(point) {
                return .menu(visualId: control.visualId)
            }
        }
        for control in layout.controls where control.visible {
            if case .stick(let isRight) = control.kind, hitRect(for: control, padding: 14).contains(point) {
                return .stick(visualId: control.visualId, isRight: isRight)
            }
        }
        for control in layout.controls where control.visible {
            if case .dpad = control.kind, hitRect(for: control, padding: 16).contains(point) {
                return .dpad(visualId: control.visualId)
            }
        }
        return .buttons
    }

    private func recomputeAll() {
        guard let layout, let inputState, let visualState else { return }

        var newPressedVisualIds = Set<String>()
        var pressedControls = Set<CoreControlId>()
        var dpadUp = false, dpadDown = false, dpadLeft = false, dpadRight = false
        var leftStick = CGPoint.zero, leftActive = false
        var rightStick = CGPoint.zero, rightActive = false

        let visibleControls = layout.controls.filter(\.visible)
        let buttonDefs: [(TouchControlDefinition, CoreControlId, CGRect)] = visibleControls.compactMap { def in
            if case .button(let cid, _, _) = def.kind {
                return (def, cid, controlFrame(for: def))
            }
            return nil
        }

        for entry in activeTouches.values {
            switch entry.role {
            case .menu(let vid):
                if let def = visibleControls.first(where: { $0.visualId == vid }),
                   hitRect(for: def, padding: 16).contains(entry.location) {
                    newPressedVisualIds.insert(vid)
                }

            case .dpad(let vid):
                if let def = visibleControls.first(where: { $0.visualId == vid }) {
                    let rect = controlFrame(for: def)
                    let dx = (entry.location.x - rect.midX) / max(1, rect.width / 2)
                    let dy = (entry.location.y - rect.midY) / max(1, rect.height / 2)
                    let dist = hypot(dx, dy)
                    // Polar angle sectors: generous +/-28 deg cardinal zones (56 deg wide)
                    // and intentional 34 deg diagonal corners (28..62 deg) to prevent accidental diagonals.
                    if dist >= 0.20 {
                        let angleDeg = atan2(dy, dx) * 180.0 / .pi // -180..180 (0=Right, 90=Down, -90=Up)
                        let absAngle = abs(angleDeg)
                        if absAngle <= 62.0 { dpadRight = true }
                        if absAngle >= 118.0 { dpadLeft = true }
                        if angleDeg >= 28.0 && angleDeg <= 152.0 { dpadDown = true }
                        if angleDeg <= -28.0 && angleDeg >= -152.0 { dpadUp = true }
                    }
                }

            case .stick(let vid, let isRight):
                if let def = visibleControls.first(where: { $0.visualId == vid }) {
                    let rect = controlFrame(for: def)
                    let radius = max(1, rect.width * 0.5)
                    let maxR = max(1, radius * 0.78)
                    let dx = entry.location.x - rect.midX
                    let dy = entry.location.y - rect.midY
                    let dist = hypot(dx, dy)
                    let scale = dist > maxR ? maxR / dist : 1.0
                    let norm = CGPoint(x: (dx * scale) / maxR, y: (dy * scale) / maxR)
                    if isRight {
                        rightStick = norm
                        rightActive = true
                    } else {
                        leftStick = norm
                        leftActive = true
                    }
                }

            case .buttons:
                // Check every button within a generous hit radius (+10pt) so:
                // 1) Multiple fingers can chord any combination of buttons simultaneously, AND
                // 2) One thumb placed between / rolled across adjacent face buttons (e.g. Y + B or X + A) chords both!
                for (def, cid, rect) in buttonDefs {
                    let expanded = rect.insetBy(dx: -10, dy: -10)
                    if expanded.contains(entry.location) {
                        newPressedVisualIds.insert(def.visualId)
                        pressedControls.insert(cid)
                    }
                }
            }
        }

        // Fire haptics ONLY on newly pressed buttons or newly engaged D-pad directions.
        let newlyPressedButtons = newPressedVisualIds.subtracting(lastPressedVisualIds)
        if !newlyPressedButtons.isEmpty {
            TouchHaptics.shared.buttonPress(enabled: hapticsEnabled)
        }
        let dpadNewlyEngaged = (dpadUp && !lastDpad.up) || (dpadDown && !lastDpad.down)
            || (dpadLeft && !lastDpad.left) || (dpadRight && !lastDpad.right)
        if dpadNewlyEngaged {
            TouchHaptics.shared.dpadStep(enabled: hapticsEnabled)
        }

        lastPressedVisualIds = newPressedVisualIds
        lastDpad = (dpadUp, dpadDown, dpadLeft, dpadRight)

        // Update thread-safe emulator/streaming input state atomically.
        for control in CoreControlId.allCases {
            switch control {
            case .dpadUp, .dpadDown, .dpadLeft, .dpadRight, .leftStickX, .leftStickY, .rightStickX, .rightStickY, .pauseMenu:
                continue
            default:
                inputState.setPressed(control, pressed: pressedControls.contains(control))
            }
        }
        inputState.setDpad(up: dpadUp, down: dpadDown, left: dpadLeft, right: dpadRight)
        inputState.setStick(isRight: false, x: leftStick.x, y: leftStick.y)
        inputState.setStick(isRight: true, x: rightStick.x, y: rightStick.y)

        // Sync visuals on main actor.
        visualState.pressedVisualIds = newPressedVisualIds
        visualState.dpadUp = dpadUp
        visualState.dpadDown = dpadDown
        visualState.dpadLeft = dpadLeft
        visualState.dpadRight = dpadRight
        visualState.leftStickOffset = leftStick
        visualState.leftStickActive = leftActive
        visualState.rightStickOffset = rightStick
        visualState.rightStickActive = rightActive
    }
}

// MARK: - Pure Visual Components

private struct TouchButtonVisual: View {
    let label: String
    let shape: TouchControlShape
    let width: CGFloat
    let height: CGFloat
    let accentColor: Color
    let isPressed: Bool

    var body: some View {
        let fillColor = isPressed ? accentColor.opacity(0.88) : Color.white.opacity(0.16)
        let strokeColor = isPressed ? Color.white : Color.white.opacity(0.65)
        let strokeWidth: CGFloat = isPressed ? 2.5 : 1.5
        let w = (shape == .circle) ? min(width, height) : width
        let h = (shape == .circle) ? min(width, height) : height

        let content = Text(label)
            .font(.system(size: min(w, h) * 0.34, weight: .bold, design: .rounded))
            .foregroundStyle(isPressed ? Color.black : Color.white)
            .frame(width: w, height: h)
            .background(fillColor)

        Group {
            if shape == .circle {
                content
                    .clipShape(Circle())
                    .overlay(Circle().stroke(strokeColor, lineWidth: strokeWidth))
                    .shadow(color: isPressed ? accentColor.opacity(0.85) : .clear, radius: 10)
            } else {
                content
                    .clipShape(RoundedRectangle(cornerRadius: 12))
                    .overlay(RoundedRectangle(cornerRadius: 12).stroke(strokeColor, lineWidth: strokeWidth))
                    .shadow(color: isPressed ? accentColor.opacity(0.85) : .clear, radius: 8)
            }
        }
        .scaleEffect(isPressed ? 0.90 : 1.0)
        .animation(.easeOut(duration: 0.05), value: isPressed)
    }
}

private struct TouchDpadVisual: View {
    let size: CGFloat
    let accentColor: Color
    let up: Bool
    let down: Bool
    let left: Bool
    let right: Bool

    private var anyActive: Bool { up || down || left || right }

    var body: some View {
        let arm = size * 0.34
        let halfArm = size * 0.33
        ZStack {
            RoundedRectangle(cornerRadius: 8)
                .fill(Color.white.opacity(0.16))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(anyActive ? Color.white.opacity(0.85) : Color.white.opacity(0.6), lineWidth: 1.5))
                .frame(width: arm, height: size)
            RoundedRectangle(cornerRadius: 8)
                .fill(Color.white.opacity(0.16))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(anyActive ? Color.white.opacity(0.85) : Color.white.opacity(0.6), lineWidth: 1.5))
                .frame(width: size, height: arm)

            if up {
                RoundedRectangle(cornerRadius: 7)
                    .fill(accentColor.opacity(0.88))
                    .frame(width: arm - 3, height: halfArm)
                    .offset(y: -(size - halfArm) / 2 + 1)
                    .shadow(color: accentColor.opacity(0.8), radius: 6)
            }
            if down {
                RoundedRectangle(cornerRadius: 7)
                    .fill(accentColor.opacity(0.88))
                    .frame(width: arm - 3, height: halfArm)
                    .offset(y: (size - halfArm) / 2 - 1)
                    .shadow(color: accentColor.opacity(0.8), radius: 6)
            }
            if left {
                RoundedRectangle(cornerRadius: 7)
                    .fill(accentColor.opacity(0.88))
                    .frame(width: halfArm, height: arm - 3)
                    .offset(x: -(size - halfArm) / 2 + 1)
                    .shadow(color: accentColor.opacity(0.8), radius: 6)
            }
            if right {
                RoundedRectangle(cornerRadius: 7)
                    .fill(accentColor.opacity(0.88))
                    .frame(width: halfArm, height: arm - 3)
                    .offset(x: (size - halfArm) / 2 - 1)
                    .shadow(color: accentColor.opacity(0.8), radius: 6)
            }

            Circle()
                .fill(Color.black.opacity(0.28))
                .frame(width: arm * 0.42, height: arm * 0.42)

            Image(systemName: "arrowtriangle.up.fill")
                .font(.system(size: 12))
                .foregroundStyle(up ? Color.black : Color.white.opacity(0.75))
                .offset(y: -size * 0.34)
            Image(systemName: "arrowtriangle.down.fill")
                .font(.system(size: 12))
                .foregroundStyle(down ? Color.black : Color.white.opacity(0.75))
                .offset(y: size * 0.34)
            Image(systemName: "arrowtriangle.left.fill")
                .font(.system(size: 12))
                .foregroundStyle(left ? Color.black : Color.white.opacity(0.75))
                .offset(x: -size * 0.34)
            Image(systemName: "arrowtriangle.right.fill")
                .font(.system(size: 12))
                .foregroundStyle(right ? Color.black : Color.white.opacity(0.75))
                .offset(x: size * 0.34)
        }
        .frame(width: size, height: size)
    }
}

private struct TouchAnalogStickVisual: View {
    let size: CGFloat
    let accentColor: Color
    let normalizedOffset: CGPoint
    let isActive: Bool

    var body: some View {
        let maxR = size * 0.30
        let knobSize = size * 0.44
        ZStack {
            Circle()
                .fill(Color.white.opacity(isActive ? 0.22 : 0.14))
                .overlay(Circle().stroke(isActive ? accentColor : Color.white.opacity(0.55), lineWidth: isActive ? 2.5 : 1.5))
            Circle()
                .fill(isActive ? accentColor.opacity(0.92) : Color.white.opacity(0.55))
                .overlay(Circle().stroke(isActive ? Color.white : .clear, lineWidth: 2))
                .shadow(color: isActive ? accentColor.opacity(0.8) : .clear, radius: 8)
                .frame(width: knobSize, height: knobSize)
                .offset(x: normalizedOffset.x * maxR, y: normalizedOffset.y * maxR)
        }
        .frame(width: size, height: size)
    }
}
