#include "rommpsp/archive_extract.hpp"
#include "rommpsp/psp_formats.hpp"
#include "rommpsp/storage.hpp"
#include "lzma_paged_dec.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef ROMMPSP_HAS_ZLIB
#include <zlib.h>
#endif

extern "C" {
#include "7z.h"
#include "7zAlloc.h"
#include "7zCrc.h"
#include "Lzma2Dec.h"
#include "LzmaDec.h"
}

namespace rommpsp {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string getExtensionLower(const std::string& name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos) return "";
    return toLowerAscii(name.substr(dot));
}

std::string getBaseName(const std::string& path) {
    size_t s1 = path.rfind('/');
    size_t s2 = path.rfind('\\');
    size_t pos = std::string::npos;
    if (s1 != std::string::npos && s2 != std::string::npos) pos = std::max(s1, s2);
    else if (s1 != std::string::npos) pos = s1;
    else pos = s2;
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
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

struct ZipCdEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
    uint32_t localHeaderOffset = 0;
};

bool readZipCentralDirectory(FILE* f, std::vector<ZipCdEntry>& outEntries, std::string& errorOut,
                             int64_t offset = 0, uint32_t maxDirectoryBytes = UINT32_MAX) {
    if (std::fseek(f, 0, SEEK_END) != 0) {
        errorOut = "Failed seeking ZIP archive";
        return false;
    }
    long fileLenSigned = std::ftell(f);
    if (fileLenSigned < 22) {
        errorOut = "Archive too small to be a ZIP";
        return false;
    }
    const uint64_t fileLen = static_cast<uint64_t>(fileLenSigned);

    // Locate End of Central Directory (EOCD) signature 0x06054b50 in last <= 65557 bytes
    long searchWindow = static_cast<long>(std::min<uint64_t>(fileLen, 65557ULL));
    std::vector<uint8_t> tail(static_cast<size_t>(searchWindow));
    if (std::fseek(f, fileLenSigned - searchWindow, SEEK_SET) != 0 ||
        std::fread(tail.data(), 1, tail.size(), f) != tail.size()) {
        errorOut = "Failed reading ZIP tail";
        return false;
    }

    long eocdPos = -1;
    for (long i = static_cast<long>(tail.size()) - 22; i >= 0; --i) {
        if (tail[static_cast<size_t>(i)] == 0x50 &&
            tail[static_cast<size_t>(i + 1)] == 0x4B &&
            tail[static_cast<size_t>(i + 2)] == 0x05 &&
            tail[static_cast<size_t>(i + 3)] == 0x06) {
            uint16_t commentLen = readLe16(tail.data() + i + 20);
            if (static_cast<size_t>(i) + 22u + commentLen == tail.size()) {
                eocdPos = i;
                break;
            }
        }
    }
    if (eocdPos < 0) {
        errorOut = "ZIP End-Of-Central-Directory not found";
        return false;
    }

    const uint8_t* eocd = tail.data() + eocdPos;
    uint16_t totalEntries = readLe16(eocd + 10);
    uint32_t cdSize = readLe32(eocd + 12);
    uint32_t cdOffset = readLe32(eocd + 16);

    // Reject ZIP64 sentinels & check 64-bit bounds + 32-bit fseek range
    if (totalEntries == 0xFFFFu || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
        errorOut = "ZIP64 archives are not supported on PSP";
        return false;
    }
    if (cdSize > maxDirectoryBytes) {
        errorOut = "ZIP directory too large for PSP";
        return false;
    }
    if (offset < 0 || cdOffset < offset || static_cast<uint64_t>(cdOffset) + cdSize > fileLen + offset ||
        cdOffset - offset > INT32_MAX) {
        errorOut = "Corrupted ZIP central directory bounds";
        return false;
    }

    if (std::fseek(f, static_cast<long>(cdOffset - offset), SEEK_SET) != 0) {
        errorOut = "Failed seeking ZIP central directory";
        return false;
    }

    // Cap pre-reservation strictly by physical central directory size (prevents OOM abort!)
    size_t maxPossibleEntries = std::min<size_t>(totalEntries, std::min<size_t>(cdSize / 46u, 4096u));
    outEntries.reserve(maxPossibleEntries);

    uint64_t consumed = 0;
    uint8_t hdr[46];
    uint16_t idx = 0;
    for (; idx < totalEntries && consumed + 46ULL <= cdSize; ++idx) {
        if (std::fread(hdr, 1, 46, f) != 46) break;
        if (readLe32(hdr) != 0x02014B50u) break;

        uint16_t method = readLe16(hdr + 10);
        uint32_t crc = readLe32(hdr + 16);
        uint32_t compSize = readLe32(hdr + 20);
        uint32_t uncompSize = readLe32(hdr + 24);
        uint16_t nameLen = readLe16(hdr + 28);
        uint16_t extraLen = readLe16(hdr + 30);
        uint16_t commentLen = readLe16(hdr + 32);
        uint32_t localOffset = readLe32(hdr + 42);

        uint64_t recBytes = 46ULL + nameLen + extraLen + commentLen;
        if (recBytes > static_cast<uint64_t>(cdSize) - consumed) break;

        std::string name(nameLen, '\0');
        if (nameLen > 0 && std::fread(&name[0], 1, nameLen, f) != nameLen) break;
        if (extraLen + commentLen > 0) {
            if (std::fseek(f, static_cast<long>(extraLen) + static_cast<long>(commentLen), SEEK_CUR) != 0) break;
        }
        consumed += recBytes;

        if (compSize == 0xFFFFFFFFu || uncompSize == 0xFFFFFFFFu || localOffset > static_cast<uint32_t>(INT32_MAX)) {
            continue; // Skip unsupported ZIP64 entry
        }
        if (!name.empty() && name.back() != '/' && name.back() != '\\') {
            ZipCdEntry e;
            e.name = std::move(name);
            e.method = method;
            e.crc32 = crc;
            e.compSize = compSize;
            e.uncompSize = uncompSize;
            e.localHeaderOffset = localOffset;
            outEntries.push_back(std::move(e));
        }
    }

    if (idx != totalEntries) {
        errorOut = "Incomplete ZIP central directory";
        return false;
    }
    if (outEntries.empty()) {
        errorOut = "ZIP archive contains no files";
        return false;
    }
    return true;
}

bool extractSingleZipEntry(
    FILE* zipFile,
    const ZipCdEntry& entry,
    const std::string& outPath,
    int filesSoFar,
    int64_t& totalWritten,
    const ExtractProgressFn& progress,
    std::string& errorOut
) {
    if (entry.method != 0 && entry.method != 8) {
        errorOut = "Unsupported ZIP compression method (only STORE/DEFLATE supported)";
        return false;
    }
    if (entry.localHeaderOffset > static_cast<uint32_t>(INT32_MAX)) {
        errorOut = "ZIP entry offset exceeds 32-bit range";
        return false;
    }

    if (std::fseek(zipFile, static_cast<long>(entry.localHeaderOffset), SEEK_SET) != 0) {
        errorOut = "Failed seeking ZIP local header";
        return false;
    }
    uint8_t lhdr[30];
    if (std::fread(lhdr, 1, 30, zipFile) != 30 || readLe32(lhdr) != 0x04034B50u) {
        errorOut = "Invalid ZIP local file header";
        return false;
    }
    uint16_t nameLen = readLe16(lhdr + 26);
    uint16_t extraLen = readLe16(lhdr + 28);
    if (std::fseek(zipFile, static_cast<long>(nameLen) + static_cast<long>(extraLen), SEEK_CUR) != 0) {
        errorOut = "Failed skipping ZIP local header extras";
        return false;
    }

    FILE* out = std::fopen(outPath.c_str(), "wb");
    if (!out) {
        errorOut = "Failed creating extracted file: " + outPath;
        return false;
    }

    constexpr size_t kChunk = 16384; // 16 KB streaming buffer (safe for DSi 16 MB RAM!)
    std::vector<uint8_t> inBuf(kChunk);
    std::vector<uint8_t> outBuf(kChunk);

    bool ok = true;
    uint64_t entryWritten = 0;
#ifdef ROMMPSP_HAS_ZLIB
    uLong runningCrc = crc32(0L, Z_NULL, 0);
#endif

    if (entry.method == 0) {
        // STORE (uncompressed)
        uint32_t rem = entry.compSize;
        while (rem > 0) {
            size_t want = std::min<size_t>(rem, kChunk);
            size_t got = std::fread(inBuf.data(), 1, want, zipFile);
            if (got == 0) {
                ok = false;
                errorOut = "Unexpected EOF in stored ZIP entry";
                break;
            }
            if (std::fwrite(inBuf.data(), 1, got, out) != got) {
                ok = false;
                errorOut = "SD write error while extracting ZIP";
                break;
            }
#ifdef ROMMPSP_HAS_ZLIB
            runningCrc = crc32(runningCrc, inBuf.data(), static_cast<uInt>(got));
#endif
            rem -= static_cast<uint32_t>(got);
            entryWritten += got;
            totalWritten += static_cast<int64_t>(got);
            if (progress && !progress(filesSoFar, totalWritten)) {
                ok = false;
                errorOut = "Cancelled";
                break;
            }
        }
    } else {
#ifdef ROMMPSP_HAS_ZLIB
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            std::fclose(out);
            StorageManager::removeFile(outPath);
            errorOut = "zlib inflateInit2 failed";
            return false;
        }
        uint32_t rem = entry.compSize;
        int zret = Z_OK;
        while (zret != Z_STREAM_END) {
            if (zs.avail_in == 0 && rem > 0) {
                size_t want = std::min<size_t>(rem, kChunk);
                size_t got = std::fread(inBuf.data(), 1, want, zipFile);
                if (got == 0) {
                    ok = false;
                    errorOut = "Unexpected EOF in deflated ZIP entry";
                    break;
                }
                rem -= static_cast<uint32_t>(got);
                zs.next_in = inBuf.data();
                zs.avail_in = static_cast<uInt>(got);
            }

            zs.next_out = outBuf.data();
            zs.avail_out = static_cast<uInt>(outBuf.size());
            zret = inflate(&zs, rem == 0 ? Z_FINISH : Z_NO_FLUSH);
            size_t produced = outBuf.size() - zs.avail_out;
            if (produced > 0) {
                if (std::fwrite(outBuf.data(), 1, produced, out) != produced) {
                    ok = false;
                    errorOut = "SD write error while decompressing ZIP";
                    break;
                }
                runningCrc = crc32(runningCrc, outBuf.data(), static_cast<uInt>(produced));
                entryWritten += produced;
                totalWritten += static_cast<int64_t>(produced);
                if (progress && !progress(filesSoFar, totalWritten)) {
                    ok = false;
                    errorOut = "Cancelled";
                    break;
                }
            }
            if (zret == Z_STREAM_END) break;
            if (zret == Z_BUF_ERROR && zs.avail_in == 0 && rem == 0 && produced == 0) {
                ok = false;
                errorOut = "Truncated deflated ZIP stream";
                break;
            }
            if (zret != Z_OK && zret != Z_BUF_ERROR) {
                ok = false;
                errorOut = "ZIP decompression error";
                break;
            }
        }
        inflateEnd(&zs);
        if (ok && zret != Z_STREAM_END) {
            ok = false;
            errorOut = "Incomplete ZIP stream";
        }
#else
        ok = false;
        errorOut = "zlib not enabled in this build";
#endif
    }

    if (ok && std::fflush(out) != 0) {
        ok = false;
        errorOut = "SD flush error while extracting ZIP";
    }
    if (std::fclose(out) != 0 && ok) {
        ok = false;
        errorOut = "SD close error while extracting ZIP";
    }

    if (ok && entryWritten != entry.uncompSize) {
        ok = false;
        errorOut = "ZIP extracted size mismatch";
    }
#ifdef ROMMPSP_HAS_ZLIB
    if (ok && entry.crc32 != 0 && static_cast<uint32_t>(runningCrc) != entry.crc32) {
        ok = false;
        errorOut = "ZIP CRC-32 checksum mismatch";
    }
#endif
    if (!ok) {
        StorageManager::removeFile(outPath);
    }
    return ok;
}

} // namespace

PspSaveZipResult extractPspSaveZip(const std::string& archivePath, int64_t offset,
                                   const std::string& stagingDir, const std::string& discId,
                                   std::vector<std::string>& extractedFiles, std::string& errorOut) {
    using Result = PspSaveZipResult;
    extractedFiles.clear();
    const std::string id = toLowerAscii(normalizeSonyDiscId(discId));
    if (id.size() != 9) {
        errorOut = "Missing PSP disc ID";
        return Result::Error;
    }
    FILE* f = std::fopen(archivePath.c_str(), "rb");
    if (!f) {
        errorOut = "Failed opening downloaded save";
        return Result::Error;
    }
    std::vector<ZipCdEntry> entries;
    if (!readZipCentralDirectory(f, entries, errorOut, offset, 512 * 1024)) {
        std::fclose(f);
        return offset ? Result::NeedFullArchive : Result::Error;
    }
    int64_t written = 0;
    for (const auto& entry : entries) {
        std::string path = entry.name;
        std::replace(path.begin(), path.end(), '\\', '/');
        // Native exports start with the save folder. RetroArch broker ZIPs
        // wrap it in saves/PPSSPP/PSP/SAVEDATA/ alongside NAND and manifests.
        const std::string lower = toLowerAscii(path);
        const size_t marker = lower.find("savedata/");
        if (marker != std::string::npos && (marker == 0 || path[marker - 1] == '/')) {
            path.erase(0, marker + 9);
        }
        const size_t slash = path.find('/');
        if (slash == std::string::npos || toLowerAscii(path.substr(0, id.size())) != id) continue;
        if (offset) {
            std::fclose(f);
            return Result::NeedFullArchive;
        }
        const auto folder = path.substr(0, slash);
        const auto name = path.substr(slash + 1);
        if (StorageManager::sanitizeFileName(folder) != folder || StorageManager::sanitizeFileName(name) != name ||
            !StorageManager::mkdirRecursive(stagingDir + "/" + folder)) {
            errorOut = "Invalid PSP save path or directory";
            std::fclose(f);
            return Result::Error;
        }
        if (StorageManager::fileExists(stagingDir + "/" + path)) {
            errorOut = "Duplicate PSP save file";
            std::fclose(f);
            return Result::Error;
        }
        if (!extractSingleZipEntry(f, entry, stagingDir + "/" + path, static_cast<int>(extractedFiles.size()),
                                   written, {}, errorOut)) {
            std::fclose(f);
            return Result::Error;
        }
        extractedFiles.push_back(path);
    }
    std::fclose(f);
    if (extractedFiles.empty()) {
        errorOut = "No savedata for " + discId + " in archive";
        return Result::NoMatch;
    }
    return Result::Extracted;
}

bool isZipArchiveExtension(const std::string& fileName) {
    return getExtensionLower(fileName) == ".zip";
}

bool is7zArchiveExtension(const std::string& fileName) {
    return getExtensionLower(fileName) == ".7z";
}

bool isArchiveExtension(const std::string& fileName) {
    return isZipArchiveExtension(fileName) || is7zArchiveExtension(fileName);
}

ArchiveExtractResult extractArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions,
    const ExtractProgressFn& progress,
    const std::string& targetFileName
) {
    if (is7zArchiveExtension(archivePath)) {
        return extract7zArchive(archivePath, destDir, preferredExtensions, progress, targetFileName);
    }
    return extractZipArchive(archivePath, destDir, preferredExtensions, progress, targetFileName);
}

ArchiveExtractResult extractZipArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions,
    const ExtractProgressFn& progress,
    const std::string& targetFileName
) {
    ArchiveExtractResult res;
    StorageManager::mkdirRecursive(destDir);

    FILE* f = std::fopen(archivePath.c_str(), "rb");
    if (!f) {
        res.errorMessage = "Cannot open ZIP archive: " + archivePath;
        return res;
    }

    std::vector<ZipCdEntry> entries;
    if (!readZipCentralDirectory(f, entries, res.errorMessage)) {
        std::fclose(f);
        return res;
    }

    // Filter down to target entry (or preferred ROM entry) so we don't waste SD space/time on READMEs
    std::vector<const ZipCdEntry*> toExtract;
    if (!targetFileName.empty()) {
        std::string wantLow = toLowerAscii(targetFileName);
        for (const auto& e : entries) {
            if (toLowerAscii(getBaseName(e.name)) == wantLow) {
                toExtract.push_back(&e);
                break;
            }
        }
        if (toExtract.empty()) {
            std::fclose(f);
            res.errorMessage = "Target entry not found in ZIP: " + targetFileName;
            return res;
        }
    } else if (!preferredExtensions.empty()) {
        // Pick all entries matching preferredExtensions; fall back to largest file
        for (const auto& e : entries) {
            std::string ext = getExtensionLower(e.name);
            for (const auto& pref : preferredExtensions) {
                if (ext == toLowerAscii(pref)) {
                    toExtract.push_back(&e);
                    break;
                }
            }
        }
        if (toExtract.empty()) {
            const ZipCdEntry* largest = &entries.front();
            for (const auto& e : entries) {
                if (e.uncompSize > largest->uncompSize) largest = &e;
            }
            toExtract.push_back(largest);
        }
    } else {
        for (const auto& e : entries) toExtract.push_back(&e);
    }

    int64_t totalWritten = 0;
    int extractedCount = 0;
    for (const ZipCdEntry* e : toExtract) {
        std::string base = StorageManager::sanitizeFileName(getBaseName(e->name));
        if (base.empty()) continue;
        std::string outPath = destDir + "/" + base;
        if (!extractSingleZipEntry(f, *e, outPath, extractedCount, totalWritten, progress, res.errorMessage)) {
            std::fclose(f);
            return res;
        }
        ++extractedCount;
        res.extractedFiles.push_back(outPath);
        if (res.primaryRomPath.empty()) {
            res.primaryRomPath = outPath;
        }
    }

    std::fclose(f);
    if (res.extractedFiles.empty()) {
        res.errorMessage = "No matching files extracted from ZIP";
        return res;
    }
    res.success = true;
    return res;
}

ArchiveExtractResult extractZipSubtree(
    const std::string& archivePath,
    const std::string& prefixDir,
    const std::string& destDir,
    const std::vector<std::string>& skipRelPrefixes,
    const std::string& primaryRelPath,
    const ExtractProgressFn& progress
) {
    ArchiveExtractResult res;
    if (!StorageManager::mkdirRecursive(destDir)) {
        res.errorMessage = "Cannot create directory: " + destDir;
        return res;
    }

    FILE* f = std::fopen(archivePath.c_str(), "rb");
    if (!f) {
        res.errorMessage = "Cannot open ZIP archive: " + archivePath;
        return res;
    }

    std::vector<ZipCdEntry> entries;
    if (!readZipCentralDirectory(f, entries, res.errorMessage)) {
        std::fclose(f);
        return res;
    }

    std::string normPrefix = prefixDir;
    std::replace(normPrefix.begin(), normPrefix.end(), '\\', '/');
    while (!normPrefix.empty() && normPrefix.front() == '/') normPrefix.erase(normPrefix.begin());
    if (!normPrefix.empty() && normPrefix.back() != '/') normPrefix.push_back('/');
    const std::string normPrefixLow = toLowerAscii(normPrefix);

    std::vector<std::string> skipLow;
    skipLow.reserve(skipRelPrefixes.size());
    for (std::string s : skipRelPrefixes) {
        std::replace(s.begin(), s.end(), '\\', '/');
        while (!s.empty() && s.front() == '/') s.erase(s.begin());
        if (!s.empty()) skipLow.push_back(toLowerAscii(s));
    }

    std::string primaryLow = primaryRelPath;
    std::replace(primaryLow.begin(), primaryLow.end(), '\\', '/');
    while (!primaryLow.empty() && primaryLow.front() == '/') primaryLow.erase(primaryLow.begin());
    primaryLow = toLowerAscii(primaryLow);

    int64_t totalWritten = 0;
    int extractedCount = 0;
    for (const auto& entry : entries) {
        std::string normName = entry.name;
        std::replace(normName.begin(), normName.end(), '\\', '/');
        while (!normName.empty() && normName.front() == '/') normName.erase(normName.begin());
        if (normName.empty() || normName.back() == '/') continue;

        const std::string normNameLow = toLowerAscii(normName);
        if (!normPrefixLow.empty()) {
            if (normNameLow.size() <= normPrefixLow.size() ||
                normNameLow.compare(0, normPrefixLow.size(), normPrefixLow) != 0) {
                continue;
            }
        }
        const std::string rel = normName.substr(normPrefixLow.size());
        const std::string relLow = normNameLow.substr(normPrefixLow.size());

        bool skip = false;
        for (const auto& pat : skipLow) {
            if (pat.back() == '/') {
                if (relLow.rfind(pat, 0) == 0) { skip = true; break; }
            } else if (relLow == pat) {
                skip = true;
                break;
            }
        }
        if (skip) continue;

        // Validate every relative path segment against traversal or invalid characters.
        std::string safeRel;
        bool validPath = !rel.empty();
        size_t pos = 0;
        while (validPath && pos < rel.size()) {
            size_t slash = rel.find('/', pos);
            std::string seg = (slash == std::string::npos) ? rel.substr(pos) : rel.substr(pos, slash - pos);
            if (seg.empty() || seg == "." || seg == ".." || seg.find(':') != std::string::npos) {
                validPath = false;
                break;
            }
            if (!safeRel.empty()) safeRel.push_back('/');
            safeRel += seg;
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
        if (!validPath) {
            std::fclose(f);
            res.errorMessage = "Unsafe path in ZIP archive: " + entry.name;
            return res;
        }

        const std::string outPath = destDir + "/" + safeRel;
        const size_t lastSlash = outPath.rfind('/');
        if (lastSlash != std::string::npos && !StorageManager::mkdirRecursive(outPath.substr(0, lastSlash))) {
            std::fclose(f);
            res.errorMessage = "Cannot create directory for: " + safeRel;
            return res;
        }

        const std::string partPath = outPath + ".part";
        if (!extractSingleZipEntry(f, entry, partPath, extractedCount, totalWritten, progress, res.errorMessage)) {
            StorageManager::removeFile(partPath);
            std::fclose(f);
            return res;
        }

        // Crash-safe replace so a cancelled/failed reinstall never corrupts an existing EBOOT.PBP.
        const std::string oldPath = outPath + ".old";
        const bool hadExisting = StorageManager::fileExists(outPath);
        if (hadExisting) {
            StorageManager::removeFile(oldPath);
            if (std::rename(outPath.c_str(), oldPath.c_str()) != 0) {
                StorageManager::removeFile(partPath);
                std::fclose(f);
                res.errorMessage = "Failed replacing file: " + safeRel;
                return res;
            }
        }
        if (std::rename(partPath.c_str(), outPath.c_str()) != 0) {
            if (hadExisting) std::rename(oldPath.c_str(), outPath.c_str());
            StorageManager::removeFile(partPath);
            std::fclose(f);
            res.errorMessage = "Failed finalizing extracted file: " + safeRel;
            return res;
        }
        if (hadExisting) StorageManager::removeFile(oldPath);

        ++extractedCount;
        res.extractedFiles.push_back(outPath);
        if (!primaryLow.empty() && relLow == primaryLow) {
            res.primaryRomPath = outPath;
        } else if (primaryLow.empty() && res.primaryRomPath.empty()) {
            res.primaryRomPath = outPath;
        }
    }

    std::fclose(f);
    if (res.extractedFiles.empty() || (!primaryLow.empty() && res.primaryRomPath.empty())) {
        res.errorMessage = primaryLow.empty()
            ? "No matching files extracted from ZIP"
            : ("Target entry not found in ZIP: " + primaryRelPath);
        return res;
    }
    res.success = true;
    return res;
}

namespace {

struct StdioSeekInStream {
    ISeekInStream vt;
    FILE* file = nullptr;
};

SRes stdioRead(ISeekInStreamPtr pp, void* buf, size_t* size) {
    const auto* p = reinterpret_cast<const StdioSeekInStream*>(pp);
    if (*size == 0) return SZ_OK;
    *size = std::fread(buf, 1, *size, p->file);
    return std::ferror(p->file) ? SZ_ERROR_READ : SZ_OK;
}

SRes stdioSeek(ISeekInStreamPtr pp, Int64* pos, ESzSeek origin) {
    const auto* p = reinterpret_cast<const StdioSeekInStream*>(pp);
    if (!pos || *pos < static_cast<Int64>(INT32_MIN) || *pos > static_cast<Int64>(INT32_MAX)) {
        return SZ_ERROR_FAIL;
    }
    int whence = SEEK_SET;
    if (origin == SZ_SEEK_CUR) whence = SEEK_CUR;
    else if (origin == SZ_SEEK_END) whence = SEEK_END;
    if (std::fseek(p->file, static_cast<long>(*pos), whence) != 0) return SZ_ERROR_FAIL;
    long cur = std::ftell(p->file);
    if (cur < 0) return SZ_ERROR_FAIL;
    *pos = static_cast<Int64>(cur);
    return SZ_OK;
}

bool verifyFileCrc32(const std::string& path, UInt32 expectedCrc) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    // Heap-allocate CRC buffer so we never overflow DSi ARM9's 9.6 KB DTCM stack!
    constexpr size_t kBufLen = 4096;
    auto* buf = static_cast<uint8_t*>(std::malloc(kBufLen));
    if (!buf) {
        std::fclose(f);
        return false;
    }
    UInt32 crc = CRC_INIT_VAL;
    bool ok = true;
    while (true) {
        size_t n = std::fread(buf, 1, kBufLen, f);
        if (n > 0) crc = CrcUpdate(crc, buf, n);
        if (n < kBufLen) {
            if (std::ferror(f)) ok = false;
            break;
        }
    }
    std::free(buf);
    std::fclose(f);
    return ok && (CRC_GET_DIGEST(crc) == expectedCrc);
}

std::string utf16ToAscii(const UInt16* utf16, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len && utf16[i] != 0; ++i) {
        UInt16 ch = utf16[i];
        out.push_back((ch >= 0x20 && ch < 0x7F) ? static_cast<char>(ch) : '_');
    }
    return out;
}

enum class Stream7zResult {
    Succeeded,
    UnsupportedFormat,
    FailedOrCancelled
};

// Streaming single-codec LZMA/LZMA2 path for >4 MB GBA/DS .7z ROMs so we never
// allocate a 16-32 MB full uncompressed buffer in DSi's 16 MB RAM!
Stream7zResult tryStream7zFolderToFile(
    const CSzArEx& db,
    FILE* archiveFile,
    UInt32 fileIndex,
    const std::string& outPath,
    const ExtractProgressFn& progress,
    std::string& errorOut
) {
    UInt32 folderIndex = db.FileToFolder[fileIndex];
    if (folderIndex == static_cast<UInt32>(-1)) return Stream7zResult::UnsupportedFormat;

    CSzFolder folder;
    CSzData sd;
    const Byte* data = db.db.CodersData + db.db.FoCodersOffsets[folderIndex];
    sd.Data = data;
    sd.Size = db.db.FoCodersOffsets[folderIndex + 1] - db.db.FoCodersOffsets[folderIndex];
    if (SzGetNextFolderItem(&folder, &sd) != SZ_OK) return Stream7zResult::UnsupportedFormat;

    // Only stream simple single-coder LZMA (0x030101) or LZMA2 (0x21) folders with target at offset 0
    if (folder.NumCoders != 1 || folder.NumPackStreams != 1) return Stream7zResult::UnsupportedFormat;
    const CSzCoderInfo& coder = folder.Coders[0];
    const bool isLzma = (coder.MethodID == 0x030101u && coder.PropsSize == 5);
    const bool isLzma2 = (coder.MethodID == 0x21u && coder.PropsSize == 1);
    if (!isLzma && !isLzma2) return Stream7zResult::UnsupportedFormat;

    UInt32 startFile = db.FolderToFile[folderIndex];
    if (startFile != fileIndex) return Stream7zResult::UnsupportedFormat;

    UInt64 packOffset = db.dataPos + db.db.PackPositions[db.db.FoStartPackStreamIndex[folderIndex]];
    UInt64 packSize = db.db.PackPositions[db.db.FoStartPackStreamIndex[folderIndex] + 1] -
                      db.db.PackPositions[db.db.FoStartPackStreamIndex[folderIndex]];
    UInt64 uncompSize = SzArEx_GetFileSize(&db, fileIndex);
    UInt64 folderUnpackSize = SzAr_GetFolderUnpackSize(&db.db, folderIndex);
    const bool singleFileFolder = (uncompSize == folderUnpackSize);
    const bool hasExpectedCrc = (SzBitWithVals_Check(&db.CRCs, fileIndex) != 0);
    const UInt32 expectedCrc = hasExpectedCrc ? db.CRCs.Vals[fileIndex] : 0u;

    if (packOffset > static_cast<UInt64>(INT32_MAX) ||
        std::fseek(archiveFile, static_cast<long>(packOffset), SEEK_SET) != 0) {
        errorOut = "Failed seeking 7z stream";
        return Stream7zResult::FailedOrCancelled;
    }

    // Check dictionary size: if dictionary > 4 MB (e.g. LZMA2:24 = 16 MB or LZMA2:25 = 32 MB on GBA .7z!),
    // go straight to our hybrid RAM + SD-file paged LZMA/LZMA2 decoder (~6.2 MB peak RAM!).
    uint32_t dictSize = 0;
    if (isLzma) {
        const Byte* props = db.db.CodersData + db.db.FoCodersOffsets[folderIndex] + coder.PropsOffset;
        dictSize = readLe32(props + 1);
    } else {
        const Byte prop = (db.db.CodersData + db.db.FoCodersOffsets[folderIndex] + coder.PropsOffset)[0];
        if (prop <= 40) {
            dictSize = (prop == 40) ? 0xFFFFFFFFu : ((2u | (prop & 1u)) << (prop / 2u + 11u));
        }
    }
    if (dictSize > 4u * 1024u * 1024u) {
        auto pagedProg = [&](int64_t written) -> bool {
            return progress ? progress(0, written) : true;
        };
        bool pagedOk = isLzma2
            ? decodeLzma2PagedToFile(archiveFile, packSize, uncompSize, outPath, pagedProg, errorOut)
            : decodeLzma1PagedToFile(archiveFile, packSize, uncompSize,
                                     db.db.CodersData + db.db.FoCodersOffsets[folderIndex] + coder.PropsOffset,
                                     outPath, pagedProg, errorOut);
        if (pagedOk && hasExpectedCrc && !verifyFileCrc32(outPath, expectedCrc)) {
            StorageManager::removeFile(outPath);
            errorOut = "7z CRC-32 mismatch (corrupt archive)";
            pagedOk = false;
        }
        return pagedOk ? Stream7zResult::Succeeded : Stream7zResult::FailedOrCancelled;
    }

    FILE* out = std::fopen(outPath.c_str(), "wb");
    if (!out) {
        errorOut = "Failed creating output ROM: " + outPath;
        return Stream7zResult::FailedOrCancelled;
    }

    static const ISzAlloc kAlloc = {SzAlloc, SzFree};
    constexpr size_t kBufSize = 16384;
    std::vector<Byte> inBuf(kBufSize);
    std::vector<Byte> outBuf(kBufSize);
    size_t inPos = 0, inSize = 0;
    UInt64 packRem = packSize;
    UInt64 outRem = uncompSize;
    int64_t writtenTotal = 0;
    UInt32 runningCrc = CRC_INIT_VAL;
    bool ok = true;

    if (isLzma) {
        CLzmaDec dec;
        LzmaDec_Construct(&dec);
        const Byte* props = db.db.CodersData + db.db.FoCodersOffsets[folderIndex] + coder.PropsOffset;
        if (LzmaDec_Allocate(&dec, props, 5, &kAlloc) != SZ_OK) {
            std::fclose(out);
            StorageManager::removeFile(outPath);
            errorOut = "Not enough RAM for 7z LZMA dictionary";
            return Stream7zResult::FailedOrCancelled;
        }
        LzmaDec_Init(&dec);
        while (outRem > 0 && ok) {
            if (inPos == inSize && packRem > 0) {
                size_t want = static_cast<size_t>(std::min<UInt64>(packRem, inBuf.size()));
                inSize = std::fread(inBuf.data(), 1, want, archiveFile);
                inPos = 0;
                packRem -= inSize;
                if (inSize == 0) { ok = false; errorOut = "Unexpected EOF in 7z LZMA stream"; break; }
            }
            SizeT inProc = inSize - inPos;
            SizeT outProc = static_cast<SizeT>(std::min<UInt64>(outRem, outBuf.size()));
            ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
            ELzmaFinishMode fmode = (singleFileFolder && outRem <= outBuf.size()) ? LZMA_FINISH_END : LZMA_FINISH_ANY;
            SRes r = LzmaDec_DecodeToBuf(&dec, outBuf.data(), &outProc, inBuf.data() + inPos, &inProc, fmode, &status);
            inPos += inProc;
            if (outProc > 0) {
                if (std::fwrite(outBuf.data(), 1, outProc, out) != outProc) { ok = false; errorOut = "SD write error"; break; }
                runningCrc = CrcUpdate(runningCrc, outBuf.data(), outProc);
                outRem -= outProc;
                writtenTotal += static_cast<int64_t>(outProc);
                if (progress && !progress(0, writtenTotal)) { ok = false; errorOut = "Cancelled"; break; }
            }
            if (r != SZ_OK || (inProc == 0 && outProc == 0)) {
                ok = (r == SZ_OK && outRem == 0);
                if (!ok && errorOut.empty()) errorOut = "Corrupted 7z LZMA stream";
                break;
            }
        }
        LzmaDec_Free(&dec, &kAlloc);
    } else {
        CLzma2Dec dec;
        Lzma2Dec_Construct(&dec);
        const Byte prop = (db.db.CodersData + db.db.FoCodersOffsets[folderIndex] + coder.PropsOffset)[0];
        if (Lzma2Dec_Allocate(&dec, prop, &kAlloc) != SZ_OK) {
            std::fclose(out);
            StorageManager::removeFile(outPath);
            errorOut = "Not enough RAM for 7z LZMA2 dictionary";
            return Stream7zResult::FailedOrCancelled;
        }
        Lzma2Dec_Init(&dec);
        while (outRem > 0 && ok) {
            if (inPos == inSize && packRem > 0) {
                size_t want = static_cast<size_t>(std::min<UInt64>(packRem, inBuf.size()));
                inSize = std::fread(inBuf.data(), 1, want, archiveFile);
                inPos = 0;
                packRem -= inSize;
                if (inSize == 0) { ok = false; errorOut = "Unexpected EOF in 7z LZMA2 stream"; break; }
            }
            SizeT inProc = inSize - inPos;
            SizeT outProc = static_cast<SizeT>(std::min<UInt64>(outRem, outBuf.size()));
            ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
            ELzmaFinishMode fmode = (singleFileFolder && outRem <= outBuf.size()) ? LZMA_FINISH_END : LZMA_FINISH_ANY;
            SRes r = Lzma2Dec_DecodeToBuf(&dec, outBuf.data(), &outProc, inBuf.data() + inPos, &inProc, fmode, &status);
            inPos += inProc;
            if (outProc > 0) {
                if (std::fwrite(outBuf.data(), 1, outProc, out) != outProc) { ok = false; errorOut = "SD write error"; break; }
                runningCrc = CrcUpdate(runningCrc, outBuf.data(), outProc);
                outRem -= outProc;
                writtenTotal += static_cast<int64_t>(outProc);
                if (progress && !progress(0, writtenTotal)) { ok = false; errorOut = "Cancelled"; break; }
            }
            if (r != SZ_OK || (inProc == 0 && outProc == 0)) {
                ok = (r == SZ_OK && outRem == 0);
                if (!ok && errorOut.empty()) errorOut = "Corrupted 7z LZMA2 stream";
                break;
            }
        }
        Lzma2Dec_Free(&dec, &kAlloc);
    }

    if (ok && hasExpectedCrc && CRC_GET_DIGEST(runningCrc) != expectedCrc) {
        ok = false;
        errorOut = "7z CRC-32 mismatch (corrupt archive)";
    }
    if (ok && std::fflush(out) != 0) ok = false;
    if (std::fclose(out) != 0) ok = false;
    if (!ok) StorageManager::removeFile(outPath);
    return ok ? Stream7zResult::Succeeded : Stream7zResult::FailedOrCancelled;
}

} // namespace

ArchiveExtractResult extract7zArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions,
    const ExtractProgressFn& progress,
    const std::string& targetFileName
) {
    ArchiveExtractResult res;
    StorageManager::mkdirRecursive(destDir);

    static bool sCrcInit = false;
    if (!sCrcInit) {
        CrcGenerateTable();
        sCrcInit = true;
    }

    FILE* f = std::fopen(archivePath.c_str(), "rb");
    if (!f) {
        res.errorMessage = "Cannot open 7z archive: " + archivePath;
        return res;
    }

    StdioSeekInStream fileStream{};
    fileStream.vt.Read = stdioRead;
    fileStream.vt.Seek = stdioSeek;
    fileStream.file = f;

    CLookToRead2 lookStream{};
    std::vector<Byte> lookBuf(16384);
    LookToRead2_CreateVTable(&lookStream, False);
    lookStream.buf = lookBuf.data();
    lookStream.bufSize = lookBuf.size();
    lookStream.realStream = &fileStream.vt;
    LookToRead2_INIT(&lookStream);

    static const ISzAlloc kAlloc = {SzAlloc, SzFree};
    CSzArEx db;
    SzArEx_Init(&db);

    SRes sres = SzArEx_Open(&db, &lookStream.vt, &kAlloc, &kAlloc);
    if (sres != SZ_OK) {
        SzArEx_Free(&db, &kAlloc);
        std::fclose(f);
        res.errorMessage = "Invalid or corrupted 7z archive";
        return res;
    }

    // Enumerate files inside the 7z archive
    struct Entry7z { UInt32 idx; std::string name; UInt64 size; };
    std::vector<Entry7z> entries;
    std::vector<UInt16> nameBuf;
    for (UInt32 i = 0; i < db.NumFiles; ++i) {
        if (SzArEx_IsDir(&db, i)) continue;
        size_t len = SzArEx_GetFileNameUtf16(&db, i, nullptr);
        nameBuf.resize(len);
        SzArEx_GetFileNameUtf16(&db, i, nameBuf.data());
        entries.push_back({i, utf16ToAscii(nameBuf.data(), len), SzArEx_GetFileSize(&db, i)});
    }

    if (entries.empty()) {
        SzArEx_Free(&db, &kAlloc);
        std::fclose(f);
        res.errorMessage = "7z archive contains no files";
        return res;
    }

    // Select matching entry
    const Entry7z* chosen = nullptr;
    if (!targetFileName.empty()) {
        std::string wantLow = toLowerAscii(targetFileName);
        for (const auto& e : entries) {
            if (toLowerAscii(getBaseName(e.name)) == wantLow) { chosen = &e; break; }
        }
        if (!chosen) {
            SzArEx_Free(&db, &kAlloc);
            std::fclose(f);
            res.errorMessage = "Target entry not found in 7z: " + targetFileName;
            return res;
        }
    } else if (!preferredExtensions.empty()) {
        for (const auto& e : entries) {
            std::string ext = getExtensionLower(e.name);
            for (const auto& pref : preferredExtensions) {
                if (ext == toLowerAscii(pref)) { chosen = &e; break; }
            }
            if (chosen) break;
        }
    }
    if (!chosen) {
        chosen = &entries.front();
        for (const auto& e : entries) {
            if (e.size > chosen->size) chosen = &e;
        }
    }

    std::string base = StorageManager::sanitizeFileName(getBaseName(chosen->name));
    std::string outPath = destDir + "/" + base;
    if (progress && !progress(0, 0)) {
        SzArEx_Free(&db, &kAlloc);
        std::fclose(f);
        res.errorMessage = "Cancelled";
        return res;
    }

    bool ok = false;
    bool allowInMemFallback = true;
    // Try streaming / paged extraction first for large (>4 MB) single-codec ROMs (handles 16-32 MB GBA .7z!)
    if (chosen->size > 4ULL * 1024ULL * 1024ULL) {
        Stream7zResult sr = tryStream7zFolderToFile(db, f, chosen->idx, outPath, progress, res.errorMessage);
        if (sr == Stream7zResult::Succeeded) {
            ok = true;
            allowInMemFallback = false;
        } else if (sr == Stream7zResult::FailedOrCancelled) {
            allowInMemFallback = false;
        }
    }

    if (!ok && allowInMemFallback) {
        // Standard SzArEx_Extract handles all 7z codecs/filters cleanly for <= ~6 MB ROMs!
        UInt32 blockIndex = 0xFFFFFFFFu;
        Byte* outBuffer = nullptr;
        size_t outBufferSize = 0;
        size_t offset = 0;
        size_t outSizeProcessed = 0;

        sres = SzArEx_Extract(
            &db, &lookStream.vt, chosen->idx,
            &blockIndex, &outBuffer, &outBufferSize,
            &offset, &outSizeProcessed,
            &kAlloc, &kAlloc
        );
        if (sres == SZ_OK && outBuffer) {
            FILE* out = std::fopen(outPath.c_str(), "wb");
            if (out) {
                ok = (std::fwrite(outBuffer + offset, 1, outSizeProcessed, out) == outSizeProcessed);
                if (ok && std::fflush(out) != 0) ok = false;
                if (std::fclose(out) != 0) ok = false;
                if (ok && progress) progress(1, static_cast<int64_t>(outSizeProcessed));
            }
            if (!ok) {
                StorageManager::removeFile(outPath);
                res.errorMessage = "SD write error while extracting 7z";
            }
        } else {
            res.errorMessage = "7z decompression failed (too large for DSi RAM?)";
        }
        IAlloc_Free(&kAlloc, outBuffer);
    }

    SzArEx_Free(&db, &kAlloc);
    std::fclose(f);

    if (!ok) return res;
    res.extractedFiles.push_back(outPath);
    res.primaryRomPath = outPath;
    res.success = true;
    return res;
}

} // namespace rommpsp
