#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rommpsp {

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

struct StreamingClaimConflict {
    bool draining = false;
    std::string claimedAt;
    std::string romName;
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

struct StreamingExitStatus {
    bool saved = false;
    bool released = false;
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
    std::string id = "PlayStation Portable Controller";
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

struct StreamApiStatus {
    std::string currentMode;
    std::vector<std::string> availableModes;
    bool enableDualMode = false;

    bool supportsMode(const std::string& mode) const {
        for (const auto& m : availableModes) {
            if (m == mode) return true;
        }
        return false;
    }
};

namespace streaming {

// Count distinct controller samples observed by the game loop, not repeated
// peeks at the same firmware buffer. The microsecond timestamp wraps at 32 bits.
class PadSampleStats {
public:
    // Stage names are static literals. Time work independently of the
    // firmware clock: a single sample gap can span several stages.
    void finishStage(const char* stage, uint32_t durationUs) {
        if (started_ && durationUs > longestUs_) {
            longestUs_ = durationUs;
            longestStage_ = stage;
        }
    }

    void observe(uint32_t sampleUs) {
        if (!started_) {
            started_ = true;
            startUs_ = lastUs_ = sampleUs;
            return;
        }
        const uint32_t gapUs = sampleUs - lastUs_;
        if (!gapUs) return;
        lastUs_ = sampleUs;
        if (gapUs > peakUs_) peakUs_ = gapUs;
        ++intervals_;
        const uint32_t elapsedUs = sampleUs - startUs_;
        if (elapsedUs < 1000000) return;
        hz = static_cast<unsigned>((intervals_ * 1000000ULL + elapsedUs / 2) / elapsedUs);
        maxGapMs = (peakUs_ + 500) / 1000;
        stage = longestStage_;
        stageMs = (longestUs_ + 500) / 1000;
        startUs_ = sampleUs;
        peakUs_ = intervals_ = longestUs_ = 0;
        longestStage_ = "";
    }

    unsigned hz = 0;
    unsigned maxGapMs = 0;
    const char* stage = "";
    unsigned stageMs = 0;

private:
    bool started_ = false;
    uint32_t startUs_ = 0, lastUs_ = 0, peakUs_ = 0, intervals_ = 0;
    uint32_t longestUs_ = 0;
    const char* longestStage_ = "";
};

// Decode every reference, but present only the freshest completed picture.
class AvcFrameQueue {
public:
    static constexpr int kSlots = 3;

    int writeSlot() const { return (newest_ + 1) % kSlots; }
    void publish(uint64_t nowMs) {
        newest_ = writeSlot();
        pending_ = true;
        nextProbeMs_ = nowMs + 1500;
    }
    // Ask for a fresh reference once per severe backlog, not again when
    // the requested IDR arrives behind the same burst of old pictures.
    bool needsResync(unsigned queuedMs) {
        if (queuedMs < 67) behind_ = false;
        if (behind_ || queuedMs < 200) return false;
        behind_ = true;
        return true;
    }
    // No later packet may arrive to expose a missing tail. A static scene
    // is also legal, so probe sparingly without dropping predictive frames.
    bool takeStallProbe(uint64_t nowMs) {
        if (!nextProbeMs_) nextProbeMs_ = nowMs + 1500;
        if (nowMs < nextProbeMs_) return false;
        nextProbeMs_ = nowMs + 5000;
        return true;
    }
    bool pending() const { return pending_; }
    int take() {
        if (!pending_) return -1;
        pending_ = false;
        return newest_;
    }

private:
    int newest_ = -1;
    bool pending_ = false;
    bool behind_ = false;
    uint64_t nextProbeMs_ = 0;
};

// REST JSON parsers
bool parseStreamingConfig(const std::string& body, StreamingConfig& out);
bool parseSessionClaim(const std::string& body, StreamingSessionClaim& out);
bool parseClaimConflict(const std::string& body, StreamingClaimConflict& out);
bool parseSessionStatus(const std::string& body, StreamingSessionStatus& out);
bool parseExitStatus(const std::string& body, StreamingExitStatus& out);
bool parseJoinableSessions(const std::string& body, const std::string& origin, std::vector<JoinableStreamSession>& out);
bool parseWebstationContext(const std::string& body, WebstationSessionContext& out);
bool parseStreamApiStatus(const std::string& body, StreamApiStatus& out);

// Resolve room host ("/streaming-4" or full URL) into absolute HTTP(S) room URL
std::string resolveRoomUrl(const std::string& origin, const std::string& rawHost);
std::string buildSessionContextUrl(const std::string& roomUrl);
std::string buildStreamApiStatusUrl(const std::string& roomUrl, const std::string& iframeSrc);
std::string buildStreamApiSwitchUrl(const std::string& roomUrl, const std::string& iframeSrc);
std::string buildStreamModeSwitchBody(const std::string& mode);
std::string buildMediaWsUrl(const std::string& roomUrl, const std::string& iframeSrc);
std::string buildRoomWsUrl(const std::string& roomUrl, const std::string& userToken);
ParsedWsUrl parseWebSocketUrl(const std::string& wsUrl);

// Selkies WebSocket subprotocol list: "selkies, selkies.token.<base64url>"
std::string buildSubprotocolHeader(const std::string& userToken);

// Use the tested PSP-1000 stream budget at every resolution.
inline constexpr int kVideoBitrateKbps = 500;
inline constexpr int kStreamFps = 30;

// Selkies binary frame parsers
bool parseVideoPacket(const uint8_t* data, size_t len, SelkiesVideoPacket& out);
// Returns pointer + size of primary Opus packet inside a 0x01 audio message (false if invalid/empty)
bool unpackOpusPacket(const uint8_t* data, size_t len, const uint8_t*& outPtr, size_t& outLen);

// Splits an Annex-B H.264 access unit into individual NAL units, each normalized to
// start with the 3-byte `00 00 01` prefix required by New 3DS mvdstdProcessVideoFrame()!
std::vector<std::vector<uint8_t>> splitAnnexBNalUnitsForMvd(const uint8_t* data, size_t len);

// Selkies text commands
std::string buildSettingsCommand(int width, int height, bool manualResolution, const std::string& encoder, int jpegQuality = 65);
std::string buildResizeCommand(int width, int height);
std::string buildGamepadConnectCommand(int slot, const std::string& name, int axes = 4, int buttons = 16);
std::string buildGamepadDisconnectCommand(int slot);
std::string buildGamepadButtonCommand(int slot, int buttonIndex, float value);
std::string buildGamepadAxisCommand(int slot, int axisIndex, float value);
std::string buildGamepadHeartbeatCommand(int slot);
std::string buildFrameAckCommand(uint16_t frameId, int decodeMs, double nowMs);

} // namespace streaming
} // namespace rommpsp
