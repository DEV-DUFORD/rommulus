#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>
#ifdef __3DS__
#include <mbedtls/aes.h>
#endif

namespace romm3ds {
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
    int audioOpusPt = -1;
    uint32_t videoSsrc = 0;
    uint32_t audioSsrc = 0;
    int sctpPort = 5000;
    std::string firstMid;
    bool videoOffersNack = false;
};

bool parseIceCandidateLine(const std::string& line, IceCandidate& out);
bool parseSdpOffer(const std::string& sdp, ParsedSdpOffer& out);
void configureMonoAudioFmtp(ParsedSdpOffer& offer, int maxPlaybackRateHz, int maxAverageBitrateBps);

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
#ifdef __3DS__
    mbedtls_aes_context rtpAesCtx_{};
    mbedtls_aes_context rtcpAesCtx_{};
#else
    uint8_t rtpRoundKeys_[176]{};
    uint8_t rtcpRoundKeys_[176]{};
#endif
    uint32_t srtcpIndex_ = 0;
    std::vector<SsrcState> ssrcStates_;
};

// Minimal RTCP builders (RFC 4585 PLI & Generic NACK + RFC 3550 RR)
std::vector<uint8_t> buildRtcpPli(uint32_t senderSsrc, uint32_t mediaSsrc);
std::vector<uint8_t> buildRtcpNack(uint32_t senderSsrc, uint32_t mediaSsrc, uint16_t pid, uint16_t blp);
std::vector<uint8_t> buildRtcpReceiverReport(uint32_t senderSsrc, uint32_t mediaSsrc, uint32_t extHighestSeq);

// ---- RFC 6184 H.264 RTP Depacketizer (outputs 3-byte 00 00 01 Annex-B NALUs for New 3DS mvdstd!) ----

// Parses an H.264 SPS NAL unit (with or without leading 00 00 01 start code) to extract exact decoded width x height.
bool parseH264SpsDimensions(const uint8_t* nalu, size_t len, int& outWidth, int& outHeight);

class H264RtpDepacketizer {
public:
    void reset();

    // Feeds one decrypted H.264 RTP payload. Appends completed 00 00 01-prefixed NAL units to `outNalus`.
    void pushRtpPayload(const uint8_t* payload, size_t len, uint16_t seq, std::vector<std::vector<uint8_t>>& outNalus);

private:
    bool inFuA_ = false;
    uint16_t lastFuSeq_ = 0;
    std::vector<uint8_t> fuBuf_;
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
        std::vector<std::string>& outTexts
    );

    // Build an SCTP DATA packet carrying a UTF-8 DataChannel string (PPID 51) on the open channel.
    std::vector<uint8_t> buildSendText(const std::string& text);

    // Build a DCEP DATA_CHANNEL_OPEN packet (PPID 50) if client wants to open a channel (e.g. "input").
    std::vector<uint8_t> buildOpenChannel(uint16_t streamId, const std::string& label);

private:
    struct SentChunk {
        uint32_t tsn = 0;
        uint16_t streamId = 0;
        uint16_t streamSeq = 0;
        bool unordered = false;
        std::vector<uint8_t> packet;
    };

    std::vector<uint8_t> wrapSctpPacket(uint32_t verifyTag, const std::vector<uint8_t>& chunks) const;
    std::vector<uint8_t> buildSackChunk() const;
    std::vector<uint8_t> buildDataPacket(uint16_t streamId, uint32_t ppid, const uint8_t* payload, size_t len, bool unordered = false);

    uint16_t localPort_ = 5000;
    uint16_t remotePort_ = 5000;
    uint32_t localTag_ = 0x524D3344u;
    uint32_t peerTag_ = 0;
    uint32_t localTsn_ = 1;
    uint32_t peerCumTsn_ = 0;
    bool hasPeerTsn_ = false;
    bool associated_ = false;
    bool channelOpen_ = false;
    struct EvictedOrdered {
        uint32_t tsn = 0;
        uint16_t streamId = 0;
        uint16_t streamSeq = 0;
    };

    uint16_t openStreamId_ = 0;
    uint16_t streamSeq_[16]{};
    std::deque<SentChunk> unacked_;
    std::deque<EvictedOrdered> evictedOrdered_;
};

} // namespace webrtc
} // namespace romm3ds
