import Foundation

public enum SyncAction: String, Equatable, Sendable {
    case upload
    case download
    case conflict
    case noOp = "no_op"
    case delete
}

public struct ClientSaveState: Equatable, Sendable {
    public let romId: Int64
    public let fileName: String
    public let slot: String?
    public let emulator: String?
    public let contentHash: String?
    public let updatedAt: Date
    public let fileSizeBytes: Int64

    public init(
        romId: Int64,
        fileName: String,
        slot: String?,
        emulator: String?,
        contentHash: String?,
        updatedAt: Date,
        fileSizeBytes: Int64
    ) {
        self.romId = romId
        self.fileName = fileName
        self.slot = slot
        self.emulator = emulator
        self.contentHash = contentHash
        self.updatedAt = updatedAt
        self.fileSizeBytes = fileSizeBytes
    }
}

public struct SyncOperation: Equatable, Sendable {
    public let action: SyncAction
    public let romId: Int64
    public let saveId: Int64?
    public let fileName: String
    public let slot: String?
    public let emulator: String?
    public let reason: String
    public let serverUpdatedAt: Date?
    public let serverContentHash: String?

    public init(
        action: SyncAction,
        romId: Int64,
        saveId: Int64?,
        fileName: String,
        slot: String?,
        emulator: String?,
        reason: String,
        serverUpdatedAt: Date?,
        serverContentHash: String?
    ) {
        self.action = action
        self.romId = romId
        self.saveId = saveId
        self.fileName = fileName
        self.slot = slot
        self.emulator = emulator
        self.reason = reason
        self.serverUpdatedAt = serverUpdatedAt
        self.serverContentHash = serverContentHash
    }
}

public struct SyncNegotiateInfo: Equatable, Sendable {
    public let sessionId: Int64
    public let operations: [SyncOperation]

    public init(sessionId: Int64, operations: [SyncOperation]) {
        self.sessionId = sessionId
        self.operations = operations
    }
}

public struct ServerSaveInfo: Identifiable, Equatable, Hashable, Sendable {
    public var id: Int64 { saveId }
    public let saveId: Int64
    public let romId: Int64
    public let fileName: String
    public let slot: String?
    public let emulator: String?
    public let contentHash: String?
    public let updatedAt: Date?
    public let fileSizeBytes: Int64
    public let isFavorite: Bool
    public let labels: [String]
    public let originDeviceId: String?

    public init(
        saveId: Int64,
        romId: Int64,
        fileName: String,
        slot: String?,
        emulator: String?,
        contentHash: String?,
        updatedAt: Date?,
        fileSizeBytes: Int64,
        isFavorite: Bool = false,
        labels: [String] = [],
        originDeviceId: String? = nil
    ) {
        self.saveId = saveId
        self.romId = romId
        self.fileName = fileName
        self.slot = slot
        self.emulator = emulator
        self.contentHash = contentHash
        self.updatedAt = updatedAt
        self.fileSizeBytes = fileSizeBytes
        self.isFavorite = isFavorite
        self.labels = labels
        self.originDeviceId = originDeviceId
    }
}

public struct SaveSlotSummary: Equatable, Hashable, Sendable {
    public let slot: String?
    public let count: Int
    public let latest: ServerSaveInfo?

    public init(slot: String?, count: Int, latest: ServerSaveInfo?) {
        self.slot = slot
        self.count = count
        self.latest = latest
    }
}

public struct SaveSummaryInfo: Equatable, Sendable {
    public let totalCount: Int
    public let slots: [SaveSlotSummary]

    public init(totalCount: Int, slots: [SaveSlotSummary]) {
        self.totalCount = totalCount
        self.slots = slots
    }
}

public enum SaveSyncStatus: String, Equatable, Sendable {
    case synced
    case dirtyLocal = "dirty_local"
    case conflict
    case quarantined
}

public struct SaveReplicaRecord: Equatable, Identifiable, Sendable {
    public var id: String { "\(romId)::\(slot)" }
    public let romId: Int64
    public let slot: String
    public let coreId: String
    public let localPath: String
    public let fileName: String
    public let contentMd5: String
    public let fileSizeBytes: Int64
    public let updatedAtMillis: Int64
    public let serverSaveId: Int64?
    public let serverContentHash: String?
    public let syncStatus: SaveSyncStatus

    public init(
        romId: Int64,
        slot: String,
        coreId: String,
        localPath: String,
        fileName: String,
        contentMd5: String,
        fileSizeBytes: Int64,
        updatedAtMillis: Int64,
        serverSaveId: Int64? = nil,
        serverContentHash: String? = nil,
        syncStatus: SaveSyncStatus = .synced
    ) {
        self.romId = romId
        self.slot = slot
        self.coreId = coreId
        self.localPath = localPath
        self.fileName = fileName
        self.contentMd5 = contentMd5
        self.fileSizeBytes = fileSizeBytes
        self.updatedAtMillis = updatedAtMillis
        self.serverSaveId = serverSaveId
        self.serverContentHash = serverContentHash
        self.syncStatus = syncStatus
    }
}

public enum PendingOperationType: String, Equatable, Sendable {
    case uploadSave = "upload_save"
    case confirmDownload = "confirm_download"
    case playSession = "play_session"
}

public enum PendingOperationStatus: String, Equatable, Sendable {
    case pending
    case inFlight = "in_flight"
    case failed
    case completed
}

public struct PendingOperationRecord: Equatable, Identifiable, Sendable {
    public let id: Int64
    public let type: PendingOperationType
    public let romId: Int64
    public let slot: String
    public let localPath: String
    public let fileName: String
    public let coreId: String
    public let payloadJson: String?
    public let attemptCount: Int
    public let status: PendingOperationStatus
    public let createdAtMillis: Int64
    public let lastError: String?

    public init(
        id: Int64,
        type: PendingOperationType,
        romId: Int64,
        slot: String,
        localPath: String,
        fileName: String,
        coreId: String,
        payloadJson: String? = nil,
        attemptCount: Int = 0,
        status: PendingOperationStatus = .pending,
        createdAtMillis: Int64,
        lastError: String? = nil
    ) {
        self.id = id
        self.type = type
        self.romId = romId
        self.slot = slot
        self.localPath = localPath
        self.fileName = fileName
        self.coreId = coreId
        self.payloadJson = payloadJson
        self.attemptCount = attemptCount
        self.status = status
        self.createdAtMillis = createdAtMillis
        self.lastError = lastError
    }
}

public struct SaveConflictInfo: Equatable, Identifiable, Sendable {
    public var id: String { "\(romId)::\(slot)" }
    public let romId: Int64
    public let romTitle: String
    public let slot: String
    public let localUpdatedAt: Date
    public let localSizeBytes: Int64
    public let localMd5: String
    public let serverSaveId: Int64?
    public let serverUpdatedAt: Date?
    public let serverContentHash: String?
    public let reason: String

    public init(
        romId: Int64,
        romTitle: String,
        slot: String,
        localUpdatedAt: Date,
        localSizeBytes: Int64,
        localMd5: String,
        serverSaveId: Int64?,
        serverUpdatedAt: Date?,
        serverContentHash: String?,
        reason: String
    ) {
        self.romId = romId
        self.romTitle = romTitle
        self.slot = slot
        self.localUpdatedAt = localUpdatedAt
        self.localSizeBytes = localSizeBytes
        self.localMd5 = localMd5
        self.serverSaveId = serverSaveId
        self.serverUpdatedAt = serverUpdatedAt
        self.serverContentHash = serverContentHash
        self.reason = reason
    }
}

/// User's chosen native save resume target (RomM 5.4+ Save Slots & Picker parity).
public enum NativeSaveChoice: Equatable, Hashable, Sendable {
    case latest
    case startFresh
    case serverSave(ServerSaveInfo)
    case slot(String)

    public var summaryLabel: String {
        switch self {
        case .latest: return "Latest Save"
        case .startFresh: return "Start Fresh"
        case .serverSave(let save): return save.fileName
        case .slot(let slot): return "Slot: \(slot)"
        }
    }

    public var targetSlot: String {
        switch self {
        case .latest, .startFresh: return "autosave"
        case .serverSave(let save): return save.slot ?? "autosave"
        case .slot(let slot): return slot
        }
    }
}

public struct PlaySessionEntry: Equatable, Sendable {
    public let romId: Int64
    public let saveSlot: String?
    public let startTime: Date
    public let endTime: Date
    public let durationMs: Int64

    public init(romId: Int64, saveSlot: String?, startTime: Date, endTime: Date, durationMs: Int64) {
        self.romId = romId
        self.saveSlot = saveSlot
        self.startTime = startTime
        self.endTime = endTime
        self.durationMs = durationMs
    }
}

/// Canonical save slot options shown in the Save Picker (matching Android RomM 5.4+ Save Slots).
public enum SaveSlotConstants {
    public static let autosave = "autosave"
    public static let defaultSlots: [String] = ["autosave", "slot-1", "slot-2", "slot-3"]
}
