import Foundation
import GameController
import RomMulusCore

/// Tracks up to 4 physical iOS/MFi/DualSense/Xbox/Switch controllers via `GCController`,
/// producing both native Libretro input snapshots and W3C Gamepad API snapshots for `WKWebView` streaming.
@MainActor
final class PhysicalGamepadManager: ObservableObject {
    @Published private(set) var connectedControllers: [GCController] = []
    @Published private(set) var hasPhysicalGamepad: Bool = false

    private var connectObserver: NSObjectProtocol?
    private var disconnectObserver: NSObjectProtocol?
    private var shortcutWasHeld: Bool = false

    init() {
        refreshControllers()
        connectObserver = NotificationCenter.default.addObserver(
            forName: .GCControllerDidConnect,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            Task { @MainActor in self?.refreshControllers() }
        }
        disconnectObserver = NotificationCenter.default.addObserver(
            forName: .GCControllerDidDisconnect,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            Task { @MainActor in self?.refreshControllers() }
        }
        GCController.startWirelessControllerDiscovery {}
    }

    deinit {
        if let connectObserver { NotificationCenter.default.removeObserver(connectObserver) }
        if let disconnectObserver { NotificationCenter.default.removeObserver(disconnectObserver) }
    }

    func refreshControllers() {
        // Only treat real extended gamepads as physical controllers (ignore Siri/micro remotes or virtual keyboards).
        let all = GCController.controllers().filter { controller in
            guard controller.extendedGamepad != nil else { return false }
            let vendor = (controller.vendorName ?? "").lowercased()
            if vendor.contains("keyboard") || vendor.contains("virtual") { return false }
            return true
        }
        connectedControllers = Array(all.prefix(4))
        for (idx, controller) in connectedControllers.enumerated() {
            controller.playerIndex = GCControllerPlayerIndex(rawValue: idx) ?? .indexUnset
        }
        hasPhysicalGamepad = !connectedControllers.isEmpty
    }

    /// Reads current snapshots for all 4 logical ports (0..3).
    func pollSnapshots() -> [GamepadPortSnapshot?] {
        var result: [GamepadPortSnapshot?] = [nil, nil, nil, nil]
        for (idx, controller) in connectedControllers.prefix(4).enumerated() {
            guard let gp = controller.extendedGamepad else { continue }

            var buttons = Array(repeating: 0.0, count: 16)
            var pressed = Set<GamepadButtonCode>()

            func setBtn(_ index: Int, _ value: Float, _ code: GamepadButtonCode) {
                let d = Double(value)
                buttons[index] = d
                if d > 0.5 { pressed.insert(code) }
            }

            // Standard W3C Gamepad button order:
            // 0=A, 1=B, 2=X, 3=Y, 4=LB, 5=RB, 6=LT, 7=RT, 8=Select/Options, 9=Start/Menu,
            // 10=L3, 11=R3, 12=Up, 13=Down, 14=Left, 15=Right
            setBtn(0, gp.buttonA.value, .a)
            setBtn(1, gp.buttonB.value, .b)
            setBtn(2, gp.buttonX.value, .x)
            setBtn(3, gp.buttonY.value, .y)
            setBtn(4, gp.leftShoulder.value, .leftShoulder)
            setBtn(5, gp.rightShoulder.value, .rightShoulder)
            setBtn(6, gp.leftTrigger.value, .leftTrigger)
            setBtn(7, gp.rightTrigger.value, .rightTrigger)
            if let opt = gp.buttonOptions { setBtn(8, opt.value, .options) }
            setBtn(9, gp.buttonMenu.value, .menu)
            if let l3 = gp.leftThumbstickButton { setBtn(10, l3.value, .leftThumbstickButton) }
            if let r3 = gp.rightThumbstickButton { setBtn(11, r3.value, .rightThumbstickButton) }
            setBtn(12, gp.dpad.up.value, .dpadUp)
            setBtn(13, gp.dpad.down.value, .dpadDown)
            setBtn(14, gp.dpad.left.value, .dpadLeft)
            setBtn(15, gp.dpad.right.value, .dpadRight)
            if let home = gp.buttonHome, home.isPressed { pressed.insert(.home) }

            // W3C Gamepad axes have Y inverted compared to GCController (+Y is up in GC, down in W3C/Libretro).
            let axes: [Double] = [
                Double(gp.leftThumbstick.xAxis.value),
                Double(-gp.leftThumbstick.yAxis.value),
                Double(gp.rightThumbstick.xAxis.value),
                Double(-gp.rightThumbstick.yAxis.value),
            ]

            result[idx] = GamepadPortSnapshot(
                port: idx,
                id: controller.vendorName ?? "iOS Gamepad \(idx + 1)",
                connected: true,
                buttons: buttons,
                axes: axes,
                pressedCodes: pressed
            )
        }
        return result
    }

    /// Edge-triggered pause shortcut check (fires once when shortcut transitions from released -> held).
    func consumePauseShortcut(shortcut: StreamPauseShortcut, snapshots: [GamepadPortSnapshot?]) -> Bool {
        let heldNow = snapshots.compactMap { $0 }.contains { shortcut.isPressed(in: $0.pressedCodes) }
        defer { shortcutWasHeld = heldNow }
        return heldNow && !shortcutWasHeld
    }
}
