#include "rommpsp/romm_json.hpp"
#include "rommpsp/romm_url.hpp"
#include <cstdlib>
#include <nlohmann/json.hpp>

namespace rommpsp {
namespace json_api {

namespace {

using json = nlohmann::json;

std::string strOrEmpty(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return "";
    const auto& v = obj[key];
    if (v.is_string()) return v.get<std::string>();
    return "";
}

int64_t int64OrZero(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return 0;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number_float()) return static_cast<int64_t>(v.get<double>());
    return 0;
}

int intOrZero(const json& obj, const char* key) {
    return static_cast<int>(int64OrZero(obj, key));
}

bool boolOrFalse(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return false;
    const auto& v = obj[key];
    if (v.is_boolean()) return v.get<bool>();
    return false;
}

float floatOrZero(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return 0.0f;
    const auto& v = obj[key];
    if (v.is_number()) return static_cast<float>(v.get<double>());
    if (v.is_string()) {
        return std::strtof(v.get<std::string>().c_str(), nullptr);
    }
    return 0.0f;
}

std::vector<std::string> stringList(const json& obj, const char* key) {
    std::vector<std::string> out;
    if (!obj.is_object() || !obj.contains(key) || !obj[key].is_array()) return out;
    for (const auto& item : obj[key]) {
        if (item.is_string()) {
            auto s = item.get<std::string>();
            if (!s.empty()) out.push_back(std::move(s));
        }
    }
    return out;
}

std::string firstNonEmpty(std::initializer_list<std::string> values) {
    for (const auto& s : values) {
        if (!s.empty()) return s;
    }
    return "";
}

std::string resolveBestUrl(const std::string& origin, const std::string& relPath, const std::string& absUrl) {
    if (!relPath.empty() && relPath.rfind("file://", 0) != 0) {
        // RomM metadata fields like ss_metadata.box2d_path / box2d_back_path / box2d_side_path
        // store bare resource paths ("roms/22/38639/box2d/box2d.png") without the
        // "/assets/romm/resources/" prefix required by RomM's static asset route.
        std::string normalizedRel = relPath;
        if (normalizedRel.rfind("http://", 0) != 0 &&
            normalizedRel.rfind("https://", 0) != 0 &&
            normalizedRel.front() != '/' &&
            normalizedRel.rfind("assets/", 0) != 0) {
            normalizedRel = "/assets/romm/resources/" + normalizedRel;
        }
        std::string r = resolveRelativeUrl(origin, normalizedRel);
        if (!r.empty()) return r;
    }
    if (!absUrl.empty() && absUrl.rfind("file://", 0) != 0) {
        return resolveRelativeUrl(origin, absUrl);
    }
    return {};
}

void extractBoxArtPathsOnly(const json& meta, const std::string& origin, BoxArtUrls& box) {
    if (!meta.is_object()) return;
    if (box.box2dFront.empty()) box.box2dFront = resolveBestUrl(origin, strOrEmpty(meta, "box2d_path"), "");
    if (box.box2dBack.empty())  box.box2dBack  = resolveBestUrl(origin, strOrEmpty(meta, "box2d_back_path"), "");
    if (box.box2dSide.empty())  box.box2dSide  = resolveBestUrl(origin, strOrEmpty(meta, "box2d_side_path"), "");
    if (box.box3dUrl.empty())   box.box3dUrl   = resolveBestUrl(origin, strOrEmpty(meta, "box3d_path"), "");
}

void extractBoxArtUrlsOnly(const json& meta, const std::string& origin, BoxArtUrls& box) {
    if (!meta.is_object()) return;
    if (box.box2dFront.empty()) box.box2dFront = resolveBestUrl(origin, "", strOrEmpty(meta, "box2d_url"));
    if (box.box2dBack.empty())  box.box2dBack  = resolveBestUrl(origin, "", strOrEmpty(meta, "box2d_back_url"));
    if (box.box2dSide.empty())  box.box2dSide  = resolveBestUrl(origin, "", strOrEmpty(meta, "box2d_side_url"));
    if (box.box3dUrl.empty())   box.box3dUrl   = resolveBestUrl(origin, "", strOrEmpty(meta, "box3d_url"));

    // LaunchBox metadata also lists typed assets in images[] ("Box - Spine", "Box - Back", "Box - Front")
    if (meta.contains("images") && meta["images"].is_array()) {
        auto pickImageByType = [&](const char* wantType) -> std::string {
            std::string fallback;
            for (const auto& img : meta["images"]) {
                if (!img.is_object()) continue;
                if (strOrEmpty(img, "type") != wantType) continue;
                std::string u = resolveBestUrl(origin, "", strOrEmpty(img, "url"));
                if (u.empty()) continue;
                std::string reg = strOrEmpty(img, "region");
                if (reg == "North America" || reg == "United States" || reg == "World") return u;
                if (fallback.empty()) fallback = u;
            }
            return fallback;
        };
        if (box.box2dSide.empty())  box.box2dSide  = pickImageByType("Box - Spine");
        if (box.box2dBack.empty())  box.box2dBack  = pickImageByType("Box - Back");
        if (box.box2dFront.empty()) box.box2dFront = pickImageByType("Box - Front");
    }
}

void extractAllBoxArt(const json& root, const std::string& origin, BoxArtUrls& box) {
    // Pass 1: Prefer local RomM-hosted *_path assets across ALL metadata providers first so a
    // slow/broken remote ScreenScraper URL never shadows a fast local LaunchBox box2d_side_path!
    static const char* kKeys[3] = {"ss_metadata", "launchbox_metadata", "gamelist_metadata"};
    for (const char* k : kKeys) {
        if (root.contains(k)) extractBoxArtPathsOnly(root[k], origin, box);
    }
    // Pass 2: Fall back to remote *_url & LaunchBox images[] only for faces still missing
    for (const char* k : kKeys) {
        if (root.contains(k)) extractBoxArtUrlsOnly(root[k], origin, box);
    }
}

LibraryRom parseLibraryRomObject(const json& item, const std::string& origin) {
    LibraryRom rom;
    rom.id = int64OrZero(item, "id");
    rom.fsName = strOrEmpty(item, "fs_name");
    rom.fsExtension = strOrEmpty(item, "fs_extension");
    rom.fileSizeBytes = int64OrZero(item, "fs_size_bytes");
    rom.platformId = int64OrZero(item, "platform_id");
    rom.platformDisplayName = strOrEmpty(item, "platform_display_name");
    rom.platformSlug = strOrEmpty(item, "platform_slug");

    rom.title = firstNonEmpty({
        strOrEmpty(item, "name"),
        strOrEmpty(item, "fs_name_no_tags"),
        strOrEmpty(item, "fs_name_no_ext"),
        rom.fsName,
        "ROM #" + std::to_string(rom.id)
    });

    std::string coverSmall = strOrEmpty(item, "path_cover_small");
    std::string coverLarge = strOrEmpty(item, "path_cover_large");
    std::string coverUrl = strOrEmpty(item, "url_cover");
    rom.coverSmallUrl = resolveBestUrl(origin, coverSmall.empty() ? coverLarge : coverSmall, coverUrl);
    rom.coverUrl = resolveBestUrl(origin, coverLarge.empty() ? coverSmall : coverLarge, coverUrl);

    rom.boxArt.coverSmall = rom.coverSmallUrl;
    rom.boxArt.coverLarge = rom.coverUrl;
    extractAllBoxArt(item, origin, rom.boxArt);

    if (item.contains("rom_user") && item["rom_user"].is_object()) {
        const auto& ru = item["rom_user"];
        rom.lastPlayedIso = strOrEmpty(ru, "last_played");
        rom.nowPlaying = boolOrFalse(ru, "now_playing");
    }
    return rom;
}

ServerSaveInfo parseSaveObject(const json& item) {
    ServerSaveInfo s;
    s.saveId = int64OrZero(item, "id");
    s.romId = int64OrZero(item, "rom_id");
    s.fileName = strOrEmpty(item, "file_name");
    s.slot = strOrEmpty(item, "slot");
    s.emulator = strOrEmpty(item, "emulator");
    s.contentHash = strOrEmpty(item, "content_hash");
    s.updatedAtIso = strOrEmpty(item, "updated_at");
    s.fileSizeBytes = int64OrZero(item, "file_size_bytes");
    s.isFavorite = boolOrFalse(item, "is_favorite");
    return s;
}

} // namespace

std::optional<HeartbeatInfo> parseHeartbeat(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    HeartbeatInfo hb;
    hb.hasServer = true;
    if (doc.contains("SYSTEM") && doc["SYSTEM"].is_object()) {
        hb.version = strOrEmpty(doc["SYSTEM"], "VERSION");
    }
    if (doc.contains("OIDC") && doc["OIDC"].is_object()) {
        hb.oidcEnabled = boolOrFalse(doc["OIDC"], "ENABLED");
        hb.oidcProvider = strOrEmpty(doc["OIDC"], "PROVIDER");
    }
    return hb;
}

std::optional<VerifiedUser> parseVerifiedUser(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    VerifiedUser u;
    u.id = int64OrZero(doc, "id");
    u.username = firstNonEmpty({
        strOrEmpty(doc, "username"),
        strOrEmpty(doc, "name"),
        strOrEmpty(doc, "user")
    });
    if (doc.contains("admin") && doc["admin"].is_boolean()) {
        u.isAdmin = doc["admin"].get<bool>();
    } else {
        std::string role = strOrEmpty(doc, "role");
        u.isAdmin = (role == "admin" || role == "ADMIN");
    }
    u.oauthScopes = stringList(doc, "oauth_scopes");
    return u;
}

std::vector<PlatformSummary> parsePlatforms(const std::string& body, const std::string& origin) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return {};
    std::vector<PlatformSummary> out;
    out.reserve(doc.size());
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        int64_t id = int64OrZero(item, "id");
        if (id <= 0) continue;
        PlatformSummary p;
        p.id = id;
        p.slug = strOrEmpty(item, "slug");
        p.fsSlug = strOrEmpty(item, "fs_slug");
        p.displayName = firstNonEmpty({
            strOrEmpty(item, "display_name"),
            strOrEmpty(item, "custom_name"),
            strOrEmpty(item, "name"),
            p.slug
        });
        p.romCount = intOrZero(item, "rom_count");
        p.logoUrl = resolveRelativeUrl(origin, strOrEmpty(item, "url_logo"));
        if (!p.slug.empty()) {
            p.iconUrl = resolveRelativeUrl(origin, "/assets/platforms/" + p.slug + ".ico");
        }
        out.push_back(std::move(p));
    }
    return out;
}

RomPage parseRomPage(const std::string& body, const std::string& origin) {
    auto doc = json::parse(body, nullptr, false);
    RomPage page;
    if (doc.is_discarded()) return page;
    const json* arr = nullptr;
    if (doc.is_object() && doc.contains("items") && doc["items"].is_array()) {
        arr = &doc["items"];
        page.total = intOrZero(doc, "total");
    } else if (doc.is_array()) {
        arr = &doc;
        page.total = static_cast<int>(doc.size());
    } else {
        return page;
    }

    page.roms.reserve(arr->size());
    for (const auto& item : *arr) {
        if (!item.is_object()) continue;
        auto rom = parseLibraryRomObject(item, origin);
        if (rom.id > 0) page.roms.push_back(std::move(rom));
    }
    if (page.total < static_cast<int>(page.roms.size())) {
        page.total = static_cast<int>(page.roms.size());
    }
    return page;
}

std::vector<CollectionSummary> parseCollections(const std::string& body, const std::string& origin) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return {};
    std::vector<CollectionSummary> out;
    out.reserve(doc.size());
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        CollectionSummary c;
        c.id = int64OrZero(item, "id");
        c.name = strOrEmpty(item, "name");
        c.romCount = intOrZero(item, "rom_count");
        c.isPublic = boolOrFalse(item, "is_public");
        c.isFavorite = boolOrFalse(item, "is_favorite");
        c.isVirtual = boolOrFalse(item, "is_virtual");
        c.isSmart = boolOrFalse(item, "is_smart");
        c.userId = int64OrZero(item, "user_id");
        c.ownerUsername = strOrEmpty(item, "owner_username");
        std::string coverRel = strOrEmpty(item, "path_cover_large");
        if (coverRel.empty() && item.contains("path_covers_large") && item["path_covers_large"].is_array() && !item["path_covers_large"].empty()) {
            if (item["path_covers_large"][0].is_string()) {
                coverRel = item["path_covers_large"][0].get<std::string>();
            }
        }
        c.coverUrl = resolveRelativeUrl(origin, coverRel);
        if (item.contains("rom_ids") && item["rom_ids"].is_array()) {
            for (const auto& rid : item["rom_ids"]) {
                if (rid.is_number_integer()) c.romIds.push_back(rid.get<int64_t>());
            }
        }
        out.push_back(std::move(c));
    }
    return out;
}

std::optional<RomDetail> parseRomDetail(const std::string& body, const std::string& origin) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    int64_t id = int64OrZero(doc, "id");
    if (id <= 0) return std::nullopt;

    RomDetail d;
    d.id = id;
    d.fsName = strOrEmpty(doc, "fs_name");
    d.fsExtension = strOrEmpty(doc, "fs_extension");
    d.platformId = int64OrZero(doc, "platform_id");
    d.platformDisplayName = strOrEmpty(doc, "platform_display_name");
    d.platformSlug = strOrEmpty(doc, "platform_slug");
    d.summary = strOrEmpty(doc, "summary");
    d.fileSizeBytes = int64OrZero(doc, "fs_size_bytes");
    d.hasMultipleFiles = boolOrFalse(doc, "has_multiple_files");

    d.title = firstNonEmpty({
        strOrEmpty(doc, "name"),
        strOrEmpty(doc, "fs_name_no_tags"),
        strOrEmpty(doc, "fs_name_no_ext"),
        d.fsName,
        "ROM #" + std::to_string(d.id)
    });

    // Cover & 3D Box Art extraction (front, back, side/spine, pre-rendered 3D box)
    std::string coverSmall = strOrEmpty(doc, "path_cover_small");
    std::string coverLarge = strOrEmpty(doc, "path_cover_large");
    std::string urlCover = strOrEmpty(doc, "url_cover");
    d.boxArt.coverSmall = resolveBestUrl(origin, coverSmall, urlCover);
    d.boxArt.coverLarge = resolveBestUrl(origin, coverLarge.empty() ? coverSmall : coverLarge, urlCover);

    extractAllBoxArt(doc, origin, d.boxArt);

    if (doc.contains("merged_screenshots") && doc["merged_screenshots"].is_array()) {
        for (const auto& s : doc["merged_screenshots"]) {
            if (s.is_string()) {
                auto resolved = resolveBestUrl(origin, s.get<std::string>(), "");
                if (!resolved.empty()) d.screenshotUrls.push_back(std::move(resolved));
            }
        }
    }

    if (doc.contains("metadatum") && doc["metadatum"].is_object()) {
        const auto& m = doc["metadatum"];
        d.genres = stringList(m, "genres");
        d.companies = stringList(m, "companies");
        d.firstReleaseDateEpoch = int64OrZero(m, "first_release_date");
        d.averageRating = floatOrZero(m, "average_rating");
    }

    d.regions = stringList(doc, "regions");
    d.languages = stringList(doc, "languages");

    if (doc.contains("rom_user") && doc["rom_user"].is_object()) {
        const auto& ru = doc["rom_user"];
        d.lastPlayedIso = strOrEmpty(ru, "last_played");
        d.nowPlaying = boolOrFalse(ru, "now_playing");
    }

    if (doc.contains("files") && doc["files"].is_array()) {
        for (const auto& f : doc["files"]) {
            if (!f.is_object()) continue;
            RomFileInfo rf;
            rf.fileId = int64OrZero(f, "id");
            rf.fileName = strOrEmpty(f, "file_name");
            rf.sizeBytes = int64OrZero(f, "file_size_bytes");
            rf.isTopLevel = boolOrFalse(f, "is_top_level");
            rf.sha1Hash = strOrEmpty(f, "sha1_hash");
            rf.md5Hash = strOrEmpty(f, "md5_hash");
            rf.crcHash = strOrEmpty(f, "crc_hash");
            d.files.push_back(std::move(rf));
        }
    }

    if (doc.contains("sibling_roms") && doc["sibling_roms"].is_array()) {
        for (const auto& s : doc["sibling_roms"]) {
            if (!s.is_object()) continue;
            SiblingRomInfo sib;
            sib.id = int64OrZero(s, "id");
            sib.name = strOrEmpty(s, "name");
            sib.fsNameNoExt = strOrEmpty(s, "fs_name_no_ext");
            if (sib.fsNameNoExt.empty()) sib.fsNameNoExt = strOrEmpty(s, "fs_name");
            if (sib.id > 0) d.siblingRoms.push_back(std::move(sib));
        }
    }

        return d;
}

std::vector<FirmwareInfo> parseFirmwareList(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return {};
    std::vector<FirmwareInfo> out;
    for (const auto& item : doc) {
        if (!item.is_object() || boolOrFalse(item, "missing_from_fs")) continue;
        int64_t id = int64OrZero(item, "id");
        std::string name = strOrEmpty(item, "file_name");
        if (id <= 0 || name.empty()) continue;
        FirmwareInfo fw;
        fw.firmwareId = id;
        fw.fileName = std::move(name);
        fw.sizeBytes = int64OrZero(item, "file_size_bytes");
        fw.sha1Hash = strOrEmpty(item, "sha1_hash");
        fw.md5Hash = strOrEmpty(item, "md5_hash");
        fw.isVerified = boolOrFalse(item, "is_verified");
        out.push_back(std::move(fw));
    }
    return out;
}

std::vector<ServerSaveInfo> parseSavesList(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return {};
    std::vector<ServerSaveInfo> out;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        auto s = parseSaveObject(item);
        if (s.saveId > 0) out.push_back(std::move(s));
    }
    return out;
}

std::optional<ServerSaveInfo> parseSingleSave(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    auto s = parseSaveObject(doc);
    if (s.saveId <= 0) return std::nullopt;
    return s;
}

std::optional<SyncNegotiationResult> parseSyncNegotiation(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    SyncNegotiationResult res;
    res.sessionId = int64OrZero(doc, "session_id");
    if (doc.contains("operations") && doc["operations"].is_array()) {
        for (const auto& opJson : doc["operations"]) {
            if (!opJson.is_object()) continue;
            SyncOperation op;
            std::string act = strOrEmpty(opJson, "action");
            if (act == "upload") op.action = SyncAction::Upload;
            else if (act == "download") op.action = SyncAction::Download;
            else if (act == "conflict") op.action = SyncAction::Conflict;
            else op.action = SyncAction::Noop;

            op.romId = int64OrZero(opJson, "rom_id");
            op.saveId = int64OrZero(opJson, "save_id");
            op.fileName = strOrEmpty(opJson, "file_name");
            op.slot = strOrEmpty(opJson, "slot");
            op.emulator = strOrEmpty(opJson, "emulator");
            op.reason = strOrEmpty(opJson, "reason");
            op.serverUpdatedAt = strOrEmpty(opJson, "server_updated_at");
            op.serverContentHash = strOrEmpty(opJson, "server_content_hash");
            res.operations.push_back(std::move(op));
        }
    }
    return res;
}

std::optional<DeviceAuthInitInfo> parseDeviceAuthInit(const std::string& body, const std::string& origin) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    DeviceAuthInitInfo info;
    info.deviceCode = strOrEmpty(doc, "device_code");
    info.userCode = strOrEmpty(doc, "user_code");
    std::string rel = strOrEmpty(doc, "verification_path_complete");
    info.verificationUrl = resolveRelativeUrl(origin, rel);
    info.expiresInSeconds = intOrZero(doc, "expires_in");
    info.pollIntervalSeconds = intOrZero(doc, "interval");
    if (info.deviceCode.empty() || info.userCode.empty() || info.verificationUrl.empty()) {
        return std::nullopt;
    }
    if (info.expiresInSeconds <= 0) info.expiresInSeconds = 300;
    if (info.pollIntervalSeconds <= 0) info.pollIntervalSeconds = 5;
    return info;
}

DeviceAuthPollResult parseDeviceAuthPoll(int statusCode, const std::string& body) {
    DeviceAuthPollResult res;
    auto doc = json::parse(body, nullptr, false);
    if (statusCode >= 200 && statusCode < 300 && !doc.is_discarded() && doc.is_object()) {
        res.accessToken = strOrEmpty(doc, "access_token");
        res.deviceId = strOrEmpty(doc, "device_id");
        res.scopes = stringList(doc, "scopes");
        if (!res.accessToken.empty()) {
            res.status = DeviceAuthPollStatus::Approved;
            return res;
        }
    }
    std::string detail = (!doc.is_discarded() && doc.is_object()) ? strOrEmpty(doc, "detail") : "";
    if (detail == "authorization_pending") {
        res.status = DeviceAuthPollStatus::Pending;
    } else if (detail == "slow_down") {
        res.status = DeviceAuthPollStatus::SlowDown;
    } else if (detail == "access_denied") {
        res.status = DeviceAuthPollStatus::Denied;
    } else if (detail == "expired_token") {
        res.status = DeviceAuthPollStatus::Expired;
    } else {
        res.status = DeviceAuthPollStatus::Error;
        res.errorMessage = detail.empty() ? ("HTTP " + std::to_string(statusCode)) : detail;
    }
    return res;
}

std::string buildRegisterDevicePayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
) {
    json j = json::object();
    j["name"] = deviceName;
    j["platform"] = "psp";
    j["client"] = "rommulus-psp";
    j["client_version"] = clientVersion;
    j["client_device_identifier"] = clientDeviceIdentifier;
    j["allow_existing"] = true;
    j["allow_duplicate"] = false;
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string buildMintTokenPayload(
    const std::string& tokenName,
    const std::vector<std::string>& scopes
) {
    json j = json::object();
    j["name"] = tokenName;
    j["scopes"] = scopes;
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string buildDeviceAuthInitPayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
) {
    json scopes = json::array();
    static const char* kScopes[] = {
        "me.read", "roms.read", "roms.user.read", "roms.user.write",
        "platforms.read", "assets.read", "assets.write",
        "devices.read", "devices.write", "firmware.read",
        "collections.read", "collections.write"
    };
    for (const char* sc : kScopes) scopes.push_back(sc);
    json j = json::object();
    j["client_device_identifier"] = clientDeviceIdentifier;
    j["name"] = deviceName;
    j["client"] = "rommulus";
    j["platform"] = "psp";
    j["client_version"] = clientVersion;
    j["requested_scopes"] = std::move(scopes);
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string buildSyncNegotiatePayload(
    const std::string& deviceId,
    const std::vector<ClientSaveState>& saves
) {
    json arr = json::array();
    for (const auto& s : saves) {
        json entry = {
            {"rom_id", s.romId},
            {"file_name", s.fileName},
            {"updated_at", s.updatedAtIso},
            {"file_size_bytes", s.fileSizeBytes}
        };
        if (!s.slot.empty()) entry["slot"] = s.slot;
        if (!s.emulator.empty()) entry["emulator"] = s.emulator;
        if (!s.contentHash.empty()) entry["content_hash"] = s.contentHash;
        arr.push_back(std::move(entry));
    }
    json j = {
        {"device_id", deviceId},
        {"saves", std::move(arr)}
    };
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string buildCompleteSyncSessionPayload(int completed, int failed) {
    json j = {
        {"operations_completed", completed},
        {"operations_failed", failed}
    };
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string buildPlaySessionPayload(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& startIso,
    const std::string& endIso,
    int64_t durationMs
) {
    json sess = {
        {"rom_id", romId},
        {"start_time", startIso},
        {"end_time", endIso},
        {"duration_ms", durationMs}
    };
    if (!slot.empty()) sess["save_slot"] = slot;
    json j = {{"sessions", json::array({std::move(sess)})}};
    if (!deviceId.empty()) j["device_id"] = deviceId;
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}


std::string parseRegisteredDeviceId(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return "";
    return strOrEmpty(doc, "device_id");
}

std::string parseCreatedTokenRaw(const std::string& body) {
    auto doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return "";
    return strOrEmpty(doc, "raw_token");
}

} // namespace json_api
} // namespace rommpsp
