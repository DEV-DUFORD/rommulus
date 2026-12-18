import Foundation

public let touchLayoutSchemaVersion = 1

public struct NormalizedPoint: Codable, Equatable, Hashable, Sendable {
    public var x: Double
    public var y: Double

    public init(x: Double, y: Double) {
        self.x = min(max(x, 0.0), 1.0)
        self.y = min(max(y, 0.0), 1.0)
    }
}

public struct NormalizedSize: Codable, Equatable, Hashable, Sendable {
    public var width: Double
    public var height: Double

    public init(width: Double, height: Double) {
        self.width = min(max(width, 0.02), 1.0)
        self.height = min(max(height, 0.02), 1.0)
    }
}

public enum TouchControlShape: String, Codable, Equatable, Sendable {
    case circle
    case roundedRect = "rounded_rect"
}

public enum TouchControlKind: Codable, Equatable, Sendable {
    case button(controlId: CoreControlId, label: String, shape: TouchControlShape)
    case dpad
    case stick(isRight: Bool)
    case menu
}

public struct TouchControlDefinition: Identifiable, Codable, Equatable, Sendable {
    public var id: String { visualId }
    public let visualId: String
    public let kind: TouchControlKind
    public var center: NormalizedPoint
    public var size: NormalizedSize
    public var opacity: Double
    public var visible: Bool

    public init(
        visualId: String,
        kind: TouchControlKind,
        center: NormalizedPoint,
        size: NormalizedSize,
        opacity: Double = 0.72,
        visible: Bool = true
    ) {
        self.visualId = visualId
        self.kind = kind
        self.center = center
        self.size = size
        self.opacity = min(max(opacity, 0.0), 1.0)
        self.visible = visible
    }
}

public struct ConsoleTouchLayout: Equatable, Sendable {
    public let schemaVersion: Int
    public let layoutId: String
    public let coreId: String
    public var controls: [TouchControlDefinition]

    public init(
        schemaVersion: Int = touchLayoutSchemaVersion,
        layoutId: String,
        coreId: String,
        controls: [TouchControlDefinition]
    ) {
        self.schemaVersion = schemaVersion
        self.layoutId = layoutId
        self.coreId = coreId
        self.controls = controls
    }
}

/// Visual-only overrides persisted per layout/core (cannot remap logical control targets).
public struct TouchLayoutOverride: Codable, Equatable, Sendable {
    public var center: NormalizedPoint?
    public var size: NormalizedSize?
    public var opacity: Double?
    public var visible: Bool?

    public init(
        center: NormalizedPoint? = nil,
        size: NormalizedSize? = nil,
        opacity: Double? = nil,
        visible: Bool? = nil
    ) {
        self.center = center
        self.size = size
        self.opacity = opacity.map { min(max($0, 0.0), 1.0) }
        self.visible = visible
    }
}

public struct TouchLayoutOverrideDocument: Codable, Equatable, Sendable {
    public let schemaVersion: Int
    public let layoutId: String
    public let coreId: String
    public var controls: [String: TouchLayoutOverride]

    public init(
        schemaVersion: Int = touchLayoutSchemaVersion,
        layoutId: String,
        coreId: String,
        controls: [String: TouchLayoutOverride]
    ) {
        self.schemaVersion = schemaVersion
        self.layoutId = layoutId
        self.coreId = coreId
        self.controls = controls
    }
}

public enum TouchLayoutMigration {
    public static func applyOrReset(
        defaults: ConsoleTouchLayout,
        saved: TouchLayoutOverrideDocument?
    ) -> ConsoleTouchLayout {
        guard let saved,
              saved.schemaVersion == touchLayoutSchemaVersion,
              saved.layoutId == defaults.layoutId,
              saved.coreId == defaults.coreId else {
            return defaults
        }
        var updated = defaults
        updated.controls = defaults.controls.map { def in
            guard let ov = saved.controls[def.visualId] else { return def }
            var copy = def
            if let c = ov.center { copy.center = c }
            if let s = ov.size { copy.size = s }
            if let o = ov.opacity { copy.opacity = o }
            if let v = ov.visible { copy.visible = v }
            return copy
        }
        return updated
    }
}

/// Default per-console touch controller layouts (matching Android DefaultTouchLayouts).
public enum DefaultTouchLayouts {
    public static func layout(forCoreId coreId: String, landscape: Bool = true) -> ConsoleTouchLayout {
        let versionSuffix = (coreId == "genesis_plus_gx") ? "v2" : "v1"
        let layoutId = landscape ? "\(coreId)_landscape_\(versionSuffix)" : "\(coreId)_portrait_\(versionSuffix)"
        let dpadCenter = landscape ? NormalizedPoint(x: 0.14, y: 0.68) : NormalizedPoint(x: 0.21, y: 0.72)
        let dpadSize = landscape ? NormalizedSize(width: 0.18, height: 0.30) : NormalizedSize(width: 0.32, height: 0.16)
        let btnSize = landscape ? NormalizedSize(width: 0.08, height: 0.14) : NormalizedSize(width: 0.15, height: 0.07)
        let pillSize = landscape ? NormalizedSize(width: 0.08, height: 0.07) : NormalizedSize(width: 0.16, height: 0.045)
        let shoulderSize = landscape ? NormalizedSize(width: 0.11, height: 0.085) : NormalizedSize(width: 0.20, height: 0.05)

        let selectLabel = (coreId == "genesis_plus_gx") ? "MODE" : "SELECT"
        var controls: [TouchControlDefinition] = [
            TouchControlDefinition(visualId: "system.pause", kind: .menu, center: NormalizedPoint(x: 0.50, y: landscape ? 0.08 : 0.53), size: pillSize),
            TouchControlDefinition(visualId: "dpad", kind: .dpad, center: dpadCenter, size: dpadSize),
            TouchControlDefinition(visualId: "btn.select", kind: .button(controlId: .select, label: selectLabel, shape: .roundedRect), center: NormalizedPoint(x: landscape ? 0.42 : 0.38, y: 0.90), size: pillSize),
            TouchControlDefinition(visualId: "btn.start", kind: .button(controlId: .start, label: "START", shape: .roundedRect), center: NormalizedPoint(x: landscape ? 0.58 : 0.62, y: 0.90), size: pillSize),
        ]

        let rightX = landscape ? 0.84 : 0.77
        let rightY = landscape ? 0.66 : 0.72
        let dx = landscape ? 0.08 : 0.13
        let dy = landscape ? 0.13 : 0.072

        switch coreId {
        case "gambatte", "fceumm", "stella", "prosystem", "handy", "beetle_pce_fast", "mednafen_ngp":
            // 2-button classic handheld/console (B & A)
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: rightX - dx * 0.75, y: rightY + dy * 0.35), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "A", shape: .circle), center: NormalizedPoint(x: rightX + dx * 0.75, y: rightY - dy * 0.35), size: btnSize),
            ])
        case "mgba":
            // GBA: B, A + L, R shoulders
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: rightX - dx * 0.75, y: rightY + dy * 0.35), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "A", shape: .circle), center: NormalizedPoint(x: rightX + dx * 0.75, y: rightY - dy * 0.35), size: btnSize),
                TouchControlDefinition(visualId: "btn.l", kind: .button(controlId: .buttonL, label: "L", shape: .roundedRect), center: NormalizedPoint(x: 0.10, y: landscape ? 0.18 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.r", kind: .button(controlId: .buttonR, label: "R", shape: .roundedRect), center: NormalizedPoint(x: 0.90, y: landscape ? 0.18 : 0.56), size: shoulderSize),
            ])
        case "genesis_plus_gx":
            // Authentic 6-button Sega Genesis layout: X/Y/Z top arc + A/B/C bottom arc, MODE + START
            if landscape {
                let gBtn = NormalizedSize(width: 0.068, height: 0.145)
                controls.append(contentsOf: [
                    TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonL, label: "X", shape: .circle), center: NormalizedPoint(x: 0.71, y: 0.55), size: gBtn),
                    TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonX, label: "Y", shape: .circle), center: NormalizedPoint(x: 0.81, y: 0.50), size: gBtn),
                    TouchControlDefinition(visualId: "btn.z", kind: .button(controlId: .buttonR, label: "Z", shape: .circle), center: NormalizedPoint(x: 0.91, y: 0.46), size: gBtn),
                    TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonY, label: "A", shape: .circle), center: NormalizedPoint(x: 0.71, y: 0.78), size: gBtn),
                    TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: 0.81, y: 0.73), size: gBtn),
                    TouchControlDefinition(visualId: "btn.c", kind: .button(controlId: .buttonA, label: "C", shape: .circle), center: NormalizedPoint(x: 0.91, y: 0.69), size: gBtn),
                ])
            } else {
                let gBtn = NormalizedSize(width: 0.13, height: 0.062)
                controls.append(contentsOf: [
                    TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonL, label: "X", shape: .circle), center: NormalizedPoint(x: 0.56, y: 0.675), size: gBtn),
                    TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonX, label: "Y", shape: .circle), center: NormalizedPoint(x: 0.725, y: 0.650), size: gBtn),
                    TouchControlDefinition(visualId: "btn.z", kind: .button(controlId: .buttonR, label: "Z", shape: .circle), center: NormalizedPoint(x: 0.89, y: 0.630), size: gBtn),
                    TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonY, label: "A", shape: .circle), center: NormalizedPoint(x: 0.56, y: 0.775), size: gBtn),
                    TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: 0.725, y: 0.750), size: gBtn),
                    TouchControlDefinition(visualId: "btn.c", kind: .button(controlId: .buttonA, label: "C", shape: .circle), center: NormalizedPoint(x: 0.89, y: 0.730), size: gBtn),
                ])
            }
        case "snes9x", "mednafen_wswan":
            // 4-face-button + L/R shoulders
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonY, label: "Y", shape: .circle), center: NormalizedPoint(x: rightX - dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY + dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "A", shape: .circle), center: NormalizedPoint(x: rightX + dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonX, label: "X", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY - dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.l", kind: .button(controlId: .buttonL, label: "L", shape: .roundedRect), center: NormalizedPoint(x: 0.10, y: landscape ? 0.18 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.r", kind: .button(controlId: .buttonR, label: "R", shape: .roundedRect), center: NormalizedPoint(x: 0.90, y: landscape ? 0.18 : 0.56), size: shoulderSize),
            ])
        case "pcsx_rearmed":
            // PlayStation: 4 face buttons, L1/R1/L2/R2 + left analog stick
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "stick.left", kind: .stick(isRight: false), center: NormalizedPoint(x: landscape ? 0.28 : 0.34, y: landscape ? 0.78 : 0.83), size: NormalizedSize(width: landscape ? 0.13 : 0.22, height: landscape ? 0.22 : 0.12)),
                TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonY, label: "□", shape: .circle), center: NormalizedPoint(x: rightX - dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "✕", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY + dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "○", shape: .circle), center: NormalizedPoint(x: rightX + dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonX, label: "△", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY - dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.l", kind: .button(controlId: .buttonL, label: "L1", shape: .roundedRect), center: NormalizedPoint(x: 0.09, y: landscape ? 0.22 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.l2", kind: .button(controlId: .buttonL2, label: "L2", shape: .roundedRect), center: NormalizedPoint(x: 0.21, y: landscape ? 0.16 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.r", kind: .button(controlId: .buttonR, label: "R1", shape: .roundedRect), center: NormalizedPoint(x: 0.91, y: landscape ? 0.22 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.r2", kind: .button(controlId: .buttonR2, label: "R2", shape: .roundedRect), center: NormalizedPoint(x: 0.79, y: landscape ? 0.16 : 0.56), size: shoulderSize),
            ])
        case "mupen64plus_next":
            // N64: Left analog stick prominent, A/B, Z (L2), L/R, C-buttons on right stick or face
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "stick.left", kind: .stick(isRight: false), center: NormalizedPoint(x: landscape ? 0.28 : 0.34, y: landscape ? 0.76 : 0.83), size: NormalizedSize(width: landscape ? 0.14 : 0.24, height: landscape ? 0.24 : 0.13)),
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "A", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY + dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonY, label: "B", shape: .circle), center: NormalizedPoint(x: rightX - dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "C▶", shape: .circle), center: NormalizedPoint(x: rightX + dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonX, label: "C▲", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY - dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.l", kind: .button(controlId: .buttonL, label: "L", shape: .roundedRect), center: NormalizedPoint(x: 0.09, y: landscape ? 0.20 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.l2", kind: .button(controlId: .buttonL2, label: "Z", shape: .roundedRect), center: NormalizedPoint(x: 0.21, y: landscape ? 0.16 : 0.56), size: shoulderSize),
                TouchControlDefinition(visualId: "btn.r", kind: .button(controlId: .buttonR, label: "R", shape: .roundedRect), center: NormalizedPoint(x: 0.91, y: landscape ? 0.20 : 0.56), size: shoulderSize),
            ])
        case "streaming_xbox360":
            // Full Xbox 360 / W3C Standard Gamepad layout for Selkies remote container streaming:
            // Dual analog sticks, D-Pad, A/B/X/Y (Xbox diamond), LB/RB/LT/RT, L3/R3, Back/Start.
            if landscape {
                let smallPill = NormalizedSize(width: 0.065, height: 0.065)
                let stickSz = NormalizedSize(width: 0.135, height: 0.24)
                let dpadSz = NormalizedSize(width: 0.145, height: 0.26)
                let faceSz = NormalizedSize(width: 0.072, height: 0.13)
                let shSz = NormalizedSize(width: 0.10, height: 0.085)
                controls = [
                    TouchControlDefinition(visualId: "system.pause", kind: .menu, center: NormalizedPoint(x: 0.50, y: 0.07), size: pillSize),
                    // Top triggers & bumpers
                    TouchControlDefinition(visualId: "btn.lt", kind: .button(controlId: .buttonL2, label: "LT", shape: .roundedRect), center: NormalizedPoint(x: 0.08, y: 0.14), size: shSz),
                    TouchControlDefinition(visualId: "btn.lb", kind: .button(controlId: .buttonL, label: "LB", shape: .roundedRect), center: NormalizedPoint(x: 0.20, y: 0.14), size: shSz),
                    TouchControlDefinition(visualId: "btn.rb", kind: .button(controlId: .buttonR, label: "RB", shape: .roundedRect), center: NormalizedPoint(x: 0.80, y: 0.14), size: shSz),
                    TouchControlDefinition(visualId: "btn.rt", kind: .button(controlId: .buttonR2, label: "RT", shape: .roundedRect), center: NormalizedPoint(x: 0.92, y: 0.14), size: shSz),
                    // Left side: Left Stick (upper-left) + D-Pad (lower-inner-left) + L3
                    TouchControlDefinition(visualId: "stick.left", kind: .stick(isRight: false), center: NormalizedPoint(x: 0.11, y: 0.54), size: stickSz),
                    TouchControlDefinition(visualId: "dpad", kind: .dpad, center: NormalizedPoint(x: 0.25, y: 0.76), size: dpadSz),
                    TouchControlDefinition(visualId: "btn.l3", kind: .button(controlId: .buttonL3, label: "L3", shape: .roundedRect), center: NormalizedPoint(x: 0.08, y: 0.88), size: smallPill),
                    // Right side: Xbox A/B/X/Y diamond (upper-right) + Right Stick (lower-inner-right) + R3
                    TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonX, label: "Y", shape: .circle), center: NormalizedPoint(x: 0.88, y: 0.40), size: faceSz),
                    TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonY, label: "X", shape: .circle), center: NormalizedPoint(x: 0.815, y: 0.52), size: faceSz),
                    TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonA, label: "B", shape: .circle), center: NormalizedPoint(x: 0.945, y: 0.52), size: faceSz),
                    TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonB, label: "A", shape: .circle), center: NormalizedPoint(x: 0.88, y: 0.64), size: faceSz),
                    TouchControlDefinition(visualId: "stick.right", kind: .stick(isRight: true), center: NormalizedPoint(x: 0.75, y: 0.78), size: stickSz),
                    TouchControlDefinition(visualId: "btn.r3", kind: .button(controlId: .buttonR3, label: "R3", shape: .roundedRect), center: NormalizedPoint(x: 0.92, y: 0.88), size: smallPill),
                    // Center Back / Start
                    TouchControlDefinition(visualId: "btn.back", kind: .button(controlId: .select, label: "BACK", shape: .roundedRect), center: NormalizedPoint(x: 0.43, y: 0.91), size: pillSize),
                    TouchControlDefinition(visualId: "btn.start", kind: .button(controlId: .start, label: "START", shape: .roundedRect), center: NormalizedPoint(x: 0.57, y: 0.91), size: pillSize),
                ]
            } else {
                let smallPill = NormalizedSize(width: 0.13, height: 0.042)
                let stickSz = NormalizedSize(width: 0.23, height: 0.125)
                let dpadSz = NormalizedSize(width: 0.26, height: 0.14)
                let faceSz = NormalizedSize(width: 0.125, height: 0.058)
                let shSz = NormalizedSize(width: 0.18, height: 0.046)
                controls = [
                    TouchControlDefinition(visualId: "system.pause", kind: .menu, center: NormalizedPoint(x: 0.50, y: 0.50), size: pillSize),
                    // Bumpers & Triggers row just below game video
                    TouchControlDefinition(visualId: "btn.lt", kind: .button(controlId: .buttonL2, label: "LT", shape: .roundedRect), center: NormalizedPoint(x: 0.11, y: 0.56), size: shSz),
                    TouchControlDefinition(visualId: "btn.lb", kind: .button(controlId: .buttonL, label: "LB", shape: .roundedRect), center: NormalizedPoint(x: 0.31, y: 0.56), size: shSz),
                    TouchControlDefinition(visualId: "btn.rb", kind: .button(controlId: .buttonR, label: "RB", shape: .roundedRect), center: NormalizedPoint(x: 0.69, y: 0.56), size: shSz),
                    TouchControlDefinition(visualId: "btn.rt", kind: .button(controlId: .buttonR2, label: "RT", shape: .roundedRect), center: NormalizedPoint(x: 0.89, y: 0.56), size: shSz),
                    // Middle row: Left Stick + Xbox A/B/X/Y diamond
                    TouchControlDefinition(visualId: "stick.left", kind: .stick(isRight: false), center: NormalizedPoint(x: 0.20, y: 0.68), size: stickSz),
                    TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonX, label: "Y", shape: .circle), center: NormalizedPoint(x: 0.79, y: 0.625), size: faceSz),
                    TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonY, label: "X", shape: .circle), center: NormalizedPoint(x: 0.675, y: 0.68), size: faceSz),
                    TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonA, label: "B", shape: .circle), center: NormalizedPoint(x: 0.905, y: 0.68), size: faceSz),
                    TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonB, label: "A", shape: .circle), center: NormalizedPoint(x: 0.79, y: 0.735), size: faceSz),
                    // Lower row: D-Pad + Right Stick + L3/R3
                    TouchControlDefinition(visualId: "dpad", kind: .dpad, center: NormalizedPoint(x: 0.30, y: 0.83), size: dpadSz),
                    TouchControlDefinition(visualId: "stick.right", kind: .stick(isRight: true), center: NormalizedPoint(x: 0.70, y: 0.83), size: stickSz),
                    TouchControlDefinition(visualId: "btn.l3", kind: .button(controlId: .buttonL3, label: "L3", shape: .roundedRect), center: NormalizedPoint(x: 0.09, y: 0.83), size: smallPill),
                    TouchControlDefinition(visualId: "btn.r3", kind: .button(controlId: .buttonR3, label: "R3", shape: .roundedRect), center: NormalizedPoint(x: 0.91, y: 0.83), size: smallPill),
                    // Bottom Back / Start
                    TouchControlDefinition(visualId: "btn.back", kind: .button(controlId: .select, label: "BACK", shape: .roundedRect), center: NormalizedPoint(x: 0.38, y: 0.94), size: pillSize),
                    TouchControlDefinition(visualId: "btn.start", kind: .button(controlId: .start, label: "START", shape: .roundedRect), center: NormalizedPoint(x: 0.62, y: 0.94), size: pillSize),
                ]
            }
        default:
            controls.append(contentsOf: [
                TouchControlDefinition(visualId: "btn.y", kind: .button(controlId: .buttonY, label: "Y", shape: .circle), center: NormalizedPoint(x: rightX - dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.b", kind: .button(controlId: .buttonB, label: "B", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY + dy), size: btnSize),
                TouchControlDefinition(visualId: "btn.a", kind: .button(controlId: .buttonA, label: "A", shape: .circle), center: NormalizedPoint(x: rightX + dx, y: rightY), size: btnSize),
                TouchControlDefinition(visualId: "btn.x", kind: .button(controlId: .buttonX, label: "X", shape: .circle), center: NormalizedPoint(x: rightX, y: rightY - dy), size: btnSize),
            ])
        }

        return ConsoleTouchLayout(
            layoutId: layoutId,
            coreId: coreId,
            controls: controls
        )
    }
}
