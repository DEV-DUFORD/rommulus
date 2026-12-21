#pragma once

#include <set>
#include <string>

namespace romm3ds {

struct RomFileTags {
    std::set<std::string> variants; // demo, kiosk, beta, proto, sample, trial, debug, hack, ...
    std::set<std::string> regions;  // usa, europe, japan, world, korea, ...
    std::string revision;           // e.g. "rev1", "rev2", "reva", "v1.1" (empty for base/Rev 0)
    bool hasAnyTags = false;
};

// Strips parenthetical (...) and bracket [...] tags from a ROM title or filename stem.
std::string stripRomParenTags(const std::string& raw);

// Extracts normalized variant, region, and revision tags from a ROM filename stem or title.
RomFileTags extractRomFileTags(const std::string& raw);

// Token-based normalized title similarity in [0.0, 1.0] (ignores parenthetical tags).
float scoreRomTitleSimilarity(const std::string& titleA, const std::string& titleB);

// Tag-aware Nintendo DS ROM matcher.
// Returns:
//   2.00f        : exact filename stem match (case-insensitive / sanitized)
//   [0.80, 1.50] : compatible title + tag match (higher = better region/revision fit)
//   0.00f        : incompatible variant (e.g. Demo/Kiosk vs Retail), region, revision, or low title similarity
float scoreNdsRomMatch(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& localFileStem,
    const std::string& localHeaderTitle = {}
);

// Helper for 3DS fuzzy SMDH matching: checks whether a RomM candidate has incompatible
// Demo/Kiosk/Beta/Proto tags relative to an installed 3DS title's SMDH names, and computes
// an optional region bonus from the 3DS CTR product code (e.g. "CTR-P-AJRE" -> 'E' = USA).
bool are3dsVariantTagsCompatible(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& smdhShortTitle,
    const std::string& smdhLongTitle
);

float regionBonusFor3dsProductCode(
    const std::string& romFsName,
    const std::string& productCode
);

} // namespace romm3ds
