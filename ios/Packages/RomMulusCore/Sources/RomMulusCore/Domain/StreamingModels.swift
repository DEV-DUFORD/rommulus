import Foundation

public struct StreamingSlotCapabilities: Equatable, Hashable, Sendable {
    public let maxSlots: Int
    public let hasAutosave: Bool
    public let autosaveSlot: Int
    public let hasMemoryCard: Bool
    public let supportsDiscSwap: Bool
    public let hasManualDiscSwap: Bool

    public init(
        maxSlots: Int = 0,
        hasAutosave: Bool = false,
        autosaveSlot: Int = 0,
        hasMemoryCard: Bool = false,
        supportsDiscSwap: Bool = false,
        hasManualDiscSwap: Bool = false
    ) {
        self.maxSlots = maxSlots
        self.hasAutosave = hasAutosave
        self.autosaveSlot = autosaveSlot
        self.hasMemoryCard = hasMemoryCard
        self.supportsDiscSwap = supportsDiscSwap
        self.hasManualDiscSwap = hasManualDiscSwap
    }
}

public struct StreamingContainerConfig: Equatable, Hashable, Sendable {
    public let platform: String
    public let host: String
    public let label: String
    public let emulator: String?
    public let capabilities: StreamingSlotCapabilities
    public let supportsMemoryCards: Bool
    public let supportsSavePicker: Bool
    public let supportsLiveStates: Bool
    public let importKinds: [String]

    public init(
        platform: String,
        host: String,
        label: String,
        emulator: String? = nil,
        capabilities: StreamingSlotCapabilities = StreamingSlotCapabilities(),
        supportsMemoryCards: Bool = false,
        supportsSavePicker: Bool = false,
        supportsLiveStates: Bool = false,
        importKinds: [String] = []
    ) {
        self.platform = platform
        self.host = host
        self.label = label
        self.emulator = emulator
        self.capabilities = capabilities
        self.supportsMemoryCards = supportsMemoryCards
        self.supportsSavePicker = supportsSavePicker
        self.supportsLiveStates = supportsLiveStates
        self.importKinds = importKinds
    }
}

public struct StreamingConfig: Equatable, Sendable {
    public let enabled: Bool
    public let containers: [StreamingContainerConfig]
    public let emulatorLabels: [String: String]

    public init(
        enabled: Bool = false,
        containers: [StreamingContainerConfig] = [],
        emulatorLabels: [String: String] = [:]
    ) {
        self.enabled = enabled
        self.containers = containers
        self.emulatorLabels = emulatorLabels
    }

    public func container(forPlatform platformSlug: String) -> StreamingContainerConfig? {
        guard enabled, !platformSlug.isEmpty else { return nil }
        return containers.first { $0.platform.caseInsensitiveCompare(platformSlug) == .orderedSame }
    }

    public var streamablePlatformSlugs: Set<String> {
        guard enabled else { return [] }
        return Set(containers.map { $0.platform.lowercased() })
    }
}

public struct StreamingSessionClaim: Equatable, Sendable {
    public let platform: String
    public let container: String?
    public let label: String?
    public let romName: String?
    public let claimedAt: String?

    public init(platform: String, container: String?, label: String?, romName: String?, claimedAt: String?) {
        self.platform = platform
        self.container = container
        self.label = label
        self.romName = romName
        self.claimedAt = claimedAt
    }
}

public struct StreamingSessionStatus: Equatable, Sendable {
    public let status: String
    public let platform: String?
    public let host: String?
    public let core: String?
    public let coreTier: String?
    public let extractionPhase: String?
    public let terminationReason: String?
    public let endedBy: String?

    public init(
        status: String,
        platform: String? = nil,
        host: String? = nil,
        core: String? = nil,
        coreTier: String? = nil,
        extractionPhase: String? = nil,
        terminationReason: String? = nil,
        endedBy: String? = nil
    ) {
        self.status = status
        self.platform = platform
        self.host = host
        self.core = core
        self.coreTier = coreTier
        self.extractionPhase = extractionPhase
        self.terminationReason = terminationReason
        self.endedBy = endedBy
    }
}

public struct StreamingStatePicks: Equatable, Sendable {
    public let nativeStateIds: [Int64]
    public let pickableStateIds: [Int64]

    public init(nativeStateIds: [Int64], pickableStateIds: [Int64]) {
        self.nativeStateIds = nativeStateIds
        self.pickableStateIds = pickableStateIds
    }
}

public struct RommStreamStateInfo: Identifiable, Equatable, Hashable, Sendable {
    public var id: Int64 { stateId }
    public let stateId: Int64
    public let fileName: String
    public let emulator: String?
    public let fileSizeBytes: Int64?
    public let updatedAt: Date?
    public let isFavorite: Bool
    public let labels: [String]
    public let isNative: Bool

    public init(
        stateId: Int64,
        fileName: String,
        emulator: String? = nil,
        fileSizeBytes: Int64? = nil,
        updatedAt: Date? = nil,
        isFavorite: Bool = false,
        labels: [String] = [],
        isNative: Bool = true
    ) {
        self.stateId = stateId
        self.fileName = fileName
        self.emulator = emulator
        self.fileSizeBytes = fileSizeBytes
        self.updatedAt = updatedAt
        self.isFavorite = isFavorite
        self.labels = labels
        self.isNative = isNative
    }
}

public enum StreamResumeChoice: Equatable, Hashable, Sendable {
    case latest
    case fresh
    case state(stateId: Int64, label: String)
    case save(saveId: Int64, label: String)

    public var summaryLabel: String {
        switch self {
        case .latest: return "Latest save file"
        case .fresh: return "Start fresh (no save)"
        case .state(_, let label): return label
        case .save(_, let label): return label
        }
    }
}

public struct JoinableStreamSession: Identifiable, Equatable, Hashable, Sendable {
    public var id: String { "\(platform)::\(container)::\(romId ?? 0)" }
    public let container: String
    public let label: String?
    public let platform: String
    public let romId: Int64?
    public let romName: String?
    public let hostUsername: String?
    public let claimedAt: String?
    public let platformDisplayName: String?
    public let coverUrl: String?

    public init(
        container: String,
        label: String?,
        platform: String,
        romId: Int64?,
        romName: String?,
        hostUsername: String?,
        claimedAt: String?,
        platformDisplayName: String?,
        coverUrl: String?
    ) {
        self.container = container
        self.label = label
        self.platform = platform
        self.romId = romId
        self.romName = romName
        self.hostUsername = hostUsername
        self.claimedAt = claimedAt
        self.platformDisplayName = platformDisplayName
        self.coverUrl = coverUrl
    }
}

public struct JoinedStreamSession: Equatable, Sendable {
    public let platform: String
    public let host: String
    public let label: String
    public let romId: Int64?
    public let romName: String?

    public init(platform: String, host: String, label: String, romId: Int64?, romName: String?) {
        self.platform = platform
        self.host = host
        self.label = label
        self.romId = romId
        self.romName = romName
    }
}

public struct StreamingSaveAndExitInfo: Equatable, Sendable {
    public let status: String
    public let saved: Bool
    public let platform: String?
    public let released: Bool

    public init(status: String, saved: Bool, platform: String?, released: Bool) {
        self.status = status
        self.saved = saved
        self.platform = platform
        self.released = released
    }
}

public struct StreamBitrateOption: Identifiable, Equatable, Hashable, Sendable {
    public var id: String { label }
    public let label: String
    public let kbps: Int?

    public static let presets: [StreamBitrateOption] = [
        .init(label: "Auto (Default)", kbps: nil),
        .init(label: "2 Mbps", kbps: 2_000),
        .init(label: "4 Mbps", kbps: 4_000),
        .init(label: "8 Mbps", kbps: 8_000),
        .init(label: "12 Mbps", kbps: 12_000),
        .init(label: "16 Mbps", kbps: 16_000),
        .init(label: "20 Mbps", kbps: 20_000),
    ]
}

public struct StreamResolutionOption: Identifiable, Equatable, Hashable, Sendable {
    public var id: String { label }
    public let label: String
    public let width: Int?
    public let height: Int?

    public static let presets: [StreamResolutionOption] = [
        .init(label: "Auto (Default)", width: nil, height: nil),
        .init(label: "640 × 480 (4:3)", width: 640, height: 480),
        .init(label: "960 × 720 (4:3)", width: 960, height: 720),
        .init(label: "1280 × 960 (4:3)", width: 1280, height: 960),
        .init(label: "1440 × 1080 (4:3)", width: 1440, height: 1080),
        .init(label: "1280 × 720 (16:9)", width: 1280, height: 720),
        .init(label: "1920 × 1080 (16:9)", width: 1920, height: 1080),
    ]
}

/// Video frame pacing mode for iOS/iPadOS `WKWebView` WebRTC streams.
/// Smooths periodic Wi-Fi / AWDL radio blackouts without penalizing clean networks in `.auto` mode.
public enum StreamPacingMode: String, CaseIterable, Identifiable, Codable, Equatable, Hashable, Sendable {
    case auto
    case off
    case smooth

    public var id: String { rawValue }

    public var label: String {
        switch self {
        case .auto: return "Auto (Default)"
        case .off: return "Off (Lowest Latency)"
        case .smooth: return "Smooth (Wi-Fi)"
        }
    }

    /// Mode identifier consumed by the `RTCRtpScriptTransform` pacer worker.
    public var workerMode: String {
        switch self {
        case .auto: return "auto"
        case .off: return "off"
        case .smooth: return "fixed"
        }
    }

    /// Fixed pacing buffer target in milliseconds when `.smooth` is active.
    public var fixedTargetMs: Int { 140 }
}
