import Foundation

public struct AppPaths: Sendable {
    public let baseDirectory: URL
    public let cacheDirectory: URL
    public let romsDirectory: URL
    public let savesDirectory: URL
    public let statesDirectory: URL
    public let firmwareDirectory: URL
    public let systemDirectory: URL
    public let quarantineDirectory: URL
    public let databasePath: String

    public init(baseDirectory: URL? = nil, cacheDirectory: URL? = nil) {
        let fm = FileManager.default
        let appSupport = baseDirectory ?? (
            fm.urls(for: .applicationSupportDirectory, in: .userDomainMask).first?
                .appendingPathComponent("RomMulus", isDirectory: true)
            ?? fm.temporaryDirectory.appendingPathComponent("RomMulus", isDirectory: true)
        )
        let caches = cacheDirectory ?? (
            fm.urls(for: .cachesDirectory, in: .userDomainMask).first?
                .appendingPathComponent("RomMulus", isDirectory: true)
            ?? appSupport.appendingPathComponent("Cache", isDirectory: true)
        )

        self.baseDirectory = appSupport
        self.cacheDirectory = caches
        self.romsDirectory = caches.appendingPathComponent("roms", isDirectory: true)
        self.savesDirectory = appSupport.appendingPathComponent("saves", isDirectory: true)
        self.statesDirectory = appSupport.appendingPathComponent("states", isDirectory: true)
        self.firmwareDirectory = appSupport.appendingPathComponent("firmware", isDirectory: true)
        self.systemDirectory = appSupport.appendingPathComponent("system", isDirectory: true)
        self.quarantineDirectory = appSupport.appendingPathComponent("quarantine", isDirectory: true)
        self.databasePath = appSupport.appendingPathComponent("rommulus.sqlite3").path

        for dir in [appSupport, caches, romsDirectory, savesDirectory, statesDirectory, firmwareDirectory, systemDirectory, quarantineDirectory] {
            try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
        }
    }

    public func savePath(romId: Int64, slot: String, extension ext: String = "srm") -> URL {
        let safeSlot = slot.replacingOccurrences(of: "/", with: "_")
        let romDir = savesDirectory.appendingPathComponent("rom_\(romId)", isDirectory: true)
        try? FileManager.default.createDirectory(at: romDir, withIntermediateDirectories: true)
        return romDir.appendingPathComponent("\(safeSlot).\(ext)")
    }

    public func statePath(romId: Int64, slot: Int) -> URL {
        let romDir = statesDirectory.appendingPathComponent("rom_\(romId)", isDirectory: true)
        try? FileManager.default.createDirectory(at: romDir, withIntermediateDirectories: true)
        return romDir.appendingPathComponent("slot_\(slot).state")
    }
}

public struct SessionRecord: Codable, Equatable, Sendable {
    public let origin: String
    public let username: String
    public let isAdmin: Bool
    public let serverVersion: String?
    public let deviceId: String?
    public let clientDeviceIdentifier: String
    public let signedInAtMillis: Int64

    public init(
        origin: String,
        username: String,
        isAdmin: Bool = false,
        serverVersion: String? = nil,
        deviceId: String? = nil,
        clientDeviceIdentifier: String = UUID().uuidString,
        signedInAtMillis: Int64 = Int64(Date().timeIntervalSince1970 * 1000)
    ) {
        self.origin = origin
        self.username = username
        self.isAdmin = isAdmin
        self.serverVersion = serverVersion
        self.deviceId = deviceId
        self.clientDeviceIdentifier = clientDeviceIdentifier
        self.signedInAtMillis = signedInAtMillis
    }
}

public struct BiosSelection: Codable, Equatable, Sendable {
    public let firmwareId: Int64
    public let fileName: String
    public let localPath: String?

    public init(firmwareId: Int64, fileName: String, localPath: String? = nil) {
        self.firmwareId = firmwareId
        self.fileName = fileName
        self.localPath = localPath
    }
}

public struct CachedRomRecord: Identifiable, Equatable, Hashable, Sendable {
    public var id: Int64 { romId }
    public let romId: Int64
    public let title: String
    public let platformSlug: String
    public let platformDisplayName: String
    public let coverUrl: String?
    public let entryPath: String
    public let directoryPath: String
    public let sizeBytes: Int64
    public let cachedAtMillis: Int64

    public init(
        romId: Int64,
        title: String,
        platformSlug: String,
        platformDisplayName: String,
        coverUrl: String?,
        entryPath: String,
        directoryPath: String,
        sizeBytes: Int64,
        cachedAtMillis: Int64
    ) {
        self.romId = romId
        self.title = title
        self.platformSlug = platformSlug
        self.platformDisplayName = platformDisplayName
        self.coverUrl = coverUrl
        self.entryPath = entryPath
        self.directoryPath = directoryPath
        self.sizeBytes = sizeBytes
        self.cachedAtMillis = cachedAtMillis
    }
}

/// Unified durable local storage backed by `UserDefaults` (settings/session) and SQLite (ROM cache index,
/// save replicas, pending upload operations, controller mappings, touch layouts).
public final class RommStorage: @unchecked Sendable {
    public let paths: AppPaths
    public let db: SQLiteDatabase
    private let defaults: UserDefaults
    private let lock = NSLock()

    private enum Keys {
        static let sessionRecord = "romm.session_record"
        static let serverOrigin = "romm.server_origin"
        static let theme = "romm.theme"
        static let showStreamableGames = "romm.show_streamable_games"
        static let enableHeavyCores = "romm.enable_heavy_interpreter_cores"
        static let videoOptions = "romm.video_options"
        static let streamBitrateKbps = "romm.stream_bitrate_kbps"
        static let streamPacingMode = "romm.stream_pacing_mode"
        static let streamRumbleEnabled = "romm.stream_rumble_enabled"
        static let streamPauseShortcut = "romm.stream_pause_shortcut"
        static let psxBios = "romm.psx_bios_selection"
        static let segaCdBios = "romm.segacd_bios_selection"
        static let clientDeviceIdentifier = "romm.client_device_identifier"
    }

    public init(paths: AppPaths = AppPaths(), defaults: UserDefaults = .standard) throws {
        self.paths = paths
        self.defaults = defaults
        self.db = try SQLiteDatabase(path: paths.databasePath)
        try createTables()
    }

    private func createTables() throws {
        try db.execute("""
            CREATE TABLE IF NOT EXISTS cached_roms (
                rom_id INTEGER PRIMARY KEY,
                title TEXT NOT NULL,
                platform_slug TEXT NOT NULL,
                platform_display_name TEXT NOT NULL,
                cover_url TEXT,
                entry_path TEXT NOT NULL,
                directory_path TEXT NOT NULL,
                size_bytes INTEGER NOT NULL,
                cached_at_millis INTEGER NOT NULL
            );
        """)
        try db.execute("""
            CREATE TABLE IF NOT EXISTS save_replicas (
                rom_id INTEGER NOT NULL,
                slot TEXT NOT NULL,
                core_id TEXT NOT NULL,
                local_path TEXT NOT NULL,
                file_name TEXT NOT NULL,
                content_md5 TEXT NOT NULL,
                file_size_bytes INTEGER NOT NULL,
                updated_at_millis INTEGER NOT NULL,
                server_save_id INTEGER,
                server_content_hash TEXT,
                sync_status TEXT NOT NULL,
                PRIMARY KEY (rom_id, slot)
            );
        """)
        try db.execute("""
            CREATE TABLE IF NOT EXISTS pending_operations (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                type TEXT NOT NULL,
                rom_id INTEGER NOT NULL,
                slot TEXT NOT NULL,
                local_path TEXT NOT NULL,
                file_name TEXT NOT NULL,
                core_id TEXT NOT NULL,
                payload_json TEXT,
                attempt_count INTEGER NOT NULL DEFAULT 0,
                status TEXT NOT NULL,
                created_at_millis INTEGER NOT NULL,
                last_error TEXT
            );
        """)
        try db.execute("""
            CREATE TABLE IF NOT EXISTS controller_mappings (
                core_id TEXT PRIMARY KEY,
                mapping_json TEXT NOT NULL
            );
        """)
        try db.execute("""
            CREATE TABLE IF NOT EXISTS touch_layouts (
                layout_id TEXT PRIMARY KEY,
                core_id TEXT NOT NULL,
                override_json TEXT NOT NULL
            );
        """)
        try db.execute("""
            CREATE TABLE IF NOT EXISTS cached_firmware (
                firmware_id INTEGER PRIMARY KEY,
                file_name TEXT NOT NULL,
                local_path TEXT NOT NULL,
                sha1 TEXT NOT NULL,
                size_bytes INTEGER NOT NULL
            );
        """)
    }

    // MARK: - Session & Settings

    public var clientDeviceIdentifier: String {
        lock.lock(); defer { lock.unlock() }
        if let existing = defaults.string(forKey: Keys.clientDeviceIdentifier), !existing.isEmpty {
            return existing
        }
        let fresh = UUID().uuidString
        defaults.set(fresh, forKey: Keys.clientDeviceIdentifier)
        return fresh
    }

    public func loadSession() -> SessionRecord? {
        guard let data = defaults.data(forKey: Keys.sessionRecord) else { return nil }
        return try? JSONDecoder().decode(SessionRecord.self, from: data)
    }

    public func saveSession(_ record: SessionRecord) {
        if let data = try? JSONEncoder().encode(record) {
            defaults.set(data, forKey: Keys.sessionRecord)
            defaults.set(record.origin, forKey: Keys.serverOrigin)
        }
    }

    public func clearSession() {
        defaults.removeObject(forKey: Keys.sessionRecord)
    }

    public var lastServerOrigin: String {
        get { defaults.string(forKey: Keys.serverOrigin) ?? "" }
        set { defaults.set(newValue, forKey: Keys.serverOrigin) }
    }

    public var theme: RommTheme {
        get { RommTheme.fromStorage(defaults.string(forKey: Keys.theme)) }
        set { defaults.set(newValue.rawValue, forKey: Keys.theme) }
    }

    public var showStreamableGames: Bool {
        get { defaults.object(forKey: Keys.showStreamableGames) as? Bool ?? true }
        set { defaults.set(newValue, forKey: Keys.showStreamableGames) }
    }

    public var enableHeavyInterpreterCores: Bool {
        get { defaults.object(forKey: Keys.enableHeavyCores) as? Bool ?? true }
        set { defaults.set(newValue, forKey: Keys.enableHeavyCores) }
    }

    public var videoOptions: EmulationVideoOptions {
        get {
            guard let data = defaults.data(forKey: Keys.videoOptions),
                  let opts = try? JSONDecoder().decode(EmulationVideoOptions.self, from: data) else {
                return EmulationVideoOptions()
            }
            return opts
        }
        set {
            if let data = try? JSONEncoder().encode(newValue) {
                defaults.set(data, forKey: Keys.videoOptions)
            }
        }
    }

    public var streamBitrateKbps: Int? {
        get {
            let val = defaults.integer(forKey: Keys.streamBitrateKbps)
            return val > 0 ? val : nil
        }
        set {
            if let newValue { defaults.set(newValue, forKey: Keys.streamBitrateKbps) }
            else { defaults.removeObject(forKey: Keys.streamBitrateKbps) }
        }
    }

    public var streamPacingMode: StreamPacingMode {
        get {
            guard let raw = defaults.string(forKey: Keys.streamPacingMode),
                  let parsed = StreamPacingMode(rawValue: raw) else {
                return .auto
            }
            return parsed
        }
        set { defaults.set(newValue.rawValue, forKey: Keys.streamPacingMode) }
    }

    public var streamRumbleEnabled: Bool {
        get { defaults.object(forKey: Keys.streamRumbleEnabled) as? Bool ?? true }
        set { defaults.set(newValue, forKey: Keys.streamRumbleEnabled) }
    }

    public var streamPauseShortcut: StreamPauseShortcut {
        get {
            guard let data = defaults.data(forKey: Keys.streamPauseShortcut),
                  let parsed = try? JSONDecoder().decode(StreamPauseShortcut.self, from: data) else {
                return .default
            }
            return parsed
        }
        set {
            if let data = try? JSONEncoder().encode(newValue) {
                defaults.set(data, forKey: Keys.streamPauseShortcut)
            }
        }
    }

    public var psxBiosSelection: BiosSelection? {
        get {
            guard let data = defaults.data(forKey: Keys.psxBios) else { return nil }
            return try? JSONDecoder().decode(BiosSelection.self, from: data)
        }
        set {
            if let newValue, let data = try? JSONEncoder().encode(newValue) {
                defaults.set(data, forKey: Keys.psxBios)
            } else {
                defaults.removeObject(forKey: Keys.psxBios)
            }
        }
    }

    public var segaCdBiosSelection: BiosSelection? {
        get {
            guard let data = defaults.data(forKey: Keys.segaCdBios) else { return nil }
            return try? JSONDecoder().decode(BiosSelection.self, from: data)
        }
        set {
            if let newValue, let data = try? JSONEncoder().encode(newValue) {
                defaults.set(data, forKey: Keys.segaCdBios)
            } else {
                defaults.removeObject(forKey: Keys.segaCdBios)
            }
        }
    }

    // MARK: - Cached ROM Index

    public func upsertCachedRom(_ record: CachedRomRecord) throws {
        try db.execute("""
            INSERT OR REPLACE INTO cached_roms
            (rom_id, title, platform_slug, platform_display_name, cover_url, entry_path, directory_path, size_bytes, cached_at_millis)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);
        """, params: [
            .int(record.romId),
            .text(record.title),
            .text(record.platformSlug),
            .text(record.platformDisplayName),
            record.coverUrl.map { .text($0) } ?? .null,
            .text(record.entryPath),
            .text(record.directoryPath),
            .int(record.sizeBytes),
            .int(record.cachedAtMillis),
        ])
    }

    public func cachedRom(romId: Int64) -> CachedRomRecord? {
        let rows = try? db.query(
            "SELECT rom_id, title, platform_slug, platform_display_name, cover_url, entry_path, directory_path, size_bytes, cached_at_millis FROM cached_roms WHERE rom_id = ?;",
            params: [.int(romId)]
        ) { row in
            CachedRomRecord(
                romId: row.int64(0),
                title: row.string(1),
                platformSlug: row.string(2),
                platformDisplayName: row.string(3),
                coverUrl: row.optionalString(4),
                entryPath: row.string(5),
                directoryPath: row.string(6),
                sizeBytes: row.int64(7),
                cachedAtMillis: row.int64(8)
            )
        }
        return rows?.first
    }

    public func allCachedRoms() -> [CachedRomRecord] {
        (try? db.query(
            "SELECT rom_id, title, platform_slug, platform_display_name, cover_url, entry_path, directory_path, size_bytes, cached_at_millis FROM cached_roms ORDER BY cached_at_millis DESC;"
        ) { row in
            CachedRomRecord(
                romId: row.int64(0),
                title: row.string(1),
                platformSlug: row.string(2),
                platformDisplayName: row.string(3),
                coverUrl: row.optionalString(4),
                entryPath: row.string(5),
                directoryPath: row.string(6),
                sizeBytes: row.int64(7),
                cachedAtMillis: row.int64(8)
            )
        }) ?? []
    }

    public func deleteCachedRom(romId: Int64) {
        try? db.execute("DELETE FROM cached_roms WHERE rom_id = ?;", params: [.int(romId)])
    }

    public func deleteAllCachedRoms() {
        try? db.execute("DELETE FROM cached_roms;")
    }

    // MARK: - Save Replicas & Pending Operations

    public func upsertSaveReplica(_ record: SaveReplicaRecord) throws {
        try db.execute("""
            INSERT OR REPLACE INTO save_replicas
            (rom_id, slot, core_id, local_path, file_name, content_md5, file_size_bytes, updated_at_millis, server_save_id, server_content_hash, sync_status)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
        """, params: [
            .int(record.romId),
            .text(record.slot),
            .text(record.coreId),
            .text(record.localPath),
            .text(record.fileName),
            .text(record.contentMd5),
            .int(record.fileSizeBytes),
            .int(record.updatedAtMillis),
            record.serverSaveId.map { .int($0) } ?? .null,
            record.serverContentHash.map { .text($0) } ?? .null,
            .text(record.syncStatus.rawValue),
        ])
    }

    public func saveReplica(romId: Int64, slot: String) -> SaveReplicaRecord? {
        let rows = try? db.query(
            "SELECT rom_id, slot, core_id, local_path, file_name, content_md5, file_size_bytes, updated_at_millis, server_save_id, server_content_hash, sync_status FROM save_replicas WHERE rom_id = ? AND slot = ?;",
            params: [.int(romId), .text(slot)]
        ) { row in
            Self.mapSaveReplica(row)
        }
        return rows?.first
    }

    public func saveReplicas(romId: Int64? = nil, status: SaveSyncStatus? = nil) -> [SaveReplicaRecord] {
        var sql = "SELECT rom_id, slot, core_id, local_path, file_name, content_md5, file_size_bytes, updated_at_millis, server_save_id, server_content_hash, sync_status FROM save_replicas"
        var clauses: [String] = []
        var params: [SQLiteValue] = []
        if let romId {
            clauses.append("rom_id = ?")
            params.append(.int(romId))
        }
        if let status {
            clauses.append("sync_status = ?")
            params.append(.text(status.rawValue))
        }
        if !clauses.isEmpty { sql += " WHERE " + clauses.joined(separator: " AND ") }
        sql += " ORDER BY updated_at_millis DESC;"
        return (try? db.query(sql, params: params, map: Self.mapSaveReplica)) ?? []
    }

    private static func mapSaveReplica(_ row: SQLiteRow) -> SaveReplicaRecord {
        SaveReplicaRecord(
            romId: row.int64(0),
            slot: row.string(1),
            coreId: row.string(2),
            localPath: row.string(3),
            fileName: row.string(4),
            contentMd5: row.string(5),
            fileSizeBytes: row.int64(6),
            updatedAtMillis: row.int64(7),
            serverSaveId: row.optionalInt64(8),
            serverContentHash: row.optionalString(9),
            syncStatus: SaveSyncStatus(rawValue: row.string(10)) ?? .synced
        )
    }

    @discardableResult
    public func enqueuePendingOperation(
        type: PendingOperationType,
        romId: Int64,
        slot: String,
        localPath: String,
        fileName: String,
        coreId: String,
        payloadJson: String? = nil
    ) throws -> Int64 {
        let now = Int64(Date().timeIntervalSince1970 * 1000)
        try db.execute("""
            INSERT INTO pending_operations
            (type, rom_id, slot, local_path, file_name, core_id, payload_json, attempt_count, status, created_at_millis)
            VALUES (?, ?, ?, ?, ?, ?, ?, 0, ?, ?);
        """, params: [
            .text(type.rawValue),
            .int(romId),
            .text(slot),
            .text(localPath),
            .text(fileName),
            .text(coreId),
            payloadJson.map { .text($0) } ?? .null,
            .text(PendingOperationStatus.pending.rawValue),
            .int(now),
        ])
        return db.lastInsertRowId()
    }

    public func pendingOperations() -> [PendingOperationRecord] {
        (try? db.query(
            "SELECT id, type, rom_id, slot, local_path, file_name, core_id, payload_json, attempt_count, status, created_at_millis, last_error FROM pending_operations WHERE status IN ('pending', 'failed') ORDER BY created_at_millis ASC;"
        ) { row in
            PendingOperationRecord(
                id: row.int64(0),
                type: PendingOperationType(rawValue: row.string(1)) ?? .uploadSave,
                romId: row.int64(2),
                slot: row.string(3),
                localPath: row.string(4),
                fileName: row.string(5),
                coreId: row.string(6),
                payloadJson: row.optionalString(7),
                attemptCount: row.int(8),
                status: PendingOperationStatus(rawValue: row.string(9)) ?? .pending,
                createdAtMillis: row.int64(10),
                lastError: row.optionalString(11)
            )
        }) ?? []
    }

    public func markPendingOperation(id: Int64, status: PendingOperationStatus, incrementAttempt: Bool = false, error: String? = nil) {
        if status == .completed {
            try? db.execute("DELETE FROM pending_operations WHERE id = ?;", params: [.int(id)])
            return
        }
        let sql = incrementAttempt
            ? "UPDATE pending_operations SET status = ?, attempt_count = attempt_count + 1, last_error = ? WHERE id = ?;"
            : "UPDATE pending_operations SET status = ?, last_error = ? WHERE id = ?;"
        try? db.execute(sql, params: [.text(status.rawValue), error.map { .text($0) } ?? .null, .int(id)])
    }

    // MARK: - Controller & Touch Layouts

    public func controllerMapping(forCoreId coreId: String) -> CoreControllerMapping {
        let rows = try? db.query(
            "SELECT mapping_json FROM controller_mappings WHERE core_id = ?;",
            params: [.text(coreId)]
        ) { $0.string(0) }
        if let json = rows?.first, let data = json.data(using: .utf8),
           let decoded = try? JSONDecoder().decode(CoreControllerMapping.self, from: data) {
            return decoded
        }
        return CoreControllerMapping.defaultMapping(for: coreId)
    }

    public func saveControllerMapping(_ mapping: CoreControllerMapping) {
        guard let data = try? JSONEncoder().encode(mapping),
              let json = String(data: data, encoding: .utf8) else { return }
        try? db.execute(
            "INSERT OR REPLACE INTO controller_mappings (core_id, mapping_json) VALUES (?, ?);",
            params: [.text(mapping.coreId), .text(json)]
        )
    }

    public func resetControllerMapping(forCoreId coreId: String) {
        try? db.execute("DELETE FROM controller_mappings WHERE core_id = ?;", params: [.text(coreId)])
    }

    public func touchLayoutOverride(layoutId: String) -> TouchLayoutOverrideDocument? {
        let rows = try? db.query(
            "SELECT override_json FROM touch_layouts WHERE layout_id = ?;",
            params: [.text(layoutId)]
        ) { $0.string(0) }
        guard let json = rows?.first, let data = json.data(using: .utf8) else { return nil }
        return try? JSONDecoder().decode(TouchLayoutOverrideDocument.self, from: data)
    }

    public func saveTouchLayoutOverride(_ doc: TouchLayoutOverrideDocument) {
        guard let data = try? JSONEncoder().encode(doc),
              let json = String(data: data, encoding: .utf8) else { return }
        try? db.execute(
            "INSERT OR REPLACE INTO touch_layouts (layout_id, core_id, override_json) VALUES (?, ?, ?);",
            params: [.text(doc.layoutId), .text(doc.coreId), .text(json)]
        )
    }

    public func resetTouchLayoutOverride(layoutId: String) {
        try? db.execute("DELETE FROM touch_layouts WHERE layout_id = ?;", params: [.text(layoutId)])
    }

    // MARK: - Cached Firmware Index

    public func upsertCachedFirmware(firmwareId: Int64, fileName: String, localPath: String, sha1: String, sizeBytes: Int64) {
        try? db.execute(
            "INSERT OR REPLACE INTO cached_firmware (firmware_id, file_name, local_path, sha1, size_bytes) VALUES (?, ?, ?, ?, ?);",
            params: [.int(firmwareId), .text(fileName), .text(localPath), .text(sha1), .int(sizeBytes)]
        )
    }

    public func cachedFirmwarePath(firmwareId: Int64) -> String? {
        let rows = try? db.query(
            "SELECT local_path FROM cached_firmware WHERE firmware_id = ?;",
            params: [.int(firmwareId)]
        ) { $0.string(0) }
        guard let path = rows?.first, FileManager.default.fileExists(atPath: path) else { return nil }
        return path
    }
}
