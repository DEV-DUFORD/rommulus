#pragma once

#include "http_client.hpp"
#include "romm_types.hpp"
#include <string>
#include <vector>

namespace rommdsi {

template <typename T>
struct ApiResult {
    bool success = false;
    int httpStatus = 0;
    bool authExpired = false;
    bool tlsError = false;
    std::string errorMessage;
    T value{};

    static ApiResult<T> ok(T val, int status = 200) {
        ApiResult<T> r;
        r.success = true;
        r.httpStatus = status;
        r.value = std::move(val);
        return r;
    }

    static ApiResult<T> fail(const std::string& msg, int status = 0, bool auth = false, bool tls = false) {
        ApiResult<T> r;
        r.success = false;
        r.httpStatus = status;
        r.authExpired = auth || (status == 401);
        r.tlsError = tls;
        r.errorMessage = msg;
        return r;
    }
};

struct LoginSuccess {
    HeartbeatInfo heartbeat;
    VerifiedUser user;
    std::string deviceId;
    std::string bearerToken;
};

class RommApiClient {
public:
    explicit RommApiClient(IHttpClient& http);

    void setOrigin(const std::string& origin) {
        origin_ = origin;
        http_.setAuthOrigin(origin);
    }
    const std::string& origin() const { return origin_; }
    std::string lastTransferTag() const { return http_.lastTransferTag(); }

    // Auth & Server Discovery
    ApiResult<HeartbeatInfo> fetchHeartbeat();
    ApiResult<LoginSuccess> loginWithCredentials(
        const std::string& username,
        const std::string& password,
        const std::string& deviceName,
        const std::string& clientDeviceIdentifier
    );
    ApiResult<VerifiedUser> verifySession();
    ApiResult<DeviceAuthInitInfo> initiateDeviceAuth(
        const std::string& deviceName,
        const std::string& clientDeviceIdentifier
    );
    DeviceAuthPollResult pollDeviceAuth(const std::string& deviceCode);
    ApiResult<std::string> registerDevice(
        const std::string& deviceName,
        const std::string& clientDeviceIdentifier
    );
    ApiResult<std::string> mintClientToken(
        const std::string& tokenName,
        const std::vector<std::string>& grantedScopes
    );

    // Library Browsing
    ApiResult<std::vector<PlatformSummary>> fetchPlatforms();
    ApiResult<RomPage> fetchRoms(
        int64_t platformId = 0,
        int64_t collectionId = 0,
        const std::string& searchTerm = "",
        const std::string& orderBy = "name",
        const std::string& orderDir = "asc",
        int limit = 25,
        int offset = 0
    );
    ApiResult<RomPage> fetchRecentlyAdded(int limit = 16);
    ApiResult<RomPage> fetchContinuePlaying(int limit = 16);
    ApiResult<std::vector<CollectionSummary>> fetchCollections();
    ApiResult<RomDetail> fetchRomDetail(int64_t romId);
    ApiResult<bool> toggleFavoriteCollection(int64_t romId, bool add);

    // Firmware / BIOS
    ApiResult<std::vector<FirmwareInfo>> fetchFirmware(int64_t platformId = 0);
    HttpResponse downloadFirmware(
        int64_t firmwareId,
        const std::string& fileName,
        const std::string& destPath,
        const TransferProgressFn& progress = nullptr
    );

    // ROM Content Download
    HttpResponse downloadRomFile(
        int64_t romId,
        const std::string& fileName,
        const std::string& destPath,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
    );

    HttpResponse downloadExternalFile(
        const std::string& url,
        const std::string& destPath,
        const TransferProgressFn& progress = nullptr
    );

    // Cloud Save Sync (RomM 5.4+ negotiated sync + direct save CRUD)
    ApiResult<std::vector<ServerSaveInfo>> fetchSavesForRom(int64_t romId);
    ApiResult<SyncNegotiationResult> negotiateSaveSync(
        const std::string& deviceId,
        const std::vector<ClientSaveState>& saves
    );
    ApiResult<ServerSaveInfo> uploadSave(
        int64_t romId,
        const std::string& slot,
        const std::string& emulator,
        const std::string& deviceId,
        const std::string& fileName,
        const std::vector<uint8_t>& bytes,
        int64_t sessionId = 0,
        bool overwrite = true,
        const std::string& contentHash = "",
        bool autocleanup = false,
        int autocleanupLimit = 5
    );
    ApiResult<std::vector<uint8_t>> downloadSaveContent(
        int64_t saveId,
        const std::string& deviceId,
        int64_t sessionId = 0
    );
    bool confirmSaveDownloaded(int64_t saveId, const std::string& deviceId);
    bool completeSyncSession(int64_t sessionId, int completed, int failed);
    bool reportPlaySession(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& startIso,
        const std::string& endIso,
        int64_t durationMs
    );

    // Image / Cover Download
    ApiResult<std::vector<uint8_t>> downloadBinary(
        const std::string& url,
        int timeoutSeconds = 15,
        size_t maxResponseBytes = 0
    );
    bool downloadBinaryToFile(
        const std::string& url,
        const std::string& destPath,
        int timeoutSeconds = 12,
        size_t maxResponseBytes = 0
    );

    static const std::vector<std::string>& requestedTokenScopes();

private:
    IHttpClient& http_;
    std::string origin_;
};

} // namespace rommdsi
