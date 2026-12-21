#pragma once

#include <string>
#include <utility>
#include <vector>

namespace romm3ds {

struct NormalizedServerAddress {
    bool valid = false;
    std::string scheme;
    std::string host;
    int port = 0;
    std::string basePath;
    std::string origin; // e.g. "https://romm.example.com" or "http://192.168.1.50:8080/romm"
    std::string errorMessage;
};

NormalizedServerAddress normalizeServerAddress(const std::string& rawInput);
std::string urlEncodeSegment(const std::string& value);
std::string urlEncodeQueryValue(const std::string& value);
std::string resolveRelativeUrl(const std::string& origin, const std::string& relativeOrAbsolute);
std::string buildApiUrl(
    const std::string& origin,
    const std::string& apiPath,
    const std::vector<std::pair<std::string, std::string>>& queryParams = {}
);
std::string buildRomContentUrl(
    const std::string& origin,
    int64_t romId,
    const std::string& fileName,
    const std::vector<int64_t>& fileIds = {}
);
std::string buildFirmwareContentUrl(
    const std::string& origin,
    int64_t firmwareId,
    const std::string& fileName
);

} // namespace romm3ds
