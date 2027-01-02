#pragma once

#include "psp_sync.hpp"
#include "ws_client_psp.hpp"
#include "rommpsp/streaming_protocol.hpp"
#include "rommpsp/webrtc_protocol.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/timing.h>
#include <mbedtls/x509_crt.h>
#include <netinet/in.h>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace rommpsp {

using WebRtcProgressFn = std::function<bool(const std::string& stage, float frac, const std::string& detail)>;
using WebRtcOpusFn     = std::function<void(const uint8_t* data, size_t len)>;

// Native PSP WebRTC receiver + DataChannel transport for RomM/Selkies WebRTC containers.
// Runs over a single bundled UDP socket:
//   Signaling WS (/api/webrtc/signaling/) -> SDP Offer/Answer -> STUN/ICE ->
//   mbedTLS DTLS 1.2 + use_srtp -> RFC 3711 SRTP H.264/Opus + SCTP/DCEP DataChannel!
class WebRtcTransportPSP {
public:
    WebRtcTransportPSP();
    ~WebRtcTransportPSP();

    bool connect(
        const std::string& roomUrl,
        const WebstationSessionContext& ctx,
        const std::string& cookieHeader,
        const std::string& bearerToken,
        const std::string& caBundlePath,
        int width,
        int height,
        std::string& errorOut,
        const WebRtcProgressFn& progress = nullptr,
        bool isJoiner = false,
        bool allowInsecureTls = true
    );

    void close();
    bool isConnected() const { return dtlsReady_ && udpFd_ >= 0; }
    bool isDataChannelOpen() const { return sctp_.isChannelOpen(); }
    uint32_t udpPacketsReceived() const { return udpRxCount_; }
    uint32_t dtlsPacketsReceived() const { return dtlsRxCount_; }
    uint32_t srtpPacketsOk() const { return srtpOkCount_; }
    uint32_t srtpPacketsFail() const { return srtpFailCount_; }
    int lastDtlsError() const { return lastDtlsError_; }
    unsigned nacksSent() const { return nacksSent_; }
    unsigned queuedVideoMs() const { return queuedVideoMs_; }
    unsigned lastInputAckMs() const { return sctp_.lastInputAckMs(); }
    unsigned inputWaitMs() const { return sctp_.inputWaitMs(pspNowMs()); }
    int networkRttMs() const { return pspNowMs() - lastRttMs_ < 6000 ? networkRttMs_ : -1; }
    int hostVideoMs() const { return pspNowMs() - lastTimingMs_ < 2000 ? hostVideoMs_ : -1; }

    // Pump UDP (STUN keepalives, DTLS/SCTP, SRTP H.264 & Opus) for up to `timeoutMs`.
    bool pump(int timeoutMs, const webrtc::H264AccessUnitFn& onVideoNalus, const WebRtcOpusFn& onOpusAudio,
              const std::function<void()>& pollInput);

    // Send a Selkies text command (e.g. "js,b,0,1,1.000", "r,480x272") over the WebRTC DataChannel.
    bool sendDataChannelText(const std::string& text);

    // Send an SRTCP PLI (Picture Loss Indication) to request an immediate H.264 IDR keyframe.
    void sendPliKeyframeRequest(bool recovery = false);
    void confirmVideoStarted() { pendingSettingsSinceMs_ = 0; }

private:
    bool ensureCertificate(std::string& errorOut);
    bool initUdpSocket(std::string& errorOut);
    bool sendUdpTo(const uint8_t* data, size_t len, const sockaddr_in& dst);
    bool sendRtcp(const std::vector<uint8_t>& packet);
    void drainSignalingMessages();
    void handleSignalingText(const std::string& text);
    void sendStunChecks();
    bool runDtlsHandshake(std::string& errorOut, const WebRtcProgressFn& progress);
    bool sendDtlsPacket(std::vector<uint8_t> pkt);
    bool flushDtlsWrites();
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

    WsClientPSP sigWs_;
    WsClientPSP roomWs_;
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
    uint64_t lastStunCheckMs_ = 0;
    uint64_t lastRttMs_ = 0;
    int networkRttMs_ = -1;
    uint64_t lastTimingMs_ = 0;
    int hostVideoMs_ = -1;
    uint64_t lastPliMs_ = 0;
    uint64_t lastRrMs_ = 0;
    uint64_t lastSctpInitMs_ = 0;
    uint64_t sctpAssociatedMs_ = 0;
    uint32_t highestVideoSeq_ = 0;
    bool haveVideoSeq_ = false;
    unsigned nacksSent_ = 0;
    uint32_t localRtcpSsrc_ = 0x50535000u;

    // DTLS 1.2 + use_srtp state
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config conf_{};
    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context ctrDrbg_{};
    mbedtls_timing_delay_context timer_{};
    bool dtlsInited_ = false;
    bool dtlsReady_ = false;
    int lastDtlsError_ = 0;
    std::deque<std::vector<uint8_t>> dtlsRxQueue_;
    std::deque<std::vector<uint8_t>> dtlsTxQueue_;
    PspMutex dtlsWriteLock_;
    PspMutex sctpLock_;
    PspMutex rtcpSendLock_;

    // Exported DTLS-SRTP keying material
    bool srtpKeysExported_ = false;
    uint8_t srtpKeyBlock_[60]{};

    webrtc::SrtpContext srtpRecv_;
    webrtc::SrtpContext srtpSend_;
    webrtc::H264RtpReceiver video_;
    unsigned queuedVideoMs_ = 0;
    std::vector<uint8_t> udpBuf_;

    uint32_t udpRxCount_ = 0;
    uint32_t dtlsRxCount_ = 0;
    uint32_t srtpOkCount_ = 0;
    uint32_t srtpFailCount_ = 0;
    uint64_t iceStartMs_ = 0;

    webrtc::SctpDataChannel sctp_;
    bool sentSctpInit_ = false;
    bool sentInitialSettings_ = false;
    uint64_t pendingSettingsSinceMs_ = 0;
    int targetW_ = 480;
    int targetH_ = 272;
};

} // namespace rommpsp
