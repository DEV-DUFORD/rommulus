import Foundation

public enum BiosSystem: String, CaseIterable, Identifiable, Sendable {
    case segacd

    public var id: String { rawValue }
    public var displayName: String {
        switch self {
        case .segacd: return "Sega CD / Mega CD"
        }
    }
}

public struct BiosCatalogEntry: Identifiable, Equatable, Sendable {
    public var id: Int64 { firmware.firmwareId }
    public let firmware: FirmwareInfo
    public let regionLabel: String?
    public let isSelected: Bool
    public let isCachedLocally: Bool
}

public enum FirmwareStageResult: Equatable, Sendable {
    case ready(paths: [String])
    case missing(requiredFiles: [String])
    case authExpired
    case error(String)
}

/// Manages BIOS/firmware discovery, download from RomM, SHA-1 region recognition,
/// local file import, and staging into the libretro `system/` directory.
public final class FirmwareRepository: @unchecked Sendable {
    private let storage: RommStorage
    private let client: RommHttpClient

    public static let psxRegionBySha1: [String: String] = [
        "0555c6fae8906f3f09baf5988f00e55f88e9f30b": "USA (SCPH-5501)",
        "f6bc2d1f5eb6593de7d089c425ac681d6fffd3f0": "Europe (SCPH-5502)",
        "b05def971d8ec59f346f2d9ac21fb742e3eb6917": "Japan (SCPH-5500)",
        "10155d8d6e6e832d6ea66db9bc098321fb5e8ebf": "USA (SCPH-1001)",
    ]

    public static let segaCdRegionBySha1: [String: String] = [
        "f4f315adcef9b8feb0364c21ab7f0eaf5457f3ed": "USA (NTSC-U)",
        "f891e0ea651e2232af0c5c4cb46a0cae2ee8f356": "Europe (PAL)",
        "4846f448160059a7da0215a5df12ca160f26dd69": "Japan (NTSC-J)",
    ]

    public static let segaCdCanonicalNames = ["bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin"]
    public static let psxCanonicalNames = ["scph5501.bin", "scph5500.bin", "scph5502.bin", "scph1001.bin"]

    public init(storage: RommStorage, client: RommHttpClient) {
        self.storage = storage
        self.client = client
    }

    public func fetchCatalog(origin: String, system: BiosSystem) async -> Result<[BiosCatalogEntry], RommApiError> {
        let platformId: Int64?
        switch await RommApi.fetchPlatformId(client: client, origin: origin, platformSlug: system.rawValue) {
        case .success(let id): platformId = id
        case .failure(let err): return .failure(err)
        }

        let firmwareList: [FirmwareInfo]
        switch await RommApi.fetchFirmwareList(client: client, origin: origin, platformId: platformId) {
        case .success(let list): firmwareList = list
        case .failure(let err): return .failure(err)
        }

        let selectedId = storage.segaCdBiosSelection?.firmwareId
        let sha1Map = Self.segaCdRegionBySha1

        let entries: [BiosCatalogEntry] = firmwareList
            .filter { $0.sizeBytes > 0 }
            .map { fw in
                let region = sha1Map[fw.sha1Hash.lowercased()]
                return BiosCatalogEntry(
                    firmware: fw,
                    regionLabel: region,
                    isSelected: fw.firmwareId == selectedId,
                    isCachedLocally: storage.cachedFirmwarePath(firmwareId: fw.firmwareId) != nil
                )
            }
            .sorted { a, b in
                if (a.regionLabel != nil) != (b.regionLabel != nil) {
                    return a.regionLabel != nil
                }
                return a.firmware.fileName.localizedCaseInsensitiveCompare(b.firmware.fileName) == .orderedAscending
            }
        return .success(entries)
    }

    public func downloadAndSelect(
        origin: String,
        system: BiosSystem,
        firmware: FirmwareInfo
    ) async -> Result<URL, RommApiError> {
        if let existing = storage.cachedFirmwarePath(firmwareId: firmware.firmwareId) {
            setSelection(system: system, selection: BiosSelection(firmwareId: firmware.firmwareId, fileName: firmware.fileName, localPath: existing))
            return .success(URL(fileURLWithPath: existing))
        }

        guard let url = RommApi.firmwareContentURL(origin: origin, firmwareId: firmware.firmwareId, fileName: firmware.fileName) else {
            return .failure(.originNotConfigured)
        }
        let req = client.prepareRequest(url: url)
        do {
            let (data, http) = try await client.execute(req)
            if let err = RommHttpClient.classifyResponse(http, body: data) { return .failure(err) }
            let dest = storage.paths.firmwareDirectory.appendingPathComponent("\(firmware.firmwareId)_\(firmware.fileName)")
            try AtomicFileStore.writeAtomically(data, to: dest)
            let sha1 = HashUtils.sha1Hex(data)
            storage.upsertCachedFirmware(
                firmwareId: firmware.firmwareId,
                fileName: firmware.fileName,
                localPath: dest.path,
                sha1: sha1,
                sizeBytes: Int64(data.count)
            )
            setSelection(system: system, selection: BiosSelection(firmwareId: firmware.firmwareId, fileName: firmware.fileName, localPath: dest.path))
            return .success(dest)
        } catch {
            return .failure(RommHttpClient.classifyTransportError(error))
        }
    }

    /// Imports a user-provided BIOS file from the iOS Files picker into local storage.
    public func importLocalBios(system: BiosSystem, sourceURL: URL) throws -> BiosSelection {
        let accessed = sourceURL.startAccessingSecurityScopedResource()
        defer { if accessed { sourceURL.stopAccessingSecurityScopedResource() } }
        let data = try Data(contentsOf: sourceURL)
        let fileName = sourceURL.lastPathComponent
        let dest = storage.paths.firmwareDirectory.appendingPathComponent("local_\(system.rawValue)_\(fileName)")
        try AtomicFileStore.writeAtomically(data, to: dest)
        let selection = BiosSelection(firmwareId: -1, fileName: fileName, localPath: dest.path)
        setSelection(system: system, selection: selection)
        return selection
    }

    /// Ensures the required BIOS files are copied under `paths.systemDirectory` before launching a core.
    public func prepareSystemDirectory(origin: String, platformSlug: String) async -> FirmwareStageResult {
        let canonical = CoreManifest.canonicalSystemSlug(platformSlug)
        guard canonical == "segacd" else {
            return .ready(paths: [])
        }
        let system: BiosSystem = .segacd
        let canonicalNames = Self.segaCdCanonicalNames

        // Check existing selection first.
        var sourcePath: String? = currentSelection(for: system)?.localPath
        if let p = sourcePath, !FileManager.default.fileExists(atPath: p) {
            sourcePath = nil
        }

        // If none staged locally, auto-pick from RomM server catalog (matching Android).
        if sourcePath == nil {
            switch await fetchCatalog(origin: origin, system: system) {
            case .success(let entries):
                let candidate = entries.first(where: { $0.isSelected })
                    ?? entries.first(where: { $0.regionLabel?.contains("USA") == true })
                    ?? entries.first(where: { $0.regionLabel != nil })
                    ?? entries.first
                guard let chosen = candidate else {
                    return .missing(requiredFiles: canonicalNames)
                }
                switch await downloadAndSelect(origin: origin, system: system, firmware: chosen.firmware) {
                case .success(let url): sourcePath = url.path
                case .failure(.authExpired): return .authExpired
                case .failure(let err): return .error("BIOS download failed: \(err)")
                }
            case .failure(.authExpired):
                return .authExpired
            case .failure(let err):
                return .error("Could not fetch BIOS catalog: \(err)")
            }
        }

        guard let finalSource = sourcePath, let rawData = try? Data(contentsOf: URL(fileURLWithPath: finalSource)) else {
            return .missing(requiredFiles: canonicalNames)
        }

        // If BIOS was packaged inside a .zip, extract the first .bin/.rom inside it.
        var payloadData = rawData
        let sourceURL = URL(fileURLWithPath: finalSource)
        if sourceURL.pathExtension.lowercased() == "zip" || ZipArchiveExtractor.isZipFile(sourceURL) {
            let tmpDir = storage.paths.cacheDirectory.appendingPathComponent("bios_tmp_\(UUID().uuidString)", isDirectory: true)
            defer { try? FileManager.default.removeItem(at: tmpDir) }
            if let extracted = try? ZipArchiveExtractor.extract(data: rawData, to: tmpDir),
               let bin = extracted.first(where: { ["bin", "rom", "bios"].contains($0.pathExtension.lowercased()) }) ?? extracted.first,
               let data = try? Data(contentsOf: bin) {
                payloadData = data
            }
        }

        var written: [String] = []
        do {
            for name in canonicalNames {
                let target = storage.paths.systemDirectory.appendingPathComponent(name)
                try AtomicFileStore.writeAtomically(payloadData, to: target)
                written.append(target.path)
            }
        } catch {
            return .error(error.localizedDescription)
        }
        return .ready(paths: written)
    }

    public func currentSelection(for system: BiosSystem) -> BiosSelection? {
        storage.segaCdBiosSelection
    }

    private func setSelection(system: BiosSystem, selection: BiosSelection) {
        storage.segaCdBiosSelection = selection
    }
}
