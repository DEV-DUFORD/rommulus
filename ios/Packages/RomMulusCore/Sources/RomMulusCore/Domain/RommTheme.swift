import Foundation

/// Selectable app themes matching Android/Desktop (`RommTheme.kt`).
public enum RommTheme: String, CaseIterable, Identifiable, Codable, Sendable {
    case romMulus = "RomMulus"
    case romM = "RomM"
    case crimson = "Crimson"
    case mono = "Mono"
    case light = "Light"
    case olive = "Olive"

    public var id: String { rawValue }

    public var displayName: String {
        switch self {
        case .romMulus: return "RomMulus"
        case .romM: return "RomM"
        case .crimson: return "Crimson"
        case .mono: return "Monochrome"
        case .light: return "Light"
        case .olive: return "Olive Drab"
        }
    }

    public static func fromStorage(_ raw: String?) -> RommTheme {
        guard let raw, let found = RommTheme(rawValue: raw) else { return .romMulus }
        return found
    }
}

public enum TouchControlsVisibility: String, CaseIterable, Identifiable, Codable, Sendable {
    case alwaysOn = "always_on"
    case autoHideWithGamepad = "auto"
    case off = "off"

    public var id: String { rawValue }

    public var displayName: String {
        switch self {
        case .alwaysOn: return "Always On"
        case .autoHideWithGamepad: return "Auto (Hide with Gamepad)"
        case .off: return "Off"
        }
    }
}

/// Video & control overlay options for native emulation (matching Android VideoOptionsDialog).
public struct EmulationVideoOptions: Codable, Equatable, Sendable {
    public var scanlinesEnabled: Bool
    public var integerScaling: Bool
    public var sharpFilter: Bool
    public var showTouchControlsWhenGamepadConnected: Bool
    public var touchControlsVisibility: TouchControlsVisibility
    public var touchHapticsEnabled: Bool

    public init(
        scanlinesEnabled: Bool = false,
        integerScaling: Bool = false,
        sharpFilter: Bool = true,
        showTouchControlsWhenGamepadConnected: Bool = false,
        touchControlsVisibility: TouchControlsVisibility = .autoHideWithGamepad,
        touchHapticsEnabled: Bool = true
    ) {
        self.scanlinesEnabled = scanlinesEnabled
        self.integerScaling = integerScaling
        self.sharpFilter = sharpFilter
        self.showTouchControlsWhenGamepadConnected = showTouchControlsWhenGamepadConnected
        self.touchControlsVisibility = touchControlsVisibility
        self.touchHapticsEnabled = touchHapticsEnabled
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        scanlinesEnabled = try c.decodeIfPresent(Bool.self, forKey: .scanlinesEnabled) ?? false
        integerScaling = try c.decodeIfPresent(Bool.self, forKey: .integerScaling) ?? false
        sharpFilter = try c.decodeIfPresent(Bool.self, forKey: .sharpFilter) ?? true
        showTouchControlsWhenGamepadConnected = try c.decodeIfPresent(Bool.self, forKey: .showTouchControlsWhenGamepadConnected) ?? false
        if let vis = try c.decodeIfPresent(TouchControlsVisibility.self, forKey: .touchControlsVisibility) {
            touchControlsVisibility = vis
        } else {
            touchControlsVisibility = showTouchControlsWhenGamepadConnected ? .alwaysOn : .autoHideWithGamepad
        }
        touchHapticsEnabled = try c.decodeIfPresent(Bool.self, forKey: .touchHapticsEnabled) ?? true
    }
}
