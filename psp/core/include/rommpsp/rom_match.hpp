#pragma once

#include <set>
#include <string>

namespace rommpsp {

struct RomFileTags {
    std::set<std::string> variants;
    std::set<std::string> regions;
    std::string revision;
    bool hasAnyTags = false;
};

std::string stripRomParenTags(const std::string& raw);
RomFileTags extractRomFileTags(const std::string& raw);
std::string titleWithDemoTag(const std::string& title, const std::string& fileName);
float scoreRomTitleSimilarity(const std::string& titleA, const std::string& titleB);

// Tag-aware ROM matcher (used for matching pre-existing SD ROMs to RomM library items)
float scoreRomFileMatch(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& localFileStem,
    const std::string& localHeaderTitle = {}
);

} // namespace rommpsp
