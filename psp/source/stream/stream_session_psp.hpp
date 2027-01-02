#pragma once

#include "psp_sync.hpp"
#include "webrtc_session_psp.hpp"
#include "ws_client_psp.hpp"
#include "../ui/gu_graphics.hpp"
#include "rommpsp/romm_api.hpp"
#include "rommpsp/streaming_protocol.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#ifdef __PSP__
#include <opus/opus.h>
#include <pspmpeg.h>
#endif

namespace rommpsp {

class StorageManager;
struct MappedPad;

using StreamProgressFn = std::function<bool(const std::string& stage, float frac, const std::string& detail)>;
using StreamClosingFn = std::function<void(const char* stage)>;

struct StreamLaunchParams {
    int64_t romId = 0;
    std::string romTitle;
    std::string platform;
    std::string container;
    std::string claimedAt;
    std::string emulatorLabel;
    std::string roomUrl;
    std::string serverOrigin;
    std::string cookieHeader;
    std::string bearerToken;
    std::string caBundlePath;
    bool supportsLiveStates = false;
    bool hasAutosave = false;
    int maxSlots = 0;
    int width = 480;
    int height = 272;
    int jpegQuality = 65;
    bool stretchFull = false;
    bool isJoiner = false;
    bool allowInsecureTls = true;
    bool preferMediaEngineH264 = true;
    std::string avcModulePath;
    std::string stallReportPath;
};

struct StreamSessionResult {
    bool ran = false;
    bool savedOnExit = false;
    std::string errorMessage;
    std::string disconnectDiagnostic;
};

// Media Engine H.264/WebRTC or striped JPEG/WebSocket, with Opus audio.
class StreamSessionPSP {
public:
    StreamSessionPSP();
    ~StreamSessionPSP();

    // Runs a complete end-to-end streaming session (connect -> play -> Pause Menu -> graceful release).
    // Writes stream preferences and confirmed controls while the menu is open.
    StreamSessionResult runInteractive(
        GuGraphics& gfx,
        RommApiClient& api,
        AppSettings& settings,
        const StorageManager& storage,
        const StreamLaunchParams& params,
        const StreamProgressFn& progress = nullptr,
        const StreamClosingFn& closing = nullptr
    );

private:
    bool start(RommApiClient& api, const StreamLaunchParams& params, std::string& errorOut, const StreamProgressFn& progress);
    bool connectWebRtc(std::string& errorOut, const StreamProgressFn& progress);
    bool reconnectWebRtc(RommApiClient& api, std::string& errorOut, const StreamProgressFn& progress);
    void stop(const StreamClosingFn& closing = nullptr);

    bool initFrameBuffers();
    void shutdownFrameBuffers();
    bool switchContainerModeIfNeeded(const std::string& targetMode, std::string& errorOut);
    void restoreContainerModeIfSwitched();
    void sendWebSocketStreamStart();

    bool initMediaEngineDecoder(std::string& errorOut);
    void shutdownMediaEngineDecoder();
    int decodeAccessUnit(const uint8_t* data, size_t len, int slot);
    void handleH264AccessUnit(const uint8_t* data, size_t len);
    void handleRawH264Nalus(const std::vector<std::vector<uint8_t>>& nalus, bool packetLoss);
    void handleJpegStripe(const SelkiesVideoPacket& pkt);

    bool initAudio();
    void shutdownAudio();
    void handleRawOpusPacket(const uint8_t* opusPtr, size_t opusLen);
    void pushResampledAudio48To44(const int16_t* pcm48, size_t frames48);

    bool sendControlText(const std::string& text);
    void sendWebSocketQuality();
    void requestKeyframe();
    void pushInput(const MappedPad& pad);
    void sendInputChanges(const float (&buttons)[16], const float (&axes)[4]);
    void releaseAllInputs();
    void disconnectGamepad();
    bool pumpMediaStep(int timeoutMs, const std::function<void()>& pollInput = {});
    void renderVideoFrameGu(bool stretchFull);
    void countFrameForHud(bool presented);
    void markStreamStage(const char* stage);
    std::string statusLine() const;

#ifdef __PSP__
    static int mediaThreadEntry(SceSize args, void* argp);
    static int audioThreadEntry(SceSize args, void* argp);
    static int heartbeatThreadEntry(SceSize args, void* argp);
#endif

    StreamLaunchParams params_;
    WebstationSessionContext wsCtx_;
    WsClientPSP ws_;
    WebRtcTransportPSP rtc_;
    bool useWebRtc_ = false;
    std::atomic<bool> active_{false};
    std::atomic<bool> stopRequested_{false};

#ifdef __PSP__
    SceUID mediaThreadId_ = -1;
    SceUID audioThreadId_ = -1;
    SceUID heartbeatThreadId_ = -1;
    int audioChannel_ = -1;
    OpusDecoder* opus_ = nullptr;
#endif

    // sceMpeg mode 1 uses a caller-provided Annex-B ES buffer.
    bool meReady_ = false;
    bool ownAvcodec_ = false;
    bool ownMpegbase_ = false;
    bool mpegInited_ = false;
    bool mpegCreated_ = false;
#ifdef __PSP__
    SceUID avcModuleId_ = -1;
#endif
    int avcShutdownError_ = 0;
    std::atomic<const char*> streamStage_{nullptr};
    std::atomic<uint32_t> stageSinceUs_{0};
    bool stallReportFailed_ = false;
#ifdef __PSP__
    SceMpeg mpeg_{};
    SceMpegAu mpegAu_{};
#endif
    void* mpegMem_ = nullptr;
    void* esBufPtr_ = nullptr;
    uint32_t ptsCounter_ = 90000u;
    std::vector<uint8_t> cachedSps_;
    std::vector<uint8_t> cachedPps_;
    std::vector<uint8_t> auAccum_;
    bool waitingForIdr_ = true;

    // Live diagnostics for waiting screen
    std::atomic<uint32_t> diagNalus_{0};
    std::atomic<uint32_t> diagIdrs_{0};
    std::atomic<uint32_t> diagAus_{0};
    std::atomic<int32_t> diagLastRc_{0};
    std::atomic<uint32_t> diagMeErr_{0};
    std::atomic<uint32_t> diagLastPics_{0};
    std::atomic<int32_t> diagLastW_{0};
    std::atomic<int32_t> diagLastH_{0};
    std::atomic<int32_t> diagSpsW_{0};
    std::atomic<int32_t> diagSpsH_{0};
    std::atomic<uint32_t> diagSpsProf_{0};
    std::atomic<uint32_t> diagSpsLvl_{0};
    std::atomic<uint32_t> diagPps8x8_{0};
    std::atomic<uint32_t> diagCabac_{0};
    std::atomic<uint32_t> diagSpsRefs_{0};
    std::atomic<uint32_t> diagJpegStripes_{0};
    std::atomic<uint32_t> diagWsMsgs_{0};
    std::string activeEncoder_ = "jpeg";

    // Dual-mode switch tracking: if we switched a shared webstation container from "webrtc" to
    // "websockets", restore it to its original mode on stop()/disconnect!
    std::string switchApiUrl_;
    std::string restoreModeOnExit_;

    // 3-slot 512x288 GU_PSM_5650 frame buffers + reusable JPEG scanline scratch buffer
    static constexpr int kTexW = 512;
    static constexpr int kTexH = 288;
    streaming::AvcFrameQueue avcFrames_;
    uint16_t* sharedFrames_[streaming::AvcFrameQueue::kSlots]{};
    int sharedW_[streaming::AvcFrameQueue::kSlots]{};
    int sharedH_[streaming::AvcFrameQueue::kSlots]{};
    int latestSlot_ = -1;
    std::vector<uint8_t> jpegRowBuf_;
    uint16_t lastCountedJpegFrameId_ = 0xFFFFu;
    bool hasCountedJpegFrame_ = false;

    // Opus 48kHz -> PSP 44.1kHz double-buffered audio ring
    static constexpr uint32_t kRingFrames = 8192;
    static constexpr uint32_t kRingMask = kRingFrames - 1;
    static constexpr int kAudioChunkSamples = 512;
    int16_t audioRing_[kRingFrames * 2] = {};
    std::atomic<uint32_t> ringRead_{0};
    std::atomic<uint32_t> ringWrite_{0};
    std::atomic<bool> audioMuted_{false};
    uint32_t resamplePos16_ = 0;
    bool audioReady_ = false;

    // Differential W3C gamepad state
    bool padConnected_ = false;
    float prevBtns_[16] = {};
    float prevAxes_[4] = {};
    uint64_t lastPadHeartbeatMs_ = 0;
    uint64_t lastFrameAckMs_ = 0;
    uint16_t latestFrameId_ = 0;

    // Stats & heartbeat client
    streaming::PadSampleStats padStats_;
    uint64_t fpsWindowStartMs_ = 0;
    uint32_t fpsWindowFrames_ = 0;
    float fps_ = 0.0f;
    uint32_t decodedInWindow_ = 0;
    uint32_t decodeCalls_ = 0;
    uint64_t decodeTimeUs_ = 0;
    uint32_t lossesInWindow_ = 0;
    unsigned decodeFps_ = 0;
    unsigned decodeMs_ = 0;
    unsigned videoLosses_ = 0;
    unsigned peakQueueMs_ = 0;
    unsigned queueMs_ = 0;
    std::atomic<int> heartbeatStatus_{0};
    std::string serverEndReason_;
    mutable PspMutex statusLock_;
    std::string statusText_ = "Connecting...";
    CurlHttpClient hbHttp_;
};

} // namespace rommpsp
