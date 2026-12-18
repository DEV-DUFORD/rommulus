import Foundation

public enum StreamingClaimResult: Equatable, Sendable {
    case claimed(StreamingSessionClaim)
    case containerBusy(message: String, romName: String?)
    case memoryCardImportRequired(outcome: String?, summary: String?, reason: String?)
    case forbidden(String?)
    case failure(RommApiError)
}

public enum StreamingControlResult: Equatable, Sendable {
    case success(status: String, slot: Int?)
    case failure(RommApiError)
}

/// RomM 5.1+ / 5.4+ Remote Container Streaming REST API client (`/api/streaming/...`).
public enum RommStreamingApi {

    // MARK: - Wire DTOs

    private struct SlotCapabilitiesPayload: Decodable {
        let max_slots: Int?
        let has_autosave: Bool?
        let autosave_slot: Int?
        let has_memory_card: Bool?
        let supports_disc_swap: Bool?
        let has_manual_disc_swap: Bool?
    }

    private struct ContainerPayload: Decodable {
        let platform: String?
        let host: String?
        let label: String?
        let emulator: String?
        let capabilities: SlotCapabilitiesPayload?
        let supports_memory_cards: Bool?
        let supports_save_picker: Bool?
        let supports_live_states: Bool?
        let import_kinds: [String]?
    }

    private struct ConfigPayload: Decodable {
        let enabled: Bool?
        let containers: [ContainerPayload]?
        let emulator_labels: [String: String]?
    }

    private struct ClaimRequestPayload: Encodable {
        let rom_id: Int64
        let state_id: Int64?
        let save_id: Int64?
        let memory_card_id: Int64?
        let card_import: String?
        let multiplayer: Bool
    }

    private struct ClaimResponsePayload: Decodable {
        let platform: String?
        let container: String?
        let label: String?
        let rom_name: String?
        let claimed_at: String?
    }

    private struct TerminationPayload: Decodable {
        let reason: String?
        let ended_by: String?
    }

    private struct StatusResponsePayload: Decodable {
        let status: String?
        let platform: String?
        let host: String?
        let core: String?
        let core_tier: String?
        let extraction_phase: String?
        let termination: TerminationPayload?
    }

    private struct StatePicksPayload: Decodable {
        let native: [Int64]?
        let pickable: [Int64]?
    }

    private struct ServerStatePayload: Decodable {
        let id: Int64?
        let file_name: String?
        let emulator: String?
        let file_size_bytes: Int64?
        let updated_at: String?
        let is_favorite: Bool?
        let labels: [String]?
        let missing_from_fs: Bool?
    }

    private struct JoinableSessionPayload: Decodable {
        let container: String?
        let label: String?
        let platform: String?
        let rom_id: Int64?
        let rom_name: String?
        let host_username: String?
        let claimed_at: String?
        let platform_display_name: String?
        let path_cover_small: String?
        let path_cover_large: String?
        let url_cover: String?
    }

    private struct JoinableSessionsResponse: Decodable {
        let sessions: [JoinableSessionPayload]?
    }

    private struct JoinedSessionResponse: Decodable {
        let platform: String?
        let host: String?
        let label: String?
        let rom_id: Int64?
        let rom_name: String?
    }

    private struct SaveAndExitResponse: Decodable {
        let status: String?
        let saved: Bool?
        let platform: String?
        let released: Bool?
    }

    private struct SlotControlResponse: Decodable {
        let status: String?
        let slot: Int?
    }

    // MARK: - Helpers

    public static func resolveRoomUrl(origin: String, rawHost: String) -> String? {
        let trimmed = rawHost.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        let resolved: URL?
        if trimmed.lowercased().hasPrefix("http://") || trimmed.lowercased().hasPrefix("https://") {
            resolved = URL(string: trimmed)
        } else if case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) {
            resolved = URL(string: trimmed, relativeTo: valid.url)?.absoluteURL
        } else if let base = URL(string: origin) {
            resolved = URL(string: trimmed, relativeTo: base)?.absoluteURL
        } else {
            resolved = nil
        }
        guard let url = resolved, let scheme = url.scheme?.lowercased(), scheme == "http" || scheme == "https" else {
            return nil
        }
        return url.absoluteString
    }

    public static func parseConfig(_ data: Data) -> StreamingConfig? {
        guard let raw = try? JSONDecoder().decode(ConfigPayload.self, from: data) else { return nil }
        let containers: [StreamingContainerConfig] = (raw.containers ?? []).compactMap { c in
            guard let platform = c.platform, !platform.isEmpty else { return nil }
            let caps = c.capabilities.map {
                StreamingSlotCapabilities(
                    maxSlots: $0.max_slots ?? 0,
                    hasAutosave: $0.has_autosave ?? false,
                    autosaveSlot: $0.autosave_slot ?? 0,
                    hasMemoryCard: $0.has_memory_card ?? false,
                    supportsDiscSwap: $0.supports_disc_swap ?? false,
                    hasManualDiscSwap: $0.has_manual_disc_swap ?? false
                )
            } ?? StreamingSlotCapabilities()
            return StreamingContainerConfig(
                platform: platform,
                host: c.host ?? "",
                label: (c.label?.isEmpty == false ? c.label! : (c.emulator ?? platform.uppercased())),
                emulator: c.emulator,
                capabilities: caps,
                supportsMemoryCards: c.supports_memory_cards ?? false,
                supportsSavePicker: c.supports_save_picker ?? false,
                supportsLiveStates: c.supports_live_states ?? false,
                importKinds: c.import_kinds ?? []
            )
        }
        return StreamingConfig(
            enabled: raw.enabled ?? false,
            containers: containers,
            emulatorLabels: raw.emulator_labels ?? [:]
        )
    }

    public static func parseStatus(_ data: Data) -> StreamingSessionStatus? {
        guard let raw = try? JSONDecoder().decode(StatusResponsePayload.self, from: data) else { return nil }
        return StreamingSessionStatus(
            status: raw.status ?? "",
            platform: raw.platform,
            host: raw.host,
            core: raw.core,
            coreTier: raw.core_tier,
            extractionPhase: raw.extraction_phase,
            terminationReason: raw.termination?.reason,
            endedBy: raw.termination?.ended_by
        )
    }

    // MARK: - Network Calls

    public static func fetchConfig(client: RommHttpClient, origin: String) async -> Result<StreamingConfig, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/config") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if http.statusCode == 404 {
                return .success(StreamingConfig(enabled: false))
            }
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let config = parseConfig(data) else { return .failure(.parseError) }
            return .success(config)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchStates(client: RommHttpClient, origin: String, romId: Int64) async -> Result<StreamingStatePicks, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/states/\(romId)") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(StatePicksPayload.self, from: data) else {
                return .failure(.parseError)
            }
            return .success(StreamingStatePicks(
                nativeStateIds: parsed.native ?? [],
                pickableStateIds: parsed.pickable ?? []
            ))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func listPickableStates(client: RommHttpClient, origin: String, romId: Int64) async -> Result<[RommStreamStateInfo], RommApiError> {
        let picks: StreamingStatePicks
        switch await fetchStates(client: client, origin: origin, romId: romId) {
        case .success(let p): picks = p
        case .failure(.notFound): return .success([])
        case .failure(let err): return .failure(err)
        }
        let pickableSet = Set(picks.nativeStateIds + picks.pickableStateIds)
        guard !pickableSet.isEmpty else { return .success([]) }

        guard let url = RommServerAddress.apiURL(
            origin: origin,
            path: "states",
            queryItems: [URLQueryItem(name: "rom_id", value: String(romId))]
        ) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let rawList = try? JSONDecoder().decode([ServerStatePayload].self, from: data) else {
                return .failure(.parseError)
            }
            let nativeSet = Set(picks.nativeStateIds)
            var byId: [Int64: ServerStatePayload] = [:]
            for s in rawList where (s.missing_from_fs != true) {
                if let id = s.id, pickableSet.contains(id) {
                    byId[id] = s
                }
            }
            var seen = Set<Int64>()
            var orderedIds: [Int64] = []
            for id in picks.nativeStateIds + picks.pickableStateIds where seen.insert(id).inserted {
                orderedIds.append(id)
            }
            let results: [RommStreamStateInfo] = orderedIds.compactMap { id in
                guard let s = byId[id] else { return nil }
                return RommStreamStateInfo(
                    stateId: id,
                    fileName: (s.file_name?.isEmpty == false) ? s.file_name! : "state-\(id)",
                    emulator: (s.emulator?.isEmpty == false) ? s.emulator : nil,
                    fileSizeBytes: s.file_size_bytes,
                    updatedAt: RommHttpClient.parseISO8601Date(s.updated_at),
                    isFavorite: s.is_favorite ?? false,
                    labels: s.labels ?? [],
                    isNative: nativeSet.contains(id)
                )
            }
            return .success(results)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func resolveClaimTargets(
        client: RommHttpClient,
        origin: String,
        romId: Int64,
        container: StreamingContainerConfig,
        choice: StreamResumeChoice
    ) async -> (stateId: Int64?, saveId: Int64?) {
        switch choice {
        case .fresh:
            return (nil, nil)
        case .state(let stateId, _):
            return (stateId, nil)
        case .save(let saveId, _):
            return (nil, saveId)
        case .latest:
            guard container.supportsSavePicker else { return (nil, nil) }
            guard case .success(let saves) = await RommSyncApi.listSaves(client: client, origin: origin, romId: romId) else {
                return (nil, nil)
            }
            let sorted = saves.sorted { a, b in
                let ta = a.updatedAt?.timeIntervalSince1970 ?? 0
                let tb = b.updatedAt?.timeIntervalSince1970 ?? 0
                return ta != tb ? ta > tb : a.saveId > b.saveId
            }
            let emu = container.emulator?.lowercased()
            let picked: ServerSaveInfo?
            if emu == "retroarch" && container.importKinds.contains("save") {
                picked = sorted.first {
                    $0.fileName.lowercased().hasSuffix(".srm") ||
                        ($0.emulator?.lowercased() == emu && $0.fileName.lowercased().hasSuffix(".zip"))
                }
            } else if let emu {
                picked = sorted.first {
                    $0.emulator?.lowercased() == emu && $0.fileName.lowercased().hasSuffix(".zip")
                }
            } else {
                picked = sorted.first
            }
            return (nil, picked?.saveId)
        }
    }

    public static func fetchJoinableSessions(
        client: RommHttpClient,
        origin: String,
        romId: Int64? = nil
    ) async -> Result<[JoinableStreamSession], RommApiError> {
        let query = romId.map { [URLQueryItem(name: "rom_id", value: String($0))] } ?? []
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/sessions/joinable", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if http.statusCode == 404 || http.statusCode == 405 {
                return .success([])
            }
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(JoinableSessionsResponse.self, from: data) else {
                return .failure(.parseError)
            }
            let sessions: [JoinableStreamSession] = (parsed.sessions ?? []).compactMap { s in
                guard let platform = s.platform?.trimmingCharacters(in: .whitespacesAndNewlines), !platform.isEmpty else {
                    return nil
                }
                let rawCover = [s.path_cover_large, s.path_cover_small, s.url_cover]
                    .compactMap { $0?.trimmingCharacters(in: .whitespacesAndNewlines) }
                    .first { !$0.isEmpty }
                let cover = rawCover.flatMap { resolveRoomUrl(origin: origin, rawHost: $0) }
                return JoinableStreamSession(
                    container: s.container ?? "",
                    label: s.label,
                    platform: platform,
                    romId: s.rom_id,
                    romName: s.rom_name,
                    hostUsername: s.host_username,
                    claimedAt: s.claimed_at,
                    platformDisplayName: s.platform_display_name,
                    coverUrl: cover
                )
            }
            return .success(sessions)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func joinSession(
        client: RommHttpClient,
        origin: String,
        platform: String,
        container: String? = nil
    ) async -> Result<JoinedStreamSession, RommApiError> {
        let query = container.flatMap { $0.isEmpty ? nil : [URLQueryItem(name: "container", value: $0)] } ?? []
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/sessions/\(platform)/join", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: Data(), includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(JoinedSessionResponse.self, from: data) else {
                return .failure(.parseError)
            }
            return .success(JoinedStreamSession(
                platform: (parsed.platform?.isEmpty == false) ? parsed.platform! : platform,
                host: parsed.host ?? "",
                label: parsed.label ?? "",
                romId: parsed.rom_id,
                romName: parsed.rom_name
            ))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func claimSession(
        client: RommHttpClient,
        origin: String,
        romId: Int64,
        stateId: Int64? = nil,
        saveId: Int64? = nil,
        memoryCardId: Int64? = nil,
        cardImport: String? = nil,
        multiplayer: Bool = false
    ) async -> StreamingClaimResult {
        let payload = ClaimRequestPayload(
            rom_id: romId,
            state_id: stateId,
            save_id: saveId,
            memory_card_id: memoryCardId,
            card_import: cardImport,
            multiplayer: multiplayer
        )
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/sessions"),
              let body = try? JSONEncoder().encode(payload) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            switch http.statusCode {
            case 200...299:
                guard let parsed = try? JSONDecoder().decode(ClaimResponsePayload.self, from: data) else {
                    return .failure(.parseError)
                }
                return .claimed(StreamingSessionClaim(
                    platform: parsed.platform ?? "",
                    container: parsed.container,
                    label: parsed.label,
                    romName: parsed.rom_name,
                    claimedAt: parsed.claimed_at
                ))
            case 401:
                return .failure(.authExpired)
            case 403:
                return .forbidden(RommHttpClient.extractDetailMessage(from: data))
            case 409:
                let obj = (try? JSONSerialization.jsonObject(with: data) as? [String: Any])?["detail"] as? [String: Any]
                let msg = (obj?["message"] as? String) ?? RommHttpClient.extractDetailMessage(from: data) ?? "Streaming container is currently busy"
                return .containerBusy(message: msg, romName: obj?["rom_name"] as? String)
            case 428:
                let obj = (try? JSONSerialization.jsonObject(with: data) as? [String: Any])?["detail"] as? [String: Any]
                return .memoryCardImportRequired(
                    outcome: obj?["outcome"] as? String,
                    summary: obj?["summary"] as? String,
                    reason: obj?["reason"] as? String
                )
            default:
                return .failure(RommHttpClient.classifyResponse(http, body: data) ?? .serverError(httpCode: http.statusCode))
            }
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchStatus(
        client: RommHttpClient,
        origin: String,
        platform: String,
        claimedAt: String? = nil
    ) async -> Result<StreamingSessionStatus, RommApiError> {
        let query = claimedAt.map { [URLQueryItem(name: "claimed_at", value: $0)] } ?? []
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/sessions/\(platform)/status", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let status = parseStatus(data) else { return .failure(.parseError) }
            return .success(status)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func heartbeat(
        client: RommHttpClient,
        origin: String,
        platform: String,
        container: String? = nil,
        claimedAt: String? = nil
    ) async -> Result<StreamingSessionStatus, RommApiError> {
        guard let url = sessionActionURL(origin: origin, platform: platform, action: "heartbeat", container: container, claimedAt: claimedAt) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: Data(), includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let status = parseStatus(data) else { return .failure(.parseError) }
            return .success(status)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func saveState(
        client: RommHttpClient,
        origin: String,
        platform: String,
        slot: Int = 1,
        container: String? = nil,
        claimedAt: String? = nil
    ) async -> StreamingControlResult {
        await slotControl(client: client, origin: origin, platform: platform, action: "save-state", slot: slot, container: container, claimedAt: claimedAt)
    }

    public static func loadState(
        client: RommHttpClient,
        origin: String,
        platform: String,
        slot: Int = 1,
        container: String? = nil,
        claimedAt: String? = nil
    ) async -> StreamingControlResult {
        await slotControl(client: client, origin: origin, platform: platform, action: "load-state", slot: slot, container: container, claimedAt: claimedAt)
    }

    private static func slotControl(
        client: RommHttpClient,
        origin: String,
        platform: String,
        action: String,
        slot: Int,
        container: String?,
        claimedAt: String?
    ) async -> StreamingControlResult {
        guard let url = sessionActionURL(origin: origin, platform: platform, action: action, container: container, claimedAt: claimedAt),
              let body = try? JSONSerialization.data(withJSONObject: ["slot": slot]) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            let parsed = try? JSONDecoder().decode(SlotControlResponse.self, from: data)
            return .success(status: parsed?.status ?? "ok", slot: parsed?.slot ?? slot)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func saveAndExit(
        client: RommHttpClient,
        origin: String,
        platform: String,
        slot: Int = 0,
        wait: Bool = true,
        container: String? = nil,
        claimedAt: String? = nil
    ) async -> Result<StreamingSaveAndExitInfo, RommApiError> {
        guard let url = sessionActionURL(origin: origin, platform: platform, action: "save-and-exit", container: container, claimedAt: claimedAt),
              let body = try? JSONSerialization.data(withJSONObject: ["slot": slot, "wait": wait]) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url, method: "POST", body: body, contentType: "application/json", includeCsrf: true)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let parsed = try? JSONDecoder().decode(SaveAndExitResponse.self, from: data) else {
                return .failure(.parseError)
            }
            return .success(StreamingSaveAndExitInfo(
                status: parsed.status ?? "",
                saved: parsed.saved ?? false,
                platform: parsed.platform,
                released: parsed.released ?? false
            ))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    @discardableResult
    public static func releaseSession(
        client: RommHttpClient,
        origin: String,
        platform: String,
        save: Bool = false,
        reason: String? = nil,
        container: String? = nil,
        claimedAt: String? = nil
    ) async -> Bool {
        var query = [URLQueryItem(name: "save", value: save ? "true" : "false")]
        if let reason { query.append(URLQueryItem(name: "reason", value: reason)) }
        if let container { query.append(URLQueryItem(name: "container", value: container)) }
        if let claimedAt { query.append(URLQueryItem(name: "claimed_at", value: claimedAt)) }
        guard let url = RommServerAddress.apiURL(origin: origin, path: "streaming/sessions/\(platform)", queryItems: query) else {
            return false
        }
        let req = client.prepareRequest(url: url, method: "DELETE", includeCsrf: true)
        do {
            let (_, http) = try await client.execute(req)
            return (200...299).contains(http.statusCode)
        } catch {
            return false
        }
    }

    private static func sessionActionURL(
        origin: String,
        platform: String,
        action: String,
        container: String?,
        claimedAt: String?
    ) -> URL? {
        var query: [URLQueryItem] = []
        if let container, !container.isEmpty { query.append(URLQueryItem(name: "container", value: container)) }
        if let claimedAt, !claimedAt.isEmpty { query.append(URLQueryItem(name: "claimed_at", value: claimedAt)) }
        return RommServerAddress.apiURL(origin: origin, path: "streaming/sessions/\(platform)/\(action)", queryItems: query)
    }
}
