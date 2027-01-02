#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace romm3ds {

struct StreamingSlotCapabilities {
    int maxSlots = 0;
    bool hasAutosave = false;
    int autosaveSlot = 0;
    bool hasMemoryCard = false;
    bool supportsDiscSwap = false;
};

struct StreamingContainerConfig {
    std::string platform;
    std::string host;
    std::string label;
    std::string emulator;
    StreamingSlotCapabilities capabilities;
    bool supportsMemoryCards = false;
    bool supportsSavePicker = false;
    bool supportsLiveStates = false;
    std::vector<std::string> importKinds;
};

struct StreamingConfig {
    bool enabled = false;
    std::vector<StreamingContainerConfig> containers;
    std::unordered_map<std::string, std::string> emulatorLabels;

    const StreamingContainerConfig* containerForPlatform(const std::string& platformSlug) const;
    bool isPlatformStreamable(const std::string& platformSlug) const;
};

struct StreamingSessionClaim {
    std::string platform;
    std::string container;
    std::string label;
    std::string romName;
    std::string claimedAt;
};

struct StreamingSessionStatus {
    std::string status; // "starting", "extracting", "ready", "running", "ended", "error"
    std::string platform;
    std::string host;
    std::string core;
    std::string extractionPhase;
    std::string terminationReason;
    std::string endedBy;
};

struct JoinableStreamSession {
    std::string container;
    std::string label;
    std::string platform;
    int64_t romId = 0;
    std::string romName;
    std::string hostUsername;
    std::string claimedAt;
    std::string platformDisplayName;
    std::string coverUrl;
};

struct WebstationSessionContext {
    std::string sessionId;
    std::string userRole;
    std::string userToken;
    std::string userPublicId;
    std::string username;
    std::string gameName;
    bool multiplayer = false;
    std::string emulator;
    std::string phase;
    std::string iframeSrc = "stream/";
};

enum class SelkiesVideoKind {
    None,
    H264Frame,   // 0x04
    JpegStripe   // 0x03
};

struct SelkiesVideoPacket {
    SelkiesVideoKind kind = SelkiesVideoKind::None;
    uint16_t frameId = 0;
    uint8_t flags = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t reference = 0;
    uint16_t stripeId = 0;
    const uint8_t* payload = nullptr;
    size_t payloadSize = 0;
};

struct StreamGamepadSnapshot {
    bool connected = true;
    std::string id = "Nintendo 3DS Controller";
    float buttons[16] = {0}; // W3C Standard Gamepad indices 0..15
    float axes[4] = {0};     // LX, LY, RX, RY in [-1.0, +1.0]
};

struct ParsedWsUrl {
    bool valid = false;
    bool useTls = false;
    std::string host;
    int port = 80;
    std::string pathAndQuery;
    std::string originHeader;
};

namespace streaming {

// REST JSON parsers
bool parseStreamingConfig(const std::string& body, StreamingConfig& out);
bool parseSessionClaim(const std::string& body, StreamingSessionClaim& out);
bool parseSessionStatus(const std::string& body, StreamingSessionStatus& out);
bool parseJoinableSessions(const std::string& body, const std::string& origin, std::vector<JoinableStreamSession>& out);
bool parseWebstationContext(const std::string& body, WebstationSessionContext& out);

// Resolve room host ("/streaming-4" or full URL) into absolute HTTP(S) room URL
std::string resolveRoomUrl(const std::string& origin, const std::string& rawHost);
std::string buildSessionContextUrl(const std::string& roomUrl);
std::string buildMediaWsUrl(const std::string& roomUrl, const std::string& iframeSrc);
std::string buildRoomWsUrl(const std::string& roomUrl, const std::string& userToken);
ParsedWsUrl parseWebSocketUrl(const std::string& wsUrl);

// Selkies WebSocket subprotocol list: "selkies, selkies.token.<base64url>"
std::string buildSubprotocolHeader(const std::string& userToken);

// Selkies binary frame parsers
bool parseVideoPacket(const uint8_t* data, size_t len, SelkiesVideoPacket& out);
// Returns pointer + size of primary Opus packet inside a 0x01 audio message (false if invalid/empty)
bool unpackOpusPacket(const uint8_t* data, size_t len, const uint8_t*& outPtr, size_t& outLen);

// Splits an Annex-B H.264 access unit into individual NAL units, each normalized to
// start with the 3-byte `00 00 01` prefix required by New 3DS mvdstdProcessVideoFrame()!
std::vector<std::vector<uint8_t>> splitAnnexBNalUnitsForMvd(const uint8_t* data, size_t len);

// Selkies text commands
std::string buildSettingsCommand(
    int width,
    int height,
    int framerate,
    int bitrateKbps,
    bool manualResolution,
    bool softwareBaseline = false,
    int audioBitrateBps = 0
);
std::string buildResizeCommand(int width, int height);
std::string buildGamepadConnectCommand(int slot, const std::string& name, int axes = 4, int buttons = 16);
std::string buildGamepadDisconnectCommand(int slot);
std::string buildGamepadButtonCommand(int slot, int buttonIndex, float value);
std::string buildGamepadAxisCommand(int slot, int axisIndex, float value);
std::string buildGamepadHeartbeatCommand(int slot);
std::string buildFrameAckCommand(uint16_t frameId, int decodeMs, double nowMs);

} // namespace streaming
} // namespace romm3ds
