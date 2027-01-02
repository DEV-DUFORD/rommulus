#include "rommpsp/romm_api.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/romm_json.hpp"
#include "rommpsp/romm_url.hpp"
#include "rommpsp/storage.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <set>

namespace rommpsp {

namespace {
#ifndef ROMMPSP_APP_VERSION
#define ROMMPSP_APP_VERSION "0.5.2"
#endif
constexpr const char* kClientVersion = ROMMPSP_APP_VERSION "-psp";
}

RommApiClient::RommApiClient(IHttpClient& http) : http_(http) {}

const std::vector<std::string>& RommApiClient::requestedTokenScopes() {
    static const std::vector<std::string> kScopes = {
        "me.read",
        "roms.read",
        "roms.user.read",
        "roms.user.write",
        "platforms.read",
        "assets.read",
        "assets.write",
        "devices.read",
        "devices.write",
        "firmware.read",
        "collections.read",
        "collections.write"
    };
    return kScopes;
}

ApiResult<HeartbeatInfo> RommApiClient::fetchHeartbeat() {
    std::string url = buildApiUrl(origin_, "heartbeat");
    if (url.empty()) return ApiResult<HeartbeatInfo>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeoutSeconds = 15;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<HeartbeatInfo>::httpFailure(resp);
    }
    auto parsed = json_api::parseHeartbeat(resp.body);
    if (!parsed) return ApiResult<HeartbeatInfo>::fail("Invalid heartbeat JSON", resp.statusCode);
    return ApiResult<HeartbeatInfo>::ok(*parsed, resp.statusCode);
}

ApiResult<LoginSuccess> RommApiClient::loginWithCredentials(
    const std::string& username,
    const std::string& password,
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier
) {
    std::string loginUrl = buildApiUrl(origin_, "login");
    if (loginUrl.empty()) return ApiResult<LoginSuccess>::fail("Server origin not configured");

    // Clear any stale token/cookie before authenticating so old Bearer headers never override the new session
    http_.setBearerToken("");
    http_.setSessionCookie("");

    HttpRequest loginReq;
    loginReq.method = "POST";
    loginReq.url = loginUrl;
    loginReq.followRedirects = false;
    loginReq.headers["Authorization"] = "Basic " + base64Encode(username + ":" + password);
    loginReq.headers["Content-Type"] = "application/json";

    auto loginResp = http_.execute(loginReq);
    if (loginResp.statusCode == 401) {
        return ApiResult<LoginSuccess>::fail("Invalid username or password", 401, true, false);
    }
    if (!loginResp.ok()) {
        return ApiResult<LoginSuccess>::httpFailure(
            loginResp, "Login failed (HTTP " + std::to_string(loginResp.statusCode) + ")");
    }

    auto hb = fetchHeartbeat();
    if (!hb.success) {
        return ApiResult<LoginSuccess>::fail("Post-login heartbeat failed: " + hb.errorMessage,
                                             hb.httpStatus, hb.authExpired, hb.tlsError, hb.cancelled);
    }

    auto me = verifySession();
    if (!me.success) {
        return ApiResult<LoginSuccess>::fail("Session verification failed: " + me.errorMessage,
                                             me.httpStatus, me.authExpired, me.tlsError, me.cancelled);
    }

    LoginSuccess out;
    out.heartbeat = hb.value;
    out.user = me.value;

    // Best-effort device registration & durable client token minting (RomM 5.1+)
    auto dev = registerDevice(deviceName, clientDeviceIdentifier);
    if (dev.success) {
        out.deviceId = dev.value;
    } else if (dev.cancelled) {
        return ApiResult<LoginSuccess>::fail(dev.errorMessage, 0, false, false, true);
    }
    auto tok = mintClientToken("RomMulus PSP (" + deviceName + ")", me.value.oauthScopes);
    if (tok.success && !tok.value.empty()) {
        out.bearerToken = tok.value;
        http_.setBearerToken(tok.value);
    } else if (tok.cancelled) {
        return ApiResult<LoginSuccess>::fail(tok.errorMessage, 0, false, false, true);
    }

    return ApiResult<LoginSuccess>::ok(std::move(out), 200);
}

ApiResult<VerifiedUser> RommApiClient::verifySession() {
    std::string url = buildApiUrl(origin_, "users/me");
    if (url.empty()) return ApiResult<VerifiedUser>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeoutSeconds = 10;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<VerifiedUser>::httpFailure(resp);
    }
    auto user = json_api::parseVerifiedUser(resp.body);
    if (!user) return ApiResult<VerifiedUser>::fail("Failed to parse /api/users/me", resp.statusCode);
    return ApiResult<VerifiedUser>::ok(*user, resp.statusCode);
}

ApiResult<DeviceAuthInitInfo> RommApiClient::initiateDeviceAuth(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier
) {
    std::string url = buildApiUrl(origin_, "auth/device/init");
    if (url.empty()) return ApiResult<DeviceAuthInitInfo>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.omitAuth = true;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildDeviceAuthInitPayload(deviceName, clientDeviceIdentifier, kClientVersion);
    auto resp = http_.execute(req);
    if (resp.statusCode == 404 || resp.statusCode == 405) {
        return ApiResult<DeviceAuthInitInfo>::fail("QR sign-in requires RomM 5.1+", resp.statusCode);
    }
    if (!resp.ok()) {
        return ApiResult<DeviceAuthInitInfo>::fail(
            resp.errorMessage.empty() ? ("HTTP " + std::to_string(resp.statusCode)) : resp.errorMessage,
            resp.statusCode, false, resp.tlsError
        );
    }
    auto info = json_api::parseDeviceAuthInit(resp.body, origin_);
    if (!info) return ApiResult<DeviceAuthInitInfo>::fail("Invalid device auth response", resp.statusCode);
    return ApiResult<DeviceAuthInitInfo>::ok(*info, resp.statusCode);
}

DeviceAuthPollResult RommApiClient::pollDeviceAuth(const std::string& deviceCode) {
    std::string url = buildApiUrl(origin_, "auth/device/token");
    if (url.empty()) {
        DeviceAuthPollResult r;
        r.status = DeviceAuthPollStatus::Error;
        r.errorMessage = "Server origin not configured";
        return r;
    }

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.omitAuth = true;
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"device_code", deviceCode}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    auto resp = http_.execute(req);
    return json_api::parseDeviceAuthPoll(resp.statusCode, resp.body);
}

ApiResult<std::string> RommApiClient::registerDevice(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier
) {
    std::string url = buildApiUrl(origin_, "devices");
    if (url.empty()) return ApiResult<std::string>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildRegisterDevicePayload(deviceName, clientDeviceIdentifier, kClientVersion);
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::string>::httpFailure(resp, "Device registration failed");
    }
    auto doc = nlohmann::json::parse(resp.body, nullptr, false);
    if (!doc.is_discarded() && doc.is_object() && doc.contains("device_id") && doc["device_id"].is_string()) {
        return ApiResult<std::string>::ok(doc["device_id"].get<std::string>(), resp.statusCode);
    }
    return ApiResult<std::string>::fail("Missing device_id in response", resp.statusCode);
}

ApiResult<std::string> RommApiClient::mintClientToken(
    const std::string& tokenName,
    const std::vector<std::string>& grantedScopes
) {
    std::string url = buildApiUrl(origin_, "client-tokens");
    if (url.empty()) return ApiResult<std::string>::fail("Server origin not configured");

    std::vector<std::string> scopes;
    if (grantedScopes.empty()) {
        scopes = requestedTokenScopes();
    } else {
        std::set<std::string> granted(grantedScopes.begin(), grantedScopes.end());
        for (const auto& s : requestedTokenScopes()) {
            if (granted.count(s)) scopes.push_back(s);
        }
        if (scopes.empty()) {
            scopes = {"me.read", "roms.read"};
        }
    }

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildMintTokenPayload(tokenName, scopes);
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::string>::httpFailure(resp, "Client token mint failed");
    }
    auto doc = nlohmann::json::parse(resp.body, nullptr, false);
    if (!doc.is_discarded() && doc.is_object() && doc.contains("raw_token") && doc["raw_token"].is_string()) {
        return ApiResult<std::string>::ok(doc["raw_token"].get<std::string>(), resp.statusCode);
    }
    return ApiResult<std::string>::fail("Missing raw_token", resp.statusCode);
}

ApiResult<std::vector<PlatformSummary>> RommApiClient::fetchPlatforms() {
    std::string url = buildApiUrl(origin_, "platforms");
    if (url.empty()) return ApiResult<std::vector<PlatformSummary>>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<PlatformSummary>>::httpFailure(resp);
    }
    auto list = json_api::parsePlatforms(resp.body, origin_);
    return ApiResult<std::vector<PlatformSummary>>::ok(std::move(list), resp.statusCode);
}

ApiResult<RomPage> RommApiClient::fetchRoms(
    int64_t platformId,
    int64_t collectionId,
    const std::string& searchTerm,
    const std::string& orderBy,
    const std::string& orderDir,
    int limit,
    int offset
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (platformId > 0) params.emplace_back("platform_ids", std::to_string(platformId));
    if (collectionId > 0) params.emplace_back("collection_id", std::to_string(collectionId));
    if (!searchTerm.empty()) params.emplace_back("search_term", searchTerm);
    if (!orderBy.empty()) params.emplace_back("order_by", orderBy);
    if (!orderDir.empty()) params.emplace_back("order_dir", orderDir);
    params.emplace_back("limit", std::to_string(limit));
    params.emplace_back("offset", std::to_string(offset));

    std::string url = buildApiUrl(origin_, "roms", params);
    if (url.empty()) return ApiResult<RomPage>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<RomPage>::httpFailure(resp);
    }
    auto page = json_api::parseRomPage(resp.body, origin_);
    return ApiResult<RomPage>::ok(std::move(page), resp.statusCode);
}

ApiResult<RomPage> RommApiClient::fetchRecentlyAdded(int limit) {
    return fetchRoms(0, 0, "", "created_at", "desc", limit, 0);
}

ApiResult<RomPage> RommApiClient::fetchContinuePlaying(int limit) {
    std::vector<std::pair<std::string, std::string>> params = {
        {"last_played", "true"},
        {"order_by", "last_played"},
        {"order_dir", "desc"},
        {"limit", std::to_string(limit)},
        {"offset", "0"}
    };
    std::string url = buildApiUrl(origin_, "roms", params);
    if (url.empty()) return ApiResult<RomPage>::fail("Server origin not configured");
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<RomPage>::httpFailure(resp);
    }
    auto pageVal = json_api::parseRomPage(resp.body, origin_);
    auto* page = &pageVal;
    // Filter to items that actually have last_played or now_playing set
    std::vector<LibraryRom> played;
    for (auto& r : page->roms) {
        if (!r.lastPlayedIso.empty() || r.nowPlaying) {
            played.push_back(std::move(r));
        }
    }
    page->roms = std::move(played);
    page->total = static_cast<int>(page->roms.size());
    return ApiResult<RomPage>::ok(std::move(pageVal), resp.statusCode);
}

ApiResult<std::vector<CollectionSummary>> RommApiClient::fetchCollections() {
    std::string url = buildApiUrl(origin_, "collections");
    if (url.empty()) return ApiResult<std::vector<CollectionSummary>>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<CollectionSummary>>::httpFailure(resp);
    }
    auto list = json_api::parseCollections(resp.body, origin_);
    return ApiResult<std::vector<CollectionSummary>>::ok(std::move(list), resp.statusCode);
}

ApiResult<RomDetail> RommApiClient::fetchRomDetail(int64_t romId) {
    std::string url = buildApiUrl(origin_, "roms/" + std::to_string(romId));
    if (url.empty()) return ApiResult<RomDetail>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<RomDetail>::fail(
            resp.errorMessage.empty() ? ("HTTP " + std::to_string(resp.statusCode)) : resp.errorMessage,
            resp.statusCode, resp.statusCode == 401, resp.tlsError
        );
    }
    auto detail = json_api::parseRomDetail(resp.body, origin_);
    if (!detail) return ApiResult<RomDetail>::fail("Failed to parse ROM detail");
    return ApiResult<RomDetail>::ok(std::move(*detail), resp.statusCode);
}

ApiResult<bool> RommApiClient::toggleFavoriteCollection(int64_t romId, bool add) {
    auto cols = fetchCollections();
    if (!cols.success) return ApiResult<bool>::fail(cols.errorMessage, cols.httpStatus, cols.authExpired);

    int64_t favId = 0;
    for (const auto& c : cols.value) {
        if (c.isFavorite) {
            favId = c.id;
            break;
        }
    }

    // If the user doesn't have a Favorites collection on RomM yet and is adding a favorite, create it first!
    if (favId == 0) {
        if (!add) return ApiResult<bool>::ok(true, 200);
        std::string createUrl = buildApiUrl(origin_, "collections", {{"is_public", "false"}, {"is_favorite", "true"}});
        if (createUrl.empty()) return ApiResult<bool>::fail("Server origin not configured");
        const std::string favName = "Favorites";
        std::vector<MultipartPart> parts;
        parts.push_back({"name", "", "", std::vector<uint8_t>(favName.begin(), favName.end())});
        auto createResp = http_.uploadMultipart(createUrl, {}, parts, 30);
        if (!createResp.ok()) {
            return ApiResult<bool>::fail(
                "Failed to create Favorites (HTTP " + std::to_string(createResp.statusCode) + ")",
                createResp.statusCode, createResp.statusCode == 401
            );
        }
        auto doc = nlohmann::json::parse(createResp.body, nullptr, false);
        if (doc.is_object() && doc.contains("id") && doc["id"].is_number_integer()) {
            favId = doc["id"].get<int64_t>();
        }
        if (favId == 0) {
            return ApiResult<bool>::fail("Created Favorites collection but could not parse ID");
        }
    }

    // RomM mutates collection membership via POST / DELETE /api/collections/{id}/roms with {"rom_ids": [romId]}
    HttpRequest req;
    req.method = add ? "POST" : "DELETE";
    req.url = buildApiUrl(origin_, "collections/" + std::to_string(favId) + "/roms");
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"rom_ids", nlohmann::json::array({romId})}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<bool>::fail(
            "Failed to update Favorites (HTTP " + std::to_string(resp.statusCode) + ")",
            resp.statusCode, resp.statusCode == 401
        );
    }
    return ApiResult<bool>::ok(true, resp.statusCode);
}

ApiResult<std::vector<FirmwareInfo>> RommApiClient::fetchFirmware(int64_t platformId) {
    std::vector<std::pair<std::string, std::string>> params;
    if (platformId > 0) params.emplace_back("platform_id", std::to_string(platformId));
    std::string url = buildApiUrl(origin_, "firmware", params);
    if (url.empty()) return ApiResult<std::vector<FirmwareInfo>>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<FirmwareInfo>>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode, resp.statusCode == 401);
    }
    auto list = json_api::parseFirmwareList(resp.body);
    return ApiResult<std::vector<FirmwareInfo>>::ok(std::move(list), resp.statusCode);
}

HttpResponse RommApiClient::downloadFirmware(
    int64_t firmwareId,
    const std::string& fileName,
    const std::string& destPath,
    const TransferProgressFn& progress
) {
    std::string url = buildFirmwareContentUrl(origin_, firmwareId, fileName);
    return http_.downloadToFile(url, destPath, progress);
}

HttpResponse RommApiClient::downloadRomFile(
    int64_t romId,
    const std::string& fileName,
    const std::string& destPath,
    const TransferProgressFn& progress,
    int64_t rangeStart,
    int64_t rangeEnd
) {
    std::string url = buildRomContentUrl(origin_, romId, fileName);
    return http_.downloadToFile(url, destPath, progress, rangeStart, rangeEnd);
}

HttpResponse RommApiClient::downloadExternalFile(
    const std::string& url,
    const std::string& destPath,
    const TransferProgressFn& progress
) {
    return http_.downloadToFile(url, destPath, progress, -1, -1, true /* omitAuth */);
}

ApiResult<std::vector<ServerSaveInfo>> RommApiClient::fetchSavesForRom(int64_t romId) {
    std::string url = buildApiUrl(origin_, "saves", {{"rom_id", std::to_string(romId)}});
    if (url.empty()) return ApiResult<std::vector<ServerSaveInfo>>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<ServerSaveInfo>>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode, resp.statusCode == 401);
    }
    auto listVal = json_api::parseSavesList(resp.body);
    auto* list = &listVal;

    // RomM returns GET /api/saves oldest-first; sort newest-first so UI pickers & fallbacks
    // always see the most recent save at index 0.
    auto utcKey = [](const std::string& iso) -> std::string {
        // Normalize both "YYYY-MM-DDTHH:MM:SS+00:00" and "YYYY-MM-DDTHH:MM:SSZ"
        return iso.size() >= 19 ? iso.substr(0, 19) : iso;
    };
    std::sort(list->begin(), list->end(), [&](const ServerSaveInfo& a, const ServerSaveInfo& b) {
        std::string ka = utcKey(a.updatedAtIso);
        std::string kb = utcKey(b.updatedAtIso);
        if (ka != kb) return ka > kb;
        return a.saveId > b.saveId;
    });

    return ApiResult<std::vector<ServerSaveInfo>>::ok(std::move(listVal), resp.statusCode);
}

ApiResult<SyncNegotiationResult> RommApiClient::negotiateSaveSync(
    const std::string& deviceId,
    const std::vector<ClientSaveState>& saves
) {
    std::string url = buildApiUrl(origin_, "sync/negotiate");
    if (url.empty()) return ApiResult<SyncNegotiationResult>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildSyncNegotiatePayload(deviceId, saves);
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        std::string reason = resp.errorMessage.empty()
            ? ("Sync negotiate failed (HTTP " + std::to_string(resp.statusCode) + ")")
            : ("Sync negotiate failed: " + resp.errorMessage);
        return ApiResult<SyncNegotiationResult>::fail(reason, resp.statusCode, resp.statusCode == 401);
    }
    auto parsed = json_api::parseSyncNegotiation(resp.body);
    if (!parsed) return ApiResult<SyncNegotiationResult>::fail("Invalid sync negotiation JSON");
    return ApiResult<SyncNegotiationResult>::ok(std::move(*parsed), resp.statusCode);
}

ApiResult<ServerSaveInfo> RommApiClient::uploadSave(
    int64_t romId,
    const std::string& slot,
    const std::string& emulator,
    const std::string& deviceId,
    const std::string& fileName,
    const std::vector<uint8_t>& bytes,
    int64_t sessionId,
    bool overwrite,
    const std::string& contentHash,
    bool autocleanup,
    int autocleanupLimit
) {
    std::vector<std::pair<std::string, std::string>> params = {
        {"rom_id", std::to_string(romId)},
        {"device_id", deviceId},
        {"overwrite", overwrite ? "true" : "false"}
    };
    if (!slot.empty()) params.emplace_back("slot", slot);
    if (!emulator.empty()) params.emplace_back("emulator", emulator);
    if (!contentHash.empty()) params.emplace_back("content_hash", contentHash);
    if (sessionId > 0) params.emplace_back("session_id", std::to_string(sessionId));
    if (autocleanup && !slot.empty()) {
        params.emplace_back("autocleanup", "true");
        params.emplace_back("autocleanup_limit", std::to_string(autocleanupLimit));
    }

    std::string url = buildApiUrl(origin_, "saves", params);
    if (url.empty()) return ApiResult<ServerSaveInfo>::fail("Server origin not configured");

    std::vector<MultipartPart> parts;
    parts.push_back({"saveFile", fileName, "application/octet-stream", bytes});

    auto resp = http_.uploadMultipart(url, {}, parts, 60);
    if (!resp.ok()) {
        return ApiResult<ServerSaveInfo>::fail(
            resp.errorMessage.empty() ? ("Upload failed (HTTP " + std::to_string(resp.statusCode) + ")") : resp.errorMessage,
            resp.statusCode, resp.statusCode == 401
        );
    }
    auto saved = json_api::parseSingleSave(resp.body);
    if (!saved) {
        ServerSaveInfo fallback;
        fallback.romId = romId;
        fallback.fileName = fileName;
        fallback.slot = slot;
        fallback.emulator = emulator;
        fallback.fileSizeBytes = static_cast<int64_t>(bytes.size());
        return ApiResult<ServerSaveInfo>::ok(fallback, resp.statusCode);
    }
    return ApiResult<ServerSaveInfo>::ok(*saved, resp.statusCode);
}

static std::string saveContentUrl(const std::string& origin, int64_t saveId,
                                  const std::string& deviceId, int64_t sessionId) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!deviceId.empty()) params.emplace_back("device_id", deviceId);
    if (sessionId > 0) params.emplace_back("session_id", std::to_string(sessionId));
    return buildApiUrl(origin, "saves/" + std::to_string(saveId) + "/content", params);
}

HttpResponse RommApiClient::downloadSaveToFile(int64_t saveId, const std::string& deviceId, int64_t sessionId,
                                               const std::string& path, int64_t offset) {
    const auto url = saveContentUrl(origin_, saveId, deviceId, sessionId);
    if (url.empty()) {
        HttpResponse response;
        response.errorMessage = "Server origin not configured";
        return response;
    }
    return http_.downloadToFile(url, path, nullptr, offset > 0 ? offset : -1);
}

ApiResult<std::vector<uint8_t>> RommApiClient::downloadSaveContent(
    int64_t saveId,
    const std::string& deviceId,
    int64_t sessionId
) {
    std::string url = saveContentUrl(origin_, saveId, deviceId, sessionId);
    if (url.empty()) return ApiResult<std::vector<uint8_t>>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeoutSeconds = 60;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<uint8_t>>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode, resp.statusCode == 401);
    }
    std::vector<uint8_t> bytes(resp.body.begin(), resp.body.end());
    return ApiResult<std::vector<uint8_t>>::ok(std::move(bytes), resp.statusCode);
}

bool RommApiClient::confirmSaveDownloaded(int64_t saveId, const std::string& deviceId) {
    std::string url = buildApiUrl(origin_, "saves/" + std::to_string(saveId) + "/downloaded", {{"device_id", deviceId}});
    if (url.empty()) return false;
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    return http_.execute(req).ok();
}

bool RommApiClient::completeSyncSession(int64_t sessionId, int completed, int failed) {
    if (sessionId <= 0) return true;
    std::string url = buildApiUrl(origin_, "sync/sessions/" + std::to_string(sessionId) + "/complete");
    if (url.empty()) return false;
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildCompleteSyncSessionPayload(completed, failed);
    return http_.execute(req).ok();
}

bool RommApiClient::reportGameLaunch(const std::string& deviceId, int64_t romId, const std::string& slot,
                                     int64_t launchEpochSeconds) {
    // RomM validates whole seconds. Match the other clients' one-second
    // launch marker, with a short deadline before the PSP hands off Wi-Fi.
    return reportPlaySession(deviceId, romId, slot,
                             StorageManager::iso8601UtcFromLocalEpoch(launchEpochSeconds - 1),
                             StorageManager::iso8601UtcFromLocalEpoch(launchEpochSeconds), 1000, 3);
}

bool RommApiClient::reportPlaySession(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& startIso,
    const std::string& endIso,
    int64_t durationMs,
    int timeoutSeconds
) {
    std::string url = buildApiUrl(origin_, "play-sessions");
    if (url.empty()) return false;
    HttpRequest req;
    req.timeoutSeconds = timeoutSeconds;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = json_api::buildPlaySessionPayload(deviceId, romId, slot, startIso, endIso, durationMs);
    return http_.execute(req).ok();
}

ApiResult<std::vector<uint8_t>> RommApiClient::downloadBinary(
    const std::string& url,
    int timeoutSeconds,
    size_t maxResponseBytes
) {
    if (url.empty()) return ApiResult<std::vector<uint8_t>>::fail("Empty URL");
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeoutSeconds = timeoutSeconds;
    req.maxResponseBytes = maxResponseBytes;
    auto orig = normalizeServerAddress(origin_);
    auto targ = normalizeServerAddress(url);
    req.omitAuth = (!orig.valid || !targ.valid ||
                    orig.scheme != targ.scheme || orig.host != targ.host || orig.port != targ.port);
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<std::vector<uint8_t>>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode, resp.statusCode == 401);
    }
    std::vector<uint8_t> bytes(resp.body.begin(), resp.body.end());
    return ApiResult<std::vector<uint8_t>>::ok(std::move(bytes), resp.statusCode);
}

bool RommApiClient::downloadBinaryToFile(
    const std::string& url,
    const std::string& destPath,
    int timeoutSeconds,
    size_t maxResponseBytes
) {
    if (url.empty() || destPath.empty()) return false;
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.timeoutSeconds = timeoutSeconds;
    req.maxResponseBytes = maxResponseBytes;
    req.responseFilePath = destPath;
    auto orig = normalizeServerAddress(origin_);
    auto targ = normalizeServerAddress(url);
    req.omitAuth = (!orig.valid || !targ.valid ||
                    orig.scheme != targ.scheme || orig.host != targ.host || orig.port != targ.port);
    auto resp = http_.execute(req);
    return resp.ok();
}

ApiResult<StreamingConfig> RommApiClient::fetchStreamingConfig() {
    std::string url = buildApiUrl(origin_, "streaming/config");
    if (url.empty()) return ApiResult<StreamingConfig>::fail("Server origin not configured");
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (resp.statusCode == 404) {
        StreamingConfig off;
        off.enabled = false;
        return ApiResult<StreamingConfig>::ok(off, 404);
    }
    if (!resp.ok()) {
        return ApiResult<StreamingConfig>::httpFailure(resp);
    }
    StreamingConfig cfg;
    if (!streaming::parseStreamingConfig(resp.body, cfg)) {
        return ApiResult<StreamingConfig>::fail("Failed to parse /api/streaming/config", resp.statusCode);
    }
    return ApiResult<StreamingConfig>::ok(std::move(cfg), resp.statusCode);
}

ApiResult<StreamingSessionClaim> RommApiClient::claimStreamSession(
    int64_t romId,
    int64_t stateId,
    int64_t saveId,
    bool multiplayer,
    StreamingClaimConflict* conflict
) {
    if (conflict) *conflict = {};
    std::string url = buildApiUrl(origin_, "streaming/sessions");
    if (url.empty()) return ApiResult<StreamingSessionClaim>::fail("Server origin not configured");

    nlohmann::json payload = {
        {"rom_id", romId},
        {"multiplayer", multiplayer}
    };
    if (stateId > 0) payload["state_id"] = stateId;
    if (saveId > 0) payload["save_id"] = saveId;

    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = payload.dump();
    auto resp = http_.execute(req);
    if (resp.statusCode == 409) {
        if (conflict && streaming::parseClaimConflict(resp.body, *conflict) && conflict->draining) {
            return ApiResult<StreamingSessionClaim>::fail("Previous stream is still shutting down", 409);
        }
        return ApiResult<StreamingSessionClaim>::fail("Streaming container is currently busy", 409);
    }
    if (!resp.ok()) {
        return ApiResult<StreamingSessionClaim>::httpFailure(
            resp, "Stream claim failed (HTTP " + std::to_string(resp.statusCode) + ")");
    }
    StreamingSessionClaim claim;
    if (!streaming::parseSessionClaim(resp.body, claim)) {
        return ApiResult<StreamingSessionClaim>::fail("Invalid claim response");
    }
    return ApiResult<StreamingSessionClaim>::ok(std::move(claim), resp.statusCode);
}

ApiResult<StreamingSessionClaim> RommApiClient::findOwnedStream(
    const std::string& platform, const StreamingClaimConflict& conflict
) {
    // A 409 can describe somebody else's game. Only status is scoped to the
    // signed-in player and the exact claim, even for an administrator.
    if (platform.empty() || conflict.draining || conflict.claimedAt.empty()) {
        return ApiResult<StreamingSessionClaim>::fail("No stream to reconnect", 409);
    }
    auto status = fetchStreamStatus(platform, conflict.claimedAt);
    if (!status.success) {
        return ApiResult<StreamingSessionClaim>::fail(status.errorMessage, status.httpStatus);
    }
    if (status.value.status != "active" || status.value.platform != platform) {
        return ApiResult<StreamingSessionClaim>::fail("Streaming container is currently busy", 409);
    }
    StreamingSessionClaim claim;
    claim.platform = platform;
    claim.claimedAt = conflict.claimedAt;
    claim.romName = conflict.romName;
    return ApiResult<StreamingSessionClaim>::ok(std::move(claim));
}

ApiResult<StreamingSessionStatus> RommApiClient::fetchStreamStatus(
    const std::string& platform,
    const std::string& claimedAt
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/status", params);
    if (url.empty()) return ApiResult<StreamingSessionStatus>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<StreamingSessionStatus>::httpFailure(resp);
    }
    StreamingSessionStatus st;
    if (!streaming::parseSessionStatus(resp.body, st)) {
        return ApiResult<StreamingSessionStatus>::fail("Invalid stream status response");
    }
    return ApiResult<StreamingSessionStatus>::ok(std::move(st), resp.statusCode);
}

ApiResult<StreamingSessionStatus> RommApiClient::streamHeartbeat(
    const std::string& platform,
    const std::string& container,
    const std::string& claimedAt
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!container.empty()) params.emplace_back("container", container);
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/heartbeat", params);
    if (url.empty()) return ApiResult<StreamingSessionStatus>::fail("Server origin not configured");

    HttpRequest req;
    req.method = "POST";
    req.allowCancel = false;
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        return ApiResult<StreamingSessionStatus>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode, resp.statusCode == 401);
    }
    StreamingSessionStatus st;
    streaming::parseSessionStatus(resp.body, st);
    return ApiResult<StreamingSessionStatus>::ok(std::move(st), resp.statusCode);
}

ApiResult<bool> RommApiClient::streamSaveState(
    const std::string& platform,
    int slot,
    const std::string& container,
    const std::string& claimedAt
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!container.empty()) params.emplace_back("container", container);
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/save-state", params);
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"slot", slot}}.dump();
    auto resp = http_.execute(req);
    if (!resp.ok()) return ApiResult<bool>::fail("Save state failed (HTTP " + std::to_string(resp.statusCode) + ")", resp.statusCode);
    return ApiResult<bool>::ok(true, resp.statusCode);
}

ApiResult<bool> RommApiClient::streamLoadState(
    const std::string& platform,
    int slot,
    const std::string& container,
    const std::string& claimedAt
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!container.empty()) params.emplace_back("container", container);
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/load-state", params);
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"slot", slot}}.dump();
    auto resp = http_.execute(req);
    if (!resp.ok()) return ApiResult<bool>::fail("Load state failed (HTTP " + std::to_string(resp.statusCode) + ")", resp.statusCode);
    return ApiResult<bool>::ok(true, resp.statusCode);
}

ApiResult<StreamingExitStatus> RommApiClient::streamSaveAndExit(
    const std::string& platform,
    int slot,
    const std::string& container,
    const std::string& claimedAt,
    const std::function<void()>& onWait
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!container.empty()) params.emplace_back("container", container);
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/save-and-exit", params);
    if (url.empty()) return ApiResult<StreamingExitStatus>::fail("Server origin not configured");
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"slot", slot}, {"wait", true}}.dump();
    req.timeoutSeconds = 45;
    req.waitForCompletion = true;
    req.onWait = onWait;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        const auto reason = resp.errorMessage.empty() ? "HTTP " + std::to_string(resp.statusCode) : resp.errorMessage;
        return ApiResult<StreamingExitStatus>::fail("Save not confirmed: " + reason, resp.statusCode);
    }
    StreamingExitStatus result;
    if (!streaming::parseExitStatus(resp.body, result)) {
        return ApiResult<StreamingExitStatus>::fail("Invalid save confirmation", resp.statusCode);
    }
    return ApiResult<StreamingExitStatus>::ok(result, resp.statusCode);
}

bool RommApiClient::releaseStreamSession(
    const std::string& platform,
    bool save,
    const std::string& container,
    const std::string& claimedAt,
    const std::function<void()>& onWait
) {
    std::vector<std::pair<std::string, std::string>> params = {
        {"save", save ? "true" : "false"}
    };
    if (!container.empty()) params.emplace_back("container", container);
    if (!claimedAt.empty()) params.emplace_back("claimed_at", claimedAt);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform), params);
    HttpRequest req;
    req.method = "DELETE";
    req.allowCancel = false;
    req.url = url;
    req.onWait = onWait;
    return http_.execute(req).ok();
}

ApiResult<std::vector<JoinableStreamSession>> RommApiClient::fetchJoinableStreams(int64_t romId) {
    std::vector<std::pair<std::string, std::string>> params;
    if (romId > 0) params.emplace_back("rom_id", std::to_string(romId));
    std::string url = buildApiUrl(origin_, "streaming/sessions/joinable", params);
    if (url.empty()) return ApiResult<std::vector<JoinableStreamSession>>::fail("Server origin not configured");
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    auto resp = http_.execute(req);
    if (resp.statusCode == 404 || resp.statusCode == 405) {
        return ApiResult<std::vector<JoinableStreamSession>>::ok({}, resp.statusCode);
    }
    if (!resp.ok()) return ApiResult<std::vector<JoinableStreamSession>>::fail("HTTP " + std::to_string(resp.statusCode), resp.statusCode);
    std::vector<JoinableStreamSession> out;
    streaming::parseJoinableSessions(resp.body, origin_, out);
    return ApiResult<std::vector<JoinableStreamSession>>::ok(std::move(out), resp.statusCode);
}

ApiResult<StreamingSessionStatus> RommApiClient::joinStreamSession(
    const std::string& platform,
    const std::string& container
) {
    std::vector<std::pair<std::string, std::string>> params;
    if (!container.empty()) params.emplace_back("container", container);
    std::string url = buildApiUrl(origin_, "streaming/sessions/" + urlEncodeSegment(platform) + "/join", params);
    HttpRequest req;
    req.method = "POST";
    req.url = url;
    auto resp = http_.execute(req);
    if (!resp.ok()) return ApiResult<StreamingSessionStatus>::fail("Join failed (HTTP " + std::to_string(resp.statusCode) + ")", resp.statusCode);
    StreamingSessionStatus st;
    auto doc = nlohmann::json::parse(resp.body, nullptr, false);
    if (!doc.is_discarded() && doc.is_object()) {
        st.status = "running";
        st.platform = (doc.contains("platform") && doc["platform"].is_string()) ? doc["platform"].get<std::string>() : platform;
        st.host = (doc.contains("host") && doc["host"].is_string()) ? doc["host"].get<std::string>() : "";
    }
    return ApiResult<StreamingSessionStatus>::ok(std::move(st), resp.statusCode);
}

ApiResult<WebstationSessionContext> RommApiClient::fetchWebstationContext(const std::string& roomUrl) {
    std::string url = streaming::buildSessionContextUrl(roomUrl);
    if (url.empty()) return ApiResult<WebstationSessionContext>::fail("Invalid room URL");
    HttpRequest req;
    req.method = "GET";
    req.url = url;
    // The previous connection can predate a Wi-Fi reassociation. Don't keep
    // this socket open alongside the media and heartbeat sockets either.
    req.freshConnection = true;
    auto resp = http_.execute(req);
    if (!resp.ok()) {
        std::string reason = resp.errorMessage;
        if (reason.empty()) reason = resp.statusCode ? "HTTP " + std::to_string(resp.statusCode) : "No server response";
        return ApiResult<WebstationSessionContext>::fail("Stream context: " + reason, resp.statusCode,
                                                        resp.statusCode == 401, resp.tlsError);
    }
    WebstationSessionContext ctx;
    if (!streaming::parseWebstationContext(resp.body, ctx)) {
        return ApiResult<WebstationSessionContext>::fail("Invalid Webstation session context JSON", resp.statusCode);
    }
    return ApiResult<WebstationSessionContext>::ok(std::move(ctx), resp.statusCode);
}

} // namespace rommpsp
