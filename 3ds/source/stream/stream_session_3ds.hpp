#pragma once

#include "ws_client_3ds.hpp"
#include "webrtc_session_3ds.hpp"
#include "romm3ds/romm_api.hpp"
#include "romm3ds/streaming_protocol.hpp"
#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <opus/opus.h>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include "vdec.h"
}

namespace romm3ds {

using StreamProgressFn = std::function<bool(const std::string& stage, float frac, const std::string& detail)>;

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
    bool supportsLiveStates = false;
    int maxSlots = 0;
    int width = 640;
    int height = 368;
    int bitrateKbps = 1500;
    int targetFps = 60;
    bool isNew3ds = false;
    bool isJoiner = false;
    bool allowInsecureTls = false;
};

class StreamSession3DS {
public:
    StreamSession3DS();
    ~StreamSession3DS();

    bool start(RommApiClient& api, const StreamLaunchParams& params, std::string& errorOut, const StreamProgressFn& progress = nullptr);
    void stop();

    bool isActive() const { return active_; }
    const StreamLaunchParams& params() const { return params_; }
    bool usingHardwareH264() const { return mvdReady_; }
    bool usingSoftwareH264() const { return swMode_; }
    bool usingHardwareY2r() const { return y2rReady_; }
    bool isOversized() const { return streamTooLarge_; }
    int oversizedWidth() const { return oversizedW_; }
    int oversizedHeight() const { return oversizedH_; }
    bool audioReady() const { return audioReady_; }
    float currentFps() const { return fps_; }
    uint32_t decodedFrameCount() const { return framesDecoded_; }
    std::string statusLine() const;
    std::string disconnectReason() const;

    void updateQuality(int width, int height, int bitrateKbps, int targetFps = 60);
    void requestKeyframe();
    void pushInput(u32 keysHeld, const circlePosition& cpad, const circlePosition& cstick,
                   const StreamButtonMapping& map, uint32_t extraButtonsMask = 0);
    void releaseAllInputs();
    void renderTopScreen(bool stretchFull);
    void tickHeartbeat(RommApiClient& api);

private:
    static void mediaThreadMain(void* arg);
    static void swVideoThreadMain(void* arg);
    static void swAudioThreadMain(void* arg);
    static void heartbeatThreadMain(void* arg);
    bool initMvdDecoder(int width, int height);
    void shutdownMvdDecoder();
    bool initSwVideo();
    void shutdownSwVideo();
    bool convertSwY2r(const VdecPicture& pic, C3D_Tex& dstTex);
    bool convertSwCpu(const VdecPicture& pic, C3D_Tex& dstTex);
    void handleH264Frame(const SelkiesVideoPacket& pkt);
    void handleRawH264Nalus(const std::vector<std::vector<uint8_t>>& nalus, bool triggerRender, bool packetLoss = false);
    void handleSwH264Nalus(const std::vector<std::vector<uint8_t>>& nalus, bool triggerRender, bool packetLoss = false);
    void handleJpegFrame(const SelkiesVideoPacket& pkt);
    bool initAudio();
    void shutdownAudio();
    void handleOpusAudio(const uint8_t* pkt, size_t len);
    void handleRawOpusPacket(const uint8_t* opusPtr, size_t opusLen);
    bool sendControlText(const std::string& text);
    void ensureVideoTexture();
    void releaseVideoTexture();

    StreamLaunchParams params_;
    WebstationSessionContext wsCtx_;
    WsClient3DS ws_;
    WebRtcTransport3DS rtc_;
    bool useWebRtc_ = false;
    volatile bool active_ = false;
    volatile bool stopRequested_ = false;
    Thread mediaThread_ = nullptr;
    Thread heartbeatThread_ = nullptr;

    // Hardware H.264 decoder (New 3DS mvdstd)
    bool mvdReady_ = false;
    MVDSTD_Config mvdCfg_{};
    uint8_t* mvdInBuf_ = nullptr;
    uint16_t* mvdOutBuf_ = nullptr;
    int mvdConfigW_ = 0;
    int mvdConfigH_ = 0;
    int mvdOutStride_ = 1024;
    u32 mvdWorkBufSize_ = 0;
    bool gotFirstSps_ = false;
    bool waitingForIdr_ = true;
    volatile bool streamTooLarge_ = false;
    volatile int oversizedW_ = 0;
    volatile int oversizedH_ = 0;
    uint32_t idrCount_ = 0;
    uint32_t lossCount_ = 0;
    uint8_t spsProfileIdc_ = 0;
    std::vector<uint8_t> auAccum_;
    bool auHasSlice_ = false;

    // Software H.264 decoder (Old 3DS / 2DS: OpenCORE AVC pvavc + y2r:u HW YUV->RGB565)
    static constexpr unsigned kSwTexW = 512;
    static constexpr unsigned kSwTexH = 256;
    static constexpr int kSwMaxW = 480;
    static constexpr int kSwMaxH = 256;
    static constexpr size_t kMaxSwQueue = 16;
    static constexpr size_t kMaxSwAudioQueue = 12;
    struct SwQueuedAu {
        std::vector<uint8_t> data; // 4-byte Annex-B + 64 trailing zero bytes
        size_t rawSize = 0;
        bool isIdr = false;
        int width = 0;
        int height = 0;
    };
    struct SwQueuedAudio {
        std::vector<uint8_t> data;
        u64 arrivedMs = 0;
    };
    bool swMode_ = false;
    Thread swVideoThread_ = nullptr;
    Thread swAudioThread_ = nullptr;
    void* swDecoder_ = nullptr;
    int swDecodedW_ = 0;
    int swDecodedH_ = 0;
    Handle y2rEvent_ = 0;
    bool y2rReady_ = false;
    // 3-slot lock-free texture ring: swVideoThread_ never writes a slot PICA200 is drawing!
    C3D_Tex swTex_[3]{};
    bool swTexReady_ = false;
    int swLatestTex_ = -1;
    int swReadingTex_ = -1;
    unsigned swTexFrameW_[3] = {0, 0, 0};
    unsigned swTexFrameH_[3] = {0, 0, 0};
    LightLock swTexLock_{};
    uint8_t swClamp5_[1024]{};
    uint8_t swClamp6_[1024]{};
    std::vector<uint8_t> swSps_;
    std::vector<uint8_t> swPps_;
    std::vector<uint8_t> swAuSlices_;
    bool swAuIsIdr_ = false;
    std::atomic<bool> swWaitingForIdr_{true};
    int swSpsW_ = 0;
    int swSpsH_ = 0;
    u64 lastSwPliMs_ = 0;
    u64 lastSwResizeRetryMs_ = 0;
    u64 lastSwPadRefreshMs_ = 0;
    u64 lastSwAxisMs_[4] = {0, 0, 0, 0};
    uint32_t swDecodeErrors_ = 0;
    uint32_t swSkippedDisplays_ = 0;
    LightLock swQueueLock_{};
    LightEvent swVideoEvent_{};
    std::deque<SwQueuedAu> swAuQueue_;
    LightLock swAudioQueueLock_{};
    LightEvent swAudioEvent_{};
    std::deque<SwQueuedAudio> swAudioQueue_;

    // GPU Texture & double-buffer handoff (New 3DS media thread -> main PICA200 render thread)
    static constexpr unsigned kTexW = 1024;
    static constexpr unsigned kTexH = 512;
    C3D_Tex videoTex_{};
    Tex3DS_SubTexture subTex_{};
    C2D_Image videoImg_{};
    uint16_t* linearStage_ = nullptr;
    bool texReady_ = false;

    LightLock frameLock_{};
    // 3-slot lock-free ping-pong handoff: Core 2 media thread NEVER blocks on Core 0's Morton swizzle!
    std::vector<uint16_t> sharedFrames_[3];
    unsigned sharedW_[3] = {0, 0, 0};
    unsigned sharedH_[3] = {0, 0, 0};
    int latestSlot_ = -1;
    int readingSlot_ = -1;
    unsigned lastRenderedW_ = 0;
    unsigned lastRenderedH_ = 0;
    bool frameDirty_ = false;

    // Opus + ndsp audio (New 3DS: 48kHz stereo; Old 3DS/2DS: 24kHz mono)
    static constexpr int kAudioBufs = 8;
    static constexpr size_t kOpusFrameSamples = 960;
    static constexpr int kSwAudioRate = 24000;
    static constexpr int kSwAudioBitrate = 32000;
    static constexpr size_t kSwOpusMaxSamples = 1440; // up to 60ms @ 24kHz
    OpusDecoder* opus_ = nullptr;
    bool audioReady_ = false;
    int audioRate_ = 48000;
    int audioChannels_ = 2;
    size_t audioMaxSamples_ = kOpusFrameSamples;
    ndspWaveBuf waveBufs_[kAudioBufs]{};
    int16_t* audioLinear_ = nullptr;
    int audioSlot_ = 0;

    // Differential gamepad state
    bool padConnected_ = false;
    float prevBtns_[16] = {0};
    float prevAxes_[4] = {0};
    u64 lastPadHeartbeatMs_ = 0;
    u64 lastFrameAckMs_ = 0;
    uint16_t latestFrameId_ = 0;
    u64 lastRommHeartbeatMs_ = 0;

    volatile uint32_t framesDecoded_ = 0;
    u64 fpsWindowStartMs_ = 0;
    uint32_t fpsWindowFrames_ = 0;
    float fps_ = 0.0f;
    mutable LightLock statusLock_{};
    CurlHttpClient hbHttp_;
    std::string statusText_ = "Connecting...";
    std::string disconnectReason_;
};

} // namespace romm3ds
