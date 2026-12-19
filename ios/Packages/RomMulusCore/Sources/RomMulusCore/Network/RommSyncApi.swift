import Foundation

public struct DeviceRegisterRequest: Encodable, Sendable {
    public let name: String?
    public let platform: String?
    public let client: String?
    public let client_version: String?
    public let client_device_identifier: String?
    public let allow_existing: Bool
    public let allow_duplicate: Bool

    public init(
        name: String? = nil,
        platform: String? = "ios",
        client: String? = "rommulus-ios",
        clientVersion: String? = "0.5.1",
        clientDeviceIdentifier: String? = nil,
        allowExisting: Bool = true,
        allowDuplicate: Bool = false
    ) {
        self.name = name
        self.platform = platform
        self.client = client
        self.client_version = clientVersion
        self.client_device_identifier = clientDeviceIdentifier
        self.allow_existing = allowExisting
        self.allow_duplicate = allowDuplicate
    }
}

public struct DeviceRegisterInfo: Equatable, Sendable {
    public let deviceId: String
    public let name: String?
    public let createdAt: Date?
    public let alreadyExisted: Bool
}

public struct ClientTokenInfo: Equatable, Sendable {
    public let token: String
    public let expiresAtEpochSeconds: Int64?
    public let id: Int64
}

public struct ClientTokenSummary: Identifiable, Equatable, Sendable {
    public let id: Int64
    public let name: String
    public let createdAtEpochSeconds: Int64?
}

public enum ClientTokenAcquireResult: Equatable, Sendable {
    case success(ClientTokenInfo)
    case tokenLimitReached(String?)
    case failure(RommApiError)
}

public struct SaveUploadRequest: Sendable {
    public let romId: Int64
    public let slot: String?
    public let emulator: String?
    public let deviceId: String
    public let sessionId: Int64?
    public let overwrite: Bool
    public let fileName: String
    public let bytes: Data
    public let autocleanup: Bool
    public let autocleanupLimit: Int
    public let contentHash: String?

    public init(
        romId: Int64,
        slot: String?,
        emulator: String?,
        deviceId: String,
        sessionId: Int64? = nil,
        overwrite: Bool = false,
        fileName: String,
        bytes: Data,
        autocleanup: Bool = false,
        autocleanupLimit: Int = 10,
        contentHash: String? = nil
    ) {
        self.romId = romId
        self.slot = slot
        self.emulator = emulator
        self.deviceId = deviceId
        self.sessionId = sessionId
        self.overwrite = overwrite
        self.fileName = fileName
        self.bytes = bytes
        self.autocleanup = autocleanup
        self.autocleanupLimit = autocleanupLimit
        self.contentHash = contentHash
    }
}

public enum SaveUploadResult: Equatable, Sendable {
    case success(ServerSaveInfo)
    case conflict(Int)
    case failure(RommApiError)
}

/// RomM device registration, client tokens, negotiated save sync, play sessions, and save CRUD (`RommSyncApi.kt` parity).
public enum RommSyncApi {

    // MARK: - Wire DTOs

    private struct DeviceCreateResponse: Decodable {
        let device_id: String?
        let name: String?
        let created_at: String?
    }

    private struct ClientTokenPayload: Encodable {
        let name: String
        let scopes: [String]
    }

    private struct ClientTokenResponse: Decodable {
        let id: Int64?
        let raw_token: String?
        let expires_at: String?
    }

    private struct ClientTokenEntry: Decodable {
        let id: Int64?
        let name: String?
        let created_at: String?
    }

    private struct ClientSaveStatePayload: Encodable {
        let rom_id: Int64
        let file_name: String
        let slot: String?
        let emulator: String?
        let content_hash: String?
        let updated_at: String
        let file_size_bytes: Int64
    }

    private struct SyncNegotiatePayload: Encodable {
        let device_id: String
        let saves: [ClientSaveStatePayload]
    }

    private struct SyncOperationPayload: Decodable {
        let action: String?
        let rom_id: Int64?
        let save_id: Int64?
        let file_name: String?
        let slot: String?
        let emulator: String?
        let reason: String?
        let server_updated_at: String?
        let server_content_hash: String?
    }

    private struct SyncNegotiateResponse: Decodable {
        let session_id: Int64?
        let operations: [SyncOperationPayload]?
    }

    private struct SyncCompletePayload: Encodable {
        let operations_completed: Int
        let operations_failed: Int
    }

    private struct SyncCompleteResponse: Decodable {
        struct Session: Decodable { let status: String? }
        let session: Session?
    }

    private struct PlaySessionEntryPayload: Encodable {
        let rom_id: Int64
        let save_slot: String?
        let start_time: String
        let end_time: String
        let duration_ms: Int64
    }

    private struct PlaySessionIngestPayload: Encodable {
        let device_id: String?
        let sessions: [PlaySessionEntryPayload]
    }

    private struct PlaySessionIngestResponse: Decodable {
        let created_count: Int?
        let skipped_count: Int?
    }

    private struct SaveSchemaPayload: Decodable {
        let id: Int64?
        let rom_id: Int64?
        let file_name: String?
        let slot: String?
        let emulator: String?
        let content_hash: String?
        let updated_at: String?
        let file_size_bytes: Int64?
        let is_favorite: Bool?
        let labels: [String]?
        let origin_device_id: String?
    }

    private struct SlotSummaryPayload: Decodable {
        let slot: String?
        let count: Int?
        let latest: SaveSchemaPayload?
    }

    private struct SaveSummaryPayload: Decodable {
        let total_count: Int?
        let slots: [SlotSummaryPayload]?
    }

    // MARK: - Pure Parsers

    public static func parseSaveSchema(_ data: Data) -> ServerSaveInfo? {
        guard let raw = try? JSONDecoder().decode(SaveSchemaPayload.self, from: data),
              let id = raw.id, id > 0 else { return nil }
        return mapSave(raw)
    }

    public static func parseSaveSchemaList(_ data: Data) -> [ServerSaveInfo]? {
        guard let list = try? JSONDecoder().decode([SaveSchemaPayload].self, from: data) else { return nil }
        return list.compactMap { ($0.id ?? 0) > 0 ? mapSave($0) : nil }
    }

    public static func parseSaveSummary(_ data: Data) -> SaveSummaryInfo? {
        guard let raw = try? JSONDecoder().decode(SaveSummaryPayload.self, from: data) else { return nil }
        let slots = (raw.slots ?? []).map { s in
            SaveSlotSummary(
                slot: s.slot,
                count: s.count ?? 0,
                latest: s.latest.flatMap { ($0.id ?? 0) > 0 ? mapSave($0) : nil }
            )
        }
        return SaveSummaryInfo(totalCount: raw.total_count ?? 0, slots: slots)
    }

    public static func parseSyncNegotiate(_ data: Data) -> SyncNegotiateInfo? {
        guard let raw = try? JSONDecoder().decode(SyncNegotiateResponse.self, from: data) else { return nil }
        let ops: [SyncOperation] = (raw.operations ?? []).compactMap { op in
            guard let actionStr = op.action, let action = SyncAction(rawValue: actionStr) else { return nil }
            return SyncOperation(
                action: action,
                romId: op.rom_id ?? 0,
                saveId: op.save_id,
                fileName: op.file_name ?? "",
                slot: op.slot,
                emulator: op.emulator,
                reason: op.reason ?? "",
                serverUpdatedAt: RommHttpClient.parseISO8601Date(op.server_updated_at),
                serverContentHash: op.server_content_hash
            )
        }
        return SyncNegotiateInfo(sessionId: raw.session_id ?? 0, operations: ops)
    }

    private static func mapSave(_ raw: SaveSchemaPayload) -> ServerSaveInfo {
        ServerSaveInfo(
            saveId: raw.id ?? 0,
            romId: raw.rom_id ?? 0,
            fileName: raw.file_name ?? "",
            slot: raw.slot,
            emulator: raw.emulator,
            contentHash: raw.content_hash,
            updatedAt: RommHttpClient.parseISO8601Date(raw.updated_at),
            fileSizeBytes: raw.file_size_bytes ?? 0,
            isFavorite: raw.is_favorite ?? false,
            labels: raw.labels ?? [],
            originDeviceId: raw.origin_device_id
        )
    }

    // MARK: - Device & Token Endpoints

    public static func registerDevice(
        client: RommHttpClient,
        origin: String,
        request: DeviceRegisterRequest
    ) async -> Result<DeviceRegisterInfo, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "devices"),
              let body = try? JSONEncoder().encode(request) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(DeviceCreateResponse.self, from: data),
                  let deviceId = parsed.device_id, !deviceId.isEmpty else {
                return .failure(.parseError)
            }
            return .success(DeviceRegisterInfo(
                deviceId: deviceId,
                name: parsed.name,
                createdAt: RommHttpClient.parseISO8601Date(parsed.created_at),
                alreadyExisted: http.statusCode == 200
            ))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchDevice(client: RommHttpClient, origin: String, deviceId: String) async -> Result<Void, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "devices/\(deviceId)") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            return .success(())
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func acquireClientToken(
        client: RommHttpClient,
        origin: String,
        scopes: [String],
        name: String = "rommulus-ios"
    ) async -> ClientTokenAcquireResult {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "client-tokens"),
              let body = try? JSONEncoder().encode(ClientTokenPayload(name: name, scopes: scopes)) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeBearer: false, includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if http.statusCode == 400 {
                let detail = RommHttpClient.extractDetailMessage(from: data)
                if detail?.localizedCaseInsensitiveContains("tokens per user") == true {
                    return .tokenLimitReached(detail)
                }
            }
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(ClientTokenResponse.self, from: data),
                  let rawToken = parsed.raw_token, !rawToken.isEmpty else {
                return .failure(.parseError)
            }
            let expiresSec = RommHttpClient.parseISO8601Date(parsed.expires_at).map { Int64($0.timeIntervalSince1970) }
            return .success(ClientTokenInfo(token: rawToken, expiresAtEpochSeconds: expiresSec, id: parsed.id ?? 0))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func listClientTokens(client: RommHttpClient, origin: String) async -> Result<[ClientTokenSummary], RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "client-tokens") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let entries = try? JSONDecoder().decode([ClientTokenEntry].self, from: data) else {
                return .failure(.parseError)
            }
            return .success(entries.map {
                ClientTokenSummary(
                    id: $0.id ?? 0,
                    name: $0.name ?? "",
                    createdAtEpochSeconds: RommHttpClient.parseISO8601Date($0.created_at).map { Int64($0.timeIntervalSince1970) }
                )
            })
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    @discardableResult
    public static func revokeClientToken(client: RommHttpClient, origin: String, tokenId: Int64) async -> Bool {
        guard tokenId > 0, let url = RommServerAddress.apiURL(origin: origin, path: "client-tokens/\(tokenId)") else { return false }
        let req = client.prepareRequest(url: url, method: "DELETE", includeCsrf: true)
        do {
            let (_, http) = try await client.execute(req)
            return (200...299).contains(http.statusCode)
        } catch {
            return false
        }
    }

    // MARK: - Sync & Play Sessions

    public static func negotiateSync(
        client: RommHttpClient,
        origin: String,
        deviceId: String,
        saves: [ClientSaveState]
    ) async -> Result<SyncNegotiateInfo, RommApiError> {
        let payload = SyncNegotiatePayload(
            device_id: deviceId,
            saves: saves.map {
                ClientSaveStatePayload(
                    rom_id: $0.romId,
                    file_name: $0.fileName,
                    slot: $0.slot,
                    emulator: $0.emulator,
                    content_hash: $0.contentHash,
                    updated_at: RommHttpClient.formatISO8601Date($0.updatedAt),
                    file_size_bytes: $0.fileSizeBytes
                )
            }
        )
        guard let url = RommServerAddress.apiURL(origin: origin, path: "sync/negotiate"),
              let body = try? JSONEncoder().encode(payload) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let info = parseSyncNegotiate(data) else { return .failure(.parseError) }
            return .success(info)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func completeSyncSession(
        client: RommHttpClient,
        origin: String,
        sessionId: Int64,
        completed: Int,
        failed: Int
    ) async -> Result<String, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "sync/sessions/\(sessionId)/complete"),
              let body = try? JSONEncoder().encode(SyncCompletePayload(operations_completed: completed, operations_failed: failed)) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            let status = (try? JSONDecoder().decode(SyncCompleteResponse.self, from: data))?.session?.status ?? "completed"
            return .success(status)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func ingestPlaySessions(
        client: RommHttpClient,
        origin: String,
        deviceId: String?,
        sessions: [PlaySessionEntry]
    ) async -> Result<(created: Int, skipped: Int), RommApiError> {
        let payload = PlaySessionIngestPayload(
            device_id: deviceId,
            sessions: sessions.map {
                PlaySessionEntryPayload(
                    rom_id: $0.romId,
                    save_slot: $0.saveSlot,
                    start_time: RommHttpClient.formatISO8601Date($0.startTime),
                    end_time: RommHttpClient.formatISO8601Date($0.endTime),
                    duration_ms: $0.durationMs
                )
            }
        )
        guard let url = RommServerAddress.apiURL(origin: origin, path: "play-sessions"),
              let body = try? JSONEncoder().encode(payload) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(PlaySessionIngestResponse.self, from: data) else {
                return .failure(.parseError)
            }
            return .success((parsed.created_count ?? 0, parsed.skipped_count ?? 0))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    // MARK: - Save Endpoints

    public static func uploadSave(
        client: RommHttpClient,
        origin: String,
        request: SaveUploadRequest
    ) async -> SaveUploadResult {
        var query: [URLQueryItem] = [
            URLQueryItem(name: "rom_id", value: String(request.romId)),
            URLQueryItem(name: "device_id", value: request.deviceId),
            URLQueryItem(name: "overwrite", value: request.overwrite ? "true" : "false"),
        ]
        if let emu = request.emulator { query.append(URLQueryItem(name: "emulator", value: emu)) }
        if let slot = request.slot { query.append(URLQueryItem(name: "slot", value: slot)) }
        if let hash = request.contentHash, !hash.isEmpty { query.append(URLQueryItem(name: "content_hash", value: hash)) }
        if let sid = request.sessionId { query.append(URLQueryItem(name: "session_id", value: String(sid))) }
        if request.autocleanup {
            query.append(URLQueryItem(name: "autocleanup", value: "true"))
            query.append(URLQueryItem(name: "autocleanup_limit", value: String(request.autocleanupLimit)))
        }
        guard let url = RommServerAddress.apiURL(origin: origin, path: "saves", queryItems: query) else {
            return .failure(.originNotConfigured)
        }

        let boundary = "RomMulusSave-\(UUID().uuidString)"
        var body = Data()
        body.append("--\(boundary)\r\n".data(using: .utf8)!)
        body.append("Content-Disposition: form-data; name=\"saveFile\"; filename=\"\(request.fileName)\"\r\n".data(using: .utf8)!)
        body.append("Content-Type: application/octet-stream\r\n\r\n".data(using: .utf8)!)
        body.append(request.bytes)
        body.append("\r\n--\(boundary)--\r\n".data(using: .utf8)!)

        let req = client.prepareRequest(
            url: url,
            method: "POST",
            body: body,
            contentType: "multipart/form-data; boundary=\(boundary)",
            includeCsrf: true
        )
        do {
            let (data, http) = try await client.execute(req)
            if http.statusCode == 409 { return .conflict(409) }
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let save = parseSaveSchema(data) else { return .failure(.parseError) }
            return .success(save)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func downloadSaveContent(
        client: RommHttpClient,
        origin: String,
        saveId: Int64,
        deviceId: String,
        sessionId: Int64? = nil,
        optimistic: Bool = true
    ) async -> Result<Data, RommApiError> {
        var query = [URLQueryItem(name: "device_id", value: deviceId)]
        if !optimistic {
            query.append(URLQueryItem(name: "optimistic", value: "false"))
        } else if let sid = sessionId {
            query.append(URLQueryItem(name: "session_id", value: String(sid)))
        }
        guard let url = RommServerAddress.apiURL(origin: origin, path: "saves/\(saveId)/content", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            return .success(data)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func listSaves(
        client: RommHttpClient,
        origin: String,
        romId: Int64,
        deviceId: String? = nil,
        slot: String? = nil
    ) async -> Result<[ServerSaveInfo], RommApiError> {
        var query = [URLQueryItem(name: "rom_id", value: String(romId))]
        if let deviceId { query.append(URLQueryItem(name: "device_id", value: deviceId)) }
        if let slot { query.append(URLQueryItem(name: "slot", value: slot)) }
        guard let url = RommServerAddress.apiURL(origin: origin, path: "saves", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let saves = parseSaveSchemaList(data) else { return .failure(.parseError) }
            return .success(saves)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchSaveSummary(
        client: RommHttpClient,
        origin: String,
        romId: Int64
    ) async -> Result<SaveSummaryInfo, RommApiError> {
        guard let url = RommServerAddress.apiURL(
            origin: origin,
            path: "saves/summary",
            queryItems: [URLQueryItem(name: "rom_id", value: String(romId))]
        ) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let summary = parseSaveSummary(data) else { return .failure(.parseError) }
            return .success(summary)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    @discardableResult
    public static func setSaveFavorite(
        client: RommHttpClient,
        origin: String,
        saveId: Int64,
        isFavorite: Bool
    ) async -> Bool {
        guard saveId > 0,
              let url = RommServerAddress.apiURL(origin: origin, path: "saves/\(saveId)/favorite"),
              let body = try? JSONSerialization.data(withJSONObject: ["is_favorite": isFavorite]) else { return false }
        let req = client.prepareRequest(url: url, method: "PUT", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (_, http) = try await client.execute(req)
            return (200...299).contains(http.statusCode)
        } catch {
            return false
        }
    }

    public static func confirmDownload(
        client: RommHttpClient,
        origin: String,
        saveId: Int64,
        deviceId: String
    ) async -> Result<Void, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "saves/\(saveId)/downloaded"),
              let body = try? JSONSerialization.data(withJSONObject: ["device_id": deviceId]) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            return .success(())
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }
}
