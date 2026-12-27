#pragma once

#include "http_client.hpp"
#include "romm_types.hpp"
#include "streaming_protocol.hpp"
#include <optional>
#include <string>
#include <vector>

namespace romm3ds {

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

    void setOrigin(const std::string& origin) { origin_ = origin; }
    const std::string& origin() const { return origin_; }
    std::string sessionCookie() const { return http_.sessionCookie(); }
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
        int limit = 40,
        int offset = 0
    );
    ApiResult<RomPage> fetchRecentlyAdded(int limit = 20);
    ApiResult<RomPage> fetchContinuePlaying(int limit = 20);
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

    HttpResponse streamRomFile(
        int64_t romId,
        const std::string& fileName,
        const StreamChunkFn& onChunk,
        const TransferProgressFn& progress = nullptr,
        int64_t rangeStart = -1,
        int64_t rangeEnd = -1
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

    // Remote Container Streaming (RomM 5.1+ / 5.4+ Selkies)
    ApiResult<StreamingConfig> fetchStreamingConfig();
    ApiResult<StreamingSessionClaim> claimStreamSession(
        int64_t romId,
        int64_t stateId = 0,
        int64_t saveId = 0,
        bool multiplayer = false
    );
    ApiResult<StreamingSessionStatus> fetchStreamStatus(
        const std::string& platform,
        const std::string& claimedAt = ""
    );
    ApiResult<StreamingSessionStatus> streamHeartbeat(
        const std::string& platform,
        const std::string& container = "",
        const std::string& claimedAt = ""
    );
    ApiResult<bool> streamSaveState(
        const std::string& platform,
        int slot,
        const std::string& container = "",
        const std::string& claimedAt = ""
    );
    ApiResult<bool> streamLoadState(
        const std::string& platform,
        int slot,
        const std::string& container = "",
        const std::string& claimedAt = ""
    );
    ApiResult<bool> streamSaveAndExit(
        const std::string& platform,
        int slot = 0,
        const std::string& container = "",
        const std::string& claimedAt = ""
    );
    bool releaseStreamSession(
        const std::string& platform,
        bool save = false,
        const std::string& container = "",
        const std::string& claimedAt = ""
    );
    ApiResult<std::vector<JoinableStreamSession>> fetchJoinableStreams(int64_t romId = 0);
    ApiResult<StreamingSessionStatus> joinStreamSession(
        const std::string& platform,
        const std::string& container = ""
    );
    ApiResult<WebstationSessionContext> fetchWebstationContext(const std::string& roomUrl);

    static const std::vector<std::string>& requestedTokenScopes();

private:
    IHttpClient& http_;
    std::string origin_;
};

} // namespace romm3ds
