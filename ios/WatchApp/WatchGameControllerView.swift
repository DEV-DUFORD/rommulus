import SwiftUI
import WatchKit
import RomMulusWatchProtocol

/// Console-specific on-screen controller displayed on Apple Watch while a game is active on the host.
struct WatchGameControllerView: View {
    @EnvironmentObject private var client: WatchControllerClient

    let game: WatchGameContext
    let activeLayout: WatchControllerLayoutKind
    let vibrateOnPress: Bool
    let floatingDPad: Bool
    let orientation: WatchControllerOrientation
    let onOpenSettings: () -> Void

    @State private var dpadMask: UInt32 = 0
    @State private var buttonMask: UInt32 = 0

    private let teal = Color(red: 0.25, green: 0.72, blue: 0.78)

    private var combinedMask: UInt32 {
        dpadMask | buttonMask
    }

    var body: some View {
        GeometryReader { geo in
            // In landscape mode, swap layout width & height and rotate the entire controller so
            // the watch straps become left/right grips and SwiftUI maps touch coordinates natively.
            let layoutW = orientation.isLandscape ? geo.size.height : geo.size.width
            let layoutH = orientation.isLandscape ? geo.size.width : geo.size.height
            let hasShoulders = activeLayout == .gba || activeLayout == .fourButton || activeLayout == .streaming

            controllerCanvas(width: layoutW, height: layoutH, hasShoulders: hasShoulders)
                .frame(width: layoutW, height: layoutH)
                .rotationEffect(.degrees(orientation.rotationDegrees))
                .frame(width: geo.size.width, height: geo.size.height)
        }
        .ignoresSafeArea()
        .toolbar(.hidden, for: .navigationBar)
        .onDisappear {
            dpadMask = 0
            buttonMask = 0
            client.releaseAllInputs()
        }
    }

    @ViewBuilder
    private func controllerCanvas(width w: CGFloat, height h: CGFloat, hasShoulders: Bool) -> some View {
        // Keep top/bottom bars tucked slightly inside the Watch's rounded bezel corners while
        // expanding the middle D-Pad + face-button row edge-to-edge for maximum thumb room.
        let cornerInset: CGFloat = orientation.isLandscape ? 16 : 6
        let midInset: CGFloat = orientation.isLandscape ? 3 : 2
        let topInset: CGFloat = orientation.isLandscape ? 6 : 4
        let bottomInset: CGFloat = orientation.isLandscape ? 6 : 4

        VStack(spacing: 2) {
            // Top bar: L shoulder (if applicable) + Pause + console badge + Settings + R shoulder
            HStack(spacing: 6) {
                if hasShoulders {
                    shoulderButton(label: "L", bit: WatchRetroPadBit.l)
                }

                Button {
                    triggerHaptic()
                    client.sendPause()
                } label: {
                    Image(systemName: "pause.fill")
                        .font(.system(size: 10, weight: .bold))
                        .frame(width: 26, height: 21)
                        .background(Capsule().fill(Color.white.opacity(0.14)))
                }
                .buttonStyle(.plain)

                Spacer(minLength: 2)

                Text(
                    client.availablePorts > 1
                        ? "\(activeLayout.displayBadge) · P\(client.assignedPort)"
                        : activeLayout.displayBadge
                )
                    .font(.system(size: 9, weight: .bold, design: .rounded))
                    .foregroundStyle(teal)
                    .lineLimit(1)

                Spacer(minLength: 2)

                Button {
                    triggerHaptic()
                    onOpenSettings()
                } label: {
                    Image(systemName: "gearshape.fill")
                        .font(.system(size: 10, weight: .semibold))
                        .frame(width: 26, height: 21)
                        .background(Capsule().fill(Color.white.opacity(0.14)))
                }
                .buttonStyle(.plain)

                if hasShoulders {
                    shoulderButton(label: "R", bit: WatchRetroPadBit.r)
                }
            }
            .padding(.horizontal, cornerInset)

            // Main controls area: D-Pad on left, explicit center dead-zone moat, face buttons on right
            HStack(spacing: 0) {
                let dpadBox = min(w * 0.42, h * 0.68)
                let moatWidth = max(14, w * 0.11)

                if floatingDPad {
                    WatchFloatingDPadView(
                        width: w * 0.43,
                        height: max(dpadBox, h * 0.66),
                        activeMask: dpadMask,
                        accent: teal
                    ) { newMask in
                        if newMask != dpadMask {
                            if newMask != 0 { triggerHaptic() }
                            dpadMask = newMask
                            client.sendInputMask(dpadMask | buttonMask)
                        }
                    }
                } else {
                    WatchDPadView(
                        size: dpadBox,
                        activeMask: dpadMask,
                        accent: teal
                    ) { newMask in
                        if newMask != dpadMask {
                            if newMask != 0 { triggerHaptic() }
                            dpadMask = newMask
                            client.sendInputMask(dpadMask | buttonMask)
                        }
                    }
                }

                // Non-interactive center moat separating D-Pad Right from B / Y face buttons.
                Color.clear
                    .frame(width: moatWidth)
                    .allowsHitTesting(false)

                Spacer(minLength: 0)

                faceButtonsArea(width: w * 0.44, height: dpadBox)
            }
            .frame(maxHeight: .infinity)
            .padding(.horizontal, midInset)

            // Bottom utility strip: SELECT/MODE & START
            HStack(spacing: 14) {
                pillButton(
                    label: activeLayout == .sixButton ? "MODE" : "SELECT",
                    bit: WatchRetroPadBit.select
                )
                pillButton(label: "START", bit: WatchRetroPadBit.start)
            }
            .padding(.horizontal, cornerInset)
            .padding(.bottom, bottomInset)
        }
        .padding(.top, topInset)
    }

    // MARK: - Console-specific face button clusters

    @ViewBuilder
    private func faceButtonsArea(width: CGFloat, height: CGFloat) -> some View {
        switch activeLayout {
        case .twoButton, .gba:
            let btnSize = min(width * 0.48, height * 0.48)
            ZStack {
                faceCircle(label: "B", bit: WatchRetroPadBit.b, size: btnSize, color: .orange)
                    .offset(x: -btnSize * 0.46, y: btnSize * 0.28)
                faceCircle(label: "A", bit: WatchRetroPadBit.a, size: btnSize, color: teal)
                    .offset(x: btnSize * 0.46, y: -btnSize * 0.28)
            }
            .frame(width: width, height: height)

        case .fourButton, .streaming:
            let btnSize = min(width * 0.36, height * 0.36)
            let isStream = activeLayout == .streaming
            ZStack {
                faceCircle(label: isStream ? "Y" : "X", bit: WatchRetroPadBit.x, size: btnSize, color: .yellow.opacity(0.85))
                    .offset(x: btnSize * 0.08, y: -btnSize * 0.74)
                faceCircle(label: isStream ? "X" : "Y", bit: WatchRetroPadBit.y, size: btnSize, color: .blue)
                    .offset(x: -btnSize * 0.72)
                faceCircle(label: isStream ? "B" : "A", bit: WatchRetroPadBit.a, size: btnSize, color: .red)
                    .offset(x: btnSize * 0.86)
                faceCircle(label: isStream ? "A" : "B", bit: WatchRetroPadBit.b, size: btnSize, color: .green)
                    .offset(x: btnSize * 0.08, y: btnSize * 0.74)
            }
            .frame(width: width, height: height)

        case .sixButton:
            // Sega Genesis / Sega CD 6-button layout: top X/Y/Z, bottom A/B/C
            let btnSize = min(width * 0.31, height * 0.36)
            VStack(spacing: 6) {
                HStack(spacing: 4) {
                    faceCircle(label: "X", bit: WatchRetroPadBit.l, size: btnSize, color: .gray)
                    faceCircle(label: "Y", bit: WatchRetroPadBit.x, size: btnSize, color: .gray)
                    faceCircle(label: "Z", bit: WatchRetroPadBit.r, size: btnSize, color: .gray)
                }
                HStack(spacing: 4) {
                    faceCircle(label: "A", bit: WatchRetroPadBit.y, size: btnSize, color: teal)
                    faceCircle(label: "B", bit: WatchRetroPadBit.b, size: btnSize, color: teal)
                    faceCircle(label: "C", bit: WatchRetroPadBit.a, size: btnSize, color: teal)
                }
            }
            .frame(width: width, height: height)
        }
    }

    // MARK: - Individual touch-down/release controls

    private func faceCircle(label: String, bit: Int, size: CGFloat, color: Color) -> some View {
        let bitMask = WatchRetroPadBit.mask(for: bit)
        let isPressed = (buttonMask & bitMask) != 0
        // Slightly inset hitbox (~14% smaller radius than visual ring) prevents stray thumb-edge
        // grazes from D-Pad Right accidentally misfiring B or Y.
        let hitInset = size * 0.14
        return ZStack {
            Circle()
                .fill(isPressed ? color : color.opacity(0.28))
            Circle()
                .stroke(color.opacity(isPressed ? 1.0 : 0.75), lineWidth: 1.5)
            Text(label)
                .font(.system(size: max(10, size * 0.40), weight: .bold, design: .rounded))
                .foregroundStyle(.white)
        }
        .frame(width: size, height: size)
        .scaleEffect(isPressed ? 0.90 : 1.0)
        .contentShape(Circle().inset(by: hitInset))
        .gesture(
            DragGesture(minimumDistance: 0)
                .onChanged { _ in setButton(bit, pressed: true) }
                .onEnded { _ in setButton(bit, pressed: false) }
        )
    }

    private func shoulderButton(label: String, bit: Int) -> some View {
        let bitMask = WatchRetroPadBit.mask(for: bit)
        let isPressed = (buttonMask & bitMask) != 0
        return Text(label)
            .font(.system(size: 10, weight: .bold, design: .rounded))
            .foregroundStyle(.white)
            .frame(width: 28, height: 20)
            .background(
                Capsule()
                    .fill(isPressed ? teal : Color.white.opacity(0.18))
            )
            .contentShape(Capsule())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { _ in setButton(bit, pressed: true) }
                    .onEnded { _ in setButton(bit, pressed: false) }
            )
    }

    private func pillButton(label: String, bit: Int) -> some View {
        let bitMask = WatchRetroPadBit.mask(for: bit)
        let isPressed = (buttonMask & bitMask) != 0
        return Text(label)
            .font(.system(size: 9, weight: .bold, design: .rounded))
            .foregroundStyle(.white)
            .padding(.horizontal, 10)
            .frame(height: 20)
            .background(
                Capsule()
                    .fill(isPressed ? teal : Color.white.opacity(0.16))
            )
            .contentShape(Capsule())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { _ in setButton(bit, pressed: true) }
                    .onEnded { _ in setButton(bit, pressed: false) }
            )
    }

    private func setButton(_ bit: Int, pressed: Bool) {
        let bitMask = WatchRetroPadBit.mask(for: bit)
        let wasPressed = (buttonMask & bitMask) != 0
        guard pressed != wasPressed else { return }
        if pressed {
            buttonMask |= bitMask
            triggerHaptic()
        } else {
            buttonMask &= ~bitMask
        }
        client.sendInputMask(dpadMask | buttonMask)
    }

    private func triggerHaptic() {
        if vibrateOnPress {
            WKInterfaceDevice.current().play(.click)
        }
    }
}

/// Smooth thumb-draggable cross D-Pad sized for Apple Watch screens.
private struct WatchDPadView: View {
    let size: CGFloat
    let activeMask: UInt32
    let accent: Color
    let onMaskChanged: (UInt32) -> Void

    private func isDown(_ bit: Int) -> Bool {
        (activeMask & WatchRetroPadBit.mask(for: bit)) != 0
    }

    var body: some View {
        let arm = size * 0.34
        ZStack {
            Circle()
                .fill(Color.white.opacity(0.06))
                .frame(width: size, height: size)

            // Cross bars
            RoundedRectangle(cornerRadius: 6)
                .fill(Color.white.opacity(0.18))
                .frame(width: arm, height: size * 0.90)
            RoundedRectangle(cornerRadius: 6)
                .fill(Color.white.opacity(0.18))
                .frame(width: size * 0.90, height: arm)

            // Directional highlights
            directionHighlight(active: isDown(WatchRetroPadBit.up), icon: "chevron.up", arm: arm)
                .offset(y: -size * 0.28)
            directionHighlight(active: isDown(WatchRetroPadBit.down), icon: "chevron.down", arm: arm)
                .offset(y: size * 0.28)
            directionHighlight(active: isDown(WatchRetroPadBit.left), icon: "chevron.left", arm: arm)
                .offset(x: -size * 0.28)
            directionHighlight(active: isDown(WatchRetroPadBit.right), icon: "chevron.right", arm: arm)
                .offset(x: size * 0.28)
        }
        .frame(width: size, height: size)
        .contentShape(Circle())
        .gesture(
            DragGesture(minimumDistance: 0)
                .onChanged { value in
                    onMaskChanged(maskForPoint(value.location, size: size))
                }
                .onEnded { _ in
                    onMaskChanged(0)
                }
        )
    }

    private func directionHighlight(active: Bool, icon: String, arm: CGFloat) -> some View {
        ZStack {
            if active {
                RoundedRectangle(cornerRadius: 5)
                    .fill(accent)
                    .frame(width: arm * 0.88, height: arm * 0.88)
            }
            Image(systemName: icon)
                .font(.system(size: 10, weight: .bold))
                .foregroundStyle(active ? .black : .white.opacity(0.75))
        }
    }

    private func maskForPoint(_ point: CGPoint, size: CGFloat) -> UInt32 {
        let center = CGPoint(x: size / 2, y: size / 2)
        let dx = point.x - center.x
        let dy = point.y - center.y
        let deadzone = size * 0.11
        let dist = hypot(dx, dy)
        guard dist >= deadzone else { return 0 }

        var mask: UInt32 = 0
        // Allow diagonals when angle is within ~22.5..67.5 degrees of axes.
        let angle = atan2(dy, dx) * 180 / .pi // -180..180
        if angle > -157.5 && angle < -22.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.up) }
        if angle > 22.5 && angle < 157.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.down) }
        if abs(angle) > 112.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.left) }
        if abs(angle) < 67.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.right) }
        return mask
    }
}

/// Touch-down-anchored floating thumbstick D-Pad: wherever the left thumb lands becomes the center
/// origin, and sliding ~10pt in any direction fires crisp D-Pad directions while keeping the thumb
/// safely away from the face buttons on the right side of the Watch.
private struct WatchFloatingDPadView: View {
    let width: CGFloat
    let height: CGFloat
    let activeMask: UInt32
    let accent: Color
    let onMaskChanged: (UInt32) -> Void

    @State private var anchor: CGPoint? = nil
    @State private var thumbOffset: CGSize = .zero

    private let maxTravel: CGFloat = 22
    private let deadzone: CGFloat = 9

    var body: some View {
        let baseSize = min(width, height) * 0.72
        let center = CGPoint(x: width / 2, y: height / 2)
        let origin = anchor ?? center

        ZStack {
            // Subtle touch zone indicator
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .fill(Color.white.opacity(anchor == nil ? 0.05 : 0.09))
                .overlay(
                    RoundedRectangle(cornerRadius: 16, style: .continuous)
                        .stroke(accent.opacity(anchor == nil ? 0.22 : 0.55), lineWidth: 1)
                )

            // Ring centered on touch-down anchor (or center at rest)
            Circle()
                .stroke(accent.opacity(anchor == nil ? 0.35 : 0.75), lineWidth: 1.5)
                .frame(width: baseSize, height: baseSize)
                .position(origin)

            // Thumbstick nub
            Circle()
                .fill(activeMask != 0 ? accent : Color.white.opacity(0.32))
                .frame(width: baseSize * 0.42, height: baseSize * 0.42)
                .position(
                    x: origin.x + thumbOffset.width,
                    y: origin.y + thumbOffset.height
                )
        }
        .frame(width: width, height: height)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0)
                .onChanged { value in
                    if anchor == nil {
                        anchor = value.startLocation
                    }
                    let origin = anchor ?? value.startLocation
                    let dx = value.location.x - origin.x
                    let dy = value.location.y - origin.y
                    let dist = hypot(dx, dy)

                    if dist > maxTravel, dist > 0 {
                        let scale = maxTravel / dist
                        thumbOffset = CGSize(width: dx * scale, height: dy * scale)
                    } else {
                        thumbOffset = CGSize(width: dx, height: dy)
                    }

                    guard dist >= deadzone else {
                        onMaskChanged(0)
                        return
                    }
                    var mask: UInt32 = 0
                    let angle = atan2(dy, dx) * 180 / .pi
                    if angle > -157.5 && angle < -22.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.up) }
                    if angle > 22.5 && angle < 157.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.down) }
                    if abs(angle) > 112.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.left) }
                    if abs(angle) < 67.5 { mask |= WatchRetroPadBit.mask(for: WatchRetroPadBit.right) }
                    onMaskChanged(mask)
                }
                .onEnded { _ in
                    anchor = nil
                    thumbOffset = .zero
                    onMaskChanged(0)
                }
        )
    }
}
