import Foundation

/// Canonical logical control identifiers mapped to Libretro RETRO_DEVICE_ID_JOYPAD_* and analog axes.
public enum CoreControlId: String, CaseIterable, Codable, Hashable, Sendable {
    case dpadUp = "d_pad_up"
    case dpadDown = "d_pad_down"
    case dpadLeft = "d_pad_left"
    case dpadRight = "d_pad_right"
    case buttonA = "button_a"
    case buttonB = "button_b"
    case buttonX = "button_x"
    case buttonY = "button_y"
    case buttonL = "button_l"
    case buttonR = "button_r"
    case buttonL2 = "button_l2"
    case buttonR2 = "button_r2"
    case buttonL3 = "button_l3"
    case buttonR3 = "button_r3"
    case start = "start"
    case select = "select"
    case leftStickX = "left_stick_x"
    case leftStickY = "left_stick_y"
    case rightStickX = "right_stick_x"
    case rightStickY = "right_stick_y"
    case pauseMenu = "pause_menu"

    /// Libretro RETRO_DEVICE_ID_JOYPAD_* index (0..15), matching `libretro.h` and `native/engine/src/input_state.h`.
    public var retroJoypadBit: Int? {
        switch self {
        case .buttonB: return 0
        case .buttonY: return 1
        case .select: return 2
        case .start: return 3
        case .dpadUp: return 4
        case .dpadDown: return 5
        case .dpadLeft: return 6
        case .dpadRight: return 7
        case .buttonA: return 8
        case .buttonX: return 9
        case .buttonL: return 10
        case .buttonR: return 11
        case .buttonL2: return 12
        case .buttonR2: return 13
        case .buttonL3: return 14
        case .buttonR3: return 15
        default: return nil
        }
    }

    public var displayName: String {
        switch self {
        case .dpadUp: return "D-Pad Up"
        case .dpadDown: return "D-Pad Down"
        case .dpadLeft: return "D-Pad Left"
        case .dpadRight: return "D-Pad Right"
        case .buttonA: return "A (East)"
        case .buttonB: return "B (South)"
        case .buttonX: return "X (North)"
        case .buttonY: return "Y (West)"
        case .buttonL: return "L1 / LB"
        case .buttonR: return "R1 / RB"
        case .buttonL2: return "L2 / LT"
        case .buttonR2: return "R2 / RT"
        case .buttonL3: return "L3"
        case .buttonR3: return "R3"
        case .start: return "Start"
        case .select: return "Select"
        case .leftStickX: return "Left Stick X"
        case .leftStickY: return "Left Stick Y"
        case .rightStickX: return "Right Stick X"
        case .rightStickY: return "Right Stick Y"
        case .pauseMenu: return "Pause Menu"
        }
    }
}

/// Platform-neutral physical gamepad button identifiers (mapped from GCExtendedGamepad on iOS).
public enum GamepadButtonCode: String, CaseIterable, Codable, Hashable, Sendable {
    case a = "button_a"
    case b = "button_b"
    case x = "button_x"
    case y = "button_y"
    case leftShoulder = "l1"
    case rightShoulder = "r1"
    case leftTrigger = "l2"
    case rightTrigger = "r2"
    case leftThumbstickButton = "l3"
    case rightThumbstickButton = "r3"
    case dpadUp = "dpad_up"
    case dpadDown = "dpad_down"
    case dpadLeft = "dpad_left"
    case dpadRight = "dpad_right"
    case menu = "menu"
    case options = "options"
    case home = "home"

    public var displayLabel: String {
        switch self {
        case .a: return "A / Cross"
        case .b: return "B / Circle"
        case .x: return "X / Square"
        case .y: return "Y / Triangle"
        case .leftShoulder: return "L1"
        case .rightShoulder: return "R1"
        case .leftTrigger: return "L2"
        case .rightTrigger: return "R2"
        case .leftThumbstickButton: return "L3"
        case .rightThumbstickButton: return "R3"
        case .dpadUp: return "D-Pad Up"
        case .dpadDown: return "D-Pad Down"
        case .dpadLeft: return "D-Pad Left"
        case .dpadRight: return "D-Pad Right"
        case .menu: return "Start / Menu"
        case .options: return "Select / Options"
        case .home: return "Home"
        }
    }
}

public struct ConsoleControlEntry: Identifiable, Equatable, Sendable {
    public var id: String { "\(controlId.rawValue)::\(label)" }
    public let controlId: CoreControlId
    public let label: String
    public let defaultButton: GamepadButtonCode

    public init(controlId: CoreControlId, label: String, defaultButton: GamepadButtonCode) {
        self.controlId = controlId
        self.label = label
        self.defaultButton = defaultButton
    }
}

/// Authoritative per-console button lists & labels matching Android `CoreControllerProfiles.kt`.
public enum CoreControllerCatalog {
    private static let dpadControls: [ConsoleControlEntry] = [
        .init(controlId: .dpadUp, label: "D-Pad Up", defaultButton: .dpadUp),
        .init(controlId: .dpadDown, label: "D-Pad Down", defaultButton: .dpadDown),
        .init(controlId: .dpadLeft, label: "D-Pad Left", defaultButton: .dpadLeft),
        .init(controlId: .dpadRight, label: "D-Pad Right", defaultButton: .dpadRight),
    ]

    public static func controls(forCoreId coreId: String) -> [ConsoleControlEntry] {
        switch coreId {
        case "fceumm", "gambatte":
            // NES & Game Boy / Color: D-Pad, A, B, Select, Start
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        case "mgba":
            // Game Boy Advance: D-Pad, A, B, L, R, Select, Start
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .buttonL, label: "L", defaultButton: .leftShoulder),
                .init(controlId: .buttonR, label: "R", defaultButton: .rightShoulder),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        case "snes9x":
            // Super Nintendo: D-Pad, A, B, X, Y, L, R, Select, Start
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .buttonX, label: "X", defaultButton: .y),
                .init(controlId: .buttonY, label: "Y", defaultButton: .x),
                .init(controlId: .buttonL, label: "L", defaultButton: .leftShoulder),
                .init(controlId: .buttonR, label: "R", defaultButton: .rightShoulder),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        case "genesis_plus_gx":
            // Sega Genesis 6-button (matches genesis_plus_gx libretro RetroPad mapping):
            // A->Y, B->B, C->A, X->L, Y->X, Z->R, Mode->Select, Start->Start
            return dpadControls + [
                .init(controlId: .buttonY, label: "A", defaultButton: .x),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .buttonA, label: "C", defaultButton: .b),
                .init(controlId: .buttonL, label: "X", defaultButton: .leftShoulder),
                .init(controlId: .buttonX, label: "Y", defaultButton: .y),
                .init(controlId: .buttonR, label: "Z", defaultButton: .rightShoulder),
                .init(controlId: .select, label: "Mode", defaultButton: .options),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        case "beetle_pce_fast":
            return dpadControls + [
                .init(controlId: .buttonA, label: "I", defaultButton: .b),
                .init(controlId: .buttonB, label: "II", defaultButton: .a),
                .init(controlId: .buttonY, label: "III", defaultButton: .x),
                .init(controlId: .buttonX, label: "IV", defaultButton: .y),
                .init(controlId: .buttonL, label: "V", defaultButton: .leftShoulder),
                .init(controlId: .buttonR, label: "VI", defaultButton: .rightShoulder),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Run", defaultButton: .menu),
            ]
        case "stella":
            return dpadControls + [
                .init(controlId: .buttonA, label: "Trigger", defaultButton: .b),
                .init(controlId: .buttonB, label: "Fire", defaultButton: .a),
                .init(controlId: .buttonY, label: "Booster", defaultButton: .x),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Start / Reset", defaultButton: .menu),
            ]
        case "prosystem":
            return dpadControls + [
                .init(controlId: .buttonB, label: "Button 1", defaultButton: .a),
                .init(controlId: .buttonA, label: "Button 2", defaultButton: .b),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Pause", defaultButton: .menu),
            ]
        case "handy":
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .buttonL, label: "Option 1", defaultButton: .leftShoulder),
                .init(controlId: .buttonR, label: "Option 2", defaultButton: .rightShoulder),
                .init(controlId: .start, label: "Pause", defaultButton: .menu),
            ]
        case "mednafen_ngp":
            return dpadControls + [
                .init(controlId: .buttonB, label: "A", defaultButton: .a),
                .init(controlId: .buttonA, label: "B", defaultButton: .b),
                .init(controlId: .start, label: "Option", defaultButton: .menu),
            ]
        case "mednafen_wswan":
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        default:
            return dpadControls + [
                .init(controlId: .buttonA, label: "A", defaultButton: .b),
                .init(controlId: .buttonB, label: "B", defaultButton: .a),
                .init(controlId: .buttonX, label: "X", defaultButton: .y),
                .init(controlId: .buttonY, label: "Y", defaultButton: .x),
                .init(controlId: .buttonL, label: "L", defaultButton: .leftShoulder),
                .init(controlId: .buttonR, label: "R", defaultButton: .rightShoulder),
                .init(controlId: .select, label: "Select", defaultButton: .options),
                .init(controlId: .start, label: "Start", defaultButton: .menu),
            ]
        }
    }
}

public struct CoreControllerMapping: Codable, Equatable, Sendable {
    public let coreId: String
    /// Maps a logical `CoreControlId` to the physical `GamepadButtonCode` bound to it.
    public var bindings: [CoreControlId: GamepadButtonCode]

    public init(coreId: String, bindings: [CoreControlId: GamepadButtonCode]) {
        self.coreId = coreId
        self.bindings = bindings
    }

    public static func defaultMapping(for coreId: String) -> CoreControllerMapping {
        var map: [CoreControlId: GamepadButtonCode] = [:]
        for entry in CoreControllerCatalog.controls(forCoreId: coreId) {
            map[entry.controlId] = entry.defaultButton
        }
        return CoreControllerMapping(coreId: coreId, bindings: map)
    }

    /// Evaluates a pressed physical button set into a 16-bit Libretro joypad bitmask.
    public func joypadBitmask(pressedPhysical: Set<GamepadButtonCode>) -> Int32 {
        var mask: Int32 = 0
        for (logical, physical) in bindings {
            if pressedPhysical.contains(physical), let bit = logical.retroJoypadBit {
                mask |= (1 << bit)
            }
        }
        return mask
    }
}

/// Controller shortcut for opening the in-stream or in-game Pause Menu (default: L3 + R3).
public struct StreamPauseShortcut: Codable, Equatable, Sendable {
    public var primary: GamepadButtonCode?
    public var secondary: GamepadButtonCode?

    public init(primary: GamepadButtonCode?, secondary: GamepadButtonCode?) {
        self.primary = primary
        self.secondary = secondary
    }

    public static let `default` = StreamPauseShortcut(
        primary: .leftThumbstickButton,
        secondary: .rightThumbstickButton
    )

    public var isDisabled: Bool {
        primary == nil && secondary == nil
    }

    public var distinctBindings: [GamepadButtonCode] {
        var list: [GamepadButtonCode] = []
        if let p = primary { list.append(p) }
        if let s = secondary, s != primary { list.append(s) }
        return list
    }

    public func isPressed(in pressedButtons: Set<GamepadButtonCode>) -> Bool {
        let required = distinctBindings
        guard !required.isEmpty else { return false }
        return required.allSatisfy { pressedButtons.contains($0) }
    }

    public var summaryLabel: String {
        let list = distinctBindings
        switch list.count {
        case 0: return "Disabled"
        case 1: return list[0].displayLabel
        default: return "\(list[0].displayLabel) + \(list[1].displayLabel)"
        }
    }
}

/// Live snapshot of one physical/virtual gamepad port (ports 0..3).
public struct GamepadPortSnapshot: Equatable, Sendable {
    public let port: Int
    public let id: String
    public let connected: Bool
    /// W3C Gamepad API standard 16 buttons (0.0...1.0).
    public let buttons: [Double]
    /// W3C Gamepad API 4 axes (-1.0...1.0): LX, LY, RX, RY.
    public let axes: [Double]
    /// Pressed physical button codes for native remapping & shortcut evaluation.
    public let pressedCodes: Set<GamepadButtonCode>

    public init(
        port: Int,
        id: String,
        connected: Bool,
        buttons: [Double] = Array(repeating: 0.0, count: 16),
        axes: [Double] = Array(repeating: 0.0, count: 4),
        pressedCodes: Set<GamepadButtonCode> = []
    ) {
        self.port = port
        self.id = id
        self.connected = connected
        self.buttons = buttons
        self.axes = axes
        self.pressedCodes = pressedCodes
    }
}
