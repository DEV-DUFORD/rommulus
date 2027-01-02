#include "rommpsp/romm_url.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace rommpsp {

namespace {

std::string trimWhitespace(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool isUnreservedUrlChar(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.' || c == '~';
}

} // namespace

NormalizedServerAddress normalizeServerAddress(const std::string& rawInput) {
    NormalizedServerAddress result;
    std::string s = trimWhitespace(rawInput);
    if (s.empty()) {
        result.errorMessage = "Server address is empty";
        return result;
    }

    // Default to https:// if scheme omitted
    size_t schemePos = s.find("://");
    if (schemePos == std::string::npos) {
        s = "https://" + s;
        schemePos = 5;
    }

    result.scheme = toLowerCopy(s.substr(0, schemePos));
    if (result.scheme != "http" && result.scheme != "https") {
        result.errorMessage = "URL scheme must be http or https";
        return result;
    }

    size_t authorityStart = schemePos + 3;
    if (authorityStart >= s.size()) {
        result.errorMessage = "Missing hostname";
        return result;
    }

    // Strip query / fragment
    size_t cutPos = s.find_first_of("?#", authorityStart);
    if (cutPos != std::string::npos) {
        s = s.substr(0, cutPos);
    }

    size_t pathStart = s.find('/', authorityStart);
    std::string authority = (pathStart == std::string::npos)
        ? s.substr(authorityStart)
        : s.substr(authorityStart, pathStart - authorityStart);
    std::string path = (pathStart == std::string::npos) ? "" : s.substr(pathStart);

    if (authority.empty()) {
        result.errorMessage = "Missing hostname";
        return result;
    }

    // Reject embedded credentials
    if (authority.find('@') != std::string::npos) {
        result.errorMessage = "Do not include credentials in the server URL";
        return result;
    }

    // Parse host[:port] (supporting IPv6 [::1]:8080)
    if (authority.front() == '[') {
        size_t closeBracket = authority.find(']');
        if (closeBracket == std::string::npos) {
            result.errorMessage = "Invalid IPv6 host syntax";
            return result;
        }
        result.host = authority.substr(0, closeBracket + 1);
        if (closeBracket + 1 < authority.size()) {
            if (authority[closeBracket + 1] != ':') {
                result.errorMessage = "Invalid port separator";
                return result;
            }
            std::string portStr = authority.substr(closeBracket + 2);
            char* endp = nullptr;
            long parsed = std::strtol(portStr.c_str(), &endp, 10);
            if (!endp || *endp != '\0' || portStr.empty()) {
                result.errorMessage = "Invalid port number";
                return result;
            }
            result.port = static_cast<int>(parsed);
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            result.host = toLowerCopy(authority.substr(0, colon));
            std::string portStr = authority.substr(colon + 1);
            if (portStr.empty()) {
                result.errorMessage = "Empty port number";
                return result;
            }
            for (char c : portStr) {
                if (!std::isdigit(static_cast<unsigned char>(c))) {
                    result.errorMessage = "Invalid port number";
                    return result;
                }
            }
            result.port = static_cast<int>(std::strtol(portStr.c_str(), nullptr, 10));
        } else {
            result.host = toLowerCopy(authority);
        }
    }

    if (result.host.empty()) {
        result.errorMessage = "Missing hostname";
        return result;
    }

    if (result.port < 0 || result.port > 65535) {
        result.errorMessage = "Port out of range";
        return result;
    }

    // Normalize default ports
    if ((result.scheme == "http" && result.port == 80) ||
        (result.scheme == "https" && result.port == 443)) {
        result.port = 0;
    }

    // Strip trailing slashes on basePath
    while (!path.empty() && path.back() == '/') {
        path.pop_back();
    }
    result.basePath = path;

    result.origin = result.scheme + "://" + result.host;
    if (result.port > 0) {
        result.origin += ":" + std::to_string(result.port);
    }
    result.origin += result.basePath;
    result.valid = true;
    return result;
}

std::string urlEncodeSegment(const std::string& value) {
    std::string out;
    out.reserve(value.size() * 2);
    char buf[4];
    for (unsigned char c : value) {
        if (isUnreservedUrlChar(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out.append(buf);
        }
    }
    return out;
}

std::string urlEncodeQueryValue(const std::string& value) {
    return urlEncodeSegment(value);
}

std::string resolveRelativeUrl(const std::string& origin, const std::string& relativeOrAbsolute) {
    std::string trimmed = trimWhitespace(relativeOrAbsolute);
    if (trimmed.empty()) return "";

    if (trimmed.rfind("http://", 0) == 0 || trimmed.rfind("https://", 0) == 0) {
        return trimmed;
    }

    // Reject file:// or protocol-relative // URLs
    if (trimmed.rfind("file://", 0) == 0 || trimmed.rfind("//", 0) == 0) {
        return "";
    }

    std::string cleanOrigin = origin;
    while (!cleanOrigin.empty() && cleanOrigin.back() == '/') {
        cleanOrigin.pop_back();
    }
    if (cleanOrigin.empty()) return "";

    // Percent-encode spaces inside query strings (RomM timestamps like ?ts=2026-12-12 16:44:13)
    std::string encoded;
    encoded.reserve(trimmed.size() + 8);
    for (unsigned char c : trimmed) {
        if (c == ' ') {
            encoded.append("%20");
        } else {
            encoded.push_back(static_cast<char>(c));
        }
    }

    if (encoded.front() == '/') {
        return cleanOrigin + encoded;
    }
    return cleanOrigin + "/" + encoded;
}

std::string resolveRedirectLocation(const std::string& currentUrl, const std::string& location) {
    std::string loc = trimWhitespace(location);
    if (loc.empty()) return "";

    // Case-insensitive scheme detection
    auto lowerPrefix = [](const std::string& s, size_t n) {
        std::string out;
        for (size_t i = 0; i < n && i < s.size(); ++i) {
            char c = s[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            out.push_back(c);
        }
        return out;
    };
    if (lowerPrefix(loc, 7) == "http://") return "http://" + loc.substr(7);
    if (lowerPrefix(loc, 8) == "https://") return "https://" + loc.substr(8);

    // Reject any other explicit URI scheme (e.g. file://, javascript:, ftp://)
    size_t colonPos = loc.find(':');
    size_t delimPos = loc.find_first_of("/?#");
    if (colonPos != std::string::npos && (delimPos == std::string::npos || colonPos < delimPos)) {
        return "";
    }

    auto parsed = normalizeServerAddress(currentUrl);
    if (!parsed.valid) return "";

    // Protocol-relative redirect (e.g. //cdn.example.com/file.nds)
    if (loc.rfind("//", 0) == 0) {
        return parsed.scheme + ":" + loc;
    }

    // Build authority root (normalizeServerAddress sets port == 0 for default/omitted ports!)
    std::string authority = parsed.scheme + "://" + parsed.host;
    if (parsed.port > 0) {
        authority += ":" + std::to_string(parsed.port);
    }

    if (loc.front() == '/') {
        return authority + loc;
    }

    // Relative path without leading '/': resolve against currentUrl's directory path
    std::string cur = currentUrl;
    size_t qpos = cur.find_first_of("?#");
    if (qpos != std::string::npos) cur.resize(qpos);
    size_t schemeEnd = cur.find("://");
    size_t pathStart = (schemeEnd == std::string::npos) ? std::string::npos : cur.find('/', schemeEnd + 3);
    if (pathStart == std::string::npos) {
        return authority + "/" + loc;
    }
    size_t lastSlash = cur.rfind('/');
    if (lastSlash == std::string::npos || lastSlash < pathStart) {
        return authority + "/" + loc;
    }
    return cur.substr(0, lastSlash + 1) + loc;
}

std::string buildApiUrl(
    const std::string& origin,
    const std::string& apiPath,
    const std::vector<std::pair<std::string, std::string>>& queryParams
) {
    std::string cleanOrigin = origin;
    while (!cleanOrigin.empty() && cleanOrigin.back() == '/') {
        cleanOrigin.pop_back();
    }
    if (cleanOrigin.empty()) return "";

    std::string cleanPath = apiPath;
    while (!cleanPath.empty() && cleanPath.front() == '/') {
        cleanPath.erase(cleanPath.begin());
    }

    std::string url = cleanOrigin + "/api/" + cleanPath;
    if (!queryParams.empty()) {
        url.push_back('?');
        for (size_t i = 0; i < queryParams.size(); ++i) {
            if (i > 0) url.push_back('&');
            url += urlEncodeQueryValue(queryParams[i].first);
            url.push_back('=');
            url += urlEncodeQueryValue(queryParams[i].second);
        }
    }
    return url;
}

std::string buildRomContentUrl(
    const std::string& origin,
    int64_t romId,
    const std::string& fileName,
    const std::vector<int64_t>& fileIds
) {
    std::string path = "roms/" + std::to_string(romId) + "/content/" + urlEncodeSegment(fileName);
    std::vector<std::pair<std::string, std::string>> params;
    if (!fileIds.empty()) {
        std::string joined;
        for (size_t i = 0; i < fileIds.size(); ++i) {
            if (i > 0) joined.push_back(',');
            joined += std::to_string(fileIds[i]);
        }
        params.emplace_back("file_ids", joined);
    }
    return buildApiUrl(origin, path, params);
}

std::string buildFirmwareContentUrl(
    const std::string& origin,
    int64_t firmwareId,
    const std::string& fileName
) {
    std::string path = "firmware/" + std::to_string(firmwareId) + "/content/" + urlEncodeSegment(fileName);
    return buildApiUrl(origin, path);
}

} // namespace rommpsp
