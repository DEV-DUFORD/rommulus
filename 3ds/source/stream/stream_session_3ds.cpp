#include "stream_session_3ds.hpp"
#include "romm3ds/http_client.hpp"
#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <jpeglib.h>

namespace romm3ds {

namespace {

// New 3DS mvd hardware H.264 decoder (MVD_DEFAULT_WORKBUF_SIZE) supports up to 720p (1280x720);
// feeding >720p (e.g. 1080p from a PC multiplayer host) overflows mvd's internal DPB and faults!
constexpr size_t kMvdInBufSize = 512 * 1024;
constexpr int kMaxStreamW = 1280;
constexpr int kMaxStreamH = 720;

struct StreamJpegErr {
    jpeg_error_mgr pub;
    jmp_buf env;
};

void streamJpegExit(j_common_ptr cinfo) {
    auto* e = reinterpret_cast<StreamJpegErr*>(cinfo->err);
    longjmp(e->env, 1);
}

inline uint16_t rgb888ToRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

} // namespace

StreamSession3DS::StreamSession3DS() {
    LightLock_Init(&frameLock_);
    LightLock_Init(&statusLock_);
}

StreamSession3DS::~StreamSession3DS() {
    stop();
}

std::string StreamSession3DS::statusLine() const {
    LightLock_Lock(&statusLock_);
    std::string copy = statusText_;
    LightLock_Unlock(&statusLock_);
    return copy;
}

void StreamSession3DS::ensureVideoTexture() {
    if (texReady_) return;
    if (!C3D_TexInit(&videoTex_, kTexW, kTexH, GPU_RGB565)) return;
    C3D_TexSetFilter(&videoTex_, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&videoTex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    std::memset(videoTex_.data, 0, kTexW * kTexH * sizeof(uint16_t));
    GSPGPU_FlushDataCache(videoTex_.data, kTexW * kTexH * sizeof(uint16_t));
    videoImg_.tex = &videoTex_;
    videoImg_.subtex = &subTex_;
    texReady_ = true;
}

void StreamSession3DS::releaseVideoTexture() {
    if (texReady_) {
        C3D_TexDelete(&videoTex_);
        texReady_ = false;
    }
}

bool StreamSession3DS::initMvdDecoder(int /*width*/, int /*height*/) {
    shutdownMvdDecoder();
    if (!params_.isNew3ds) return false;

    // Launch New 3DS hardware H.264 sysmodule (mvd) on-demand via pm:app ONLY if not already registered!
    // Calling PMAPP_LaunchTitle when mvd:STD is already running spawns a duplicate mvd -> ErrDisp!
    bool mvdRegistered = false;
    srvIsServiceRegistered(&mvdRegistered, "mvd:STD");
    if (!mvdRegistered && R_SUCCEEDED(pmAppInit())) {
        FS_ProgramInfo prog{};
        prog.programId = 0x0004013020004102ULL;
        prog.mediaType = MEDIATYPE_NAND;
        Result lrc = PMAPP_LaunchTitle(&prog, 0);
        pmAppExit();
        if (R_SUCCEEDED(lrc)) {
            for (int i = 0; i < 20; ++i) {
                srvIsServiceRegistered(&mvdRegistered, "mvd:STD");
                if (mvdRegistered) break;
                svcSleepThread(25000000LL);
            }
        }
    }

    // Initialize New 3DS hardware H.264 decoder (MVD_OUTPUT_BGR565 matches PICA200 GPU_RGB565 byte order!)
    // Note: mvdstdInit() already rolls back mvdstdRefCount on failure AND can return positive MVD status codes!
    Result rc = mvdstdInit(MVDMODE_VIDEOPROCESSING, MVD_INPUT_H264, MVD_OUTPUT_BGR565, MVD_DEFAULT_WORKBUF_SIZE, nullptr);
    if (rc != 0) {
        return false;
    }
    // Mark mvdReady_ immediately after mvdstdInit succeeds so shutdownMvdDecoder()
    // always calls mvdstdExit() (preventing a 9.44 MB linear FCRAM leak if linearAlloc fails!).
    mvdReady_ = true;

    mvdInBuf_ = static_cast<uint8_t*>(linearAlloc(kMvdInBufSize));
    mvdOutBuf_ = static_cast<uint16_t*>(linearAlloc(kMaxStreamW * kMaxStreamH * sizeof(uint16_t)));
    if (!mvdInBuf_ || !mvdOutBuf_) {
        shutdownMvdDecoder();
        return false;
    }

    mvdConfigW_ = 400;
    mvdConfigH_ = 240;
    mvdstdGenerateDefaultConfig(
        &mvdCfg_,
        static_cast<u32>(mvdConfigW_),
        static_cast<u32>(mvdConfigH_),
        static_cast<u32>(mvdConfigW_),
        static_cast<u32>(mvdConfigH_),
        nullptr,
        reinterpret_cast<u32*>(mvdOutBuf_),
        nullptr
    );
    MVDSTD_SetConfig(&mvdCfg_);

    mvdWorkBufSize_ = MVD_DEFAULT_WORKBUF_SIZE;
    gotFirstSps_ = false;
    waitingForIdr_ = true;
    streamTooLarge_ = false;
    oversizedW_ = 0;
    oversizedH_ = 0;
    return true;
}

void StreamSession3DS::shutdownMvdDecoder() {
    if (mvdReady_) {
        mvdstdExit();
        mvdReady_ = false;
    }
    if (mvdInBuf_) {
        linearFree(mvdInBuf_);
        mvdInBuf_ = nullptr;
    }
    if (mvdOutBuf_) {
        linearFree(mvdOutBuf_);
        mvdOutBuf_ = nullptr;
    }
}

bool StreamSession3DS::initAudio() {
    shutdownAudio();
    int err = 0;
    opus_ = opus_decoder_create(48000, 2, &err);
    if (!opus_ || err != OPUS_OK) {
        opus_ = nullptr;
        return false;
    }

    if (R_FAILED(ndspInit())) {
        opus_decoder_destroy(opus_);
        opus_ = nullptr;
        return false;
    }

    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, 48000.0f);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12] = {1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ndspChnSetMix(0, mix);

    audioLinear_ = static_cast<int16_t*>(linearAlloc(kAudioBufs * kOpusFrameSamples * 2 * sizeof(int16_t)));
    if (!audioLinear_) {
        ndspExit();
        opus_decoder_destroy(opus_);
        opus_ = nullptr;
        return false;
    }
    std::memset(audioLinear_, 0, kAudioBufs * kOpusFrameSamples * 2 * sizeof(int16_t));
    for (int i = 0; i < kAudioBufs; ++i) {
        std::memset(&waveBufs_[i], 0, sizeof(ndspWaveBuf));
        waveBufs_[i].data_vaddr = audioLinear_ + i * kOpusFrameSamples * 2;
        waveBufs_[i].nsamples = kOpusFrameSamples;
        waveBufs_[i].status = NDSP_WBUF_DONE;
    }
    audioSlot_ = 0;
    audioReady_ = true;
    return true;
}

void StreamSession3DS::shutdownAudio() {
    if (audioReady_) {
        ndspChnWaveBufClear(0);
        ndspChnReset(0);
        if (audioLinear_) {
            linearFree(audioLinear_);
            audioLinear_ = nullptr;
        }
        ndspExit();
        audioReady_ = false;
    }
    if (opus_) {
        opus_decoder_destroy(opus_);
        opus_ = nullptr;
    }
}

bool StreamSession3DS::start(RommApiClient& api, const StreamLaunchParams& params, std::string& errorOut, const StreamProgressFn& progress) {
    stop();
    if (mediaThread_ || heartbeatThread_) {
        errorOut = "Previous stream session still shutting down";
        return false;
    }
    params_ = params;

    auto logStream = [](const std::string& line) {
        FILE* f = std::fopen("sdmc:/3ds/rommulus/stream.log", "a");
        if (f) {
            std::fprintf(f, "%s\n", line.c_str());
            std::fclose(f);
        }
    };
    std::remove("sdmc:/3ds/rommulus/stream.log");
    logStream("start roomUrl=" + params_.roomUrl);

    if (progress && !progress("Fetching Webstation context...", 0.86f, params_.emulatorLabel)) {
        errorOut = "Cancelled";
        return false;
    }

    // Retry context fetch up to 10s in case container proxy is still coming online right after /status
    bool gotCtx = false;
    std::string lastCtxErr;
    for (int attempt = 0; attempt < 15; ++attempt) {
        auto ctxRes = api.fetchWebstationContext(params_.roomUrl);
        if (ctxRes.success) {
            wsCtx_ = std::move(ctxRes.value);
            gotCtx = true;
            break;
        }
        lastCtxErr = ctxRes.errorMessage;
        logStream("ctx attempt " + std::to_string(attempt) + " failed: " + lastCtxErr);
        if (ctxRes.httpStatus == 401 || ctxRes.httpStatus == 403 || ctxRes.httpStatus == 404) {
            break;
        }
        if (progress && !progress("Waiting for stream room...", 0.88f, lastCtxErr)) {
            errorOut = "Cancelled";
            return false;
        }
        svcSleepThread(500000000LL);
    }
    if (!gotCtx) {
        errorOut = lastCtxErr.empty() ? "Failed fetching stream context" : lastCtxErr;
        logStream("ctx fatal: " + errorOut);
        return false;
    }

    // Refresh cookieHeader from HTTP client jar so any Set-Cookie returned by /api/session/context is forwarded!
    {
        std::string refreshedCookie = api.sessionCookie();
        if (!refreshedCookie.empty()) {
            params_.cookieHeader = refreshedCookie;
        }
    }

    std::string mediaWsUrl = streaming::buildMediaWsUrl(params_.roomUrl, wsCtx_.iframeSrc);
    std::string subprotos = streaming::buildSubprotocolHeader(wsCtx_.userToken);
    logStream("ctx ok iframe=" + wsCtx_.iframeSrc + " wsUrl=" + mediaWsUrl);

    useWebRtc_ = false;
    if (progress && !progress("Connecting Selkies stream...", 0.90f, params_.emulatorLabel)) {
        errorOut = "Cancelled";
        return false;
    }

    std::string wsErr;
    if (!ws_.connect(mediaWsUrl, subprotos, params_.cookieHeader, params_.bearerToken, wsErr, params_.allowInsecureTls)) {
        logStream("ws connect returned: " + wsErr);
        // HTTP 409 on /api/websockets means Selkies is running in WebRTC mode -> seamlessly switch to native 3DS WebRTC!
        if (wsErr.find("409") != std::string::npos) {
            logStream("Server is serving WebRTC (409 on websockets) -> switching to Native 3DS WebRTC!");
            useWebRtc_ = true;
            if (!rtc_.connect(params_.roomUrl, wsCtx_, params_.cookieHeader, params_.bearerToken,
                              params_.width, params_.height, params_.bitrateKbps, params_.targetFps,
                              errorOut, progress, params_.isJoiner, params_.allowInsecureTls)) {
                logStream("rtc connect failed: " + errorOut);
                stop();
                return false;
            }
            logStream("WebRTC connected!");
        } else {
            errorOut = wsErr;
            stop();
            return false;
        }
    } else {
        logStream("ws connected!");
    }

    if (progress && !progress("Initializing H.264 & Opus...", 0.97f, params_.isNew3ds ? "New 3DS MVD HW" : "JPEG fallback")) {
        stop();
        errorOut = "Cancelled";
        return false;
    }

    ensureVideoTexture();
    if (!texReady_) {
        stop();
        errorOut = "Failed allocating 3DS streaming texture";
        return false;
    }
    bool mvdOk = initMvdDecoder(params_.width, params_.height);
    bool audOk = initAudio();
    logStream(std::string("mode=") + (useWebRtc_ ? "WebRTC" : "WebSockets") +
              " mvd=" + (mvdOk ? "OK" : "FALLBACK") + " opus=" + (audOk ? "OK" : "OFF"));

    if (!useWebRtc_) {
        ws_.sendText("_pad,1");
        ws_.sendText(streaming::buildSettingsCommand(
            params_.width,
            params_.height,
            params_.targetFps,
            params_.bitrateKbps,
            true
        ));
        ws_.sendText(streaming::buildResizeCommand(params_.width, params_.height));
        ws_.sendText("START_VIDEO");
        ws_.sendText("START_AUDIO");
        ws_.sendText("REQUEST_KEYFRAME");
    }

    padConnected_ = false;
    std::memset(prevBtns_, 0, sizeof(prevBtns_));
    std::memset(prevAxes_, 0, sizeof(prevAxes_));
    framesDecoded_ = 0;
    fps_ = 0.0f;
    fpsWindowFrames_ = 0;
    fpsWindowStartMs_ = osGetTime();
    lastRommHeartbeatMs_ = osGetTime();
    lastFrameAckMs_ = osGetTime();
    stopRequested_ = false;
    active_ = true;

    LightLock_Lock(&statusLock_);
    statusText_ = useWebRtc_
        ? (mvdReady_ ? "WebRTC (H.264 HW)" : "WebRTC (No MVD)")
        : (mvdReady_ ? "Streaming (H.264 HW)" : "Streaming (JPEG)");
    LightLock_Unlock(&statusLock_);

    s32 prio = 0;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // On New 3DS, run mediaThread_ on dedicated Core 2 (zero contention with Core 0 PICA200 rendering!);
    // fall back to Core -2 at higher priority (prio - 1) if Core 2 isn't available.
    mediaThread_ = params_.isNew3ds
        ? threadCreate(mediaThreadMain, this, 96 * 1024, std::max<s32>(0x18, prio - 1), 2, false)
        : nullptr;
    if (!mediaThread_) {
        mediaThread_ = threadCreate(mediaThreadMain, this, 96 * 1024, std::max<s32>(0x18, prio - 1), -2, false);
    }
    if (!mediaThread_) {
        errorOut = "Failed starting stream media thread";
        stop();
        return false;
    }

    // Spawn low-priority background heartbeat thread for host sessions (guests don't own the container!)
    if (!params_.isJoiner) {
        heartbeatThread_ = threadCreate(heartbeatThreadMain, this, 32 * 1024, prio + 2, -2, false);
    }
    return true;
}

void StreamSession3DS::heartbeatThreadMain(void* arg) {
    auto* self = static_cast<StreamSession3DS*>(arg);
    if (!self || self->params_.serverOrigin.empty()) return;

    self->hbHttp_.clearAbort();
    self->hbHttp_.setAllowInsecureTls(self->params_.allowInsecureTls);
    self->hbHttp_.setBearerToken(self->params_.bearerToken);
    self->hbHttp_.setSessionCookie(self->params_.cookieHeader);
    RommApiClient hbApi(self->hbHttp_);
    hbApi.setOrigin(self->params_.serverOrigin);

    u64 lastMs = osGetTime();
    while (!self->stopRequested_) {
        svcSleepThread(250000000LL); // wake every 250ms to check stopRequested_ cleanly
        if (self->stopRequested_) break;
        u64 now = osGetTime();
        if (now - lastMs >= 15000) {
            lastMs = now;
            hbApi.streamHeartbeat(self->params_.platform, self->params_.container, self->params_.claimedAt);
        }
    }
    self->hbHttp_.closePersistentHandle();
}

bool StreamSession3DS::sendControlText(const std::string& text) {
    if (useWebRtc_) return rtc_.sendDataChannelText(text);
    return ws_.sendText(text);
}

void StreamSession3DS::stop() {
    if (padConnected_) {
        sendControlText(streaming::buildGamepadDisconnectCommand(0));
        padConnected_ = false;
    }
    stopRequested_ = true;
    hbHttp_.requestAbort();

    // Join Core 2 mediaThread_ BEFORE closing rtc_/ws_ so mbedtls SSL/SCTP/UDP state is never freed while in use!
    bool mediaJoined = true;
    if (mediaThread_) {
        if (R_SUCCEEDED(threadJoin(mediaThread_, 10000000000ULL))) {
            threadFree(mediaThread_);
            mediaThread_ = nullptr;
        } else {
            mediaJoined = false;
            if (FILE* lf = std::fopen("sdmc:/3ds/rommulus/stream.log", "a")) {
                std::fprintf(lf, "[stream] WARN: mediaThread_ join timed out; deferring teardown to avoid UAF\n");
                std::fclose(lf);
            }
        }
    }
    if (heartbeatThread_) {
        if (R_SUCCEEDED(threadJoin(heartbeatThread_, 10000000000ULL))) {
            threadFree(heartbeatThread_);
            heartbeatThread_ = nullptr;
        }
    }

    useWebRtc_ = false;
    active_ = false;
    if (!mediaJoined) {
        return;
    }

    ws_.close();
    rtc_.close();
    gotFirstSps_ = false;
    waitingForIdr_ = true;
    idrCount_ = 0;
    lossCount_ = 0;
    spsProfileIdc_ = 0;
    auAccum_.clear();
    auHasSlice_ = false;
    shutdownAudio();
    shutdownMvdDecoder();
    releaseVideoTexture();
    for (int i = 0; i < 3; ++i) {
        sharedFrames_[i].clear();
        sharedFrames_[i].shrink_to_fit();
        sharedW_[i] = 0;
        sharedH_[i] = 0;
    }
    latestSlot_ = -1;
    readingSlot_ = -1;
    lastRenderedW_ = 0;
    lastRenderedH_ = 0;
    frameDirty_ = false;
}

void StreamSession3DS::updateQuality(int width, int height, int bitrateKbps, int targetFps) {
    params_.width = std::clamp(width, 240, 800);
    params_.height = std::clamp(height, 160, 480);
    params_.bitrateKbps = bitrateKbps;
    params_.targetFps = (targetFps <= 30) ? 30 : 60;
    if (useWebRtc_) {
        rtc_.setTargetQuality(params_.width, params_.height, params_.bitrateKbps, params_.targetFps);
        rtc_.sendDataChannelText(streaming::buildSettingsCommand(params_.width, params_.height, params_.targetFps, params_.bitrateKbps, true));
        rtc_.sendDataChannelText(streaming::buildResizeCommand(params_.width, params_.height));
        rtc_.sendPliKeyframeRequest();
    } else if (ws_.isConnected()) {
        ws_.sendText(streaming::buildSettingsCommand(params_.width, params_.height, params_.targetFps, params_.bitrateKbps, true));
        ws_.sendText(streaming::buildResizeCommand(params_.width, params_.height));
        ws_.sendText("REQUEST_KEYFRAME");
    }
}

void StreamSession3DS::requestKeyframe() {
    if (useWebRtc_) {
        rtc_.sendPliKeyframeRequest();
    } else if (ws_.isConnected()) {
        ws_.sendText("REQUEST_KEYFRAME");
    }
}

void StreamSession3DS::tickHeartbeat(RommApiClient& /*api*/) {
    // Handled off-thread by heartbeatThreadMain so HTTPS POSTs never hitch the 60 Hz render loop!
}

void StreamSession3DS::releaseAllInputs() {
    if (!active_ || !padConnected_) return;
    if (useWebRtc_ && !rtc_.isDataChannelOpen()) return;
    if (!useWebRtc_ && !ws_.isConnected()) return;
    for (int i = 0; i < 16; ++i) {
        if (std::fabs(prevBtns_[i]) > 0.01f) {
            prevBtns_[i] = 0.0f;
            sendControlText(streaming::buildGamepadButtonCommand(0, i, 0.0f));
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (std::fabs(prevAxes_[i]) > 0.02f) {
            prevAxes_[i] = 0.0f;
            sendControlText(streaming::buildGamepadAxisCommand(0, i, 0.0f));
        }
    }
}

void StreamSession3DS::pushInput(u32 keysHeld, const circlePosition& cpad, const circlePosition& cstick,
                                 const StreamButtonMapping& map, uint32_t extraButtonsMask) {
    if (!active_) return;
    if (useWebRtc_) {
        if (!rtc_.isDataChannelOpen()) return;
    } else if (!ws_.isConnected()) {
        return;
    }

    if (!padConnected_) {
        sendControlText(streaming::buildGamepadConnectCommand(0, "Nintendo 3DS Controller", 4, 16));
        padConnected_ = true;
    }

    float btns[16] = {0};
    auto applyBtn = [&](u32 mask, int targetIdx) {
        if ((keysHeld & mask) && targetIdx >= 0 && targetIdx < 16) {
            btns[targetIdx] = 1.0f;
        }
    };
    applyBtn(KEY_A,      map.mapA);
    applyBtn(KEY_B,      map.mapB);
    applyBtn(KEY_X,      map.mapX);
    applyBtn(KEY_Y,      map.mapY);
    applyBtn(KEY_L,      map.mapL);
    applyBtn(KEY_R,      map.mapR);
    applyBtn(KEY_ZL,     map.mapZL);
    applyBtn(KEY_ZR,     map.mapZR);
    applyBtn(KEY_SELECT, map.mapSelect);
    applyBtn(KEY_START,  map.mapStart);
    btns[12] = (keysHeld & KEY_DUP)    ? 1.0f : 0.0f;
    btns[13] = (keysHeld & KEY_DDOWN)  ? 1.0f : 0.0f;
    btns[14] = (keysHeld & KEY_DLEFT)  ? 1.0f : 0.0f;
    btns[15] = (keysHeld & KEY_DRIGHT) ? 1.0f : 0.0f;
    for (int i = 0; i < 16; ++i) {
        if (extraButtonsMask & (1u << i)) {
            btns[i] = 1.0f;
        }
    }

    auto normAxis = [](s16 raw, float scale) -> float {
        float v = std::clamp(static_cast<float>(raw) / scale, -1.0f, 1.0f);
        return (std::fabs(v) < 0.08f) ? 0.0f : v;
    };
    float axes[4] = {
        normAxis(cpad.dx, 154.0f),
        normAxis(-cpad.dy, 154.0f),
        normAxis(cstick.dx, 140.0f),
        normAxis(-cstick.dy, 140.0f)
    };

    bool anyHeld = false;
    for (int i = 0; i < 16; ++i) {
        if (btns[i] > 0.5f) anyHeld = true;
        if (std::fabs(btns[i] - prevBtns_[i]) > 0.01f) {
            prevBtns_[i] = btns[i];
            sendControlText(streaming::buildGamepadButtonCommand(0, i, btns[i]));
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (std::fabs(axes[i]) > 0.08f) anyHeld = true;
        if (std::fabs(axes[i] - prevAxes_[i]) > 0.02f) {
            prevAxes_[i] = axes[i];
            sendControlText(streaming::buildGamepadAxisCommand(0, i, axes[i]));
        }
    }

    u64 now = osGetTime();
    u64 hbInterval = anyHeld ? 100ULL : 2000ULL;
    if ((now - lastPadHeartbeatMs_) >= hbInterval) {
        lastPadHeartbeatMs_ = now;
        sendControlText(streaming::buildGamepadHeartbeatCommand(0));
    }
}

void StreamSession3DS::handleRawH264Nalus(const std::vector<std::vector<uint8_t>>& nalus, bool /*triggerRender*/, bool packetLoss) {
    if (!mvdInBuf_ || !mvdOutBuf_) return;
    // If MVD was disabled by an oversized SPS reinit failure, still inspect incoming SPS NALUs
    // so lowering the host/stream resolution cleanly recovers hardware H.264 decoding!
    if (!mvdReady_) {
        bool hasSps = false;
        for (const auto& n : nalus) {
            if (n.size() >= 4 && (n[3] & 0x1Fu) == 7) { hasSps = true; break; }
        }
        if (!hasSps) return;
    }

    if (packetLoss) {
        ++lossCount_;
        // Do NOT freeze video waiting for an IDR on isolated Wi-Fi packet loss — PLI refreshes cleanly
        // within ~150ms without stuttering gameplay! (Only gate until the very first IDR at stream start.)
    }

    bool shouldRender = false;

    // Submit EACH individual 00 00 01-prefixed NAL unit to mvdstdProcessVideoFrame(..., flag=1)
    for (const auto& nalu : nalus) {
        if (nalu.size() < 4 || nalu.size() > kMvdInBufSize) continue;
        uint8_t nalType = nalu[3] & 0x1Fu;

        if (nalType == 7) { // SPS -> dynamically match mvdCfg_ & workbuf size to exact incoming bitstream WxH!
            if (nalu.size() >= 5) spsProfileIdc_ = nalu[4];
            uint8_t spsLevelIdc = (nalu.size() >= 7) ? nalu[6] : 31;
            int spsW = 0, spsH = 0;
            if (webrtc::parseH264SpsDimensions(nalu.data(), nalu.size(), spsW, spsH)) {
                if (spsW > kMaxStreamW || spsH > kMaxStreamH) {
                    if (!streamTooLarge_ || oversizedW_ != spsW || oversizedH_ != spsH) {
                        streamTooLarge_ = true;
                        oversizedW_ = spsW;
                        oversizedH_ = spsH;
                        char msg[80];
                        std::snprintf(msg, sizeof(msg), "Host %dx%d > 3DS 720p HW max", spsW, spsH);
                        LightLock_Lock(&statusLock_);
                        statusText_ = msg;
                        LightLock_Unlock(&statusLock_);
                        FILE* lf = std::fopen("sdmc:/3ds/rommulus/stream.log", "a");
                        if (lf) {
                            std::fprintf(lf, "[mvd] rejected oversized SPS %dx%d (profile=%u level=%u, max=%dx%d)\n",
                                         spsW, spsH, static_cast<unsigned>(spsProfileIdc_),
                                         static_cast<unsigned>(spsLevelIdc), kMaxStreamW, kMaxStreamH);
                            std::fclose(lf);
                        }
                    }
                    return;
                }

                // Compute exact MVD workbuf size for this resolution & H.264 level via MVDSTD:CalculateWorkBufSize.
                // MVD_DEFAULT_WORKBUF_SIZE (9.44 MB) is ~242 KB too small for 1280x720 Level 3.2+ and faults mvd!
                auto mapH264Level = [](uint8_t idc) -> u8 {
                    if (idc <= 10) return MVD_H264_LEVEL_1_0;
                    if (idc <= 11) return MVD_H264_LEVEL_1_1;
                    if (idc <= 12) return MVD_H264_LEVEL_1_2;
                    if (idc <= 13) return MVD_H264_LEVEL_1_3;
                    if (idc <= 20) return MVD_H264_LEVEL_2_0;
                    if (idc <= 21) return MVD_H264_LEVEL_2_1;
                    if (idc <= 22) return MVD_H264_LEVEL_2_2;
                    if (idc <= 30) return MVD_H264_LEVEL_3_0;
                    if (idc <= 31) return MVD_H264_LEVEL_3_1;
                    if (idc <= 32) return MVD_H264_LEVEL_3_2;
                    if (idc <= 40) return MVD_H264_LEVEL_4_0;
                    if (idc <= 41) return MVD_H264_LEVEL_4_1;
                    return MVD_H264_LEVEL_4_2;
                };

                // Selkies uses zerolatency (1 ref frame, 0 B-frames) but PC encoders often stamp level_idc=40/41/42
                // on 720p streams, which makes New 3DS mvd try to allocate a huge 9-16 ref-frame DPB (>16 MB) and
                // run out of workbuf! Clamp level_idc > 32 to Level 3.2 (officially supported at 1280x720@60, 5 refs).
                uint8_t effectiveLevelIdc = (spsLevelIdc > 32) ? 32 : spsLevelIdc;

                u32 neededWorkBuf = MVD_DEFAULT_WORKBUF_SIZE;
                if (spsW > 854 || spsH > 480) {
                    MVDSTD_CalculateWorkBufSizeConfig calcCfg{};
                    calcCfg.level.enable = 1;
                    calcCfg.level.flag = MVD_CALC_WITH_LEVEL_FLAG_ENABLE_CALC | MVD_CALC_WITH_LEVEL_FLAG_ENABLE_EXTRA_OP;
                    calcCfg.level.double_size = 0;
                    calcCfg.level.level = mapH264Level(effectiveLevelIdc);
                    calcCfg.width = static_cast<u32>((spsW + 15) & ~15);
                    calcCfg.height = static_cast<u32>((spsH + 15) & ~15);
                    u32 calcSize = 0;
                    if (R_SUCCEEDED(mvdstdCalculateBufferSize(&calcCfg, &calcSize)) && calcSize > 0) {
                        // Add generous 2 MB headroom so mvd's internal DPB/CABAC allocator never hits NULL!
                        neededWorkBuf = std::max<u32>(MVD_DEFAULT_WORKBUF_SIZE, (calcSize + 0x200000u) & ~0xFFFu);
                    } else {
                        neededWorkBuf = std::max<u32>(MVD_DEFAULT_WORKBUF_SIZE, 14u * 1024u * 1024u);
                    }
                }

                bool needReinit = gotFirstSps_
                    ? (spsW != mvdConfigW_ || spsH != mvdConfigH_ || neededWorkBuf > mvdWorkBufSize_)
                    : (neededWorkBuf > mvdWorkBufSize_);

                if (!gotFirstSps_ || needReinit) {
                    FILE* lf = std::fopen("sdmc:/3ds/rommulus/stream.log", "a");
                    if (lf) {
                        std::fprintf(lf, "[mvd] config SPS %dx%d profile=%u level=%u workbuf=0x%lX (prev=0x%lX reinit=%d)\n",
                                     spsW, spsH, static_cast<unsigned>(spsProfileIdc_),
                                     static_cast<unsigned>(spsLevelIdc),
                                     static_cast<unsigned long>(neededWorkBuf),
                                     static_cast<unsigned long>(mvdWorkBufSize_),
                                     needReinit ? 1 : 0);
                        std::fclose(lf);
                    }
                    if (needReinit || !mvdReady_) {
                        if (mvdReady_) {
                            mvdstdExit();
                            mvdReady_ = false;
                        }
                        Result rcReinit = mvdstdInit(
                            MVDMODE_VIDEOPROCESSING,
                            MVD_INPUT_H264,
                            MVD_OUTPUT_BGR565,
                            neededWorkBuf,
                            nullptr
                        );
                        if (rcReinit != 0) {
                            // Leave mvdWorkBufSize_ = 0 & gotFirstSps_ = false so lowering resolution recovers cleanly
                            streamTooLarge_ = true;
                            oversizedW_ = spsW;
                            oversizedH_ = spsH;
                            mvdReady_ = false;
                            mvdWorkBufSize_ = 0;
                            gotFirstSps_ = false;
                            return;
                        }
                        mvdReady_ = true;
                        mvdWorkBufSize_ = neededWorkBuf;
                    }
                    streamTooLarge_ = false;
                    gotFirstSps_ = true;
                    waitingForIdr_ = true;
                    mvdConfigW_ = spsW;
                    mvdConfigH_ = spsH;
                    mvdstdGenerateDefaultConfig(
                        &mvdCfg_,
                        static_cast<u32>(mvdConfigW_),
                        static_cast<u32>(mvdConfigH_),
                        static_cast<u32>(mvdConfigW_),
                        static_cast<u32>(mvdConfigH_),
                        nullptr,
                        reinterpret_cast<u32*>(mvdOutBuf_),
                        nullptr
                    );
                    // Use tight 16px-aligned row stride (e.g. 400 instead of 1024!) so cache invalidation
                    // & memory bandwidth are 2.5x lower per frame!
                    int alignedStride = (mvdConfigW_ + 15) & ~15;
                    if (alignedStride != mvdConfigW_) {
                        mvdCfg_.flag_x104 = 1;
                        mvdCfg_.output_width_override = static_cast<u32>(alignedStride);
                        mvdCfg_.output_height_override = static_cast<u32>((mvdConfigH_ + 15) & ~15);
                    } else {
                        mvdCfg_.flag_x104 = 0;
                    }
                    mvdOutStride_ = alignedStride;
                    MVDSTD_SetConfig(&mvdCfg_);
                } else {
                    streamTooLarge_ = false;
                }
            } else {
                // Unparseable SPS: never feed blindly into mvd
                continue;
            }
        }

        // Never submit PPS/IDR/slices to mvd while host resolution exceeds 3DS 720p hardware limit!
        if (streamTooLarge_) continue;

        // Skip SEI (6) / AUD (9)
        if (nalType == 6 || nalType == 9) continue;

        // Gate P-slices (1) until we receive a clean IDR keyframe (5) after start or packet loss!
        if (nalType == 1 && waitingForIdr_) continue;
        if (nalType == 5) {
            waitingForIdr_ = false;
            ++idrCount_;
        }

        std::memcpy(mvdInBuf_, nalu.data(), nalu.size());
        // Clamp SPS level_idc > 32 down to 32 (Level 3.2) in the copy sent to mvd so it allocates
        // a Level 3.2 DPB (5 ref frames) matching our calculated workbuf instead of Level 4.1+!
        if (nalType == 7 && nalu.size() >= 7 && mvdInBuf_[6] > 32) {
            mvdInBuf_[6] = 32;
        }
        GSPGPU_FlushDataCache(mvdInBuf_, nalu.size());

        MVDSTD_ProcessNALUnitOut out{};
        Result rc = mvdstdProcessVideoFrame(mvdInBuf_, nalu.size(), 1, &out);

        // Match devkitPro 3ds-examples: render only when MVD produced a complete frame!
        if (MVD_CHECKNALUPROC_SUCCESS(rc) &&
            rc != MVD_STATUS_PARAMSET &&
            rc != MVD_STATUS_INCOMPLETEPROCESSING) {
            shouldRender = true;
        }
    }

    if (!shouldRender || !gotFirstSps_) return;

    Result rrc = mvdstdRenderVideoFrame(&mvdCfg_, true);
    if (rrc == MVD_STATUS_OK) {
        int srcW = mvdConfigW_;
        int srcH = mvdConfigH_;
        int stride = mvdOutStride_;
        size_t invBytes = static_cast<size_t>(stride) * static_cast<size_t>(srcH) * sizeof(uint16_t);
        GSPGPU_InvalidateDataCache(mvdOutBuf_, invBytes);

        int step = 1;
        while ((srcW / step) > static_cast<int>(kTexW) || (srcH / step) > static_cast<int>(kTexH)) {
            ++step;
        }
        unsigned dstW = static_cast<unsigned>(srcW / step);
        unsigned dstH = static_cast<unsigned>(srcH / step);

        // Pick a free write slot (never colliding with Core 0's readingSlot_ or latestSlot_)
        LightLock_Lock(&frameLock_);
        int writeIdx = 0;
        for (int i = 0; i < 3; ++i) {
            if (i != latestSlot_ && i != readingSlot_) { writeIdx = i; break; }
        }
        LightLock_Unlock(&frameLock_);

        // Copy decoded pixels completely lock-free so Core 0 NEVER blocks Core 2 UDP draining!
        auto& dstBuf = sharedFrames_[writeIdx];
        dstBuf.resize(static_cast<size_t>(dstW) * dstH);
        if (step == 1 && stride == static_cast<int>(dstW)) {
            std::memcpy(dstBuf.data(), mvdOutBuf_, static_cast<size_t>(dstW) * dstH * sizeof(uint16_t));
        } else {
            for (unsigned y = 0; y < dstH; ++y) {
                const uint16_t* sRow = mvdOutBuf_ + static_cast<size_t>(y * step) * stride;
                uint16_t* dRow = dstBuf.data() + static_cast<size_t>(y) * dstW;
                if (step == 1) {
                    std::memcpy(dRow, sRow, dstW * sizeof(uint16_t));
                } else {
                    for (unsigned x = 0; x < dstW; ++x) {
                        dRow[x] = sRow[x * step];
                    }
                }
            }
        }

        LightLock_Lock(&frameLock_);
        sharedW_[writeIdx] = dstW;
        sharedH_[writeIdx] = dstH;
        latestSlot_ = writeIdx;
        frameDirty_ = true;
        LightLock_Unlock(&frameLock_);

        ++framesDecoded_;
        ++fpsWindowFrames_;

        if (framesDecoded_ == 1 || (framesDecoded_ % 30) == 0) {
            char st[64];
            std::snprintf(st, sizeof(st), "%s %dx%d DC=%d I=%lu D=%lu",
                          useWebRtc_ ? "RTC" : "WS", srcW, srcH,
                          (useWebRtc_ ? (rtc_.isDataChannelOpen() ? 1 : 0) : 1),
                          static_cast<unsigned long>(idrCount_), static_cast<unsigned long>(lossCount_));
            LightLock_Lock(&statusLock_);
            statusText_ = st;
            LightLock_Unlock(&statusLock_);
        }
    }
}

void StreamSession3DS::handleH264Frame(const SelkiesVideoPacket& pkt) {
    auto nalus = streaming::splitAnnexBNalUnitsForMvd(pkt.payload, pkt.payloadSize);
    handleRawH264Nalus(nalus, true);
}

void StreamSession3DS::handleJpegFrame(const SelkiesVideoPacket& pkt) {
    // Declare C++ vectors BEFORE setjmp() so longjmp on corrupt JPEGs destroys them cleanly (no UB/leak!)
    std::vector<uint16_t> rgb565;
    std::vector<uint8_t> row;
    jpeg_decompress_struct cinfo{};
    StreamJpegErr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = streamJpegExit;
    if (setjmp(jerr.env)) {
        jpeg_destroy_decompress(&cinfo);
        return;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, pkt.payload, static_cast<unsigned long>(pkt.payloadSize));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return;
    }
    cinfo.out_color_space = JCS_RGB;
    if (cinfo.image_width > kTexW || cinfo.image_height > kTexH) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 2;
    }
    jpeg_start_decompress(&cinfo);
    unsigned w = std::min<unsigned>(cinfo.output_width, kTexW);
    unsigned h = std::min<unsigned>(cinfo.output_height, kTexH);

    rgb565.resize(static_cast<size_t>(w) * h);
    row.resize(cinfo.output_width * 3);
    while (cinfo.output_scanline < h) {
        unsigned y = cinfo.output_scanline;
        JSAMPROW rp = row.data();
        jpeg_read_scanlines(&cinfo, &rp, 1);
        uint16_t* dst = rgb565.data() + static_cast<size_t>(y) * w;
        for (unsigned x = 0; x < w; ++x) {
            dst[x] = rgb888ToRgb565(row[x * 3 + 0], row[x * 3 + 1], row[x * 3 + 2]);
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    LightLock_Lock(&frameLock_);
    int writeIdx = 0;
    for (int i = 0; i < 3; ++i) {
        if (i != latestSlot_ && i != readingSlot_) { writeIdx = i; break; }
    }
    LightLock_Unlock(&frameLock_);

    sharedFrames_[writeIdx] = std::move(rgb565);

    LightLock_Lock(&frameLock_);
    sharedW_[writeIdx] = w;
    sharedH_[writeIdx] = h;
    latestSlot_ = writeIdx;
    frameDirty_ = true;
    LightLock_Unlock(&frameLock_);

    ++framesDecoded_;
    ++fpsWindowFrames_;
}

void StreamSession3DS::handleRawOpusPacket(const uint8_t* opusPtr, size_t opusLen) {
    if (!audioReady_ || !opus_ || !opusPtr || opusLen == 0) return;

    ndspWaveBuf& wb = waveBufs_[audioSlot_];
    if (wb.status != NDSP_WBUF_DONE && wb.status != NDSP_WBUF_FREE) {
        return;
    }

    int16_t* dst = audioLinear_ + audioSlot_ * kOpusFrameSamples * 2;
    int decoded = opus_decode(opus_, opusPtr, static_cast<opus_int32>(opusLen), dst, static_cast<int>(kOpusFrameSamples), 0);
    if (decoded <= 0) return;

    DSP_FlushDataCache(dst, static_cast<size_t>(decoded) * 2 * sizeof(int16_t));
    wb.data_vaddr = dst;
    wb.nsamples = static_cast<u32>(decoded);
    wb.looping = false;
    ndspChnWaveBufAdd(0, &wb);
    audioSlot_ = (audioSlot_ + 1) % kAudioBufs;
}

void StreamSession3DS::handleOpusAudio(const uint8_t* pkt, size_t len) {
    const uint8_t* opusPtr = nullptr;
    size_t opusLen = 0;
    if (!streaming::unpackOpusPacket(pkt, len, opusPtr, opusLen)) return;
    handleRawOpusPacket(opusPtr, opusLen);
}

void StreamSession3DS::mediaThreadMain(void* arg) {
    auto* self = static_cast<StreamSession3DS*>(arg);

    if (self->useWebRtc_) {
        while (!self->stopRequested_ && self->rtc_.isConnected()) {
            bool ok = self->rtc_.pump(
                15,
                [self](const std::vector<std::vector<uint8_t>>& nalus, bool marker, bool loss) {
                    self->handleRawH264Nalus(nalus, marker, loss);
                },
                [self](const uint8_t* data, size_t len) {
                    self->handleRawOpusPacket(data, len);
                }
            );
            if (!ok) break;
            u64 now = osGetTime();
            if (now - self->fpsWindowStartMs_ >= 1000) {
                self->fps_ = static_cast<float>(self->fpsWindowFrames_) * 1000.0f / static_cast<float>(now - self->fpsWindowStartMs_);
                self->fpsWindowFrames_ = 0;
                self->fpsWindowStartMs_ = now;
            }
        }
        self->active_ = false;
        return;
    }

    while (!self->stopRequested_ && self->ws_.isConnected()) {
        auto msg = self->ws_.recvMessage(50);
        if (msg.type == WsMessageType::None) continue;
        if (msg.type == WsMessageType::Closed || msg.type == WsMessageType::Error) {
            LightLock_Lock(&self->statusLock_);
            self->statusText_ = "Stream disconnected";
            LightLock_Unlock(&self->statusLock_);
            break;
        }
        if (msg.type == WsMessageType::Binary && !msg.data.empty()) {
            uint8_t tag = msg.data[0];
            if (tag == 0x04 || tag == 0x03) {
                SelkiesVideoPacket vp;
                if (streaming::parseVideoPacket(msg.data.data(), msg.data.size(), vp)) {
                    self->latestFrameId_ = vp.frameId;
                    if (vp.kind == SelkiesVideoKind::H264Frame) {
                        self->handleH264Frame(vp);
                    } else if (vp.kind == SelkiesVideoKind::JpegStripe) {
                        self->handleJpegFrame(vp);
                    }
                    u64 now = osGetTime();
                    if (now - self->lastFrameAckMs_ >= 120) {
                        self->lastFrameAckMs_ = now;
                        self->ws_.sendText(streaming::buildFrameAckCommand(vp.frameId, 2, static_cast<double>(now)));
                    }
                    if (now - self->fpsWindowStartMs_ >= 1000) {
                        self->fps_ = static_cast<float>(self->fpsWindowFrames_) * 1000.0f /
                                     static_cast<float>(now - self->fpsWindowStartMs_);
                        self->fpsWindowFrames_ = 0;
                        self->fpsWindowStartMs_ = now;
                    }
                }
            } else if (tag == 0x01) {
                self->handleOpusAudio(msg.data.data(), msg.data.size());
            }
        }
    }
    self->active_ = false;
}

void StreamSession3DS::renderTopScreen(bool stretchFull) {
    if (!texReady_ || !videoTex_.data) return;

    int claimSlot = -1;
    unsigned drawSrcW = lastRenderedW_;
    unsigned drawSrcH = lastRenderedH_;

    // Claim the latest completed slot in ~20ns and release frameLock_ BEFORE swizzling!
    LightLock_Lock(&frameLock_);
    if (frameDirty_ && latestSlot_ >= 0 && !sharedFrames_[latestSlot_].empty()) {
        claimSlot = latestSlot_;
        readingSlot_ = claimSlot;
        drawSrcW = sharedW_[claimSlot];
        drawSrcH = sharedH_[claimSlot];
        frameDirty_ = false;
    }
    LightLock_Unlock(&frameLock_);

    if (claimSlot >= 0 && drawSrcW > 0 && drawSrcH > 0) {
        unsigned copyW = std::min(drawSrcW, kTexW);
        unsigned copyH = std::min(drawSrcH, kTexH);
        const unsigned tilesX = (copyW + 7) >> 3;
        const unsigned tilesY = (copyH + 7) >> 3;
        const unsigned strideTiles = kTexW >> 3;
        auto* dstBase = static_cast<uint16_t*>(videoTex_.data);
        const uint16_t* src = sharedFrames_[claimSlot].data();
        const bool aligned32 = ((drawSrcW & 1u) == 0) && ((reinterpret_cast<uintptr_t>(src) & 3u) == 0);

        for (unsigned ty = 0; ty < tilesY; ++ty) {
            unsigned baseY = ty << 3;
            for (unsigned tx = 0; tx < tilesX; ++tx) {
                unsigned baseX = tx << 3;
                uint16_t* tileDst = dstBase + (ty * strideTiles + tx) * 64;
                if (baseX + 8 <= copyW && baseY + 8 <= copyH) {
                    if (aligned32) {
                        const auto* r0 = reinterpret_cast<const uint32_t*>(src + (baseY + 0) * drawSrcW + baseX);
                        const auto* r1 = reinterpret_cast<const uint32_t*>(src + (baseY + 1) * drawSrcW + baseX);
                        const auto* r2 = reinterpret_cast<const uint32_t*>(src + (baseY + 2) * drawSrcW + baseX);
                        const auto* r3 = reinterpret_cast<const uint32_t*>(src + (baseY + 3) * drawSrcW + baseX);
                        const auto* r4 = reinterpret_cast<const uint32_t*>(src + (baseY + 4) * drawSrcW + baseX);
                        const auto* r5 = reinterpret_cast<const uint32_t*>(src + (baseY + 5) * drawSrcW + baseX);
                        const auto* r6 = reinterpret_cast<const uint32_t*>(src + (baseY + 6) * drawSrcW + baseX);
                        const auto* r7 = reinterpret_cast<const uint32_t*>(src + (baseY + 7) * drawSrcW + baseX);
                        auto* td = reinterpret_cast<uint32_t*>(tileDst);
                        td[ 0]=r0[0]; td[ 1]=r1[0]; td[ 2]=r0[1]; td[ 3]=r1[1];
                        td[ 4]=r2[0]; td[ 5]=r3[0]; td[ 6]=r2[1]; td[ 7]=r3[1];
                        td[ 8]=r0[2]; td[ 9]=r1[2]; td[10]=r0[3]; td[11]=r1[3];
                        td[12]=r2[2]; td[13]=r3[2]; td[14]=r2[3]; td[15]=r3[3];
                        td[16]=r4[0]; td[17]=r5[0]; td[18]=r4[1]; td[19]=r5[1];
                        td[20]=r6[0]; td[21]=r7[0]; td[22]=r6[1]; td[23]=r7[1];
                        td[24]=r4[2]; td[25]=r5[2]; td[26]=r4[3]; td[27]=r5[3];
                        td[28]=r6[2]; td[29]=r7[2]; td[30]=r6[3]; td[31]=r7[3];
                    } else {
                        const uint16_t* r0 = src + (baseY + 0) * drawSrcW + baseX;
                        const uint16_t* r1 = src + (baseY + 1) * drawSrcW + baseX;
                        const uint16_t* r2 = src + (baseY + 2) * drawSrcW + baseX;
                        const uint16_t* r3 = src + (baseY + 3) * drawSrcW + baseX;
                        const uint16_t* r4 = src + (baseY + 4) * drawSrcW + baseX;
                        const uint16_t* r5 = src + (baseY + 5) * drawSrcW + baseX;
                        const uint16_t* r6 = src + (baseY + 6) * drawSrcW + baseX;
                        const uint16_t* r7 = src + (baseY + 7) * drawSrcW + baseX;
                        tileDst[ 0]=r0[0]; tileDst[ 1]=r0[1]; tileDst[ 2]=r1[0]; tileDst[ 3]=r1[1];
                        tileDst[ 4]=r0[2]; tileDst[ 5]=r0[3]; tileDst[ 6]=r1[2]; tileDst[ 7]=r1[3];
                        tileDst[ 8]=r2[0]; tileDst[ 9]=r2[1]; tileDst[10]=r3[0]; tileDst[11]=r3[1];
                        tileDst[12]=r2[2]; tileDst[13]=r2[3]; tileDst[14]=r3[2]; tileDst[15]=r3[3];
                        tileDst[16]=r0[4]; tileDst[17]=r0[5]; tileDst[18]=r1[4]; tileDst[19]=r1[5];
                        tileDst[20]=r0[6]; tileDst[21]=r0[7]; tileDst[22]=r1[6]; tileDst[23]=r1[7];
                        tileDst[24]=r2[4]; tileDst[25]=r2[5]; tileDst[26]=r3[4]; tileDst[27]=r3[5];
                        tileDst[28]=r2[6]; tileDst[29]=r2[7]; tileDst[30]=r3[6]; tileDst[31]=r3[7];
                        tileDst[32]=r4[0]; tileDst[33]=r4[1]; tileDst[34]=r5[0]; tileDst[35]=r5[1];
                        tileDst[36]=r4[2]; tileDst[37]=r4[3]; tileDst[38]=r5[2]; tileDst[39]=r5[3];
                        tileDst[40]=r6[0]; tileDst[41]=r6[1]; tileDst[42]=r7[0]; tileDst[43]=r7[1];
                        tileDst[44]=r6[2]; tileDst[45]=r6[3]; tileDst[46]=r7[2]; tileDst[47]=r7[3];
                        tileDst[48]=r4[4]; tileDst[49]=r4[5]; tileDst[50]=r5[4]; tileDst[51]=r5[5];
                        tileDst[52]=r4[6]; tileDst[53]=r4[7]; tileDst[54]=r5[6]; tileDst[55]=r5[7];
                        tileDst[56]=r6[4]; tileDst[57]=r6[5]; tileDst[58]=r7[4]; tileDst[59]=r7[5];
                        tileDst[60]=r6[6]; tileDst[61]=r6[7]; tileDst[62]=r7[6]; tileDst[63]=r7[7];
                    }
                } else {
                    std::memset(tileDst, 0, 64 * sizeof(uint16_t));
                }
            }
        }
        GSPGPU_FlushDataCache(videoTex_.data, tilesY * strideTiles * 64 * sizeof(uint16_t));
        lastRenderedW_ = drawSrcW;
        lastRenderedH_ = drawSrcH;

        LightLock_Lock(&frameLock_);
        readingSlot_ = -1;
        LightLock_Unlock(&frameLock_);
    }

    if (framesDecoded_ == 0 || drawSrcW == 0 || drawSrcH == 0) return;

    // citro2d's C2D_SceneSize maps BOTH 400x240 and 800x240 wide targets to 0..400 x 0..240
    // virtual coordinates (1 horizontal C2D unit = 2 crisp physical LCD pixels in wide mode!).
    const float screenW = 400.0f;
    const float screenH = 240.0f;
    float drawW = screenW;
    float drawH = screenH;
    if (!stretchFull) {
        float aspect = static_cast<float>(drawSrcW) / static_cast<float>(drawSrcH);
        drawH = screenH;
        drawW = drawH * aspect;
        if (drawW > screenW) {
            drawW = screenW;
            drawH = drawW / aspect;
        }
    }
    float x = (screenW - drawW) * 0.5f;
    float y = (screenH - drawH) * 0.5f;

    unsigned clampedW = std::min<unsigned>(drawSrcW, kTexW);
    unsigned clampedH = std::min<unsigned>(drawSrcH, kTexH);
    subTex_.width = static_cast<u16>(clampedW);
    subTex_.height = static_cast<u16>(clampedH);
    subTex_.left = 0.0f;
    subTex_.top = 1.0f;
    subTex_.right = static_cast<float>(clampedW) / static_cast<float>(kTexW);
    subTex_.bottom = 1.0f - (static_cast<float>(clampedH) / static_cast<float>(kTexH));

    C2D_DrawImageAt(videoImg_, x, y, 0.5f, nullptr,
                    drawW / static_cast<float>(clampedW),
                    drawH / static_cast<float>(clampedH));
}

} // namespace romm3ds
