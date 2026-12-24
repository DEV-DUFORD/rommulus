import Foundation

public enum RomDownloadError: Error, Equatable, Sendable {
    case apiError(RommApiError)
    case unsupportedPlatform(String)
    case extractionFailed(String)
    case ioError(String)
    case cancelled
}

public struct StagedRom: Equatable, Sendable {
    public let romId: Int64
    public let entryURL: URL
    public let directoryURL: URL
    public let core: CoreDescriptor
    public let title: String
    public let platformSlug: String
    public let platformDisplayName: String
    public let coverUrl: String?
    public let sizeBytes: Int64
}

/// Manages local ROM caching, archive extraction, entry-point resolution, and cache cleanup
/// (while strictly preserving saves and BIOS files).
public final class ContentCache: @unchecked Sendable {
    private let storage: RommStorage
    private let client: RommHttpClient

    public init(storage: RommStorage, client: RommHttpClient) {
        self.storage = storage
        self.client = client
    }

    public func cachedRom(romId: Int64) -> CachedRomRecord? {
        guard let record = storage.cachedRom(romId: romId),
              FileManager.default.fileExists(atPath: record.entryPath) else {
            return nil
        }
        return record
    }

    public func allCachedRoms() -> [CachedRomRecord] {
        storage.allCachedRoms().filter { FileManager.default.fileExists(atPath: $0.entryPath) }
    }

    public func totalCacheSizeBytes() -> Int64 {
        AtomicFileStore.directorySizeBytes(at: storage.paths.romsDirectory)
    }

    public func deleteCachedRom(romId: Int64) {
        let dir = storage.paths.romsDirectory.appendingPathComponent("rom_\(romId)", isDirectory: true)
        try? FileManager.default.removeItem(at: dir)
        storage.deleteCachedRom(romId: romId)
    }

    /// Clears all cached ROMs while preserving all game saves (`saves/`), save states (`states/`), and BIOS files (`firmware/`, `system/`).
    public func clearAllCachedRoms() {
        let fm = FileManager.default
        let romsDir = storage.paths.romsDirectory
        if let children = try? fm.contentsOfDirectory(at: romsDir, includingPropertiesForKeys: nil) {
            for child in children {
                try? fm.removeItem(at: child)
            }
        }
        storage.deleteAllCachedRoms()
    }

    /// Ensures the ROM is downloaded, extracted (if `.zip`), and staged with a verified entry file.
    public func ensureStaged(
        origin: String,
        romId: Int64,
        includeHeavyCores: Bool = true,
        onProgress: (@Sendable (Double) -> Void)? = nil
    ) async -> Result<StagedRom, RomDownloadError> {
        let info: RomInfo
        switch await RommApi.fetchRomInfo(client: client, origin: origin, romId: romId) {
        case .success(let i):
            info = i
        case .failure(let err):
            // Fall back to existing cached ROM when offline!
            if let existing = cachedRom(romId: romId),
               let core = CoreManifest.core(forPlatformSlug: existing.platformSlug, includeHeavyInterpreterCores: includeHeavyCores) {
                return .success(StagedRom(
                    romId: existing.romId,
                    entryURL: URL(fileURLWithPath: existing.entryPath),
                    directoryURL: URL(fileURLWithPath: existing.directoryPath),
                    core: core,
                    title: existing.title,
                    platformSlug: existing.platformSlug,
                    platformDisplayName: existing.platformDisplayName,
                    coverUrl: existing.coverUrl,
                    sizeBytes: existing.sizeBytes
                ))
            }
            return .failure(.apiError(err))
        }

        guard let core = CoreManifest.core(forPlatformSlug: info.platformSlug, includeHeavyInterpreterCores: includeHeavyCores) else {
            return .failure(.unsupportedPlatform(info.platformSlug))
        }

        if let existing = cachedRom(romId: romId) {
            onProgress?(1.0)
            return .success(StagedRom(
                romId: existing.romId,
                entryURL: URL(fileURLWithPath: existing.entryPath),
                directoryURL: URL(fileURLWithPath: existing.directoryPath),
                core: core,
                title: info.title,
                platformSlug: info.platformSlug,
                platformDisplayName: info.platformDisplayName,
                coverUrl: info.coverUrl ?? existing.coverUrl,
                sizeBytes: existing.sizeBytes
            ))
        }

        let romDir = storage.paths.romsDirectory.appendingPathComponent("rom_\(romId)", isDirectory: true)
        let fm = FileManager.default
        try? fm.removeItem(at: romDir)
        do {
            try fm.createDirectory(at: romDir, withIntermediateDirectories: true)
        } catch {
            return .failure(.ioError(error.localizedDescription))
        }

        let downloadFileName = info.hasMultipleFiles ? "\(info.fsName).zip" : info.fsName
        let fileIds: [Int64]? = info.hasMultipleFiles && !info.files.isEmpty ? info.files.map(\.fileId) : nil
        guard let contentURL = RommApi.romContentURL(origin: origin, romId: romId, fileName: downloadFileName, fileIds: fileIds) else {
            return .failure(.apiError(.originNotConfigured))
        }

        let req = client.prepareRequest(url: contentURL)
        onProgress?(0.05)

        let downloadedURL: URL
        do {
            if Task.isCancelled {
                try? fm.removeItem(at: romDir)
                return .failure(.cancelled)
            }
            let (tmpURL, response) = try await client.session.download(for: req)
            if Task.isCancelled {
                try? fm.removeItem(at: tmpURL)
                try? fm.removeItem(at: romDir)
                return .failure(.cancelled)
            }
            guard let http = response as? HTTPURLResponse else {
                return .failure(.apiError(.networkError))
            }
            if let err = RommHttpClient.classifyResponse(http) {
                return .failure(.apiError(err))
            }
            onProgress?(0.75)
            let destFile = romDir.appendingPathComponent((downloadFileName as NSString).lastPathComponent)
            try? fm.removeItem(at: destFile)
            try fm.moveItem(at: tmpURL, to: destFile)
            downloadedURL = destFile
        } catch is CancellationError {
            try? fm.removeItem(at: romDir)
            return .failure(.cancelled)
        } catch let urlErr as URLError where urlErr.code == .cancelled {
            try? fm.removeItem(at: romDir)
            return .failure(.cancelled)
        } catch {
            try? fm.removeItem(at: romDir)
            return .failure(.apiError(RommHttpClient.classifyTransportError(error)))
        }

        // Extract if ZIP or 7z archive and core doesn't block extraction.
        let entryURL: URL
        let extLower = downloadedURL.pathExtension.lowercased()
        if !core.blockExtract && (extLower == "zip" || ZipArchiveExtractor.isZipFile(downloadedURL)) {
            let extractDir = romDir.appendingPathComponent("extracted", isDirectory: true)
            do {
                let files = try ZipArchiveExtractor.extract(archiveURL: downloadedURL, to: extractDir)
                try? fm.removeItem(at: downloadedURL)
                entryURL = selectEntryFile(from: files, core: core) ?? files[0]
            } catch {
                try? fm.removeItem(at: romDir)
                return .failure(.extractionFailed("\(error)"))
            }
        } else if !core.blockExtract && (extLower == "7z" || SevenZArchiveExtractor.isSevenZFile(downloadedURL)) {
            let extractDir = romDir.appendingPathComponent("extracted", isDirectory: true)
            do {
                let files = try SevenZArchiveExtractor.extract(archiveURL: downloadedURL, to: extractDir)
                try? fm.removeItem(at: downloadedURL)
                entryURL = selectEntryFile(from: files, core: core) ?? files[0]
            } catch {
                try? fm.removeItem(at: romDir)
                return .failure(.extractionFailed("\(error)"))
            }
        } else {
            entryURL = downloadedURL
        }

        onProgress?(1.0)
        let sizeBytes = AtomicFileStore.directorySizeBytes(at: romDir)
        let record = CachedRomRecord(
            romId: romId,
            title: info.title,
            platformSlug: info.platformSlug,
            platformDisplayName: info.platformDisplayName,
            coverUrl: info.coverUrl,
            entryPath: entryURL.path,
            directoryPath: romDir.path,
            sizeBytes: sizeBytes,
            cachedAtMillis: Int64(Date().timeIntervalSince1970 * 1000)
        )
        try? storage.upsertCachedRom(record)

        return .success(StagedRom(
            romId: romId,
            entryURL: entryURL,
            directoryURL: romDir,
            core: core,
            title: info.title,
            platformSlug: info.platformSlug,
            platformDisplayName: info.platformDisplayName,
            coverUrl: info.coverUrl,
            sizeBytes: sizeBytes
        ))
    }

    public func selectEntryFile(from files: [URL], core: CoreDescriptor) -> URL? {
        let lowerExts = core.supportedExtensions.map { $0.lowercased() }
        // Prioritize `.m3u` -> `.cue` -> `.chd` -> other supported extensions in order.
        for preferred in [".m3u", ".cue", ".chd"] where lowerExts.contains(preferred) {
            if let match = files.first(where: { ".\($0.pathExtension.lowercased())" == preferred }) {
                return match
            }
        }
        for ext in lowerExts {
            if let match = files.first(where: { ".\($0.pathExtension.lowercased())" == ext }) {
                return match
            }
        }
        return files.first
    }
}
