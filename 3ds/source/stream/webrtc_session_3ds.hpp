#pragma once

#include "ws_client_3ds.hpp"
#include "romm3ds/streaming_protocol.hpp"
#include "romm3ds/webrtc_protocol.hpp"
#include <3ds.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/timing.h>
#include <mbedtls/x509_crt.h>
#include <netinet/in.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace romm3ds {

using WebRtcProgressFn = std::function<bool(const std::string& stage, float frac, const std::string& detail)>;
using WebRtcH264NaluFn = std::function<void(const std::vector<std::vector<uint8_t>>& nalus, bool markerBit, bool packetLossOccurred)>;
using WebRtcOpusFn     = std::function<void(const uint8_t* data, size_t len)>;

// Native Nintendo 3DS WebRTC receiver + DataChannel transport for RomM/Selkies WebRTC containers.
// Runs over a single bundled UDP socket:
//   Signaling WS (/api/webrtc/signaling/) -> SDP Offer/Answer -> STUN/ICE ->
//   mbedTLS DTLS 1.2 + use_srtp -> RFC 3711 SRTP H.264/Opus + SCTP/DCEP DataChannel!
class WebRtcTransport3DS {
public:
    WebRtcTransport3DS();
    ~WebRtcTransport3DS();

    bool connect(
        const std::string& roomUrl,
        const WebstationSessionContext& ctx,
        const std::string& cookieHeader,
        const std::string& bearerToken,
        int width,
        int height,
        int bitrateKbps,
        int targetFps,
        std::string& errorOut,
        const WebRtcProgressFn& progress = nullptr,
        bool isJoiner = false,
        bool allowInsecureTls = false,
        bool softwareBaseline = false,
        int audioMaxRateHz = 0,
        int audioBitrateBps = 0
    );

    void setTargetQuality(int width, int height, int bitrateKbps, int targetFps) {
        targetW_ = width;
        targetH_ = height;
        targetBitrateKbps_ = bitrateKbps;
        targetFps_ = (targetFps <= 30) ? 30 : 60;
    }

    void close();
    bool isConnected() const { return dtlsReady_ && udpFd_ >= 0; }
    bool isDataChannelOpen() const { return sctp_.isChannelOpen(); }

    // Pump UDP (STUN keepalives, DTLS/SCTP, SRTP H.264 & Opus) for up to `timeoutMs`.
    // Returns false if transport closed fatally.
    bool pump(int timeoutMs, const WebRtcH264NaluFn& onVideoNalus, const WebRtcOpusFn& onOpusAudio);

    // Send a Selkies text command (e.g. "js,b,0,1,1.000", "r,400x240") over the WebRTC DataChannel.
    bool sendDataChannelText(const std::string& text);

    // Send an SRTCP PLI (Picture Loss Indication) to request an immediate H.264 IDR keyframe.
    void sendPliKeyframeRequest();

    // Queue a control text or PLI to be sent strictly from the media thread (Old 3DS single-owner I/O).
    bool enqueueControlText(std::string text);
    void enqueuePliKeyframeRequest();
    std::string lastDisconnectReason() const;

    // Send an SRTCP Generic NACK (RFC 4585) requesting retransmission of missing video RTP packets.
    void sendNackRequest(uint16_t pid, uint16_t blp);

private:
    bool ensureCertificate(std::string& errorOut);
    bool initUdpSocket(std::string& errorOut);
    bool sendUdpTo(const uint8_t* data, size_t len, const sockaddr_in& dst);
    void drainSignalingMessages();
    void handleSignalingText(const std::string& text);
    void sendStunChecks();
    bool runDtlsHandshake(std::string& errorOut, const WebRtcProgressFn& progress);
    void sendDtlsPacket(const std::vector<uint8_t>& pkt);
    void pumpDtlsApplicationData();

    static int dtlsBioSend(void* ctx, const unsigned char* buf, size_t len);
    static int dtlsBioRecv(void* ctx, unsigned char* buf, size_t len);
    static int dtlsBioRecvTimeout(void* ctx, unsigned char* buf, size_t len, uint32_t timeoutMs);
    static int dtlsExportKeysCb(
        void* pExpkey,
        const unsigned char* ms,
        const unsigned char* kb,
        size_t maclen,
        size_t keylen,
        size_t ivlen,
        const unsigned char clientRandom[32],
        const unsigned char serverRandom[32],
        mbedtls_tls_prf_types tlsPrfType
    );

    WsClient3DS sigWs_;
    WsClient3DS roomWs_;
    std::string serverPeerId_;
    bool helloAcked_ = false;
    bool gotOffer_ = false;
    bool sentAnswer_ = false;
    bool isJoiner_ = false;
    webrtc::ParsedSdpOffer offer_;
    std::vector<webrtc::IceCandidate> remoteCandidates_;

    std::string localUfrag_;
    std::string localPwd_;
    std::string localIp_;
    uint16_t localUdpPort_ = 0;
    int udpFd_ = -1;

    bool hasPeerAddr_ = false;
    sockaddr_in peerAddr_{};
    bool iceNominated_ = false;
    bool iceControlling_ = false;
    uint64_t iceTieBreaker_ = 0;
    std::array<uint8_t, 12> lastStunTxId_{};
    bool hasLastStunTxId_ = false;
    u64 lastStunCheckMs_ = 0;
    u64 lastPliMs_ = 0;
    u64 lastRrMs_ = 0;
    u64 lastSctpInitMs_ = 0;
    u64 sctpAssociatedMs_ = 0;
    uint32_t highestVideoSeq_ = 0;
    uint32_t localRtcpSsrc_ = 0x33445300u;

    // DTLS 1.2 + use_srtp state
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config conf_{};
    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context ctrDrbg_{};
    mbedtls_timing_delay_context timer_{};
    bool dtlsInited_ = false;
    bool dtlsReady_ = false;
    std::deque<std::vector<uint8_t>> dtlsRxQueue_;
    LightLock dtlsWriteLock_{};
    LightLock sctpLock_{};
    LightLock rtcpSendLock_{};
    LightLock txQueueLock_{};
    std::deque<std::string> pendingTxTexts_;
    bool pendingPli_ = false;
    std::string lastDisconnectReason_;

    // Exported DTLS-SRTP keying material
    bool srtpKeysExported_ = false;
    uint8_t srtpKeyBlock_[60]{}; // client_key(16) + server_key(16) + client_salt(14) + server_salt(14)

    webrtc::SrtpContext srtpRecv_;
    webrtc::SrtpContext srtpSend_;
    webrtc::H264RtpDepacketizer h264Dep_;
    std::vector<uint8_t> udpBuf_;

    // 64-slot RTP sequence reorder buffer (accommodates large 2-4 Mbps IDR bursts cleanly!)
    struct BufferedRtpPkt {
        bool occupied = false;
        uint16_t seq = 0;
        bool marker = false;
        u64 arrivedMs = 0;
        std::vector<uint8_t> payload;
    };
    static constexpr int kReorderSlots = 64;
    BufferedRtpPkt reorderBuf_[kReorderSlots]{};
    bool hasNextVideoSeq_ = false;
    uint16_t nextVideoSeq_ = 0;
    u64 gapStartedMs_ = 0;
    bool nackSentForGap_ = false;
    uint32_t videoDropCount_ = 0;
    uint32_t nackSentCount_ = 0;
    u64 iceStartMs_ = 0;

    webrtc::SctpDataChannel sctp_;
    bool sentSctpInit_ = false;
    bool sentInitialSettings_ = false;
    bool sentFollowupSettings_ = false;
    u64 dcOpenedMs_ = 0;
    int targetW_ = 640;
    int targetH_ = 368;
    int targetBitrateKbps_ = 1500;
    int targetFps_ = 60;
    bool softwareBaseline_ = false;
    int audioMaxRateHz_ = 0;
    int audioBitrateBps_ = 0;
};

} // namespace romm3ds
