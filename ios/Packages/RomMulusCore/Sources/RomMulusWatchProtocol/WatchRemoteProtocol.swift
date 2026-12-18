import Foundation

public enum WatchRemoteService {
    /// Custom BLE GATT Service & Characteristic UUIDs for standalone Watch <-> iPhone/iPad control.
    public static let bleServiceUUID = "E4B10001-7F2A-4C9B-A1D8-6E3F9C024A11"
    /// 4-byte little-endian UInt32 RetroPad bitmask (writeWithoutResponse for low latency).
    public static let bleInputCharUUID = "E4B10002-7F2A-4C9B-A1D8-6E3F9C024A11"
    /// JSON control messages Watch -> Host (reliable write).
    public static let bleControlToHostCharUUID = "E4B10003-7F2A-4C9B-A1D8-6E3F9C024A11"
    /// JSON control messages Host -> Watch (notify).
    public static let bleControlToWatchCharUUID = "E4B10004-7F2A-4C9B-A1D8-6E3F9C024A11"
}

/// Libretro RetroPad button bit positions (matching `RETRO_DEVICE_ID_JOYPAD_*` in libretro.h).
public enum WatchRetroPadBit {
    public static let b: Int = 0
    public static let y: Int = 1
    public static let select: Int = 2
    public static let start: Int = 3
    public static let up: Int = 4
    public static let down: Int = 5
    public static let left: Int = 6
    public static let right: Int = 7
    public static let a: Int = 8
    public static let x: Int = 9
    public static let l: Int = 10
    public static let r: Int = 11
    public static let l2: Int = 12
    public static let r2: Int = 13

    public static func mask(for bit: Int) -> UInt32 {
        UInt32(1) << UInt32(bit)
    }

    /// Converts a RetroPad bitmask into a 16-element W3C Gamepad API button array
    /// (`0=A, 1=B, 2=X, 3=Y, 4=LB, 5=RB, 6=LT, 7=RT, 8=Select, 9=Start, 12=Up, 13=Down, 14=Left, 15=Right`).
    public static func w3cButtons(fromRetroPadMask mask: UInt32) -> [Double] {
        func val(_ bit: Int) -> Double {
            (mask & Self.mask(for: bit)) != 0 ? 1.0 : 0.0
        }
        var buttons = Array(repeating: 0.0, count: 16)
        // Standard Nintendo/RetroPad -> Xbox/W3C positional mapping:
        // RetroPad B (bottom) -> W3C 0 (A), RetroPad A (right) -> W3C 1 (B),
        // RetroPad Y (left) -> W3C 2 (X), RetroPad X (top) -> W3C 3 (Y)
        buttons[0] = val(b)
        buttons[1] = val(a)
        buttons[2] = val(y)
        buttons[3] = val(x)
        buttons[4] = val(l)
        buttons[5] = val(r)
        buttons[6] = val(l2)
        buttons[7] = val(r2)
        buttons[8] = val(select)
        buttons[9] = val(start)
        buttons[12] = val(up)
        buttons[13] = val(down)
        buttons[14] = val(left)
        buttons[15] = val(right)
        return buttons
    }
}

/// Console-specific on-screen controller layout shown on Apple Watch when a game is running.
public enum WatchControllerLayoutKind: String, Codable, Sendable, Equatable, CaseIterable, Identifiable {
    case twoButton
    case gba
    case fourButton
    case sixButton
    case streaming

    public var id: String { rawValue }

    public var displayName: String {
        switch self {
        case .twoButton: return "2-Button (A / B)"
        case .gba: return "GBA (A / B + L / R)"
        case .fourButton: return "4-Button (SNES)"
        case .sixButton: return "6-Button (Genesis)"
        case .streaming: return "Streaming (Xbox)"
        }
    }

    public var displayBadge: String {
        switch self {
        case .twoButton: return "2-BTN"
        case .gba: return "GBA"
        case .fourButton: return "4-BTN"
        case .sixButton: return "6-BTN"
        case .streaming: return "STREAM"
        }
    }

    public static func resolve(platformSlug: String, isStreaming: Bool) -> WatchControllerLayoutKind {
        if isStreaming { return .streaming }
        switch platformSlug.lowercased() {
        case "gba", "game-boy-advance":
            return .gba
        case "snes", "sfam", "super-nintendo", "super-famicom",
             "wonderswan", "wonderswan-color", "ws", "wsc",
             "psx", "ps1", "playstation":
            return .fourButton
        case "genesis", "md", "megadrive", "mega-drive", "genesis-slash-megadrive",
             "segacd", "sega-cd", "mega-cd":
            return .sixButton
        default:
            // GB, GBC, NES, Master System, Game Gear, Atari 2600/7800/Lynx, TG-16, NGP
            return .twoButton
        }
    }
}

public struct WatchGameContext: Codable, Sendable, Equatable {
    public let title: String
    public let platformSlug: String
    public let layoutKind: WatchControllerLayoutKind

    public init(title: String, platformSlug: String, layoutKind: WatchControllerLayoutKind) {
        // Keep payload comfortably inside a single BLE notification packet (MTU >= 185 bytes).
        self.title = String(title.prefix(48))
        self.platformSlug = platformSlug
        self.layoutKind = layoutKind
    }
}

/// Newline-delimited JSON messages exchanged over the LAN TCP link between Apple Watch and RomMulus host.
public enum WatchRemoteMessage: Codable, Sendable, Equatable {
    case pairRequest(watchName: String, watchModel: String)
    case pairAccepted(hostName: String, hostPlatform: String, activeGame: WatchGameContext?)
    case pairRejected(reason: String)
    case gameContextChanged(activeGame: WatchGameContext?)
    case portConfig(assignedPort: Int, availablePorts: Int)
    case setAssignedPort(port: Int)
    case inputState(retroPadMask: UInt32)
    case pausePressed
    case disconnect
    case ping
    case pong

    public func encodeLine() -> Data? {
        guard var data = try? JSONEncoder().encode(self) else { return nil }
        data.append(0x0A) // '\n'
        return data
    }

    public static func decodeLine(_ data: Data) -> WatchRemoteMessage? {
        try? JSONDecoder().decode(WatchRemoteMessage.self, from: data)
    }
}

/// Accumulates arbitrary TCP chunks and yields complete newline-delimited frames.
public final class LineFrameBuffer {
    private var buffer = Data()
    private let maxLineBytes = 16 * 1024

    public init() {}

    public func append(_ chunk: Data) -> [Data] {
        buffer.append(chunk)
        if buffer.count > maxLineBytes * 4 {
            buffer.removeAll(keepingCapacity: false)
            return []
        }
        var lines: [Data] = []
        while let newlineIndex = buffer.firstIndex(of: 0x0A) {
            let line = Data(buffer[buffer.startIndex..<newlineIndex])
            buffer.removeSubrange(buffer.startIndex...newlineIndex)
            if !line.isEmpty && line.count <= maxLineBytes {
                lines.append(line)
            }
        }
        return lines
    }
}
