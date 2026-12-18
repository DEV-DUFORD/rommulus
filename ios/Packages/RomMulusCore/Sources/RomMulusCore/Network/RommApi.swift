import Foundation

/// Single-ROM metadata, content download URLs, and firmware/BIOS endpoints (`RommApi.kt` parity).
public enum RommApi {

    private struct RomFilePayload: Decodable {
        let id: Int64?
        let file_name: String?
        let file_size_bytes: Int64?
        let is_top_level: Bool?
        let sha1_hash: String?
        let md5_hash: String?
        let crc_hash: String?
    }

    private struct RomPayload: Decodable {
        let id: Int64?
        let name: String?
        let fs_name: String?
        let fs_name_no_tags: String?
        let fs_size_bytes: Int64?
        let platform_display_name: String?
        let platform_slug: String?
        let path_cover_small: String?
        let path_cover_large: String?
        let url_cover: String?
        let has_multiple_files: Bool?
        let files: [RomFilePayload]?
    }

    private struct FirmwarePayload: Decodable {
        let id: Int64?
        let file_name: String?
        let file_size_bytes: Int64?
        let sha1_hash: String?
        let md5_hash: String?
        let crc_hash: String?
        let is_verified: Bool?
        let missing_from_fs: Bool?
        let created_at: String?
        let updated_at: String?
    }

    private struct PlatformIdentityPayload: Decodable {
        let id: Int64?
        let slug: String?
        let fs_slug: String?
    }

    public static func parseRomInfo(_ data: Data, origin: String = "") -> RomInfo? {
        guard let json = try? JSONDecoder().decode(RomPayload.self, from: data),
              let id = json.id, id > 0,
              let fsName = json.fs_name, !fsName.isEmpty else {
            return nil
        }
        let fallbackTitle = (fsName as NSString).deletingPathExtension
        let title = [json.name, json.fs_name_no_tags, fallbackTitle]
            .compactMap { $0?.trimmingCharacters(in: .whitespacesAndNewlines) }
            .first { !$0.isEmpty } ?? fallbackTitle
        return RomInfo(
            romId: id,
            fsName: fsName,
            fsSizeBytes: json.fs_size_bytes ?? 0,
            platformSlug: json.platform_slug ?? "",
            hasMultipleFiles: json.has_multiple_files ?? false,
            files: (json.files ?? []).map {
                RomFileInfo(
                    fileId: $0.id ?? 0,
                    fileName: $0.file_name ?? "",
                    sizeBytes: $0.file_size_bytes ?? 0,
                    isTopLevel: $0.is_top_level ?? false,
                    sha1Hash: $0.sha1_hash ?? "",
                    md5Hash: $0.md5_hash ?? "",
                    crcHash: $0.crc_hash ?? ""
                )
            },
            title: title,
            platformDisplayName: json.platform_display_name ?? "",
            coverUrl: LibraryApi.resolveCoverUrl(
                origin: origin,
                relativePath: json.path_cover_large ?? json.path_cover_small,
                absoluteFallback: json.url_cover
            )
        )
    }

    public static func parseFirmwareList(_ data: Data) -> [FirmwareInfo]? {
        guard let list = try? JSONDecoder().decode([FirmwarePayload].self, from: data) else { return nil }
        return list.compactMap { item in
            if item.missing_from_fs == true { return nil }
            guard let id = item.id, id > 0, let name = item.file_name, !name.isEmpty else { return nil }
            return FirmwareInfo(
                firmwareId: id,
                fileName: name,
                sizeBytes: item.file_size_bytes ?? 0,
                sha1Hash: item.sha1_hash ?? "",
                md5Hash: item.md5_hash ?? "",
                crcHash: item.crc_hash ?? "",
                isVerified: item.is_verified ?? false,
                missingFromFs: false,
                createdAt: item.created_at,
                updatedAt: item.updated_at
            )
        }
    }

    public static func parsePlatformId(_ data: Data, platformSlug: String) -> Int64? {
        guard let list = try? JSONDecoder().decode([PlatformIdentityPayload].self, from: data) else { return nil }
        return list.first { $0.slug == platformSlug || $0.fs_slug == platformSlug }?.id.flatMap { $0 > 0 ? $0 : nil }
    }

    public static func fetchRomInfo(client: RommHttpClient, origin: String, romId: Int64) async -> Result<RomInfo, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "roms/\(romId)") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let info = parseRomInfo(data, origin: origin) else { return .failure(.parseError) }
            return .success(info)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchFirmwareList(
        client: RommHttpClient,
        origin: String,
        platformId: Int64? = nil
    ) async -> Result<[FirmwareInfo], RommApiError> {
        let query = platformId.map { [URLQueryItem(name: "platform_id", value: String($0))] } ?? []
        guard let url = RommServerAddress.apiURL(origin: origin, path: "firmware", queryItems: query) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            guard let list = parseFirmwareList(data) else { return .failure(.parseError) }
            return .success(list)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func fetchPlatformId(
        client: RommHttpClient,
        origin: String,
        platformSlug: String
    ) async -> Result<Int64?, RommApiError> {
        guard let url = RommServerAddress.apiURL(origin: origin, path: "platforms") else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            return .success(parsePlatformId(data, platformSlug: platformSlug))
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    public static func romContentURL(origin: String, romId: Int64, fileName: String, fileIds: [Int64]? = nil) -> URL? {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else { return nil }
        var url = valid.url
            .appendingPathComponent("api")
            .appendingPathComponent("roms")
            .appendingPathComponent(String(romId))
            .appendingPathComponent("content")
            .appendingPathComponent(fileName)
        if let fileIds, !fileIds.isEmpty, var comps = URLComponents(url: url, resolvingAgainstBaseURL: false) {
            comps.queryItems = [URLQueryItem(name: "file_ids", value: fileIds.map(String.init).joined(separator: ","))]
            if let built = comps.url { url = built }
        }
        return url
    }

    public static func firmwareContentURL(origin: String, firmwareId: Int64, fileName: String) -> URL? {
        guard case .valid(let valid) = RommServerAddress.parseAndNormalize(origin) else { return nil }
        return valid.url
            .appendingPathComponent("api")
            .appendingPathComponent("firmware")
            .appendingPathComponent(String(firmwareId))
            .appendingPathComponent("content")
            .appendingPathComponent(fileName)
    }
}
