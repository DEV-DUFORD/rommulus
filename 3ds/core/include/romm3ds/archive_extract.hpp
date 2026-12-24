#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace romm3ds {

struct ExtractedArchiveResult {
    bool success = false;
    std::vector<std::string> extractedFiles;
    std::string primaryRomPath;
    std::string errorMessage;
};

using ExtractProgressFn = std::function<bool(int filesExtracted, int64_t bytesWritten)>;

// Checks if a file path has a supported archive extension (.zip, .7z).
bool isArchiveExtension(const std::string& path);

// Picks the best launchable ROM/CIA/NDS file from a list of extracted files,
// prioritizing preferredExtensions (e.g. {".gba", ".sfc", ".nds", ".cia", ".3ds"}).
std::string pickPrimaryRomFile(
    const std::vector<std::string>& files,
    const std::vector<std::string>& preferredExtensions
);

// Extracts a .zip or .7z archive into `destDir` with path-traversal protection.
// Uses libarchive on 3DS (handling both .zip and .7z LZMA/LZMA2) with a built-in
// pure-C++ stored/deflate ZIP fallback for minimal builds.
ExtractedArchiveResult extractArchive(
    const std::string& archivePath,
    const std::string& destDir,
    const std::vector<std::string>& preferredExtensions = {},
    const ExtractProgressFn& progress = nullptr
);

// Packs a list of (relativePath, bytes) entries into a deterministic uncompressed/deflated ZIP buffer.
// Used for packing Nintendo 3DS multi-file ARCHIVE_USER_SAVEDATA into RomM-compatible .zip saves!
bool createZipFromEntries(
    const std::vector<std::pair<std::string, std::vector<uint8_t>>>& entries,
    std::vector<uint8_t>& outZipBytes,
    std::string& errorOut
);

// Reads all file entries from a ZIP buffer into (relativePath, bytes) pairs.
// Used for restoring a RomM cloud .zip save back into Nintendo 3DS ARCHIVE_USER_SAVEDATA!
bool readZipEntriesFromMemory(
    const uint8_t* zipData,
    size_t zipLen,
    std::vector<std::pair<std::string, std::vector<uint8_t>>>& outEntries,
    std::string& errorOut
);

} // namespace romm3ds
