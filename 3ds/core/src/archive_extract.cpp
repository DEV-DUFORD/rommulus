#include "romm3ds/archive_extract.hpp"
#include "romm3ds/storage.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef ROMM3DS_HAS_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

#ifdef ROMM3DS_HAS_ZLIB
#include <zlib.h>
#endif

namespace romm3ds {

namespace {

std::string lowerExt(const std::string& path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

bool isSafeRelativePath(const std::string& rel) {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') return false;
    if (rel.find("..") != std::string::npos) {
        // Check path components strictly
        size_t i = 0;
        while (i < rel.size()) {
            size_t next = rel.find_first_of("/\\", i);
            std::string seg = (next == std::string::npos) ? rel.substr(i) : rel.substr(i, next - i);
            if (seg == "..") return false;
            if (next == std::string::npos) break;
            i = next + 1;
        }
    }
    if (rel.find(':') != std::string::npos) return false;
    return true;
}

uint32_t crc32Compute(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320U & (-(crc & 1U)));
        }
    }
    return ~crc;
}

void pushLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void pushLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

bool isArchiveExtension(const std::string& path) {
    std::string ext = lowerExt(path);
    return ext == ".zip" || ext == ".7z";
}

std::string pickPrimaryRomFile(
    const std::vector<std::string>& files,
    const std::vector<std::string>& preferredExtensions
) {
    if (files.empty()) return "";

    // Pass 1: exact match against preferred extensions in priority order
    for (const auto& pref : preferredExtensions) {
        std::string prefLow = pref;
        std::transform(prefLow.begin(), prefLow.end(), prefLow.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        for (const auto& f : files) {
            if (lowerExt(f) == prefLow) return f;
        }
    }

    // Pass 2: skip common metadata/text files and pick the largest remaining file
    std::string best;
    int64_t bestSize = -1;
    for (const auto& f : files) {
        std::string ext = lowerExt(f);
        if (ext == ".txt" || ext == ".nfo" || ext == ".md" || ext == ".jpg" || ext == ".png") continue;
        int64_t sz = StorageManager::fileSize(f);
        if (sz > bestSize) {
            bestSize = sz;
            best = f;
        }
    }
    return best.empty() ? files.front() : best;
}

bool createZipFromEntries(
    const std::vector<std::pair<std::string, std::vector<uint8_t>>>& entries,
    std::vector<uint8_t>& outZipBytes,
    std::string& errorOut
) {
    outZipBytes.clear();
    struct CentralRecord {
        std::string name;
        uint32_t crc;
        uint32_t size;
        uint32_t localOffset;
    };
    std::vector<CentralRecord> records;
    records.reserve(entries.size());

    // Sort entries deterministically by path so MD5 is stable for identical 3DS save trees!
    std::vector<size_t> order(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return entries[a].first < entries[b].first;
    });

    for (size_t idx : order) {
        const auto& name = entries[idx].first;
        const auto& data = entries[idx].second;
        if (!isSafeRelativePath(name)) {
            errorOut = "Unsafe ZIP entry path: " + name;
            return false;
        }
        uint32_t localOffset = static_cast<uint32_t>(outZipBytes.size());
        uint32_t crc = crc32Compute(data.data(), data.size());
        uint32_t sz = static_cast<uint32_t>(data.size());

        // Local file header (method 0 = STORE for speed & determinism; DOS date 0x0021 = 1980-01-01)
        pushLe32(outZipBytes, 0x04034b50U);
        pushLe16(outZipBytes, 20);     // version needed
        pushLe16(outZipBytes, 0);      // flags
        pushLe16(outZipBytes, 0);      // method = STORE
        pushLe16(outZipBytes, 0x0000); // mod time = 00:00:00
        pushLe16(outZipBytes, 0x0021); // mod date = 1980-01-01 (valid in Python zipfile!)
        pushLe32(outZipBytes, crc);
        pushLe32(outZipBytes, sz);
        pushLe32(outZipBytes, sz);
        pushLe16(outZipBytes, static_cast<uint16_t>(name.size()));
        pushLe16(outZipBytes, 0);  // extra len
        outZipBytes.insert(outZipBytes.end(), name.begin(), name.end());
        outZipBytes.insert(outZipBytes.end(), data.begin(), data.end());

        records.push_back({name, crc, sz, localOffset});
    }

    uint32_t centralDirOffset = static_cast<uint32_t>(outZipBytes.size());
    for (const auto& rec : records) {
        pushLe32(outZipBytes, 0x02014b50U);
        pushLe16(outZipBytes, 20);
        pushLe16(outZipBytes, 20);
        pushLe16(outZipBytes, 0);
        pushLe16(outZipBytes, 0);      // STORE
        pushLe16(outZipBytes, 0x0000); // mod time = 00:00:00
        pushLe16(outZipBytes, 0x0021); // mod date = 1980-01-01
        pushLe32(outZipBytes, rec.crc);
        pushLe32(outZipBytes, rec.size);
        pushLe32(outZipBytes, rec.size);
        pushLe16(outZipBytes, static_cast<uint16_t>(rec.name.size()));
        pushLe16(outZipBytes, 0);
        pushLe16(outZipBytes, 0);
        pushLe16(outZipBytes, 0);
        pushLe16(outZipBytes, 0);
        pushLe32(outZipBytes, 0);
        pushLe32(outZipBytes, rec.localOffset);
        outZipBytes.insert(outZipBytes.end(), rec.name.begin(), rec.name.end());
    }
    uint32_t centralDirSize = static_cast<uint32_t>(outZipBytes.size()) - centralDirOffset;

    // End of Central Directory Record
    pushLe32(outZipBytes, 0x06054b50U);
    pushLe16(outZipBytes, 0);
    pushLe16(outZipBytes, 0);
    pushLe16(outZipBytes, static_cast<uint16_t>(records.size()));
    pushLe16(outZipBytes, static_cast<uint16_t>(records.size()));
    pushLe32(outZipBytes, centralDirSize);
    pushLe32(outZipBytes, centralDirOffset);
    pushLe16(outZipBytes, 0);
    return true;
}

bool readZipEntriesFromMemory(
    const uint8_t* zipData,
    size_t zipLen,
    std::vector<std::pair<std::string, std::vector<uint8_t>>>& outEntries,
    std::string& errorOut
) {
    outEntries.clear();
    if (!zipData || zipLen < 22) {
        errorOut = "Invalid ZIP buffer";
        return false;
    }

    // Locate End of Central Directory signature (0x06054b50) scanning backwards
    size_t eocdPos = std::string::npos;
    size_t minPos = (zipLen > 65557) ? (zipLen - 65557) : 0;
    for (size_t i = zipLen - 22;; --i) {
        if (readLe32(zipData + i) == 0x06054b50U) {
            eocdPos = i;
            break;
        }
        if (i == minPos) break;
    }
    if (eocdPos == std::string::npos) {
        errorOut = "ZIP EOCD signature not found";
        return false;
    }

    uint16_t entryCount = readLe16(zipData + eocdPos + 10);
    uint32_t cdSize = readLe32(zipData + eocdPos + 12);
    uint32_t cdOffset = readLe32(zipData + eocdPos + 16);
    const uint64_t cdEnd = static_cast<uint64_t>(cdOffset) + static_cast<uint64_t>(cdSize);
    if (cdEnd > static_cast<uint64_t>(zipLen)) {
        errorOut = "ZIP central directory out of bounds";
        return false;
    }

    // Cap total decompressed in-memory archive size (16 MB — protects 64 MB Old 2DS against corrupt/zip-bomb saves)
    constexpr uint64_t kMaxTotalUncompressedBytes = 16ULL * 1024ULL * 1024ULL;
    uint64_t totalUncompressed = 0;

    uint64_t pos = cdOffset;
    for (uint16_t idx = 0; idx < entryCount; ++idx) {
        if (pos + 46ULL > cdEnd || readLe32(zipData + pos) != 0x02014b50U) {
            errorOut = "Corrupt ZIP central directory entry";
            return false;
        }
        uint16_t method = readLe16(zipData + pos + 10);
        uint32_t expectedCrc = readLe32(zipData + pos + 16);
        uint32_t compSize = readLe32(zipData + pos + 20);
        uint32_t uncompSize = readLe32(zipData + pos + 24);
        uint16_t nameLen = readLe16(zipData + pos + 28);
        uint16_t extraLen = readLe16(zipData + pos + 30);
        uint16_t commentLen = readLe16(zipData + pos + 32);
        uint32_t localOffset = readLe32(zipData + pos + 42);

        uint64_t entryRecordLen = 46ULL + nameLen + extraLen + commentLen;
        if (pos + entryRecordLen > cdEnd) {
            errorOut = "Truncated ZIP central directory entry";
            return false;
        }
        std::string name(reinterpret_cast<const char*>(zipData + pos + 46), nameLen);
        pos += entryRecordLen;

        // Normalize Windows backslash separators before path safety & directory checks
        for (char& c : name) {
            if (c == '\\') c = '/';
        }
        // Skip directory entries
        if (!name.empty() && name.back() == '/') continue;
        if (!isSafeRelativePath(name)) {
            errorOut = "Unsafe ZIP entry path: " + name;
            return false;
        }

        if (static_cast<uint64_t>(localOffset) + 30ULL > static_cast<uint64_t>(zipLen) ||
            readLe32(zipData + localOffset) != 0x04034b50U) {
            errorOut = "Invalid ZIP local header";
            return false;
        }
        uint16_t lNameLen = readLe16(zipData + localOffset + 26);
        uint16_t lExtraLen = readLe16(zipData + localOffset + 28);
        uint64_t dataStart = static_cast<uint64_t>(localOffset) + 30ULL + lNameLen + lExtraLen;
        if (dataStart + static_cast<uint64_t>(compSize) > static_cast<uint64_t>(zipLen)) {
            errorOut = "ZIP entry data out of bounds";
            return false;
        }

        std::vector<uint8_t> content;
        if (method == 0) {
            if (totalUncompressed + compSize > kMaxTotalUncompressedBytes) {
                errorOut = "ZIP archive exceeds 16 MB in-memory safety limit";
                return false;
            }
            content.assign(zipData + dataStart, zipData + dataStart + compSize);
            totalUncompressed += content.size();
        } else if (method == 8) {
#ifdef ROMM3DS_HAS_ZLIB
            if (uncompSize > kMaxTotalUncompressedBytes ||
                totalUncompressed + uncompSize > kMaxTotalUncompressedBytes) {
                errorOut = "ZIP entry exceeds 16 MB in-memory safety limit";
                return false;
            }
            z_stream zs{};
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                errorOut = "zlib inflateInit2 failed";
                return false;
            }
            zs.next_in = const_cast<Bytef*>(zipData + dataStart);
            zs.avail_in = compSize;
            content.reserve(std::min<size_t>(uncompSize, 256u * 1024u));
            uint8_t chunk[16384];
            int ret = Z_OK;
            while (ret == Z_OK) {
                zs.next_out = chunk;
                zs.avail_out = sizeof(chunk);
                ret = inflate(&zs, Z_NO_FLUSH);
                size_t produced = sizeof(chunk) - zs.avail_out;
                if (produced > 0) {
                    if (totalUncompressed + content.size() + produced > kMaxTotalUncompressedBytes) {
                        inflateEnd(&zs);
                        errorOut = "ZIP inflate exceeded 16 MB safety limit";
                        return false;
                    }
                    content.insert(content.end(), chunk, chunk + produced);
                }
            }
            inflateEnd(&zs);
            if (ret != Z_STREAM_END) {
                errorOut = "zlib inflate failed on ZIP entry: " + name;
                return false;
            }
            totalUncompressed += content.size();
#else
            errorOut = "Deflate decompression requires zlib";
            return false;
#endif
        } else {
            errorOut = "Unsupported ZIP compression method: " + std::to_string(method);
            return false;
        }

        uint32_t actualCrc = crc32Compute(content.data(), content.size());
        if (actualCrc != expectedCrc) {
            errorOut = "ZIP CRC-32 mismatch on entry: " + name;
            return false;
        }

        outEntries.emplace_back(std::move(name), std::move(content));
    }
    return true;
}

ExtractedArchiveResult extractArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions,
    const ExtractProgressFn& progress
) {
    ExtractedArchiveResult res;
    StorageManager::mkdirRecursive(destDir);

#ifdef ROMM3DS_HAS_LIBARCHIVE
    struct archive* a = archive_read_new();
    archive_read_support_format_zip(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_tar(a);
    archive_read_support_filter_all(a);

    if (archive_read_open_filename(a, archivePath.c_str(), 65536) != ARCHIVE_OK) {
        res.errorMessage = archive_error_string(a) ? archive_error_string(a) : "Failed to open archive";
        archive_read_free(a);
        return res;
    }

    struct archive_entry* entry = nullptr;
    int filesExtracted = 0;
    int64_t totalBytes = 0;
    std::vector<uint8_t> buf(65536);
    std::vector<char> ioBuf(65536);

    int hr = ARCHIVE_EOF;
    while ((hr = archive_read_next_header(a, &entry)) == ARCHIVE_OK || hr == ARCHIVE_WARN) {
        const char* rawPath = archive_entry_pathname(entry);
        if (!rawPath) continue;
        std::string relPath(rawPath);
        for (char& c : relPath) {
            if (c == '\\') c = '/';
        }
        const auto ftype = archive_entry_filetype(entry);
        if (ftype == AE_IFDIR || (ftype != 0 && ftype != AE_IFREG) || (!relPath.empty() && relPath.back() == '/')) {
            continue;
        }
        if (!isSafeRelativePath(relPath)) {
            res.errorMessage = "Rejected unsafe archive path: " + relPath;
            archive_read_free(a);
            return res;
        }

        std::string outPath = destDir + "/" + relPath;
        size_t slash = outPath.rfind('/');
        if (slash != std::string::npos) {
            StorageManager::mkdirRecursive(outPath.substr(0, slash));
        }

        FILE* out = std::fopen(outPath.c_str(), "wb");
        if (!out) {
            res.errorMessage = "Cannot write extracted file: " + outPath;
            archive_read_free(a);
            return res;
        }
        std::setvbuf(out, ioBuf.data(), _IOFBF, ioBuf.size());

        la_ssize_t n;
        while ((n = archive_read_data(a, buf.data(), buf.size())) > 0) {
            if (std::fwrite(buf.data(), 1, static_cast<size_t>(n), out) != static_cast<size_t>(n)) {
                std::fclose(out);
                std::remove(outPath.c_str());
                res.errorMessage = "SD write error while extracting";
                archive_read_free(a);
                return res;
            }
            totalBytes += n;
            if (progress && !progress(filesExtracted, totalBytes)) {
                std::fclose(out);
                std::remove(outPath.c_str());
                res.errorMessage = "Extraction cancelled";
                archive_read_free(a);
                return res;
            }
        }
        bool flushOk = (std::fflush(out) == 0);
        bool closeOk = (std::fclose(out) == 0);
        if (n < 0 || !flushOk || !closeOk) {
            std::remove(outPath.c_str());
            res.errorMessage = (n < 0)
                ? (archive_error_string(a) ? archive_error_string(a) : "Archive decompression error")
                : "SD full or write error closing extracted file";
            archive_read_free(a);
            return res;
        }

        res.extractedFiles.push_back(outPath);
        ++filesExtracted;
    }

    if (hr != ARCHIVE_EOF) {
        res.errorMessage = archive_error_string(a) ? archive_error_string(a) : "Truncated or corrupt archive";
        archive_read_free(a);
        return res;
    }

    archive_read_free(a);
    res.primaryRomPath = pickPrimaryRomFile(res.extractedFiles, preferredExtensions);
    res.success = !res.extractedFiles.empty();
    if (!res.success && res.errorMessage.empty()) {
        res.errorMessage = "Archive contained no files";
    }
    return res;
#else
    // Built-in ZIP extraction fallback (for host tests without libarchive)
    std::vector<uint8_t> zipBytes;
    if (!StorageManager::readFileBytes(archivePath, zipBytes)) {
        res.errorMessage = "Cannot read archive: " + archivePath;
        return res;
    }
    std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
    if (!readZipEntriesFromMemory(zipBytes.data(), zipBytes.size(), entries, res.errorMessage)) {
        return res;
    }
    int count = 0;
    int64_t totalBytes = 0;
    for (const auto& kv : entries) {
        std::string outPath = destDir + "/" + kv.first;
        if (!StorageManager::writeFileAtomic(outPath, kv.second.data(), kv.second.size())) {
            res.errorMessage = "Failed to write " + outPath;
            return res;
        }
        res.extractedFiles.push_back(outPath);
        ++count;
        totalBytes += static_cast<int64_t>(kv.second.size());
        if (progress && !progress(count, totalBytes)) {
            res.errorMessage = "Extraction cancelled";
            return res;
        }
    }
    res.primaryRomPath = pickPrimaryRomFile(res.extractedFiles, preferredExtensions);
    res.success = !res.extractedFiles.empty();
    return res;
#endif
}

} // namespace romm3ds
