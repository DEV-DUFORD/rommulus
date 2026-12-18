import Foundation

public enum LibraryApi {

    // MARK: - Wire DTOs

    private struct PlatformPayload: Decodable {
        let id: Int64?
        let slug: String?
        let name: String?
        let custom_name: String?
        let display_name: String?
        let rom_count: Int?
        let url_logo: String?
    }

    private struct RomUserPayload: Decodable {
        let last_played: String?
        let now_playing: Bool?
    }

    private struct LibraryRomPayload: Decodable {
        let id: Int64?
        let name: String?
        let fs_name_no_tags: String?
        let platform_display_name: String?
        let platform_slug: String?
        let path_cover_small: String?
        let path_cover_large: String?
        let url_cover: String?
        let rom_user: RomUserPayload?
    }

    private struct RomsPagePayload: Decodable {
        let items: [LibraryRomPayload]?
        let total: Int?
    }

    private struct CollectionPayload: Decodable {
        let id: Int64?
        let name: String?
        let rom_count: Int?
        let rom_ids: [Int64]?
        let is_public: Bool?
        let is_favorite: Bool?
        let is_virtual: Bool?
        let is_smart: Bool?
        let user_id: Int64?
        let owner_username: String?
        let path_cover_large: String?
        let path_covers_large: [String]?
    }

    private struct RomMetadatumPayload: Decodable {
        let genres: [String]?
        let companies: [String]?
        let game_modes: [String]?
        let player_count: String?
        let first_release_date: Int64?
        let average_rating: Double?
    }

    private struct SiblingRomPayload: Decodable {
        let id: Int64?
        let name: String?
        let fs_name_no_ext: String?
        let is_main_sibling: Bool?
    }

    private struct RomVideoMetadataPayload: Decodable {
        let youtube_video_id: String?
        let video_url: String?
        let video_normalized_url: String?
    }

    private struct RomDetailPayload: Decodable {
        let id: Int64?
        let name: String?
        let fs_name_no_tags: String?
        let fs_name_no_ext: String?
        let platform_display_name: String?
        let platform_slug: String?
        let summary: String?
        let path_cover_small: String?
        let path_cover_large: String?
        let url_cover: String?
        let merged_screenshots: [String]?
        let metadatum: RomMetadatumPayload?
        let regions: [String]?
        let languages: [String]?
        let fs_size_bytes: Int64?
        let rom_user: RomUserPayload?
        let sibling_roms: [SiblingRomPayload]?
        let youtube_video_id: String?
        let path_video: String?
        let igdb_metadata: RomVideoMetadataPayload?
        let ss_metadata: RomVideoMetadataPayload?
        let launchbox_metadata: RomVideoMetadataPayload?
    }

    // MARK: - Pure Parsing

    public static func platformIconUrls(origin: String, slug: String) -> [String] {
        let trimmed = slug.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return [] }
        let normalizedOrigin: String
        if case .valid(let valid) = RommServerAddress.parseStructure(origin) {
            normalizedOrigin = valid.origin
        } else {
            normalizedOrigin = origin.hasSuffix("/") ? String(origin.dropLast()) : origin
        }
        guard !normalizedOrigin.isEmpty else { return [] }
        return ["svg", "ico"].map { "\(normalizedOrigin)/assets/platforms/\(trimmed).\($0)" }
    }

    public static func resolveCoverUrl(origin: String, relativePath: String?, absoluteFallback: String?) -> String? {
        if let rel = relativePath?.trimmingCharacters(in: .whitespacesAndNewlines), !rel.isEmpty {
            return RommServerAddress.resolveRelativeURL(origin: origin, relativeOrAbsolute: rel)
        }
        if let abs = absoluteFallback?.trimmingCharacters(in: .whitespacesAndNewlines), !abs.isEmpty {
            return abs
        }
        return nil
    }

    public static func parsePlatformList(_ data: Data, origin: String) -> [PlatformSummary]? {
        guard let list = try? JSONDecoder().decode([PlatformPayload].self, from: data) else { return nil }
        return list.compactMap { item in
            guard let id = item.id, id > 0 else { return nil }
            let slug = item.slug ?? ""
            let icons = platformIconUrls(origin: origin, slug: slug)
            let name = nonEmpty(item.display_name) ?? nonEmpty(item.custom_name) ?? nonEmpty(item.name) ?? slug
            return PlatformSummary(
                id: id,
                displayName: name,
                romCount: item.rom_count ?? 0,
                logoUrl: nonEmpty(item.url_logo),
                iconUrl: icons.first,
                iconUrlCandidates: icons,
                slug: slug
            )
        }
    }

    public static func parseRomsPage(_ data: Data, origin: String) -> RomPage? {
        guard let page = try? JSONDecoder().decode(RomsPagePayload.self, from: data) else { return nil }
        let roms = (page.items ?? []).compactMap { item -> LibraryRom? in
            guard let id = item.id, id > 0 else { return nil }
            let title = nonEmpty(item.name) ?? nonEmpty(item.fs_name_no_tags) ?? "ROM #\(id)"
            return LibraryRom(
                id: id,
                title: title,
                platformDisplayName: item.platform_display_name ?? "",
                platformSlug: item.platform_slug ?? "",
                coverUrl: resolveCoverUrl(origin: origin, relativePath: item.path_cover_large ?? item.path_cover_small, absoluteFallback: item.url_cover),
                lastPlayedIso: item.rom_user?.last_played,
                nowPlaying: item.rom_user?.now_playing ?? false
            )
        }
        return RomPage(roms: roms, total: page.total ?? roms.count)
    }

    public static func parseCollectionList(_ data: Data, origin: String) -> [CollectionSummary]? {
        guard let list = try? JSONDecoder().decode([CollectionPayload].self, from: data) else { return nil }
        return list.map { mapCollection($0, origin: origin) }
    }

    public static func parseCollection(_ data: Data, origin: String) -> CollectionSummary? {
        guard let item = try? JSONDecoder().decode(CollectionPayload.self, from: data) else { return nil }
        return mapCollection(item, origin: origin)
    }

    private static func mapCollection(_ item: CollectionPayload, origin: String) -> CollectionSummary {
        CollectionSummary(
            id: item.id ?? 0,
            name: item.name ?? "",
            romCount: item.rom_count ?? 0,
            coverUrl: resolveCoverUrl(
                origin: origin,
                relativePath: item.path_cover_large ?? item.path_covers_large?.first,
                absoluteFallback: nil
            ),
            romIds: Set(item.rom_ids ?? []),
            isPublic: item.is_public ?? false,
            isFavorite: item.is_favorite ?? false,
            isVirtual: item.is_virtual ?? false,
            isSmart: item.is_smart ?? false,
            userId: item.user_id ?? 0,
            ownerUsername: item.owner_username ?? ""
        )
    }

    public static func parseRomDetail(_ data: Data, origin: String) -> RomDetail? {
        guard let item = try? JSONDecoder().decode(RomDetailPayload.self, from: data),
              let id = item.id, id > 0 else { return nil }
        let meta = item.metadatum
        let title = nonEmpty(item.name) ?? nonEmpty(item.fs_name_no_tags) ?? "ROM #\(id)"
        let youtubeId = nonEmpty(item.youtube_video_id)
            ?? nonEmpty(item.igdb_metadata?.youtube_video_id)
            ?? nonEmpty(item.launchbox_metadata?.youtube_video_id)
        let videoUrl = resolveCoverUrl(
            origin: origin,
            relativePath: item.path_video,
            absoluteFallback: nonEmpty(item.ss_metadata?.video_normalized_url)
                ?? nonEmpty(item.ss_metadata?.video_url)
                ?? nonEmpty(item.launchbox_metadata?.video_url)
        )
        return RomDetail(
            id: id,
            title: title,
            platformDisplayName: item.platform_display_name ?? "",
            platformSlug: item.platform_slug ?? "",
            summary: nonEmpty(item.summary),
            coverUrl: resolveCoverUrl(origin: origin, relativePath: item.path_cover_large ?? item.path_cover_small, absoluteFallback: item.url_cover),
            screenshotUrls: (item.merged_screenshots ?? []).compactMap { resolveCoverUrl(origin: origin, relativePath: $0, absoluteFallback: nil) },
            genres: meta?.genres ?? [],
            companies: meta?.companies ?? [],
            gameModes: meta?.game_modes ?? [],
            playerCount: nonEmpty(meta?.player_count),
            firstReleaseDateEpochMillis: meta?.first_release_date,
            averageRating: meta?.average_rating.map { Float($0) },
            regions: item.regions ?? [],
            languages: item.languages ?? [],
            fileSizeBytes: item.fs_size_bytes ?? 0,
            lastPlayedIso: item.rom_user?.last_played,
            nowPlaying: item.rom_user?.now_playing ?? false,
            fileName: item.fs_name_no_ext ?? "",
            siblingRoms: (item.sibling_roms ?? []).compactMap { sib in
                guard let sibId = sib.id, sibId > 0 else { return nil }
                let fn = sib.fs_name_no_ext ?? ""
                return SiblingRomInfo(
                    id: sibId,
                    title: nonEmpty(sib.name) ?? fn,
                    fileName: fn,
                    isMainSibling: sib.is_main_sibling ?? false
                )
            },
            youtubeVideoId: youtubeId,
            videoUrl: videoUrl
        )
    }

    // MARK: - Network Calls

    public static func fetchPlatforms(client: RommHttpClient, origin: String) async -> Result<[PlatformSummary], RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "platforms") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let platforms = parsePlatformList(data, origin: origin) else { return .failure(.parseError) }
            return .success(platforms)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchRoms(
        client: RommHttpClient,
        origin: String,
        query: RomQuery,
        limit: Int = 20,
        offset: Int = 0
    ) async -> Result<RomPage, RommApiError> {
        var items: [URLQueryItem] = [
            URLQueryItem(name: "with_char_index", value: "false"),
            URLQueryItem(name: "with_filter_values", value: "false"),
            URLQueryItem(name: "with_rom_id_index", value: "false"),
            URLQueryItem(name: "group_by_meta_id", value: "true"),
            URLQueryItem(name: "limit", value: String(limit)),
            URLQueryItem(name: "offset", value: String(offset)),
        ]
        switch query {
        case .recentlyAdded:
            items.append(URLQueryItem(name: "order_by", value: "created_at"))
            items.append(URLQueryItem(name: "order_dir", value: "desc"))
        case .continuePlaying:
            items.append(URLQueryItem(name: "last_played", value: "true"))
            items.append(URLQueryItem(name: "order_by", value: "last_played"))
            items.append(URLQueryItem(name: "order_dir", value: "desc"))
        case .favorites:
            items.append(URLQueryItem(name: "favorite", value: "true"))
        case .search(let term):
            items.append(URLQueryItem(name: "search_term", value: term))
        case .byPlatform(let platformId):
            items.append(URLQueryItem(name: "platform_ids", value: String(platformId)))
        case .byCollection(let collectionId):
            items.append(URLQueryItem(name: "collection_id", value: String(collectionId)))
        }
        guard let url = RommServerAddress.apiURL(origin: origin, path: "roms", queryItems: items) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let page = parseRomsPage(data, origin: origin) else { return .failure(.parseError) }
            return .success(page)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchCollections(client: RommHttpClient, origin: String) async -> Result<[CollectionSummary], RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "collections") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let collections = parseCollectionList(data, origin: origin) else { return .failure(.parseError) }
            return .success(collections)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchRomDetail(client: RommHttpClient, origin: String, romId: Int64) async -> Result<RomDetail, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "roms/\(romId)") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let detail = parseRomDetail(data, origin: origin) else { return .failure(.parseError) }
            return .success(detail)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func createCollection(
        client: RommHttpClient,
        origin: String,
        name: String,
        isFavorite: Bool = false
    ) async -> Result<CollectionSummary, RommApiError> {
        guard let url = RommServerAddress.apiURL(
            origin: origin,
            path: "collections",
            queryItems: [
                URLQueryItem(name: "is_public", value: "false"),
                URLQueryItem(name: "is_favorite", value: isFavorite ? "true" : "false"),
            ]
        ) else {
            return .failure(.originNotConfigured)
        }
        let boundary = "RomMulusBoundary-\(UUID().uuidString)"
        var body = Data()
        body.append("--\(boundary)\r\n".data(using: .utf8)!)
        body.append("Content-Disposition: form-data; name=\"name\"\r\n\r\n".data(using: .utf8)!)
        body.append("\(name.trimmingCharacters(in: .whitespacesAndNewlines))\r\n".data(using: .utf8)!)
        body.append("--\(boundary)--\r\n".data(using: .utf8)!)

        let req = client.prepareRequest(
            url: url,
            method: "POST",
            body: body,
            contentType: "multipart/form-data; boundary=\(boundary)",
            includeCsrf: true
        )
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let collection = parseCollection(data, origin: origin) else { return .failure(.parseError) }
            return .success(collection)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func addRomToCollection(
        client: RommHttpClient,
        origin: String,
        collectionId: Int64,
        romId: Int64
    ) async -> Result<CollectionSummary, RommApiError> {
        await mutateCollectionMembership(client: client, origin: origin, collectionId: collectionId, romId: romId, add: true)
    }

    public static func removeRomFromCollection(
        client: RommHttpClient,
        origin: String,
        collectionId: Int64,
        romId: Int64
    ) async -> Result<CollectionSummary, RommApiError> {
        await mutateCollectionMembership(client: client, origin: origin, collectionId: collectionId, romId: romId, add: false)
    }

    private static func mutateCollectionMembership(
        client: RommHttpClient,
        origin: String,
        collectionId: Int64,
        romId: Int64,
        add: Bool
    ) async -> Result<CollectionSummary, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "collections/\(collectionId)/roms"),
              let body = try? JSONSerialization.data(withJSONObject: ["rom_ids": [romId]]) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(
            url: url,
            method: add ? "POST" : "DELETE",
            body: body,
            contentType: "application/json",
            includeCsrf: true
        )
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let collection = parseCollection(data, origin: origin) else { return .failure(.parseError) }
            return .success(collection)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    private static func nonEmpty(_ value: String?) -> String? {
        guard let trimmed = value?.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else {
            return nil
        }
        return trimmed
    }
}
