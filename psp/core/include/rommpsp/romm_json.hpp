#pragma once

#include "romm_types.hpp"
#include <optional>
#include <string>
#include <vector>

namespace rommpsp {
namespace json_api {

std::optional<HeartbeatInfo> parseHeartbeat(const std::string& body);
std::optional<VerifiedUser> parseVerifiedUser(const std::string& body);
std::optional<DeviceAuthInitInfo> parseDeviceAuthInit(const std::string& body, const std::string& origin);
DeviceAuthPollResult parseDeviceAuthPoll(int statusCode, const std::string& body);
std::string parseRegisteredDeviceId(const std::string& body);
std::string parseCreatedTokenRaw(const std::string& body);

std::vector<PlatformSummary> parsePlatforms(const std::string& body, const std::string& origin);
RomPage parseRomPage(const std::string& body, const std::string& origin);
std::optional<RomDetail> parseRomDetail(const std::string& body, const std::string& origin);
std::vector<CollectionSummary> parseCollections(const std::string& body, const std::string& origin);
std::vector<FirmwareInfo> parseFirmwareList(const std::string& body);

std::vector<ServerSaveInfo> parseSavesList(const std::string& body);
std::optional<ServerSaveInfo> parseSingleSave(const std::string& body);
std::optional<SyncNegotiationResult> parseSyncNegotiation(const std::string& body);

std::string buildDeviceAuthInitPayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
);
std::string buildRegisterDevicePayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
);
std::string buildMintTokenPayload(
    const std::string& tokenName,
    const std::vector<std::string>& scopes
);
std::string buildSyncNegotiatePayload(
    const std::string& deviceId,
    const std::vector<ClientSaveState>& saves
);
std::string buildCompleteSyncSessionPayload(int completed, int failed);
std::string buildPlaySessionPayload(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& startIso,
    const std::string& endIso,
    int64_t durationMs
);

} // namespace json_api
} // namespace rommpsp
