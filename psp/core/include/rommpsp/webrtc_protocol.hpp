#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#ifdef __PSP__
#include <mbedtls/aes.h>
#endif

namespace rommpsp {
namespace webrtc {

// ---- SDP & ICE Candidate models ----

struct IceCandidate {
    std::string foundation;
    int component = 1;
    std::string transport; // "udp" / "tcp"
    uint32_t priority = 0;
    std::string ip;
    uint16_t port = 0;
    std::string type;      // "host" / "srflx" / "relay"
    std::string sdpMid;
    int sdpMLineIndex = 0;
};

struct SdpMediaSection {
    std::string type;      // "video", "audio", "application"
    std::string mid;
    std::string proto;
    int sctpPort = 5000;
    int preferredPt = -1;  // H.264 PT for video, Opus PT for audio
    std::string fmtpLine;  // Matching a=fmtp:<pt> ... from offer
    bool nack = false;
    uint8_t videoTimingId = 0;
    uint32_t ssrc = 0;
};

struct ParsedSdpOffer {
    bool valid = false;
    std::string remoteUfrag;
    std::string remotePwd;
    std::string remoteFingerprint; // "AA:BB:..."
    std::string remoteSetup;       // "actpass", "passive", "active"
    std::vector<std::string> bundleMids;
    std::vector<SdpMediaSection> media;
    std::vector<IceCandidate> candidates;

    int videoH264Pt = -1;
    bool videoNack = false;
    uint8_t videoTimingId = 0;
    int audioOpusPt = -1;
    uint32_t videoSsrc = 0;
    uint32_t audioSsrc = 0;
    int sctpPort = 5000;
    std::string firstMid;
};

bool parseIceCandidateLine(const std::string& line, IceCandidate& out);
bool parseSdpOffer(const std::string& sdp, ParsedSdpOffer& out);

std::string buildSdpAnswer(
    const ParsedSdpOffer& offer,
    const std::string& localUfrag,
    const std::string& localPwd,
    const std::string& localFingerprintColonHex,
    const std::string& localIp,
    uint16_t localUdpPort
);

// Build Selkies WebRTC signaling URL: wss://<host><roomBase>/<iframeDir>api/webrtc/signaling/
std::string buildSignalingWsUrl(const std::string& roomUrl, const std::string& iframeSrc);

// Build Selkies WebRTC TURN config URL: https://<host><roomBase>/<iframeDir>api/turn
std::string buildTurnUrl(const std::string& roomUrl, const std::string& iframeSrc);

// ---- RFC 5389 / RFC 8445 STUN / ICE ----

enum class StunPacketType {
    Invalid,
    BindingRequest,
    BindingSuccessResponse,
    BindingErrorResponse,
    Other
};

struct ParsedStunPacket {
    StunPacketType type = StunPacketType::Invalid;
    std::array<uint8_t, 12> txId{};
    bool hasXorMapped = false;
    uint32_t mappedIpv4Be = 0;
    uint16_t mappedPort = 0;
    int errorCode = 0;
    std::string username;
};

uint32_t crc32Ieee(const uint8_t* data, size_t len);
uint32_t crc32cCastagnoli(const uint8_t* data, size_t len);
std::array<uint8_t, 20> hmacSha1(const uint8_t* key, size_t keyLen, const uint8_t* data, size_t dataLen);

std::vector<uint8_t> buildStunBindingRequest(
    const std::array<uint8_t, 12>& txId,
    const std::string& remoteUfrag,
    const std::string& localUfrag,
    const std::string& remotePwd,
    uint64_t tieBreaker,
    bool controlling = false,
    bool useCandidate = true
);

std::vector<uint8_t> buildStunBindingResponse(
    const std::array<uint8_t, 12>& txId,
    uint32_t peerIpv4HostOrder,
    uint16_t peerPortHostOrder,
    const std::string& localPwd
);

ParsedStunPacket parseStunPacket(const uint8_t* data, size_t len);

// ---- RFC 3711 SRTP / SRTCP (AES_CM_128_HMAC_SHA1_80) ----

struct RtpHeaderInfo {
    bool valid = false;
    uint8_t payloadType = 0;
    bool marker = false;
    uint16_t seq = 0;
    uint32_t timestamp = 0;
    uint32_t ssrc = 0;
    size_t headerLen = 0;
    size_t payloadLen = 0;
};

// Capture to packetization, or -1 when no timing sample was supplied.
int videoPacketizationMs(const uint8_t* header, size_t headerLen, uint8_t extensionId);

class SrtpContext {
public:
    bool init(const uint8_t masterKey[16], const uint8_t masterSalt[14]);
    bool isReady() const { return ready_; }

    // Encrypts an RTP packet into SRTP (appends 10-byte HMAC-SHA1-80 auth tag).
    std::vector<uint8_t> protectRtp(const uint8_t* rtpPlain, size_t len);

    // Decrypts RTP packet in-place (verifies & strips 10-byte HMAC-SHA1-80 auth tag and padding).
    bool unprotectRtp(uint8_t* packet, size_t len, RtpHeaderInfo& outInfo);

    // Encrypts an RTCP packet into SRTCP (appends E-bit + 31-bit index + 10-byte HMAC-SHA1-80 tag).
    std::vector<uint8_t> protectRtcp(const uint8_t* rtcpPlain, size_t len);

private:
    static void deriveKey(const uint8_t masterKey[16], const uint8_t masterSalt[14], uint8_t label, uint8_t* out, size_t outLen);
    static void aes128CtrCrypt(const uint8_t key[16], const uint8_t iv[16], uint8_t* data, size_t len);
    void aes128CtrCryptPreExpanded(bool forRtcp, const uint8_t iv[16], uint8_t* data, size_t len);

    struct SsrcState {
        uint32_t ssrc = 0;
        uint32_t roc = 0;
        uint16_t maxSeq = 0;
        bool initialized = false;
    };
    SsrcState& stateForSsrc(uint32_t ssrc);

    bool ready_ = false;
    uint8_t rtpEncKey_[16]{};
    uint8_t rtpSalt_[14]{};
    uint8_t rtpAuthKey_[20]{};
    uint8_t rtcpEncKey_[16]{};
    uint8_t rtcpSalt_[14]{};
    uint8_t rtcpAuthKey_[20]{};
#ifdef __PSP__
    mbedtls_aes_context rtpAesCtx_{};
    mbedtls_aes_context rtcpAesCtx_{};
#else
    uint8_t rtpRoundKeys_[176]{};
    uint8_t rtcpRoundKeys_[176]{};
#endif
    uint32_t srtcpIndex_ = 0;
    std::vector<SsrcState> ssrcStates_;
};

// Minimal RTCP builders (RFC 4585 PLI for instant IDR keyframe + RFC 3550 RR)
std::vector<uint8_t> buildRtcpPli(uint32_t senderSsrc, uint32_t mediaSsrc);
std::vector<uint8_t> buildRtcpNack(uint32_t senderSsrc, uint32_t mediaSsrc, uint16_t pid, uint16_t mask);
std::vector<uint8_t> buildRtcpReceiverReport(uint32_t senderSsrc, uint32_t mediaSsrc, uint32_t extHighestSeq);

// ---- RFC 6184 H.264 RTP depacketizer ----

// Parses an H.264 SPS NAL unit (with or without leading 00 00 01 start code) to extract exact decoded width x height.
bool parseH264SpsDimensions(const uint8_t* nalu, size_t len, int& outWidth, int& outHeight, uint32_t* refs = nullptr);
bool rewriteH264SpsForPsp(const uint8_t* nalu, size_t len, std::vector<uint8_t>& outAnnexBNalu);
bool parseH264Pps(const uint8_t* nalu, size_t len, bool& cabac, bool& transform8x8);

using H264AccessUnitFn = std::function<void(const std::vector<std::vector<uint8_t>>& nalus, bool loss)>;

class H264RtpDepacketizer {
public:
    void reset();

    // Feed in sequence order. A socket read burst may contain parts of several pictures.
    void pushPacket(const uint8_t* payload, size_t len, uint16_t seq, uint32_t timestamp,
                    bool marker, const H264AccessUnitFn& emit);

private:
    bool appendPayload(const uint8_t* payload, size_t len);
    std::vector<std::vector<uint8_t>> nalus_;
    bool haveSeq_ = false;
    uint16_t nextSeq_ = 0;
    uint32_t timestamp_ = 0;
    bool dropping_ = false;
    size_t bytes_ = 0;
    bool inFuA_ = false;
    std::vector<uint8_t> fuBuf_;
};

// Read ahead into the reorder ring before spending time on Media Engine decode.
class H264RtpReceiver {
public:
    void reset();
    void enqueue(const RtpHeaderInfo& info, const uint8_t* payload, uint64_t nowMs);
    bool ready() const { return buffered_ && slots_[next_ % kSlots].occupied; }
    bool needsDrain() const { return ready() && buffered_ >= kSlots / 2; }
    unsigned queuedMs() const;
    bool drain(uint64_t nowMs, const H264AccessUnitFn& emit, bool expireGap = false);
    void drainForDisplay(uint64_t nowMs, const H264AccessUnitFn& emit);
    bool takeNack(uint64_t nowMs, uint16_t& pid, uint16_t& mask);

private:
    struct Packet {
        bool occupied = false;
        uint16_t seq = 0;
        uint32_t timestamp = 0;
        bool marker = false;
        uint64_t arrivedMs = 0;
        std::vector<uint8_t> payload;
    };
    static constexpr int kSlots = 64;
    Packet slots_[kSlots]{};
    int buffered_ = 0;
    bool started_ = false;
    uint16_t next_ = 0;
    int nackSpan_ = 0; // All gaps in [next_, next_ + nackSpan_) have been requested.
    void advance(int count);
    H264RtpDepacketizer dep_;
};

// ---- Minimal RFC 4960 SCTP + RFC 8832 DCEP WebRTC DataChannel over DTLS ----

class SctpDataChannel {
public:
    void reset(uint16_t localPort = 5000, uint16_t remotePort = 5000);

    bool isAssociated() const { return associated_; }
    bool isChannelOpen() const { return channelOpen_; }
    uint16_t channelStreamId() const { return openStreamId_; }

    // Build initial SCTP INIT packet to start association (if client initiates)
    std::vector<uint8_t> buildInit();

    // Process one decrypted DTLS application packet containing an SCTP datagram.
    // Produces zero or more SCTP reply packets in `outReplies` and any received text messages in `outTexts`.
    void onIncomingPacket(
        const uint8_t* data,
        size_t len,
        std::vector<std::vector<uint8_t>>& outReplies,
        std::vector<std::string>& outTexts,
        uint64_t nowMs
    );

    // Build an SCTP DATA packet carrying a UTF-8 DataChannel string (PPID 51) on the open channel.
    std::vector<uint8_t> buildSendText(const std::string& text, uint64_t nowMs);
    std::vector<uint8_t> takeDueInputRetry(uint64_t nowMs);
    unsigned inputWaitMs(uint64_t nowMs) const;
    unsigned lastInputAckMs() const { return lastInputAckMs_; }

    // Build a DCEP DATA_CHANNEL_OPEN packet (PPID 50) if client wants to open a channel (e.g. "input").
    std::vector<uint8_t> buildOpenChannel(uint16_t streamId, const std::string& label);

private:
    struct SentChunk {
        uint32_t tsn = 0;
        uint16_t streamId = 0;
        uint16_t streamSeq = 0;
        bool unordered = false;
        std::vector<uint8_t> packet;
        uint64_t retryAtMs = 0;
        uint32_t retryDelayMs = 60;
        uint64_t inputSentMs = 0;
    };

    std::vector<uint8_t> wrapSctpPacket(uint32_t verifyTag, const std::vector<uint8_t>& chunks) const;
    std::vector<uint8_t> buildSackChunk() const;
    std::vector<uint8_t> buildDataPacket(uint16_t streamId, uint32_t ppid, const uint8_t* payload, size_t len,
                                         bool unordered = false, bool immediateAck = false);

    uint16_t localPort_ = 5000;
    uint16_t remotePort_ = 5000;
    uint32_t localTag_ = 0x524D3344u;
    uint32_t peerTag_ = 0;
    uint32_t localTsn_ = 1;
    uint32_t peerCumTsn_ = 0;
    bool hasPeerTsn_ = false;
    bool associated_ = false;
    bool channelOpen_ = false;
    bool awaitingOpenAck_ = false;
    struct EvictedOrdered {
        uint32_t tsn = 0;
        uint16_t streamId = 0;
        uint16_t streamSeq = 0;
    };

    uint16_t openStreamId_ = 0;
    uint16_t streamSeq_[16]{};
    unsigned lastInputAckMs_ = 0;
    std::deque<SentChunk> unacked_;
    std::deque<EvictedOrdered> evictedOrdered_;
};

} // namespace webrtc
} // namespace rommpsp
