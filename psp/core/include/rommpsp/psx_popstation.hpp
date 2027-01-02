#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace rommpsp {

class RommApiClient;
struct RomDetail;
struct RomFileInfo;

struct PopsArtwork {
    std::vector<uint8_t> iconRgba;
    std::vector<uint8_t> backgroundRgba;
};

PopsArtwork fetchPopsArtwork(RommApiClient& api, const RomDetail& detail);
bool writePopsArtwork(FILE* out, const PopsArtwork& art, uint32_t& iconEnd, uint32_t& backgroundEnd);

struct PsxDiscTag {
    bool hasDisc = false;
    int discNumber = 0;        // 1..5 when hasDisc is true
    std::string baseKey;       // Normalized key with only the (Disc N) tag removed (keeps region & revision)
    std::string cleanStem;     // Original stem with only the (Disc N) tag removed
};

struct PsxSiblingDisc {
    int discNumber = 0;
    int64_t romId = 0;
    std::string fsNameNoExt;
};

// Parse a "(Disc N)" / "(Disk N)" / "[Disc N]" tag (N in 1..5) from a ROM title or filename stem.
PsxDiscTag parsePsxDiscTag(const std::string& nameOrStem);

// Collect all matching discs (2..5, sorted by discNumber ascending) from detail + detail.siblingRoms
// sharing the same base title, region, and revision. Returns empty if not a multi-disc set.
std::vector<PsxSiblingDisc> collectPsxSiblingDiscs(const RomDetail& detail);

// Collect 2..5 playable PS1 disc files from a multi-file RomDetail (detail.files), sorted by disc order.
// Prefers .chd files when present; returns empty if fewer than 2 discs are found.
std::vector<RomFileInfo> collectPsxMultiFileDiscs(const RomDetail& detail);

// Filter and sort local extracted paths to playable PS1 disc images (.chd/.bin/.img/.iso) in disc order.
std::vector<std::string> sortPsxDiscPaths(const std::vector<std::string>& paths);

struct PsxConvertResult {
    bool ok = false;
    bool cancelled = false;
    std::string discId;      // 9-char PlayStation Game ID (Disc 1 ID for multi-disc)
    std::string ebootPath;   // Output EBOOT.PBP path
    uint64_t totalSectors = 0;
    int discCount = 1;
    std::string errorMessage;
};

// Progress callback: (writtenBytes, totalBytes, stageText) -> return false to cancel
using PsxConvertProgressFn = std::function<bool(uint64_t doneBytes, uint64_t totalBytes, const std::string& stage)>;

// Per-disc provider for streaming multi-disc conversion (allows downloading & deleting one disc at a time).
// Must return true and set outDiscPath; set outCancelled=true if user cancelled.
using PsxDiscAcquireFn = std::function<bool(size_t discIndex, std::string& outDiscPath, bool& outCancelled, std::string& errorOut)>;
using PsxDiscReleaseFn = std::function<void(size_t discIndex, const std::string& discPath)>;

// Convert a PlayStation 1 disc image (.chd, .bin, .img, or .iso) into a native
// Sony POPS single-disc EBOOT.PBP with raw-DEFLATE blocks.
//
// dataPspPath: path to open-source DATA.PSP launcher PRX (e.g. ms0:/PSP/GAME/RomMulus/pops_data.psp)
// artwork: 80x80 ICON0 and 480x272 PIC1, falling back independently to the app artwork.
PsxConvertResult convertPsxDiscToPopsEboot(
    const std::string& inputDiscPath,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork = {},
    const PsxConvertProgressFn& onProgress = {}
);

// Convert 2..5 PlayStation 1 disc images into a native Sony POPS multi-disc
// PSTITLEIMG000000 EBOOT.PBP (supporting HOME -> Switch Discs and a shared memory card).
PsxConvertResult convertPsxMultiDiscToPopsEboot(
    size_t discCount,
    const PsxDiscAcquireFn& acquireDisc,
    const PsxDiscReleaseFn& releaseDisc,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork = {},
    const PsxConvertProgressFn& onProgress = {}
);

// Convenience wrapper for converting 2..5 already-present local disc files into a multi-disc EBOOT.PBP.
PsxConvertResult convertPsxDiscsToPopsEboot(
    const std::vector<std::string>& inputDiscPaths,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork = {},
    const PsxConvertProgressFn& onProgress = {}
);

// Extract a 9-character PlayStation Disc ID (e.g. "SLUS00594") from SYSTEM.CNF text.
// Returns empty string if no valid PlayStation boot ID is present.
std::string parsePsxDiscIdFromSystemCnf(const std::string& systemCnfText);

} // namespace rommpsp
