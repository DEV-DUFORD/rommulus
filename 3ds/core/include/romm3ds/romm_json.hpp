#pragma once

#include "romm_types.hpp"
#include <optional>
#include <string>
#include <vector>

namespace romm3ds {

namespace json_api {

std::optional<HeartbeatInfo> parseHeartbeat(const std::string& body);
std::optional<VerifiedUser> parseVerifiedUser(const std::string& body);
std::optional<std::vector<PlatformSummary>> parsePlatformList(const std::string& body, const std::string& origin);
std::optional<RomPage> parseRomsPage(const std::string& body, const std::string& origin);
std::optional<std::vector<CollectionSummary>> parseCollectionList(const std::string& body, const std::string& origin);
std::optional<RomDetail> parseRomDetail(const std::string& body, const std::string& origin);
std::optional<std::vector<FirmwareInfo>> parseFirmwareList(const std::string& body);
std::optional<std::vector<ServerSaveInfo>> parseSaveList(const std::string& body);
std::optional<ServerSaveInfo> parseServerSave(const std::string& body);
std::optional<SyncNegotiationResult> parseSyncNegotiation(const std::string& body);
std::optional<DeviceAuthInitInfo> parseDeviceAuthInit(const std::string& body, const std::string& origin);
DeviceAuthPollResult parseDeviceAuthPoll(int statusCode, const std::string& body);

std::string buildDeviceRegisterPayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
);

std::string buildClientTokenPayload(
    const std::string& tokenName,
    const std::vector<std::string>& scopes
);

std::string buildDeviceAuthInitPayload(
    const std::string& deviceName,
    const std::string& clientDeviceIdentifier,
    const std::string& clientVersion
);

std::string buildSyncNegotiatePayload(
    const std::string& deviceId,
    const std::vector<ClientSaveState>& saves
);

std::string buildSyncCompletePayload(int completed, int failed);

std::string buildPlaySessionPayload(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& startIso,
    const std::string& endIso,
    int64_t durationMs
);

} // namespace json_api

} // namespace romm3ds
