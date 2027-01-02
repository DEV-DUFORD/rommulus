#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rommpsp {

struct ParamSfoInfo {
    bool valid = false;
    std::string discId;      // e.g. "ULUS10505", "SLUS00594"
    std::string title;       // Game title from SFO
    std::string category;    // "UG" (PSP UMD), "ME" (PS1 POPS), "MG" (Homebrew), "EG" (PSN)
    std::string discVersion; // e.g. "1.00"
};

// Parse raw Sony PARAM.SFO binary ("\x00PSF")
ParamSfoInfo parseParamSfo(const uint8_t* data, size_t size);

// Read PSP_GAME/PARAM.SFO directly inside an uncompressed .iso or zlib-compressed .cso (CISO)
ParamSfoInfo readPspIsoMetadata(const std::string& isoOrCsoPath);

// Read PARAM.SFO inside a PBP container (PS1 POPS EBOOT.PBP or Homebrew EBOOT.PBP)
ParamSfoInfo readPbpMetadata(const std::string& pbpPath);

// Check the POPS VMP container and embedded PS1 card layout, not the signature.
bool hasPopsVmpLayout(const std::vector<uint8_t>& bytes);
bool isPopsVmpPath(const std::string& path);
bool popsSaveInitialized(const std::string& cardPath);
bool isRawPsxCard(const std::vector<uint8_t>& bytes);
bool isBlankPsxCard(const std::vector<uint8_t>& raw);
bool unpackPopsVmp(std::vector<uint8_t>& bytes);

// Normalize a Sony product code (e.g. "ULUS-10505" -> "ULUS10505", "SLUS_005.94" -> "SLUS00594")
std::string normalizeSonyDiscId(const std::string& raw);

// Find all PSP SAVEDATA folders matching a DISC_ID prefix (e.g. ms0:/PSP/SAVEDATA/ULUS10505*)
std::vector<std::string> findPspSavedataFolders(const std::string& savedataRoot, const std::string& discId);

// Compute a deterministic canonical MD5 & total size across all matching PSP SAVEDATA/<DISC_ID>* folders
// (sorted by relative path, hashing relative path + file bytes so conflict detection is 100% reproducible!)
bool computePspSavedataDigest(
    const std::string& savedataRoot,
    const std::string& discId,
    std::string& outMd5Hex,
    int64_t& outTotalBytes,
    std::string& outNewestMtimeIso
);

// Pack matching PSP SAVEDATA/<DISC_ID>* folders into a standard ZIP archive (compatible with RomM & PPSSPP!)
// Paths inside ZIP are stored as "<FOLDER_NAME>/<FILE_NAME>" (e.g. "ULUS105050000/DATA.BIN").
bool packPspSavedataToZip(
    const std::string& savedataRoot,
    const std::string& discId,
    std::vector<uint8_t>& outZipBytes,
    std::string& errorOut
);

// RetroArch mupen64plus_next 296,960-byte unified N64 .srm <-> DaedalusX64 (.sav/.mpk/.sra/.fla) bridge!
inline constexpr size_t kN64RetroArchSrmSize = 296960;
bool n64UnpackSrmToDaedalus(const uint8_t* srmData, size_t srmSize, const std::string& daedalusSavPath);
bool n64PackDaedalusToSrm(const std::string& daedalusSavPath, std::vector<uint8_t>& outSrmBytes);

} // namespace rommpsp
