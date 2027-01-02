#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rommpsp {

struct ArchiveExtractResult {
    bool success = false;
    std::string primaryRomPath;
    std::vector<std::string> extractedFiles;
    std::string errorMessage;
};

using ExtractProgressFn = std::function<bool(int filesExtracted, int64_t bytesWritten)>;

bool isZipArchiveExtension(const std::string& fileName);
bool is7zArchiveExtension(const std::string& fileName);
bool isArchiveExtension(const std::string& fileName);

// Unified archive extractor supporting both .zip (streaming zlib STORE/DEFLATE) and .7z (LZMA/LZMA2/BCJ/Copy).
ArchiveExtractResult extractArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions = {},
    const ExtractProgressFn& progress = nullptr,
    const std::string& targetFileName = {}
);

// Streaming ZIP extractor using zlib (supports STORE & DEFLATE with tiny 16 KB RAM footprint —
// safely extracts 64-128 MB DS ROMs on DSi's 16 MB RAM without loading the archive into memory!).
// If targetFileName is non-empty, extracts ONLY matching entry (case-insensitive basename).
ArchiveExtractResult extractZipArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions = {},
    const ExtractProgressFn& progress = nullptr,
    const std::string& targetFileName = {}
);

// Extracts all files under `prefixDir` (e.g. "TempGBA/") from a ZIP archive into `destDir`,
// preserving relative subdirectories and skipping entries matching any lowercased `skipRelPrefixes`
// (exact relative path or directory prefix ending in '/'). Writes files atomically via ".part".
ArchiveExtractResult extractZipSubtree(
    const std::string& archivePath,
    const std::string& prefixDir,
    const std::string& destDir,
    const std::vector<std::string>& skipRelPrefixes = {},
    const std::string& primaryRelPath = {},
    const ExtractProgressFn& progress = nullptr
);

enum class PspSaveZipResult { Extracted, NoMatch, NeedFullArchive, Error };

// A nonzero offset means the file contains only the HTTP range at the end
// of the archive. Inspect its directory before downloading the entire ZIP.
PspSaveZipResult extractPspSaveZip(const std::string& archivePath, int64_t offset,
                                   const std::string& stagingDir, const std::string& discId,
                                   std::vector<std::string>& extractedFiles, std::string& errorOut);

ArchiveExtractResult extract7zArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions = {},
    const ExtractProgressFn& progress = nullptr,
    const std::string& targetFileName = {}
);

} // namespace rommpsp
