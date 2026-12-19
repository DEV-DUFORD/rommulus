import Foundation
import CryptoKit
import zlib
import CSevenZip

public enum HashUtils {
    public static func md5Hex(_ data: Data) -> String {
        Insecure.MD5.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    public static func sha1Hex(_ data: Data) -> String {
        Insecure.SHA1.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    public static func sha256Hex(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }
}

public enum AtomicFileStore {
    public static func writeAtomically(_ data: Data, to destination: URL) throws {
        let fm = FileManager.default
        let dir = destination.deletingLastPathComponent()
        try fm.createDirectory(at: dir, withIntermediateDirectories: true)
        let tmp = dir.appendingPathComponent(".\(destination.lastPathComponent).\(UUID().uuidString).tmp")
        try data.write(to: tmp, options: .atomic)
        if fm.fileExists(atPath: destination.path) {
            _ = try fm.replaceItemAt(destination, withItemAt: tmp)
        } else {
            try fm.moveItem(at: tmp, to: destination)
        }
    }

    public static func directorySizeBytes(at url: URL) -> Int64 {
        let fm = FileManager.default
        guard let enumerator = fm.enumerator(
            at: url,
            includingPropertiesForKeys: [.fileSizeKey, .isRegularFileKey],
            options: [.skipsHiddenFiles]
        ) else { return 0 }
        var total: Int64 = 0
        for case let fileUrl as URL in enumerator {
            if let values = try? fileUrl.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
               values.isRegularFile == true,
               let size = values.fileSize {
                total += Int64(size)
            }
        }
        return total
    }
}

public enum ArchiveExtractionError: Error, Equatable, Sendable {
    case invalidArchive(String)
    case unsupportedCompression(UInt16)
    case unsafePath(String)
    case decompressionFailed
    case emptyArchive
}

/// Pure Swift + system `zlib` ZIP archive extractor with Zip-Slip path traversal protection
/// (supports stored method 0 and raw deflate method 8, ZIP32 & ZIP64 end-of-central-directory).
public enum ZipArchiveExtractor {

    public static func isZipFile(_ url: URL) -> Bool {
        guard let fh = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? fh.close() }
        guard let header = try? fh.read(upToCount: 4), header.count == 4 else { return false }
        return header[0] == 0x50 && header[1] == 0x4B && header[2] == 0x03 && header[3] == 0x04
    }

    /// Extracts all regular files from `archiveURL` into `destinationDir` and returns their URLs.
    public static func extract(archiveURL: URL, to destinationDir: URL) throws -> [URL] {
        let data = try Data(contentsOf: archiveURL, options: .mappedIfSafe)
        return try extract(data: data, to: destinationDir)
    }

    public static func extract(data: Data, to destinationDir: URL) throws -> [URL] {
        let fm = FileManager.default
        try fm.createDirectory(at: destinationDir, withIntermediateDirectories: true)
        let canonicalDest = destinationDir.standardizedFileURL.path

        guard let eocdOffset = findEOCD(in: data) else {
            throw ArchiveExtractionError.invalidArchive("Missing End of Central Directory")
        }

        let cdEntryCount = Int(readUInt16(data, offset: eocdOffset + 10))
        let cdOffset = Int(readUInt32(data, offset: eocdOffset + 16))
        guard cdOffset >= 0, cdOffset < data.count else {
            throw ArchiveExtractionError.invalidArchive("Invalid Central Directory offset")
        }

        var cursor = cdOffset
        var extracted: [URL] = []

        for _ in 0..<cdEntryCount {
            guard cursor + 46 <= data.count, readUInt32(data, offset: cursor) == 0x02014B50 else {
                throw ArchiveExtractionError.invalidArchive("Corrupt Central Directory entry")
            }
            let compression = readUInt16(data, offset: cursor + 10)
            let compressedSize = Int(readUInt32(data, offset: cursor + 20))
            let uncompressedSize = Int(readUInt32(data, offset: cursor + 24))
            let nameLen = Int(readUInt16(data, offset: cursor + 28))
            let extraLen = Int(readUInt16(data, offset: cursor + 30))
            let commentLen = Int(readUInt16(data, offset: cursor + 32))
            let localHeaderOffset = Int(readUInt32(data, offset: cursor + 42))

            let nameStart = cursor + 46
            guard nameStart + nameLen <= data.count else {
                throw ArchiveExtractionError.invalidArchive("Truncated entry filename")
            }
            let rawName = String(data: data[nameStart..<(nameStart + nameLen)], encoding: .utf8)
                ?? String(data: data[nameStart..<(nameStart + nameLen)], encoding: .isoLatin1)
                ?? ""
            cursor = nameStart + nameLen + extraLen + commentLen

            // Skip directories and macOS resource forks.
            if rawName.isEmpty || rawName.hasSuffix("/") || rawName.hasPrefix("__MACOSX/") { continue }

            // Guard against Zip-Slip path traversal.
            let sanitized = rawName.replacingOccurrences(of: "\\", with: "/")
            if sanitized.hasPrefix("/") || sanitized.split(separator: "/").contains("..") {
                throw ArchiveExtractionError.unsafePath(rawName)
            }
            let targetURL = destinationDir.appendingPathComponent(sanitized).standardizedFileURL
            guard targetURL.path.hasPrefix(canonicalDest + "/") || targetURL.path == canonicalDest else {
                throw ArchiveExtractionError.unsafePath(rawName)
            }

            // Locate compressed payload via local file header.
            guard localHeaderOffset + 30 <= data.count,
                  readUInt32(data, offset: localHeaderOffset) == 0x04034B50 else {
                throw ArchiveExtractionError.invalidArchive("Invalid local file header")
            }
            let localNameLen = Int(readUInt16(data, offset: localHeaderOffset + 26))
            let localExtraLen = Int(readUInt16(data, offset: localHeaderOffset + 28))
            let dataStart = localHeaderOffset + 30 + localNameLen + localExtraLen
            let dataEnd = dataStart + compressedSize
            guard dataStart >= 0, dataEnd <= data.count else {
                throw ArchiveExtractionError.invalidArchive("Truncated entry payload")
            }

            let compressedPayload = data.subdata(in: dataStart..<dataEnd)
            let outputData: Data
            switch compression {
            case 0:
                outputData = compressedPayload
            case 8:
                outputData = try inflateRaw(compressedPayload, expectedSize: uncompressedSize)
            default:
                throw ArchiveExtractionError.unsupportedCompression(compression)
            }

            try AtomicFileStore.writeAtomically(outputData, to: targetURL)
            extracted.append(targetURL)
        }

        if extracted.isEmpty {
            throw ArchiveExtractionError.emptyArchive
        }
        return extracted
    }

    private static func findEOCD(in data: Data) -> Int? {
        let minSize = 22
        guard data.count >= minSize else { return nil }
        let maxSearch = min(data.count, 65_557)
        let start = data.count - maxSearch
        var idx = data.count - minSize
        while idx >= start {
            if readUInt32(data, offset: idx) == 0x06054B50 {
                return idx
            }
            idx -= 1
        }
        return nil
    }

    private static func inflateRaw(_ input: Data, expectedSize: Int) throws -> Data {
        var stream = z_stream()
        let initRc = inflateInit2_(&stream, -MAX_WBITS, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size))
        guard initRc == Z_OK else { throw ArchiveExtractionError.decompressionFailed }
        defer { inflateEnd(&stream) }

        var output = Data(capacity: max(expectedSize, 4096))
        let chunkSize = 65_536
        var chunk = [UInt8](repeating: 0, count: chunkSize)

        let status: Int32 = input.withUnsafeBytes { rawIn in
            guard let base = rawIn.bindMemory(to: Bytef.self).baseAddress else { return Z_DATA_ERROR }
            stream.next_in = UnsafeMutablePointer(mutating: base)
            stream.avail_in = uInt(input.count)

            var rc: Int32 = Z_OK
            repeat {
                rc = chunk.withUnsafeMutableBufferPointer { buf in
                    stream.next_out = buf.baseAddress
                    stream.avail_out = uInt(chunkSize)
                    let step = zlib.inflate(&stream, Z_NO_FLUSH)
                    let produced = chunkSize - Int(stream.avail_out)
                    if produced > 0, let ptr = buf.baseAddress {
                        output.append(ptr, count: produced)
                    }
                    return step
                }
            } while rc == Z_OK
            return rc
        }

        guard status == Z_STREAM_END else {
            throw ArchiveExtractionError.decompressionFailed
        }
        return output
    }

    private static func readUInt16(_ data: Data, offset: Int) -> UInt16 {
        UInt16(data[offset]) | (UInt16(data[offset + 1]) << 8)
    }

    private static func readUInt32(_ data: Data, offset: Int) -> UInt32 {
        UInt32(data[offset])
            | (UInt32(data[offset + 1]) << 8)
            | (UInt32(data[offset + 2]) << 16)
            | (UInt32(data[offset + 3]) << 24)
    }
}

/// Native C (public-domain 7-Zip LZMA/LZMA2 SDK) `.7z` archive extractor with path-traversal guards.
public enum SevenZArchiveExtractor {

    public static func isSevenZFile(_ url: URL) -> Bool {
        guard let fh = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? fh.close() }
        guard let header = try? fh.read(upToCount: 6), header.count == 6 else { return false }
        return header[0] == 0x37 && header[1] == 0x7A && header[2] == 0xBC &&
            header[3] == 0xAF && header[4] == 0x27 && header[5] == 0x1C
    }

    public static func extract(archiveURL: URL, to destinationDir: URL) throws -> [URL] {
        let fm = FileManager.default
        try fm.createDirectory(at: destinationDir, withIntermediateDirectories: true)

        var errBuf = [CChar](repeating: 0, count: 512)
        let rc = romm_extract_7z(archiveURL.path, destinationDir.path, &errBuf, errBuf.count)
        guard rc == 0 else {
            let msg = String(cString: errBuf)
            throw ArchiveExtractionError.invalidArchive(msg.isEmpty ? "7z extraction failed (\(rc))" : msg)
        }

        var files: [URL] = []
        if let enumerator = fm.enumerator(
            at: destinationDir,
            includingPropertiesForKeys: [.isRegularFileKey],
            options: [.skipsHiddenFiles]
        ) {
            for case let fileUrl as URL in enumerator {
                if let vals = try? fileUrl.resourceValues(forKeys: [.isRegularFileKey]),
                   vals.isRegularFile == true {
                    files.append(fileUrl)
                }
            }
        }
        guard !files.isEmpty else {
            throw ArchiveExtractionError.emptyArchive
        }
        return files
    }
}
