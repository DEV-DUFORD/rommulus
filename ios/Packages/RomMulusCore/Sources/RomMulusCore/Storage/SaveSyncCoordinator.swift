import Foundation

public enum SaveLaunchOutcome: Equatable, Sendable {
    /// Ready to launch native core with optional local SRAM path pre-populated.
    case ready(saveURL: URL, slot: String, hadExistingSave: Bool)
    /// Local and server saves diverged — present conflict resolution sheet before launch.
    case conflict(SaveConflictInfo)
    case authExpired
    case offlineFallback(saveURL: URL, slot: String)
}

public enum ConflictResolutionChoice: Sendable {
    case keepLocal
    case keepServer
}

/// Durable save sync, conflict resolution, play-session reporting, and retryable upload queue
/// (1:1 parity with Android `SaveSyncCoordinatorImpl` + `SaveLaunchOrchestrator`).
public final class SaveSyncCoordinator: @unchecked Sendable {
    private let storage: RommStorage
    private let client: RommHttpClient

    public init(storage: RommStorage, client: RommHttpClient) {
        self.storage = storage
        self.client = client
    }

    /// Ensures this iOS device is registered with RomM (`POST /api/devices`) and returns its `device_id`.
    public func ensureDeviceRegistered(origin: String, deviceName: String = "RomMulus iOS") async -> String? {
        if let existing = storage.loadSession()?.deviceId, !existing.isEmpty {
            return existing
        }
        let req = DeviceRegisterRequest(
            name: deviceName,
            platform: "ios",
            client: "rommulus-ios",
            clientVersion: "0.5.1",
            clientDeviceIdentifier: storage.clientDeviceIdentifier,
            allowExisting: true,
            allowDuplicate: false
        )
        switch await RommSyncApi.registerDevice(client: client, origin: origin, request: req) {
        case .success(let info):
            if let session = storage.loadSession() {
                let updated = SessionRecord(
                    origin: session.origin,
                    username: session.username,
                    isAdmin: session.isAdmin,
                    serverVersion: session.serverVersion,
                    deviceId: info.deviceId,
                    clientDeviceIdentifier: session.clientDeviceIdentifier,
                    signedInAtMillis: session.signedInAtMillis
                )
                storage.saveSession(updated)
            }
            return info.deviceId
        case .failure:
            return nil
        }
    }

    /// Prepares the local save file before launching a native game according to `choice`.
    public func prepareSaveForLaunch(
        origin: String,
        romId: Int64,
        romTitle: String,
        coreId: String,
        choice: NativeSaveChoice
    ) async -> SaveLaunchOutcome {
        let slot = choice.targetSlot
        let saveURL = storage.paths.savePath(romId: romId, slot: slot)

        switch choice {
        case .startFresh:
            // Back up any existing local save to quarantine before clearing so nothing is ever lost.
            if FileManager.default.fileExists(atPath: saveURL.path) {
                quarantineFile(at: saveURL, romId: romId, reason: "start_fresh")
                try? FileManager.default.removeItem(at: saveURL)
            }
            return .ready(saveURL: saveURL, slot: slot, hadExistingSave: false)

        case .serverSave(let serverSave):
            guard let deviceId = await ensureDeviceRegistered(origin: origin) else {
                return .offlineFallback(saveURL: saveURL, slot: slot)
            }
            switch await RommSyncApi.downloadSaveContent(client: client, origin: origin, saveId: serverSave.saveId, deviceId: deviceId) {
            case .success(let bytes):
                do {
                    try AtomicFileStore.writeAtomically(bytes, to: saveURL)
                    let md5 = HashUtils.md5Hex(bytes)
                    let replica = SaveReplicaRecord(
                        romId: romId,
                        slot: slot,
                        coreId: coreId,
                        localPath: saveURL.path,
                        fileName: serverSave.fileName,
                        contentMd5: md5,
                        fileSizeBytes: Int64(bytes.count),
                        updatedAtMillis: Int64((serverSave.updatedAt ?? Date()).timeIntervalSince1970 * 1000),
                        serverSaveId: serverSave.saveId,
                        serverContentHash: serverSave.contentHash ?? md5,
                        syncStatus: .synced
                    )
                    try? storage.upsertSaveReplica(replica)
                    _ = await RommSyncApi.confirmDownload(client: client, origin: origin, saveId: serverSave.saveId, deviceId: deviceId)
                    return .ready(saveURL: saveURL, slot: slot, hadExistingSave: true)
                } catch {
                    return .offlineFallback(saveURL: saveURL, slot: slot)
                }
            case .failure(.authExpired):
                return .authExpired
            case .failure:
                return .offlineFallback(saveURL: saveURL, slot: slot)
            }

        case .latest, .slot:
            guard let deviceId = await ensureDeviceRegistered(origin: origin) else {
                return .offlineFallback(saveURL: saveURL, slot: slot)
            }
            return await negotiateSingleRom(
                origin: origin,
                deviceId: deviceId,
                romId: romId,
                romTitle: romTitle,
                coreId: coreId,
                slot: slot,
                saveURL: saveURL
            )
        }
    }

    private func negotiateSingleRom(
        origin: String,
        deviceId: String,
        romId: Int64,
        romTitle: String,
        coreId: String,
        slot: String,
        saveURL: URL
    ) async -> SaveLaunchOutcome {
        let localData = try? Data(contentsOf: saveURL)
        let localMd5 = localData.map(HashUtils.md5Hex)
        let replica = storage.saveReplica(romId: romId, slot: slot)

        var clientSaves: [ClientSaveState] = []
        if let localData, let localMd5 {
            let mtime = (try? FileManager.default.attributesOfItem(atPath: saveURL.path)[.modificationDate] as? Date) ?? Date()
            clientSaves.append(ClientSaveState(
                romId: romId,
                fileName: replica?.fileName ?? saveURL.lastPathComponent,
                slot: slot,
                emulator: coreId,
                contentHash: localMd5,
                updatedAt: mtime,
                fileSizeBytes: Int64(localData.count)
            ))
        }

        switch await RommSyncApi.negotiateSync(client: client, origin: origin, deviceId: deviceId, saves: clientSaves) {
        case .success(let negotiation):
            let relevantOps = negotiation.operations.filter { $0.romId == romId && ($0.slot == nil || $0.slot == slot) }
            var completed = 0
            var failed = 0

            for op in relevantOps {
                switch op.action {
                case .conflict:
                    let localDate = (try? FileManager.default.attributesOfItem(atPath: saveURL.path)[.modificationDate] as? Date) ?? Date()
                    return .conflict(SaveConflictInfo(
                        romId: romId,
                        romTitle: romTitle,
                        slot: slot,
                        localUpdatedAt: localDate,
                        localSizeBytes: Int64(localData?.count ?? 0),
                        localMd5: localMd5 ?? "",
                        serverSaveId: op.saveId,
                        serverUpdatedAt: op.serverUpdatedAt,
                        serverContentHash: op.serverContentHash,
                        reason: op.reason
                    ))

                case .download:
                    if let saveId = op.saveId {
                        switch await RommSyncApi.downloadSaveContent(client: client, origin: origin, saveId: saveId, deviceId: deviceId, sessionId: negotiation.sessionId) {
                        case .success(let bytes):
                            try? AtomicFileStore.writeAtomically(bytes, to: saveURL)
                            let md5 = HashUtils.md5Hex(bytes)
                            try? storage.upsertSaveReplica(SaveReplicaRecord(
                                romId: romId,
                                slot: slot,
                                coreId: coreId,
                                localPath: saveURL.path,
                                fileName: op.fileName.isEmpty ? saveURL.lastPathComponent : op.fileName,
                                contentMd5: md5,
                                fileSizeBytes: Int64(bytes.count),
                                updatedAtMillis: Int64((op.serverUpdatedAt ?? Date()).timeIntervalSince1970 * 1000),
                                serverSaveId: saveId,
                                serverContentHash: op.serverContentHash ?? md5,
                                syncStatus: .synced
                            ))
                            _ = await RommSyncApi.confirmDownload(client: client, origin: origin, saveId: saveId, deviceId: deviceId)
                            completed += 1
                        case .failure:
                            failed += 1
                        }
                    }

                case .upload:
                    if let localData, let localMd5 {
                        let res = await RommSyncApi.uploadSave(
                            client: client,
                            origin: origin,
                            request: SaveUploadRequest(
                                romId: romId,
                                slot: slot,
                                emulator: coreId,
                                deviceId: deviceId,
                                sessionId: negotiation.sessionId,
                                overwrite: false,
                                fileName: replica?.fileName ?? "\(romId)_\(slot).srm",
                                bytes: localData,
                                autocleanup: slot == SaveSlotConstants.autosave,
                                contentHash: localMd5
                            )
                        )
                        if case .success(let saved) = res {
                            try? storage.upsertSaveReplica(SaveReplicaRecord(
                                romId: romId,
                                slot: slot,
                                coreId: coreId,
                                localPath: saveURL.path,
                                fileName: saved.fileName,
                                contentMd5: localMd5,
                                fileSizeBytes: Int64(localData.count),
                                updatedAtMillis: Int64(Date().timeIntervalSince1970 * 1000),
                                serverSaveId: saved.saveId,
                                serverContentHash: saved.contentHash ?? localMd5,
                                syncStatus: .synced
                            ))
                            completed += 1
                        } else {
                            failed += 1
                        }
                    }

                case .noOp, .delete:
                    completed += 1
                }
            }

            if negotiation.sessionId > 0 {
                _ = await RommSyncApi.completeSyncSession(client: client, origin: origin, sessionId: negotiation.sessionId, completed: completed, failed: failed)
            }
            return .ready(saveURL: saveURL, slot: slot, hadExistingSave: FileManager.default.fileExists(atPath: saveURL.path))

        case .failure(.authExpired):
            return .authExpired
        case .failure:
            // Fallback for older RomM servers (< 5.0) without /api/sync/negotiate: fetch latest save if local missing.
            if localData == nil, case .success(let saves) = await RommSyncApi.listSaves(client: client, origin: origin, romId: romId),
               let newest = saves.sorted(by: { ($0.updatedAt ?? .distantPast) > ($1.updatedAt ?? .distantPast) }).first,
               case .success(let bytes) = await RommSyncApi.downloadSaveContent(client: client, origin: origin, saveId: newest.saveId, deviceId: deviceId) {
                try? AtomicFileStore.writeAtomically(bytes, to: saveURL)
                return .ready(saveURL: saveURL, slot: slot, hadExistingSave: true)
            }
            return .offlineFallback(saveURL: saveURL, slot: slot)
        }
    }

    public func resolveConflict(
        origin: String,
        conflict: SaveConflictInfo,
        coreId: String,
        choice: ConflictResolutionChoice
    ) async -> SaveLaunchOutcome {
        let saveURL = storage.paths.savePath(romId: conflict.romId, slot: conflict.slot)
        guard let deviceId = await ensureDeviceRegistered(origin: origin) else {
            return .offlineFallback(saveURL: saveURL, slot: conflict.slot)
        }

        switch choice {
        case .keepLocal:
            // Best-effort backup of server save into quarantine before overwriting.
            if let serverId = conflict.serverSaveId,
               case .success(let backupBytes) = await RommSyncApi.downloadSaveContent(client: client, origin: origin, saveId: serverId, deviceId: deviceId, optimistic: false) {
                let qUrl = storage.paths.quarantineDirectory.appendingPathComponent("rom_\(conflict.romId)_server_backup_\(Int(Date().timeIntervalSince1970)).srm")
                try? AtomicFileStore.writeAtomically(backupBytes, to: qUrl)
            }
            if let localBytes = try? Data(contentsOf: saveURL) {
                let md5 = HashUtils.md5Hex(localBytes)
                _ = await RommSyncApi.uploadSave(
                    client: client,
                    origin: origin,
                    request: SaveUploadRequest(
                        romId: conflict.romId,
                        slot: conflict.slot,
                        emulator: coreId,
                        deviceId: deviceId,
                        overwrite: true,
                        fileName: "\(conflict.romId)_\(conflict.slot).srm",
                        bytes: localBytes,
                        autocleanup: conflict.slot == SaveSlotConstants.autosave,
                        contentHash: md5
                    )
                )
            }
            return .ready(saveURL: saveURL, slot: conflict.slot, hadExistingSave: true)

        case .keepServer:
            if FileManager.default.fileExists(atPath: saveURL.path) {
                quarantineFile(at: saveURL, romId: conflict.romId, reason: "conflict_local_backup")
            }
            if let serverId = conflict.serverSaveId,
               case .success(let bytes) = await RommSyncApi.downloadSaveContent(client: client, origin: origin, saveId: serverId, deviceId: deviceId) {
                try? AtomicFileStore.writeAtomically(bytes, to: saveURL)
                _ = await RommSyncApi.confirmDownload(client: client, origin: origin, saveId: serverId, deviceId: deviceId)
                return .ready(saveURL: saveURL, slot: conflict.slot, hadExistingSave: true)
            }
            return .offlineFallback(saveURL: saveURL, slot: conflict.slot)
        }
    }

    /// Reports a minimal 1-second play session at launch (matching Android `GameLaunchRecorder`)
    /// so `rom_user.last_played` advances and the game appears in Continue Playing immediately.
    public func recordLaunch(origin: String, romId: Int64, slot: String) async {
        let now = Date()
        await recordPlaySession(
            origin: origin,
            romId: romId,
            slot: slot,
            startedAt: now.addingTimeInterval(-1),
            endedAt: now
        )
    }

    public func recordPlaySession(
        origin: String,
        romId: Int64,
        slot: String,
        startedAt: Date,
        endedAt: Date
    ) async {
        let deviceId = await ensureDeviceRegistered(origin: origin)
        let durationMs = max(1000, Int64(endedAt.timeIntervalSince(startedAt) * 1000))
        _ = await RommSyncApi.ingestPlaySessions(
            client: client,
            origin: origin,
            deviceId: deviceId,
            sessions: [PlaySessionEntry(romId: romId, saveSlot: slot, startTime: startedAt, endTime: endedAt, durationMs: durationMs)]
        )
    }

    /// Records a post-session SRAM save locally, attempts immediate upload with MD5 deduplication,
    /// and enqueues a durable pending operation if offline or transient error occurs.
    public func syncAfterSession(
        origin: String,
        romId: Int64,
        coreId: String,
        slot: String,
        saveURL: URL,
        startedAt: Date,
        endedAt: Date
    ) async {
        // Best-effort play session ingestion so "Continue Playing" updates immediately.
        let deviceId = await ensureDeviceRegistered(origin: origin)
        let durationMs = max(1000, Int64(endedAt.timeIntervalSince(startedAt) * 1000))
        _ = await RommSyncApi.ingestPlaySessions(
            client: client,
            origin: origin,
            deviceId: deviceId,
            sessions: [PlaySessionEntry(romId: romId, saveSlot: slot, startTime: startedAt, endTime: endedAt, durationMs: durationMs)]
        )

        guard let bytes = try? Data(contentsOf: saveURL), !bytes.isEmpty else { return }
        let md5 = HashUtils.md5Hex(bytes)

        // Skip redundant upload if identical to last synced MD5.
        if let existing = storage.saveReplica(romId: romId, slot: slot),
           existing.syncStatus == .synced,
           existing.serverContentHash == md5 {
            return
        }

        let fileName = "\(romId)_\(slot).srm"
        let dirtyReplica = SaveReplicaRecord(
            romId: romId,
            slot: slot,
            coreId: coreId,
            localPath: saveURL.path,
            fileName: fileName,
            contentMd5: md5,
            fileSizeBytes: Int64(bytes.count),
            updatedAtMillis: Int64(endedAt.timeIntervalSince1970 * 1000),
            serverSaveId: storage.saveReplica(romId: romId, slot: slot)?.serverSaveId,
            serverContentHash: storage.saveReplica(romId: romId, slot: slot)?.serverContentHash,
            syncStatus: .dirtyLocal
        )
        try? storage.upsertSaveReplica(dirtyReplica)

        if let deviceId {
            let result = await RommSyncApi.uploadSave(
                client: client,
                origin: origin,
                request: SaveUploadRequest(
                    romId: romId,
                    slot: slot,
                    emulator: coreId,
                    deviceId: deviceId,
                    overwrite: true,
                    fileName: fileName,
                    bytes: bytes,
                    autocleanup: slot == SaveSlotConstants.autosave,
                    contentHash: md5
                )
            )
            if case .success(let saved) = result {
                try? storage.upsertSaveReplica(SaveReplicaRecord(
                    romId: romId,
                    slot: slot,
                    coreId: coreId,
                    localPath: saveURL.path,
                    fileName: saved.fileName,
                    contentMd5: md5,
                    fileSizeBytes: Int64(bytes.count),
                    updatedAtMillis: Int64(endedAt.timeIntervalSince1970 * 1000),
                    serverSaveId: saved.saveId,
                    serverContentHash: saved.contentHash ?? md5,
                    syncStatus: .synced
                ))
                return
            }
        }

        // Enqueue durable retryable operation for next drain.
        _ = try? storage.enqueuePendingOperation(
            type: .uploadSave,
            romId: romId,
            slot: slot,
            localPath: saveURL.path,
            fileName: fileName,
            coreId: coreId
        )
    }

    /// Drains any pending save uploads queued while offline.
    public func drainPendingUploads(origin: String) async {
        let ops = storage.pendingOperations()
        guard !ops.isEmpty, let deviceId = await ensureDeviceRegistered(origin: origin) else { return }

        for op in ops where op.type == .uploadSave {
            guard let bytes = try? Data(contentsOf: URL(fileURLWithPath: op.localPath)), !bytes.isEmpty else {
                storage.markPendingOperation(id: op.id, status: .completed)
                continue
            }
            let md5 = HashUtils.md5Hex(bytes)
            let res = await RommSyncApi.uploadSave(
                client: client,
                origin: origin,
                request: SaveUploadRequest(
                    romId: op.romId,
                    slot: op.slot,
                    emulator: op.coreId,
                    deviceId: deviceId,
                    overwrite: true,
                    fileName: op.fileName,
                    bytes: bytes,
                    autocleanup: op.slot == SaveSlotConstants.autosave,
                    contentHash: md5
                )
            )
            switch res {
            case .success(let saved):
                storage.markPendingOperation(id: op.id, status: .completed)
                try? storage.upsertSaveReplica(SaveReplicaRecord(
                    romId: op.romId,
                    slot: op.slot,
                    coreId: op.coreId,
                    localPath: op.localPath,
                    fileName: saved.fileName,
                    contentMd5: md5,
                    fileSizeBytes: Int64(bytes.count),
                    updatedAtMillis: Int64(Date().timeIntervalSince1970 * 1000),
                    serverSaveId: saved.saveId,
                    serverContentHash: saved.contentHash ?? md5,
                    syncStatus: .synced
                ))
            case .conflict:
                storage.markPendingOperation(id: op.id, status: .failed, incrementAttempt: true, error: "Server conflict (409)")
            case .failure(let err):
                storage.markPendingOperation(id: op.id, status: .failed, incrementAttempt: true, error: "\(err)")
            }
        }
    }

    public func quarantinedFiles() -> [URL] {
        (try? FileManager.default.contentsOfDirectory(
            at: storage.paths.quarantineDirectory,
            includingPropertiesForKeys: [.fileSizeKey, .contentModificationDateKey],
            options: [.skipsHiddenFiles]
        ))?.sorted { $0.lastPathComponent > $1.lastPathComponent } ?? []
    }

    public func deleteQuarantinedFile(_ url: URL) {
        try? FileManager.default.removeItem(at: url)
    }

    private func quarantineFile(at source: URL, romId: Int64, reason: String) {
        let ts = Int(Date().timeIntervalSince1970)
        let dest = storage.paths.quarantineDirectory.appendingPathComponent("rom_\(romId)_\(reason)_\(ts).srm")
        try? FileManager.default.copyItem(at: source, to: dest)
    }
}
