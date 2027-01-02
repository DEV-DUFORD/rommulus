#include "stream_session_psp.hpp"
#include "../platform/platform_psp.hpp"
#include "../ui/controls_menu.hpp"

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

#ifdef __PSP__
#include <jpeglib.h>
#include <pspaudio.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspkerror.h>
#include <pspkernel.h>
#include <pspmpeg.h>
#include <psputility_avmodules.h>
#include <kubridge.h>
#include "rommpsp/storage.hpp"

extern "C" {
int sceMpegAvcDecodeDetail(SceMpeg* mpeg, uint32_t* detail);
}
#endif

namespace rommpsp {

namespace {

#ifdef __PSP__
struct PspJpegErrMgr {
    jpeg_error_mgr pub;
    jmp_buf env;
};

void pspJpegErrorExit(j_common_ptr cinfo) {
    auto* myerr = reinterpret_cast<PspJpegErrMgr*>(cinfo->err);
    longjmp(myerr->env, 1);
}
#endif

constexpr int kJpegQualities[] = {38, 48, 58, 65, 74, 84};
constexpr int kNumJpegQualities = static_cast<int>(sizeof(kJpegQualities) / sizeof(kJpegQualities[0]));

struct ResPreset { int w; int h; const char* label; };
constexpr ResPreset kResPresets[] = {
    {480, 272, "480x272 (Native 16:9)"},
    {368, 272, "368x272 (4:3 Classic)"},
    {400, 240, "400x240 (Low Bandwidth)"},
    {320, 240, "320x240 (4:3 Low Bandwidth)"},
};
constexpr int kNumResPresets = static_cast<int>(sizeof(kResPresets) / sizeof(kResPresets[0]));

#ifdef __PSP__
SceKernelSMOption avcModuleOptions() {
    SceKernelSMOption options{};
    options.size = sizeof(options);
    options.priority = 33;
    options.stacksize = 0x4000;
    return options;
}
#endif

// Match sceMpegGetAvcNalAu: zero_byte on the first NAL and parameter sets.
void appendAnnexBNalu(std::vector<uint8_t>& dst, const uint8_t* nalu, size_t len) {
    if (!nalu || len == 0) return;
    if (len >= 4 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 0 && nalu[3] == 1) {
        nalu += 4; len -= 4;
    } else if (len >= 3 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 1) {
        nalu += 3; len -= 3;
    }
    if (len == 0) return;
    const auto type = nalu[0] & 0x1fu;
    if (dst.empty() || type == 7 || type == 8) dst.push_back(0x00);
    dst.push_back(0x00);
    dst.push_back(0x00);
    dst.push_back(0x01);
    dst.insert(dst.end(), nalu, nalu + len);
}

uint8_t getNaluType(const uint8_t* nalu, size_t len) {
    if (!nalu || len == 0) return 0;
    if (len >= 4 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 0 && nalu[3] == 1) {
        return (len > 4) ? (nalu[4] & 0x1Fu) : 0;
    }
    if (len >= 3 && nalu[0] == 0 && nalu[1] == 0 && nalu[2] == 1) {
        return (len > 3) ? (nalu[3] & 0x1Fu) : 0;
    }
    return nalu[0] & 0x1Fu;
}

} // namespace

StreamSessionPSP::StreamSessionPSP() {
    statusLock_.init("StrmSt");
}

StreamSessionPSP::~StreamSessionPSP() {
    stop();
}

std::string StreamSessionPSP::statusLine() const {
    PspLockGuard g(const_cast<PspMutex&>(statusLock_));
    return statusText_;
}

bool StreamSessionPSP::initFrameBuffers() {
    for (int i = 0; i < streaming::AvcFrameQueue::kSlots; ++i) {
        if (!sharedFrames_[i]) {
            sharedFrames_[i] = static_cast<uint16_t*>(
                memalign(64, static_cast<size_t>(kTexW * kTexH) * sizeof(uint16_t)));
        }
        if (!sharedFrames_[i]) {
            shutdownFrameBuffers();
            return false;
        }
        std::memset(sharedFrames_[i], 0, static_cast<size_t>(kTexW * kTexH) * sizeof(uint16_t));
        sharedW_[i] = 0;
        sharedH_[i] = 0;
    }
    latestSlot_ = -1;
    jpegRowBuf_.resize(static_cast<size_t>(kTexW) * 3u);
    hasCountedJpegFrame_ = false;
    lastCountedJpegFrameId_ = 0xFFFFu;
    return true;
}

void StreamSessionPSP::shutdownFrameBuffers() {
    for (int i = 0; i < streaming::AvcFrameQueue::kSlots; ++i) {
        if (sharedFrames_[i]) {
            std::free(sharedFrames_[i]);
            sharedFrames_[i] = nullptr;
        }
        sharedW_[i] = 0;
        sharedH_[i] = 0;
    }
    latestSlot_ = -1;
    jpegRowBuf_.clear();
}

bool StreamSessionPSP::switchContainerModeIfNeeded(const std::string& targetMode, std::string& errorOut) {
    restoreModeOnExit_.clear();
    switchApiUrl_.clear();

    std::string statusUrl = streaming::buildStreamApiStatusUrl(params_.roomUrl, wsCtx_.iframeSrc);
    std::string switchUrl = streaming::buildStreamApiSwitchUrl(params_.roomUrl, wsCtx_.iframeSrc);

    CurlHttpClient client;
    client.setAuthOrigin(params_.serverOrigin);
    client.setAllowInsecureTls(params_.allowInsecureTls);
    if (!params_.caBundlePath.empty()) client.setCaBundlePath(params_.caBundlePath);

    auto attachHeaders = [&](HttpRequest& req) {
        req.omitAuth = true;
        if (!params_.serverOrigin.empty()) req.headers["Origin"] = params_.serverOrigin;
        if (!params_.cookieHeader.empty()) req.headers["Cookie"] = params_.cookieHeader;
        if (!wsCtx_.userToken.empty()) {
            req.headers["Authorization"] = "Bearer " + wsCtx_.userToken;
        } else if (!params_.bearerToken.empty()) {
            req.headers["Authorization"] = "Bearer " + params_.bearerToken;
        }
    };

    HttpRequest stReq;
    stReq.method = "GET";
    stReq.url = statusUrl;
    stReq.timeoutSeconds = 10;
    attachHeaders(stReq);
    HttpResponse stResp = client.execute(stReq);

    StreamApiStatus apiSt;
    if (stResp.ok() && streaming::parseStreamApiStatus(stResp.body, apiSt)) {
        if (apiSt.currentMode == targetMode) {
            client.closePersistentHandle();
            return true;
        }
        if (!apiSt.availableModes.empty() && !apiSt.supportsMode(targetMode)) {
            client.closePersistentHandle();
            errorOut = "Container does not support '" + targetMode + "' streaming mode";
            return false;
        }
        // Remember original mode (e.g. "webrtc") so stop() restores it for browser users!
        restoreModeOnExit_ = apiSt.currentMode;
        switchApiUrl_ = switchUrl;
    } else {
        // Status endpoint unavailable or older container — attempt switch cautiously only if needed later
        client.closePersistentHandle();
        return true;
    }

    HttpRequest swReq;
    swReq.method = "POST";
    swReq.url = switchUrl;
    swReq.timeoutSeconds = 12;
    swReq.body = streaming::buildStreamModeSwitchBody(targetMode);
    attachHeaders(swReq);
    swReq.headers["Content-Type"] = "application/json";
    HttpResponse swResp = client.execute(swReq);
    client.closePersistentHandle();

    if (!swResp.ok()) {
        restoreModeOnExit_.clear();
        switchApiUrl_.clear();
        char codeBuf[32];
        std::snprintf(codeBuf, sizeof(codeBuf), "HTTP %d", swResp.statusCode);
        errorOut = "Failed switching stream mode to " + targetMode + " (" +
                   (swResp.errorMessage.empty() ? std::string(codeBuf) : swResp.errorMessage) + ")";
        return false;
    }
    return true;
}

void StreamSessionPSP::restoreContainerModeIfSwitched() {
    if (restoreModeOnExit_.empty() || switchApiUrl_.empty()) return;
    std::string modeToRestore = restoreModeOnExit_;
    std::string url = switchApiUrl_;
    restoreModeOnExit_.clear();
    switchApiUrl_.clear();

    CurlHttpClient client;
    client.setAuthOrigin(params_.serverOrigin);
    client.setAllowInsecureTls(params_.allowInsecureTls);
    if (!params_.caBundlePath.empty()) client.setCaBundlePath(params_.caBundlePath);

    HttpRequest swReq;
    swReq.method = "POST";
    swReq.url = url;
    swReq.timeoutSeconds = 8;
    swReq.omitAuth = true;
    swReq.body = streaming::buildStreamModeSwitchBody(modeToRestore);
    if (!params_.serverOrigin.empty()) swReq.headers["Origin"] = params_.serverOrigin;
    if (!params_.cookieHeader.empty()) swReq.headers["Cookie"] = params_.cookieHeader;
    if (!wsCtx_.userToken.empty()) {
        swReq.headers["Authorization"] = "Bearer " + wsCtx_.userToken;
    } else if (!params_.bearerToken.empty()) {
        swReq.headers["Authorization"] = "Bearer " + params_.bearerToken;
    }
    swReq.headers["Content-Type"] = "application/json";
    client.execute(swReq);
    client.closePersistentHandle();
}

void StreamSessionPSP::sendWebSocketStreamStart() {
    ws_.sendText("_pad,1");
    sendWebSocketQuality();
    ws_.sendText("START_VIDEO");
    ws_.sendText("START_AUDIO");
    ws_.sendText("REQUEST_KEYFRAME");
}

bool StreamSessionPSP::initMediaEngineDecoder(std::string& errorOut) {
#ifdef __PSP__
    if (meReady_) return true;

    auto failMe = [&](const char* step, int rc) {
        char buf[96];
        uint32_t detail = diagMeErr_.load(std::memory_order_relaxed);
        if (detail) {
            std::snprintf(buf, sizeof(buf), "ME %s RC:%08x ME:%08x", step,
                          static_cast<unsigned>(rc), static_cast<unsigned>(detail));
        } else {
            std::snprintf(buf, sizeof(buf), "ME %s failed (0x%08x)", step, static_cast<unsigned>(rc));
        }
        errorOut = buf;
        shutdownMediaEngineDecoder();
        return false;
    };

    constexpr int alreadyLoaded = static_cast<int>(0x80110802);
    int rcAv = sceUtilityLoadAvModule(PSP_AV_MODULE_AVCODEC);
    if (rcAv < 0 && rcAv != alreadyLoaded) return failMe("AVCODEC", rcAv);
    ownAvcodec_ = rcAv >= 0;
    int rcMb = sceUtilityLoadAvModule(PSP_AV_MODULE_MPEGBASE);
    if (rcMb < 0 && rcMb != alreadyLoaded) return failMe("MPEGBASE", rcMb);
    ownMpegbase_ = rcMb >= 0;

    if (!initFrameBuffers()) {
        return failMe("alloc", -1);
    }

    // ME firmware mode 4 (Baseline) and sceMpeg context mode 1 are different settings.
    int fw = sceKernelDevkitVersion();
    if (fw != 0x06060110) return failMe("requires 6.61", fw);
    SceUID module = kuKernelLoadModule(params_.avcModulePath.c_str(), 0, nullptr);
    if (module < 0) return failMe("load rommulus_avc.prx", module);
    auto options = avcModuleOptions();
    int status = 0;
    int started = sceKernelStartModule(module, 0, nullptr, &status, &options);
    if (started <= 0 || status != 0) {
        if (started < 0 && status == 0) sceKernelUnloadModule(module);
        return failMe("Baseline boot", status != 0 ? status : started);
    }
    avcModuleId_ = module;
    for (auto* frame : sharedFrames_) {
        sceKernelDcacheWritebackInvalidateRange(frame, kTexW * kTexH * sizeof(uint16_t));
    }
    int rc = sceMpegInit();
    if (rc < 0) return failMe("MpegInit", rc);
    mpegInited_ = true;

    // Allocate the aligned ES block from the heap, not the network modules' partition reserve.
    esBufPtr_ = memalign(0x20000u, 0x20000u);
    if (!esBufPtr_) return failMe("EsAlloc", -1);
    std::memset(esBufPtr_, 0, 0x20000u);
    void* decTop = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(esBufPtr_) & ~static_cast<uintptr_t>(0x3FFFFFu));

    int mpSz = sceMpegQueryMemSize(1);
    if (mpSz <= 0) return failMe("MpegSz", mpSz);
    mpegMem_ = memalign(64, static_cast<size_t>(mpSz));
    if (!mpegMem_) return failMe("MpegAlloc", mpSz);

    auto createDecoder = [&]() {
        int result = sceMpegCreate(&mpeg_, mpegMem_, mpSz, nullptr, kTexW, 1,
                                   static_cast<SceInt32>(reinterpret_cast<uintptr_t>(decTop)));
        if (result < 0) return failMe("MpegCreate", result);
        mpegCreated_ = true;
        SceMpegAvcMode avcMode{-1, SCE_MPEG_AVC_FORMAT_5650};
        result = sceMpegAvcDecodeMode(&mpeg_, &avcMode);
        if (result < 0) return failMe("AvcMode", result);
        mpegAu_ = {};
        result = sceMpegInitAu(&mpeg_, esBufPtr_, &mpegAu_);
        if (result < 0) return failMe("InitAu", result);
        ptsCounter_ = 90000u;
        return true;
    };
    if (!createDecoder()) return false;
    // Original 144x80 grey x264 Baseline control (ultrafast, QP 26, ref=1).
    // Non-HRD streams may produce no picture until the fourth decode.
    static constexpr uint8_t idr[] = {
        0,0,0,1,0x67,0x42,0xc0,0x1e,0xda,0x09,0x2e,0x84,0,0,3,0,4,0,0,3,0,0xf2,0x3c,0x58,0xba,0x80,
        0,0,0,1,0x68,0xce,0x3c,0x80,0,0,1,0x65,0x88,0x84,0x3a,0x27,0x27,0x27,0x27,0x27,0x27,0x27,0x27,0x27,
        0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x5d,0x75,0xd7,
        0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x5d,0x75,0xd7,0x80
    };
    rc = decodeAccessUnit(idr, sizeof(idr), 0);
    if (rc < 0) return failMe("control IDR", rc);
    for (uint8_t i = 1; i <= 5 && rc == 0; ++i) {
        const uint8_t p[] = {0,0,0,1,0x41,0x9a,static_cast<uint8_t>(i * 32 + 2),0x81,0x74};
        rc = decodeAccessUnit(p, sizeof(p), 0);
        if (rc < 0) return failMe("control P", rc);
    }
    if (!rc) return failMe("control no picture", rc);
    uint16_t pixel = sharedFrames_[0][40 * kTexW + 72];
    int green = (pixel >> 5) & 63;
    if (green < 26 || green > 40) return failMe("control RGB565", pixel);
    sceMpegDelete(&mpeg_);
    mpegCreated_ = false;
    if (!createDecoder()) return false;
    meReady_ = true;
    waitingForIdr_ = true;
    latestSlot_ = -1;
    return true;
#else
    errorOut = "PSP hardware required";
    return false;
#endif
}

void StreamSessionPSP::shutdownMediaEngineDecoder() {
#ifdef __PSP__
    meReady_ = false;
    if (mpegCreated_) {
        sceMpegDelete(&mpeg_);
        mpegCreated_ = false;
    }
    if (esBufPtr_) {
        std::free(esBufPtr_);
        esBufPtr_ = nullptr;
    }
    if (mpegInited_) {
        sceMpegFinish();
        mpegInited_ = false;
    }
    shutdownFrameBuffers();
    if (mpegMem_) { std::free(mpegMem_); mpegMem_ = nullptr; }
    if (avcModuleId_ >= 0) {
        int status = 0;
        auto options = avcModuleOptions();
        int rc = sceKernelStopModule(avcModuleId_, 0, nullptr, &status, &options);
        if (rc >= 0 && status == 0) rc = sceKernelUnloadModule(avcModuleId_);
        if (rc < 0 || status != 0) avcShutdownError_ = status != 0 ? status : rc;
        avcModuleId_ = -1;
    }
    if (ownMpegbase_) sceUtilityUnloadAvModule(PSP_AV_MODULE_MPEGBASE);
    if (ownAvcodec_) sceUtilityUnloadAvModule(PSP_AV_MODULE_AVCODEC);
    ownMpegbase_ = ownAvcodec_ = false;
#endif
    cachedSps_.clear();
    cachedPps_.clear();
    auAccum_.clear();
}

int StreamSessionPSP::decodeAccessUnit(const uint8_t* data, size_t len, int slot) {
#ifdef __PSP__
    if (!mpegCreated_ || !data || len == 0 || len > 0x18000u) return -1;
    auto* esDst = static_cast<uint8_t*>(esBufPtr_);
    std::memcpy(esDst, data, len);
    std::memset(esDst + len, 0, 0x80);
    sceKernelDcacheWritebackRange(esDst, (len + 0xBFu) & ~63u);

    auto* frame = sharedFrames_[slot];
    void* outPtrs[4] = {frame, frame, frame, frame};

    mpegAu_.iPtsMSB = 0;
    mpegAu_.iPts = ptsCounter_;
    mpegAu_.iDtsMSB = 0;
    mpegAu_.iDts = ptsCounter_;
    ptsCounter_ += 90000u / streaming::kStreamFps;
    mpegAu_.iEsBuffer = static_cast<SceUInt32>(reinterpret_cast<uintptr_t>(esBufPtr_));
    mpegAu_.iAuSize   = static_cast<SceUInt32>(len);

    SceInt32 numPics = 0;
    int rc = sceMpegAvcDecode(&mpeg_, &mpegAu_, kTexW, outPtrs, &numPics);
    if (rc < 0) {
        uint32_t detail[16]{};
        sceMpegAvcDecodeDetail(&mpeg_, detail);
        diagMeErr_.store(detail[0], std::memory_order_relaxed);
        return rc;
    }
    if (numPics > 0) sceKernelDcacheInvalidateRange(frame, kTexW * kTexH * sizeof(uint16_t));
    return numPics;
#else
    return -1;
#endif
}

void StreamSessionPSP::handleH264AccessUnit(const uint8_t* data, size_t len) {
#ifdef __PSP__
    // Decode and GU submission run on the same thread; endFrame syncs the GU.
    const int writeSlot = avcFrames_.writeSlot();
    diagAus_.fetch_add(1u, std::memory_order_relaxed);
    markStreamStage("AVC decode");
    uint64_t startUs = pspSystemTick();
    int rc = decodeAccessUnit(data, len, writeSlot);
    decodeTimeUs_ += pspSystemTick() - startUs;
    markStreamStage("video output");
    ++decodeCalls_;
    if (rc < 0) {
        diagLastRc_.store(rc, std::memory_order_relaxed);
        diagLastPics_.store(0, std::memory_order_relaxed);
        requestKeyframe();
        return;
    }
    diagLastPics_.store(static_cast<uint32_t>(rc), std::memory_order_relaxed);
    // The first valid AU can succeed before the ME outputs its first picture.
    if (useWebRtc_) rtc_.confirmVideoStarted();
    if (rc == 0) return;
    diagLastRc_.store(0, std::memory_order_relaxed);
    diagMeErr_.store(0, std::memory_order_relaxed);

    int decW = diagSpsW_.load(std::memory_order_relaxed);
    int decH = diagSpsH_.load(std::memory_order_relaxed);
    if (decW <= 0 || decW > kTexW) decW = params_.width;
    if (decH <= 0 || decH > kTexH) decH = params_.height;
    diagLastW_.store(decW, std::memory_order_relaxed);
    diagLastH_.store(decH, std::memory_order_relaxed);

    sharedW_[writeSlot] = decW;
    sharedH_[writeSlot] = decH;
    ++decodedInWindow_;
    avcFrames_.publish(pspNowMs());
#else
    (void)data; (void)len;
#endif
}

void StreamSessionPSP::countFrameForHud(bool presented) {
    uint64_t nowMs = pspNowMs();
    if (fpsWindowStartMs_ == 0) {
        fpsWindowStartMs_ = nowMs;
        decodedInWindow_ = decodeCalls_ = lossesInWindow_ = 0;
        decodeTimeUs_ = 0;
        return;
    }
    if (presented) ++fpsWindowFrames_;
    const uint64_t elapsed = nowMs - fpsWindowStartMs_;
    if (elapsed >= 1000ULL) {
        fps_ = static_cast<float>(fpsWindowFrames_) * 1000.0f / static_cast<float>(elapsed);
        decodeFps_ = static_cast<unsigned>((decodedInWindow_ * 1000ULL + elapsed / 2) / elapsed);
        decodeMs_ = decodeCalls_ ? static_cast<unsigned>((decodeTimeUs_ / decodeCalls_ + 500) / 1000) : 0;
        videoLosses_ = lossesInWindow_;
        queueMs_ = peakQueueMs_;
        peakQueueMs_ = 0;
        decodedInWindow_ = decodeCalls_ = lossesInWindow_ = 0;
        decodeTimeUs_ = 0;
        fpsWindowFrames_ = 0;
        fpsWindowStartMs_ = nowMs;
    }
}

void StreamSessionPSP::handleRawH264Nalus(
    const std::vector<std::vector<uint8_t>>& nalus,
    bool packetLoss
) {
    auAccum_.clear();
    if (packetLoss) {
        ++lossesInWindow_;
        requestKeyframe();
        return;
    }

    for (const auto& n : nalus) {
        diagNalus_.fetch_add(1u, std::memory_order_relaxed);
        uint8_t nt = getNaluType(n.data(), n.size());
        if (nt == 7) { // SPS
            waitingForIdr_ = true;
            cachedSps_.clear();
            cachedPps_.clear();
            appendAnnexBNalu(cachedSps_, n.data(), n.size());
            uint8_t prof = (cachedSps_.size() >= 8) ? cachedSps_[5] : 0;
            uint8_t lvl  = (cachedSps_.size() >= 8) ? cachedSps_[7] : 0;
            diagSpsProf_.store(prof, std::memory_order_relaxed);
            diagSpsLvl_.store(lvl, std::memory_order_relaxed);
            int sw = 0, sh = 0;
            uint32_t refs = 0;
            bool valid = webrtc::parseH264SpsDimensions(n.data(), n.size(), sw, sh, &refs);
            diagSpsW_.store(sw, std::memory_order_relaxed);
            diagSpsH_.store(sh, std::memory_order_relaxed);
            diagSpsRefs_.store(refs, std::memory_order_relaxed);
            // Never feed another resolution into a running ME context, including
            // transient frames sent by the server before it applies our settings.
            if (!valid || prof != 0x42u || sw > 480 || sh > 272 ||
                sw != params_.width || sh != params_.height ||
                ((refs > 3 || lvl > 30) && !webrtc::rewriteH264SpsForPsp(n.data(), n.size(), cachedSps_))) {
                cachedSps_.clear();
            }
        } else if (nt == 8) { // PPS
            cachedPps_.clear();
            bool cabac = false, had8x8 = false;
            bool valid = webrtc::parseH264Pps(n.data(), n.size(), cabac, had8x8);
            diagCabac_.store(cabac, std::memory_order_relaxed);
            diagPps8x8_.store(had8x8, std::memory_order_relaxed);
            if (valid && !cabac && !had8x8) {
                appendAnnexBNalu(cachedPps_, n.data(), n.size());
            } else {
                waitingForIdr_ = true;
            }
        } else if (nt == 5) { // IDR Keyframe slice
            if (auAccum_.empty()) {
                diagIdrs_.fetch_add(1u, std::memory_order_relaxed);
                if (cachedSps_.empty() || cachedPps_.empty()) {
                    requestKeyframe();
                    return;
                }
                auAccum_.insert(auAccum_.end(), cachedSps_.begin(), cachedSps_.end());
                auAccum_.insert(auAccum_.end(), cachedPps_.begin(), cachedPps_.end());
                waitingForIdr_ = false;
            }
            appendAnnexBNalu(auAccum_, n.data(), n.size());
        } else if (nt == 1 && !waitingForIdr_) {
            appendAnnexBNalu(auAccum_, n.data(), n.size());
        }
    }
    if (!waitingForIdr_ && !auAccum_.empty()) handleH264AccessUnit(auAccum_.data(), auAccum_.size());
}

void StreamSessionPSP::handleJpegStripe(const SelkiesVideoPacket& pkt) {
#ifdef __PSP__
    if (!pkt.payload || pkt.payloadSize < 16 || !sharedFrames_[0]) return;
    diagJpegStripes_.fetch_add(1u, std::memory_order_relaxed);

    // Guard against any optional chop/extension prefix before SOI (0xFF 0xD8)
    const uint8_t* jpgPtr = pkt.payload;
    size_t jpgLen = pkt.payloadSize;
    if (!(jpgPtr[0] == 0xFF && jpgPtr[1] == 0xD8)) {
        size_t scanLim = std::min<size_t>(jpgLen, 40u);
        size_t found = jpgLen;
        for (size_t i = 0; i + 1 < scanLim; ++i) {
            if (jpgPtr[i] == 0xFF && jpgPtr[i + 1] == 0xD8) { found = i; break; }
        }
        if (found >= jpgLen) return;
        jpgPtr += found;
        jpgLen -= found;
    }

    jpeg_decompress_struct cinfo{};
    PspJpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = pspJpegErrorExit;
    if (setjmp(jerr.env)) {
        jpeg_destroy_decompress(&cinfo);
        return;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, const_cast<unsigned char*>(jpgPtr), static_cast<unsigned long>(jpgLen));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return;
    }
    cinfo.out_color_space = JCS_RGB;
    cinfo.dct_method = JDCT_IFAST;
    cinfo.do_fancy_upsampling = FALSE;
    cinfo.do_block_smoothing = FALSE;
    if (cinfo.image_width > static_cast<JDIMENSION>(kTexW) || cinfo.image_height > static_cast<JDIMENSION>(kTexH)) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 2;
    }
    jpeg_start_decompress(&cinfo);

    const int jw = std::min<int>(static_cast<int>(cinfo.output_width), kTexW);
    const int jh = static_cast<int>(cinfo.output_height);
    const int yBase = static_cast<int>(pkt.stripeId);
    const int dstSlot = 0; // Persistent stripe canvas (single-threaded main loop: GU renders after pumpMediaStep!)

    size_t neededRow = static_cast<size_t>(cinfo.output_width) * 3u;
    if (jpegRowBuf_.size() < neededRow) jpegRowBuf_.resize(neededRow);

    int firstWrittenY = kTexH;
    int lastWrittenY = -1;
    while (cinfo.output_scanline < cinfo.output_height) {
        int y = yBase + static_cast<int>(cinfo.output_scanline);
        unsigned char* rp = jpegRowBuf_.data();
        jpeg_read_scanlines(&cinfo, &rp, 1);
        if (y >= 0 && y < kTexH) {
            if (y < firstWrittenY) firstWrittenY = y;
            if (y > lastWrittenY) lastWrittenY = y;
            uint16_t* dst = sharedFrames_[dstSlot] + y * kTexW;
            const uint8_t* src = jpegRowBuf_.data();
            // Convert RGB888 -> PSP GU_PSM_5650 (BGR565) 2 pixels at a time via 32-bit stores
            int x = 0;
            for (; x + 1 < jw; x += 2, src += 6) {
                uint32_t p0 = ((static_cast<uint32_t>(src[2] >> 3) << 11) |
                               (static_cast<uint32_t>(src[1] >> 2) << 5)  |
                                static_cast<uint32_t>(src[0] >> 3));
                uint32_t p1 = ((static_cast<uint32_t>(src[5] >> 3) << 11) |
                               (static_cast<uint32_t>(src[4] >> 2) << 5)  |
                                static_cast<uint32_t>(src[3] >> 3));
                reinterpret_cast<uint32_t*>(dst)[x >> 1] = p0 | (p1 << 16);
            }
            if (x < jw) {
                dst[x] = static_cast<uint16_t>(((src[2] >> 3) << 11) | ((src[1] >> 2) << 5) | (src[0] >> 3));
            }
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    if (lastWrittenY >= firstWrittenY) {
        uint16_t* flushStart = sharedFrames_[dstSlot] + firstWrittenY * kTexW;
        size_t flushBytes = static_cast<size_t>(lastWrittenY - firstWrittenY + 1) * static_cast<size_t>(kTexW) * sizeof(uint16_t);
        sceKernelDcacheWritebackRange(flushStart, (flushBytes + 63u) & ~63u);
    }

    int targetH = std::min(kTexH, std::max(params_.height, yBase + jh));
    if (yBase == 0 && jw != sharedW_[dstSlot]) {
        // Resolution changed — reset canvas dimensions cleanly
        sharedW_[dstSlot] = jw;
        sharedH_[dstSlot] = std::min(kTexH, std::max(jh, params_.height));
    } else {
        sharedW_[dstSlot] = std::max(sharedW_[dstSlot], jw);
        sharedH_[dstSlot] = std::min(kTexH, std::max(sharedH_[dstSlot], std::max(yBase + jh, targetH)));
    }
    latestSlot_ = dstSlot;

    if (!hasCountedJpegFrame_ || pkt.frameId != lastCountedJpegFrameId_) {
        hasCountedJpegFrame_ = true;
        lastCountedJpegFrameId_ = pkt.frameId;
        countFrameForHud(true);
    }
#else
    (void)pkt;
#endif
}

void StreamSessionPSP::pushResampledAudio48To44(const int16_t* pcm48, size_t frames48) {
    if (!pcm48 || frames48 == 0 || audioMuted_.load(std::memory_order_relaxed)) return;
    // 16.16 fixed-point ratio: 48000 / 44100 = 1.088435 -> 71332
    constexpr uint32_t kStep16 = 71332u;
    const uint32_t limit16 = static_cast<uint32_t>(frames48) << 16;
    uint32_t w = ringWrite_.load(std::memory_order_relaxed);
    const uint32_t r = ringRead_.load(std::memory_order_acquire);
    uint32_t pos16 = resamplePos16_;

    while (pos16 < limit16) {
        if (((w + 1u) & kRingMask) == (r & kRingMask)) break;
        size_t i0 = pos16 >> 16;
        size_t i1 = (i0 + 1 < frames48) ? (i0 + 1) : i0;
        int32_t frac = static_cast<int32_t>((pos16 >> 8) & 0xFFu);
        int32_t l0 = pcm48[i0 * 2 + 0], r0 = pcm48[i0 * 2 + 1];
        int32_t l1 = pcm48[i1 * 2 + 0], r1 = pcm48[i1 * 2 + 1];
        uint32_t idx = (w & kRingMask) * 2u;
        audioRing_[idx + 0] = static_cast<int16_t>(l0 + (((l1 - l0) * frac) >> 8));
        audioRing_[idx + 1] = static_cast<int16_t>(r0 + (((r1 - r0) * frac) >> 8));
        ++w;
        pos16 += kStep16;
    }
    resamplePos16_ = (pos16 >= limit16) ? (pos16 - limit16) : 0;
    ringWrite_.store(w, std::memory_order_release);
}

void StreamSessionPSP::handleRawOpusPacket(const uint8_t* opusPtr, size_t opusLen) {
#ifdef __PSP__
    if (!audioReady_ || !opus_ || !opusPtr || opusLen == 0) return;
    static int16_t pcm48[2880 * 2]; // Up to 60ms stereo 48kHz Opus frame
    int decoded = opus_decode(opus_, opusPtr, static_cast<opus_int32>(opusLen), pcm48, 2880, 0);
    if (decoded > 0) {
        pushResampledAudio48To44(pcm48, static_cast<size_t>(decoded));
    }
#else
    (void)opusPtr; (void)opusLen;
#endif
}

#ifdef __PSP__
int StreamSessionPSP::audioThreadEntry(SceSize /*args*/, void* argp) {
    auto* self = *static_cast<StreamSessionPSP**>(argp);
    static int16_t __attribute__((aligned(64))) outBuf[2][kAudioChunkSamples * 2];
    int bufIdx = 0;
    int16_t lastL = 0, lastR = 0;

    while (self && !self->stopRequested_.load(std::memory_order_relaxed)) {
        int16_t* dst = outBuf[bufIdx];
        bufIdx ^= 1;

        uint32_t r = self->ringRead_.load(std::memory_order_relaxed);
        uint32_t w = self->ringWrite_.load(std::memory_order_acquire);
        uint32_t avail = w - r;
        bool muted = self->audioMuted_.load(std::memory_order_relaxed);

        if (muted || avail < kAudioChunkSamples) {
            for (int i = 0; i < kAudioChunkSamples; ++i) {
                lastL = static_cast<int16_t>((static_cast<int32_t>(lastL) * 3) >> 2);
                lastR = static_cast<int16_t>((static_cast<int32_t>(lastR) * 3) >> 2);
                dst[i * 2 + 0] = lastL;
                dst[i * 2 + 1] = lastR;
            }
            if (muted) self->ringRead_.store(w, std::memory_order_release);
        } else {
            if (avail > 4096u) r = w - 2048u;
            for (uint32_t i = 0; i < kAudioChunkSamples; ++i) {
                uint32_t idx = ((r + i) & kRingMask) * 2u;
                lastL = self->audioRing_[idx + 0];
                lastR = self->audioRing_[idx + 1];
                dst[i * 2 + 0] = lastL;
                dst[i * 2 + 1] = lastR;
            }
            self->ringRead_.store(r + kAudioChunkSamples, std::memory_order_release);
        }

        if (self->audioChannel_ >= 0) {
            sceAudioOutputBlocking(self->audioChannel_, PSP_AUDIO_VOLUME_MAX, dst);
        } else {
            sceKernelDelayThread(10 * 1000);
        }
    }
    return 0;
}

void StreamSessionPSP::markStreamStage(const char* stage) {
    const uint32_t nowUs = sceKernelGetSystemTimeLow();
    padStats_.finishStage(streamStage_.load(std::memory_order_relaxed),
                          nowUs - stageSinceUs_.load(std::memory_order_relaxed));
    streamStage_.store(stage, std::memory_order_relaxed);
    stageSinceUs_.store(nowUs, std::memory_order_release);
}

bool StreamSessionPSP::pumpMediaStep(int timeoutMs, const std::function<void()>& pollInput) {
    if (stopRequested_.load(std::memory_order_relaxed)) return false;
    if (useWebRtc_) {
        markStreamStage("WebRTC pump");
        if (rtc_.isDataChannelOpen() && (waitingForIdr_ || avcFrames_.takeStallProbe(pspNowMs()))) {
            rtc_.sendPliKeyframeRequest(true);
        }
        return rtc_.pump(
            timeoutMs,
            [&](const std::vector<std::vector<uint8_t>>& nalus, bool loss) {
                if (pollInput) pollInput();
                const unsigned queued = rtc_.queuedVideoMs();
                peakQueueMs_ = std::max(peakQueueMs_, queued);
                if (avcFrames_.needsResync(queued) && !waitingForIdr_ && !loss) requestKeyframe();
                markStreamStage("H264 assembly");
                handleRawH264Nalus(nalus, loss);
                markStreamStage("WebRTC pump");
            },
            [&](const uint8_t* opusData, size_t opusLen) {
                if (pollInput) pollInput();
                markStreamStage("Opus decode");
                handleRawOpusPacket(opusData, opusLen);
                markStreamStage("WebRTC pump");
            },
            pollInput
        );
    }
    // Drain up to 16 immediately available WebSocket messages per frame so multi-stripe
    // JPEG frames + Opus audio packets never stall behind a single-message-per-frame bottleneck!
    bool gotVideoFrame = false;
    for (int i = 0; i < 16 && !stopRequested_.load(std::memory_order_relaxed); ++i) {
        if (i && pollInput) pollInput();
        WsMessage msg = ws_.recvMessage(i == 0 ? timeoutMs : 0);
        if (msg.type == WsMessageType::None) break;
        if (msg.type == WsMessageType::Closed || msg.type == WsMessageType::Error) {
            return false;
        }
        diagWsMsgs_.fetch_add(1u, std::memory_order_relaxed);
        if (msg.type == WsMessageType::Text && !msg.data.empty()) {
            std::string txt(reinterpret_cast<const char*>(msg.data.data()), msg.data.size());
            if (txt == "MODE websockets") {
                sendWebSocketStreamStart();
            }
            continue;
        }
        if (msg.type == WsMessageType::Binary && !msg.data.empty()) {
            uint8_t tag = msg.data[0];
            if (tag == 0x03) {
                SelkiesVideoPacket pkt;
                if (streaming::parseVideoPacket(msg.data.data(), msg.data.size(), pkt) &&
                    pkt.kind == SelkiesVideoKind::JpegStripe) {
                    uint64_t t0 = pspNowMs();
                    handleJpegStripe(pkt);
                    int decMs = static_cast<int>(pspNowMs() - t0);
                    latestFrameId_ = pkt.frameId;
                    gotVideoFrame = true;
                    uint64_t nowMs = pspNowMs();
                    if (nowMs - lastFrameAckMs_ >= 60ULL) {
                        sendControlText(streaming::buildFrameAckCommand(pkt.frameId, decMs, static_cast<double>(nowMs)));
                        lastFrameAckMs_ = nowMs;
                    }
                }
            } else if (tag == 0x04 && meReady_) {
                SelkiesVideoPacket pkt;
                if (streaming::parseVideoPacket(msg.data.data(), msg.data.size(), pkt) &&
                    pkt.kind == SelkiesVideoKind::H264Frame && pkt.payload && pkt.payloadSize > 0) {
                    auto nalus = streaming::splitAnnexBNalUnitsForMvd(pkt.payload, pkt.payloadSize);
                    handleRawH264Nalus(nalus, false);
                    latestFrameId_ = pkt.frameId;
                    gotVideoFrame = true;
                    uint64_t nowMs = pspNowMs();
                    if (nowMs - lastFrameAckMs_ >= 60ULL) {
                        sendControlText(streaming::buildFrameAckCommand(pkt.frameId, 4, static_cast<double>(nowMs)));
                        lastFrameAckMs_ = nowMs;
                    }
                }
            } else if (tag == 0x01) {
                const uint8_t* opusPtr = nullptr;
                size_t opusLen = 0;
                if (streaming::unpackOpusPacket(msg.data.data(), msg.data.size(), opusPtr, opusLen)) {
                    handleRawOpusPacket(opusPtr, opusLen);
                }
            }
        }
    }
    (void)gotVideoFrame;
    return true;
}

int StreamSessionPSP::mediaThreadEntry(SceSize /*args*/, void* argp) {
    (void)argp;
    return 0;
}

int StreamSessionPSP::heartbeatThreadEntry(SceSize /*args*/, void* argp) {
    auto* self = *static_cast<StreamSessionPSP**>(argp);
    self->hbHttp_.setAuthOrigin(self->params_.serverOrigin);
    self->hbHttp_.setAllowInsecureTls(self->params_.allowInsecureTls);
    self->hbHttp_.setBearerToken(self->params_.bearerToken);
    self->hbHttp_.setSessionCookie(self->params_.cookieHeader);
    if (!self->params_.caBundlePath.empty()) self->hbHttp_.setCaBundlePath(self->params_.caBundlePath);
    RommApiClient hbApi(self->hbHttp_);
    hbApi.setOrigin(self->params_.serverOrigin);

    uint64_t nextHb = pspNowMs() + 20000;
    uint32_t reportedStageUs = 0;
    while (self && !self->stopRequested_.load(std::memory_order_relaxed)) {
        pspSleepMs(250);
        if (self->stopRequested_.load(std::memory_order_relaxed)) break;
        // No Memory Stick traffic on the playback path. An existing worker
        // can record a stalled main thread if the scheduler is still alive.
        const uint32_t since = self->stageSinceUs_.load(std::memory_order_acquire);
        const uint32_t elapsed = sceKernelGetSystemTimeLow() - since;
        if (since != reportedStageUs && elapsed >= 3000000u && !self->audioMuted_.load() &&
            self->stageSinceUs_.load(std::memory_order_acquire) == since) {
            reportedStageUs = since;
            char report[192];
            std::snprintf(report, sizeof(report),
                          "stage=%s stalled_ms=%u au=%u idr=%u last_rc=%08x me=%08x heartbeat=%d\n",
                          self->streamStage_.load(), static_cast<unsigned>(elapsed / 1000),
                          static_cast<unsigned>(self->diagAus_.load()), static_cast<unsigned>(self->diagIdrs_.load()),
                          static_cast<unsigned>(self->diagLastRc_.load()), static_cast<unsigned>(self->diagMeErr_.load()),
                          self->heartbeatStatus_.load());
            if (!StorageManager::writeFileAtomic(self->params_.stallReportPath, report)) {
                self->stallReportFailed_ = true;
            }
        }
        if (pspNowMs() >= nextHb && !self->stopRequested_.load(std::memory_order_relaxed)) {
            self->heartbeatStatus_.store(0);
            auto hb = hbApi.streamHeartbeat(self->params_.platform, self->params_.container, self->params_.claimedAt);
            if (self->stopRequested_.load(std::memory_order_relaxed)) break;
            self->heartbeatStatus_.store(hb.httpStatus > 0 ? hb.httpStatus : -1);
            if (hb.success && hb.value.status == "ended") {
                self->serverEndReason_ = hb.value.terminationReason.empty() ? "Session ended by server" : hb.value.terminationReason;
                self->active_.store(false, std::memory_order_release);
                break;
            }
            nextHb = pspNowMs() + (hb.success ? 20000 : 5000);
        }
    }
    self->hbHttp_.closePersistentHandle();
    return 0;
}
#endif

bool StreamSessionPSP::initAudio() {
#ifdef __PSP__
    int err = 0;
    opus_ = opus_decoder_create(48000, 2, &err);
    if (!opus_ || err != OPUS_OK) {
        opus_ = nullptr;
        return false;
    }
    ringRead_.store(0);
    ringWrite_.store(0);
    resamplePos16_ = 0;
    audioMuted_.store(false);
    audioChannel_ = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, kAudioChunkSamples, PSP_AUDIO_FORMAT_STEREO);
    audioReady_ = (audioChannel_ >= 0);
    if (audioReady_) {
        StreamSessionPSP* selfPtr = this;
        audioThreadId_ = sceKernelCreateThread("RomMStreamAud", audioThreadEntry, 0x12, 0x4000, PSP_THREAD_ATTR_USER, nullptr);
        if (audioThreadId_ >= 0) {
            sceKernelStartThread(audioThreadId_, sizeof(selfPtr), &selfPtr);
        }
    }
    return audioReady_;
#else
    return false;
#endif
}

void StreamSessionPSP::shutdownAudio() {
#ifdef __PSP__
    if (audioThreadId_ >= 0) {
        sceKernelWaitThreadEnd(audioThreadId_, nullptr);
        sceKernelDeleteThread(audioThreadId_);
        audioThreadId_ = -1;
    }
    if (audioChannel_ >= 0) {
        sceAudioChRelease(audioChannel_);
        audioChannel_ = -1;
    }
    if (opus_) {
        opus_decoder_destroy(opus_);
        opus_ = nullptr;
    }
#endif
    audioReady_ = false;
}

bool StreamSessionPSP::sendControlText(const std::string& text) {
    if (useWebRtc_) return rtc_.sendDataChannelText(text);
    return ws_.sendText(text);
}

void StreamSessionPSP::sendWebSocketQuality() {
    ws_.sendText(streaming::buildSettingsCommand(
        params_.width, params_.height, true, activeEncoder_, params_.jpegQuality));
    ws_.sendText(streaming::buildResizeCommand(params_.width, params_.height));
}

void StreamSessionPSP::requestKeyframe() {
    waitingForIdr_ = true;
    if (useWebRtc_) rtc_.sendPliKeyframeRequest(true);
}

void StreamSessionPSP::pushInput(const MappedPad& pad) {
    if (!active_.load(std::memory_order_relaxed)) return;
    if (useWebRtc_ && !rtc_.isDataChannelOpen()) return;

    if (!padConnected_) {
        if (sendControlText(streaming::buildGamepadConnectCommand(0, "PlayStation Portable Controller", 4, 16))) {
            padConnected_ = true;
            lastPadHeartbeatMs_ = pspNowMs();
        } else {
            return;
        }
    }

    sendInputChanges(pad.buttons, pad.axes);
}

void StreamSessionPSP::sendInputChanges(const float (&buttons)[16], const float (&axes)[4]) {
    bool held = false;
    for (int i = 0; i < 16; ++i) {
        held |= buttons[i] != 0.0f;
        if (buttons[i] != prevBtns_[i] && sendControlText(streaming::buildGamepadButtonCommand(0, i, buttons[i]))) {
            prevBtns_[i] = buttons[i];
        }
    }
    for (int a = 0; a < 4; ++a) {
        held |= axes[a] != 0.0f;
        bool changed = std::fabs(axes[a] - prevAxes_[a]) >= 0.03f || (axes[a] == 0.0f && prevAxes_[a] != 0.0f);
        if (changed && sendControlText(streaming::buildGamepadAxisCommand(0, a, axes[a]))) {
            prevAxes_[a] = axes[a];
        }
    }

    // js,h extends Selkies' held-state lease. Never renew it for an idle pad.
    uint64_t nowMs = pspNowMs();
    if (held && nowMs - lastPadHeartbeatMs_ >= 500 && sendControlText(streaming::buildGamepadHeartbeatCommand(0))) {
        lastPadHeartbeatMs_ = nowMs;
    }
}

void StreamSessionPSP::releaseAllInputs() {
    if (!padConnected_) return;
    sendInputChanges({}, {});
}

void StreamSessionPSP::disconnectGamepad() {
    if (!padConnected_) return;
    releaseAllInputs();
    sendControlText(streaming::buildGamepadDisconnectCommand(0));
    padConnected_ = false;
    std::memset(prevBtns_, 0, sizeof(prevBtns_));
    std::memset(prevAxes_, 0, sizeof(prevAxes_));
}

void StreamSessionPSP::renderVideoFrameGu(bool stretchFull) {
#ifdef __PSP__
    const int slot = latestSlot_;
    if (slot < 0 || !sharedFrames_[slot]) return;
    const int fw = sharedW_[slot], fh = sharedH_[slot];
    if (fw <= 0 || fh <= 0) return;

    int dstW = kScreenW;
    int dstH = kScreenH;
    if (!stretchFull) {
        float ar = static_cast<float>(fw) / static_cast<float>(fh);
        dstH = kScreenH;
        dstW = std::min(kScreenW, std::max(1, static_cast<int>(static_cast<float>(kScreenH) * ar + 0.5f)));
    }
    int dstX = (kScreenW - dstW) / 2;
    int dstY = (kScreenH - dstH) / 2;

    // Media Engine DMA wrote sharedFrames_[slot] directly to RAM — invalidate cache & blit in 32px GU strips!
    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_5650, 0, 0, 0);
    sceGuTexImage(0, kTexW, 512, kTexW, sharedFrames_[slot]);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);

    struct StrmVtx { float u, v; uint32_t color; float x, y, z; };
    constexpr int kStripSrcW = 32;
    int numStrips = (fw + kStripSrcW - 1) / kStripSrcW;
    auto* v = static_cast<StrmVtx*>(sceGuGetMemory(static_cast<size_t>(numStrips * 2) * sizeof(StrmVtx)));
    float scaleX = static_cast<float>(dstW) / static_cast<float>(fw);
    for (int i = 0; i < numStrips; ++i) {
        int sx0 = i * kStripSrcW;
        int sx1 = std::min(sx0 + kStripSrcW, fw);
        float dx0 = static_cast<float>(dstX) + static_cast<float>(sx0) * scaleX;
        float dx1 = static_cast<float>(dstX) + static_cast<float>(sx1) * scaleX;
        v[i * 2 + 0] = {static_cast<float>(sx0), 0.0f, 0xFFFFFFFFu, dx0, static_cast<float>(dstY), 0.0f};
        v[i * 2 + 1] = {static_cast<float>(sx1), static_cast<float>(fh), 0xFFFFFFFFu, dx1, static_cast<float>(dstY + dstH), 0.0f};
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   numStrips * 2, nullptr, v);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_BLEND);

#else
    (void)stretchFull;
#endif
}

bool StreamSessionPSP::connectWebRtc(std::string& errorOut, const StreamProgressFn& progress) {
    std::string reason;
    if (!rtc_.connect(params_.roomUrl, wsCtx_, params_.cookieHeader, params_.bearerToken,
                      params_.caBundlePath, params_.width, params_.height, reason, progress,
                      params_.isJoiner, params_.allowInsecureTls)) {
        rtc_.close();
        errorOut = "WebRTC connect failed: " + reason;
        return false;
    }
    useWebRtc_ = true;
    waitingForIdr_ = true;
    return true;
}

bool StreamSessionPSP::reconnectWebRtc(RommApiClient& api, std::string& errorOut, const StreamProgressFn& progress) {
    // Keep the RomM claim, heartbeat, and initialized ME. Only replace the media connection.
    if (progress && !progress("Reconnecting stream...", 0.2f, "Checking running session")) {
        errorOut = "Cancelled";
        return false;
    }
    ApiResult<WebstationSessionContext> context;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!PlatformPSP::isWifiConnected()) {
            // Release sockets tied to the old Wi-Fi interface before rejoining.
            rtc_.close();
            disconnectGamepad();
            bool joined = PlatformPSP::connectWifi([&](const std::string& status) {
                errorOut = status;
                if (progress && !progress("Restoring Wi-Fi...", 0.3f, status)) {
                    errorOut = "Cancelled";
                    return false;
                }
                return true;
            });
            if (!joined) return false;
        }
        if (progress && !progress("Reconnecting stream...", 0.5f, "Refreshing session")) {
            errorOut = "Cancelled";
            return false;
        }
        context = api.fetchWebstationContext(params_.roomUrl);
        // Only retry if the link dropped during the GET, not on a server rejection.
        if (context.success || context.httpStatus != 0 || context.tlsError || PlatformPSP::isWifiConnected()) break;
    }
    if (!context.success) {
        errorOut = context.errorMessage.empty() ? "Could not refresh stream session" : context.errorMessage;
        return false;
    }
    if (!active_.load(std::memory_order_acquire) ||
        (!wsCtx_.sessionId.empty() && context.value.sessionId != wsCtx_.sessionId)) {
        errorOut = "The original game session has ended";
        return false;
    }
    wsCtx_ = std::move(context.value);
    disconnectGamepad();
    cachedSps_.clear();
    cachedPps_.clear();
    auAccum_.clear();
    avcFrames_ = {};
    latestSlot_ = -1;
    diagLastRc_.store(0);
    diagMeErr_.store(0);
    diagAus_.store(0);
    diagIdrs_.store(0);
    diagNalus_.store(0);
    resamplePos16_ = 0;
#ifdef __PSP__
    if (opus_) opus_decoder_ctl(opus_, OPUS_RESET_STATE);
#endif
    return connectWebRtc(errorOut, progress);
}

bool StreamSessionPSP::start(
    RommApiClient& api,
    const StreamLaunchParams& params,
    std::string& errorOut,
    const StreamProgressFn& progress
) {
    stop();
    params_ = params;
    stopRequested_.store(false);
    avcFrames_ = {};
    diagJpegStripes_.store(0);
    diagWsMsgs_.store(0);
    fps_ = 0.0f;
    fpsWindowStartMs_ = 0;
    fpsWindowFrames_ = 0;
    decodeFps_ = decodeMs_ = videoLosses_ = 0;
    peakQueueMs_ = queueMs_ = 0;
    heartbeatStatus_.store(0);
    serverEndReason_.clear();
    padConnected_ = false;
    activeEncoder_ = params_.preferMediaEngineH264 ? "h264enc" : "jpeg";
    std::memset(prevBtns_, 0, sizeof(prevBtns_));
    std::memset(prevAxes_, 0, sizeof(prevAxes_));

    if (progress && !progress("Fetching stream session context...", 0.20f, params_.roomUrl)) {
        errorOut = "Cancelled";
        return false;
    }
    auto ctxRes = api.fetchWebstationContext(params_.roomUrl);
    if (!ctxRes.success) {
        errorOut = ctxRes.errorMessage.empty() ? "Failed fetching Webstation session context" : ctxRes.errorMessage;
        return false;
    }
    wsCtx_ = std::move(ctxRes.value);

    if (params_.preferMediaEngineH264) {
        if (progress && !progress("Testing Media Engine H.264...", 0.35f, "Baseline / CAVLC")) {
            errorOut = "Cancelled";
            return false;
        }
        if (!initMediaEngineDecoder(errorOut)) {
            if (errorOut.empty()) errorOut = "Failed initializing PSP Media Engine AVC decoder";
            return false;
        }
        initAudio();
        if (!connectWebRtc(errorOut, progress)) {
            stop();
            return false;
        }
    } else {
        // Legacy Selkies WebSocket striped JPEG (libjpeg-turbo) + Opus audio.
        // Check GET .../stream/api/status and switch to "websockets" if needed, restoring the
        // original mode (e.g. "webrtc") on teardown so browser users are unaffected!
        if (progress && !progress("Checking Selkies stream mode...", 0.35f, "Preparing WebSocket JPEG")) {
            errorOut = "Cancelled";
            return false;
        }
        if (!initFrameBuffers()) {
            errorOut = "Failed allocating PSP stream frame buffers";
            return false;
        }
        initAudio();

        std::string switchErr;
        if (!switchContainerModeIfNeeded("websockets", switchErr)) {
            stop();
            errorOut = switchErr;
            return false;
        }

        if (progress && !progress("Connecting Selkies WebSocket...", 0.65f,
                                  restoreModeOnExit_.empty() ? "480x272 JPEG + Opus" : "Switched to WebSockets (restores WebRTC on exit)")) {
            stop();
            errorOut = "Cancelled";
            return false;
        }

        std::string wsUrl = streaming::buildMediaWsUrl(params_.roomUrl, wsCtx_.iframeSrc);
        std::string subproto = streaming::buildSubprotocolHeader(wsCtx_.userToken);
        std::string wsErr;
        bool wsOk = false;
        const int maxAttempts = restoreModeOnExit_.empty() ? 2 : 6;
        for (int attempt = 0; attempt < maxAttempts; ++attempt) {
            if (attempt > 0) {
                if (progress && !progress("Waiting for WebSocket server...", 0.65f + 0.05f * static_cast<float>(attempt),
                                          "Retry " + std::to_string(attempt + 1) + "/" + std::to_string(maxAttempts))) {
                    stop();
                    errorOut = "Cancelled";
                    return false;
                }
                pspSleepMs(500);
            }
            if (ws_.connect(wsUrl, subproto, params_.cookieHeader, params_.bearerToken,
                            params_.caBundlePath, wsErr, params_.allowInsecureTls)) {
                wsOk = true;
                break;
            }
        }
        if (!wsOk) {
            stop(); // Restores original WebRTC mode cleanly!
            errorOut = "WebSocket JPEG connect failed: " + wsErr;
            return false;
        }
        useWebRtc_ = false;
        sendWebSocketStreamStart();
    }

    active_.store(true, std::memory_order_release);
#ifdef __PSP__
    // Media pumping runs directly on the 256 KB VFPU-enabled main thread inside runInteractive()
    // (zero extra Partition 2 stack allocation or thread contention on single-core PSP-1000!).
    if (!params_.isJoiner) {
        hbHttp_.clearAbort();
        StreamSessionPSP* selfPtr = this;
        // With Wi-Fi and AVC loaded, a 64 KiB stack fails on the PSP-1000 (0x80020190).
        heartbeatThreadId_ = sceKernelCreateThread("RomMStreamHb", heartbeatThreadEntry, 0x1f, 24 * 1024, PSP_THREAD_ATTR_USER, nullptr);
        int rc = heartbeatThreadId_;
        if (rc >= 0) {
            rc = sceKernelStartThread(heartbeatThreadId_, sizeof(selfPtr), &selfPtr);
            if (rc < 0) {
                sceKernelDeleteThread(heartbeatThreadId_);
                heartbeatThreadId_ = -1;
            }
        }
        if (rc < 0) {
            char message[64];
            std::snprintf(message, sizeof(message), "Stream heartbeat failed (0x%08x)", static_cast<unsigned>(rc));
            errorOut = message;
            stop();
            return false;
        }
    }
#endif
    return true;
}

void StreamSessionPSP::stop(const StreamClosingFn& closing) {
    stopRequested_.store(true, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    if (closing) closing("Disconnecting controller and stream...");
#ifdef __PSP__
    if (heartbeatThreadId_ >= 0) hbHttp_.requestAbort();
#endif
    disconnectGamepad();
    rtc_.close();
    ws_.close();

#ifdef __PSP__
    if (mediaThreadId_ >= 0) {
        sceKernelWaitThreadEnd(mediaThreadId_, nullptr);
        sceKernelDeleteThread(mediaThreadId_);
        mediaThreadId_ = -1;
    }
    if (heartbeatThreadId_ >= 0) {
        int rc;
        do {
            if (closing) closing("Stopping session heartbeat...");
            SceUInt timeout = 250000;
            rc = sceKernelWaitThreadEnd(heartbeatThreadId_, &timeout);
        } while (rc == static_cast<int>(SCE_KERNEL_ERROR_WAIT_TIMEOUT));
        sceKernelDeleteThread(heartbeatThreadId_);
        heartbeatThreadId_ = -1;
    }
#endif

    if (closing && !restoreModeOnExit_.empty()) closing("Restoring stream mode...");
    restoreContainerModeIfSwitched();

    if (closing) closing("Closing audio...");
    shutdownAudio();
    if (closing) closing("Closing video decoder...");
    shutdownMediaEngineDecoder();
}

StreamSessionResult StreamSessionPSP::runInteractive(
    GuGraphics& gfx,
    RommApiClient& api,
    AppSettings& settings,
    const StorageManager& storage,
    const StreamLaunchParams& params,
    const StreamProgressFn& progress,
    const StreamClosingFn& closing
) {
    StreamSessionResult res;
    std::string err;
    if (!start(api, params, err, progress)) {
        res.errorMessage = err;
        if (avcShutdownError_) res.errorMessage += " (ME restore failed)";
        return res;
    }
    res.ran = true;
    const uint64_t connectedAt = pspNowMs();

    bool paused = false;
    int pauseSel = 0;
    int stateSlot = 0;
    bool& showHud = settings.streamShowHud;
    ControlsMenu controls;
    controls.load(storage.baseDir(), "", settings.streamSwapFaceButtons);
    PadMapper mapper;
    bool settingsError = false;
    bool redrawAfterMenu = false;
    uint64_t lastVideoDrawMs = 0;
    bool disconnected = false;
    bool flipQueued = false;
    unsigned flipVcount = 0;
    if (useWebRtc_) guSwapBuffersBehaviour(PSP_DISPLAY_SETBUF_NEXTVSYNC);
    auto flipPending = [&]() {
        return flipQueued && sceDisplayGetVcount() == flipVcount;
    };
    auto restoreDisplay = [&]() {
        if (!useWebRtc_) return;
        if (flipPending()) sceDisplayWaitVblankStart();
        flipQueued = false;
        guSwapBuffersBehaviour(PSP_DISPLAY_SETBUF_NEXTHSYNC);
    };
    auto finishDraw = [&](bool menu) {
        gfx.endFrame(menu && !useWebRtc_);
        if (useWebRtc_) {
            // GU swaps its pointers immediately, but the LCD releases the old
            // buffer at vblank. Pump packets instead of sleeping until then.
            flipVcount = sceDisplayGetVcount();
            flipQueued = true;
        }
    };
    std::string pauseBanner;
    int bannerFrames = 0;
    uint32_t prevBtns = 0;

    const bool jpeg = activeEncoder_ == "jpeg";
    const int resolutionRow = jpeg ? 2 : 1;
    const int saveRow = resolutionRow + 3;
    const int hudRow = saveRow + (params_.supportsLiveStates ? 2 : 0);
    const int reconnectRow = hudRow + 1;
    const int exitRow = reconnectRow + (useWebRtc_ ? 1 : 0);
    const int menuCount = exitRow + 1;
    uint64_t nextWifiCheckMs = 0;
    auto onDisconnect = [&]() {
        controls.close();
        disconnected = true;
        paused = true;
        audioMuted_.store(true);
        pauseSel = reconnectRow;
        pauseBanner = "Connection lost. Reconnect or save and end.";
    };
    int qualityIdx = 0;
    while (qualityIdx + 1 < kNumJpegQualities && kJpegQualities[qualityIdx] < params_.jpegQuality) ++qualityIdx;
    int resIdx = 0; // 480x272
    for (int i = 0; i < kNumResPresets; ++i) {
        if (kResPresets[i].w == params_.width && kResPresets[i].h == params_.height) { resIdx = i; break; }
    }

    // The default cycle only refreshes the controller at vblank (~16.7 ms).
    const int previousCycle = sceCtrlSetSamplingCycle(8000);
    padStats_ = {};
    SceCtrlData pad{};
    uint32_t kDown = 0;
    uint64_t lastPressMs = 0;
    bool drawPress = false;
    PadInput input;
    auto readPad = [&]() {
        sceCtrlPeekBufferPositive(&pad, 1);
        kDown = pad.Buttons & ~prevBtns;
        prevBtns = pad.Buttons;
        input = padInput(pad.Buttons, pad.Lx - 128, pad.Ly - 128);
    };
    // Every gameplay poll, including those inside the media pump, must
    // consume the menu chord locally and stop sending until resume.
    const std::function<void()> pollInput = [&]() {
        if (paused) return;
        markStreamStage("input");
        readPad();
        constexpr uint32_t triggers = PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER;
        if ((pad.Buttons & triggers) == triggers && (kDown & (PSP_CTRL_START | PSP_CTRL_SELECT))) {
            paused = true;
            pauseSel = 0;
            audioMuted_.store(true, std::memory_order_relaxed);
            releaseAllInputs();
            redrawAfterMenu = true;
            return;
        }
        const uint64_t nowMs = pspNowMs();
        if (showHud) {
            padStats_.observe(pad.TimeStamp);
            if (useWebRtc_ && kDown && padInput(kDown, 0, 0).keys) {
                lastPressMs = nowMs;
                // Don't use the next flip for stale video during motion.
                drawPress = nowMs - lastVideoDrawMs >= 100;
            }
        }
        pushInput(mapper.sample(controls.layout(), input, nowMs));
        markStreamStage(useWebRtc_ ? "WebRTC pump" : "WS pump");
    };

    while (PlatformPSP::isRunning() && active_.load(std::memory_order_acquire)) {
        PlatformPSP::keepAwake();
        if (useWebRtc_ && !disconnected && pspNowMs() >= nextWifiCheckMs) {
            nextWifiCheckMs = pspNowMs() + 1000;
            markStreamStage("Wi-Fi check");
            if (!PlatformPSP::isWifiConnected()) {
                onDisconnect();
                pauseBanner = "Wi-Fi lost. Select Reconnect Stream.";
                continue;
            }
        }

        if (!paused) {
            pollInput();
            if (paused) continue;

            const int waitMs = useWebRtc_ ? (avcFrames_.pending() ? (flipPending() ? 1 : 0) : 4) : 8;
            if (!pumpMediaStep(waitMs, pollInput)) {
                onDisconnect();
                if (!useWebRtc_) break;
                continue;
            }
            if (paused || flipPending()) continue;
            const bool freshPicture = useWebRtc_ && avcFrames_.pending();
            if (freshPicture) {
                latestSlot_ = avcFrames_.take();
            } else if (useWebRtc_ && latestSlot_ >= 0 && !redrawAfterMenu && !drawPress) {
                if (pspNowMs() - lastVideoDrawMs < 1000) continue;
                fps_ = 0;
            }
            // A press during synchronous decode need not wait for GU sync too.
            pollInput();
            if (paused) continue;
            if (redrawAfterMenu && useWebRtc_) {
                fpsWindowStartMs_ = 0;
                fpsWindowFrames_ = 0;
            }
            redrawAfterMenu = false;
            markStreamStage("GU draw");
            gfx.beginFrame(ColorRGBA(0, 0, 0, 255), false);
            if (latestSlot_ >= 0) {
                renderVideoFrameGu(params_.stretchFull);
                if (showHud) {
                    char hud[96];
                    if (activeEncoder_ == "jpeg") {
                        std::snprintf(hud, sizeof(hud), "%dx%d  %d FPS  JPEG Q%d  WS  (L+R+START: Menu)",
                                      params_.width, params_.height, static_cast<int>(fps_ + 0.5f),
                                      params_.jpegQuality);
                    } else if (waitingForIdr_ && (diagSpsW_.load() != params_.width || diagSpsH_.load() != params_.height)) {
                        std::snprintf(hud, sizeof(hud), "Waiting for %dx%d (received %dx%d)",
                                      params_.width, params_.height, static_cast<int>(diagSpsW_.load()),
                                      static_cast<int>(diagSpsH_.load()));
                    } else if (waitingForIdr_ && diagLastRc_.load() != 0) {
                        std::snprintf(hud, sizeof(hud), "Waiting for IDR  RC:%08x ME:%08x",
                                      static_cast<unsigned>(diagLastRc_.load(std::memory_order_relaxed)),
                                      static_cast<unsigned>(diagMeErr_.load(std::memory_order_relaxed)));
                    } else if (waitingForIdr_) {
                        std::snprintf(hud, sizeof(hud), "Waiting for keyframe  NACK:%u  HB:%d",
                                      rtc_.nacksSent(), heartbeatStatus_.load());
                    } else {
                        std::snprintf(hud, sizeof(hud), "%dx%d  %d FPS  Dec:%u  ME:%ums  Loss:%u  NACK:%u  HB:%d  %dk",
                                      params_.width, params_.height, static_cast<int>(fps_ + 0.5f),
                                      decodeFps_, decodeMs_, videoLosses_, rtc_.nacksSent(),
                                      heartbeatStatus_.load(), streaming::kVideoBitrateKbps);
                    }
                    gfx.fillRect(4, 4, useWebRtc_ ? 430 : 344, 12, ColorRGBA(0, 0, 0, 150));
                    gfx.drawText(8, 6, hud, ColorRGBA(180, 240, 200, 255), 0.9f);
                    if (padStats_.maxGapMs) {
                        std::snprintf(hud, sizeof(hud), "Pad: %u Hz  Max gap: %u ms  Longest: %s %u ms",
                                      padStats_.hz, padStats_.maxGapMs, padStats_.stage, padStats_.stageMs);
                        gfx.fillRect(4, 16, 430, 12, ColorRGBA(0, 0, 0, 150));
                        gfx.drawText(8, 18, hud, ColorRGBA(180, 240, 200, 255), 0.9f);
                    }
                    if (useWebRtc_) {
                        std::snprintf(hud, sizeof(hud), "Video queue peak: %u ms  Pad ACK: %u ms  Pending: %u ms",
                                      queueMs_, rtc_.lastInputAckMs(), rtc_.inputWaitMs());
                        gfx.fillRect(4, 28, 430, 12, ColorRGBA(0, 0, 0, 150));
                        gfx.drawText(8, 30, hud, ColorRGBA(180, 240, 200, 255), 0.9f);
                        auto formatMs = [](char (&buf)[16], int ms) {
                            if (ms < 0) std::snprintf(buf, sizeof(buf), "--");
                            else std::snprintf(buf, sizeof(buf), "%d ms", ms);
                        };
                        char rtt[16], host[16], press[16];
                        const uint64_t elapsed = pspNowMs() - lastPressMs;
                        formatMs(rtt, rtc_.networkRttMs());
                        formatMs(host, rtc_.hostVideoMs());
                        formatMs(press, lastPressMs && elapsed < 3000 ? static_cast<int>(elapsed) : -1);
                        std::snprintf(hud, sizeof(hud), "RTT: %s  Host video: %s  Since press: %s", rtt, host, press);
                        gfx.fillRect(4, 40, 430, 12, ColorRGBA(0, 0, 0, 150));
                        gfx.drawText(8, 42, hud, elapsed < 100 && lastPressMs ? ColorRGBA(255, 225, 80, 255)
                                                                              : ColorRGBA(180, 240, 200, 255), 0.9f);
                        drawPress = false;
                    }
                }
            } else {
                gfx.drawText(116, 88, useWebRtc_ ? "Waiting for Media Engine H.264 stream..." : "Waiting for Selkies JPEG stream...",
                             ColorRGBA(220, 220, 240, 255), 1.0f);
                char diag1[128], diag2[128];
                if (!useWebRtc_) {
                    std::snprintf(diag1, sizeof(diag1), "WS:%d  MSGS:%u  STRIPES:%u  ENC:%s  Q:%d",
                                  ws_.isConnected() ? 1 : 0,
                                  static_cast<unsigned>(diagWsMsgs_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagJpegStripes_.load(std::memory_order_relaxed)),
                                  activeEncoder_.c_str(),
                                  params_.jpegQuality);
                    std::snprintf(diag2, sizeof(diag2), "RES:%dx%d  FPS:%d  RESTORE:%s",
                                  params_.width, params_.height, streaming::kStreamFps,
                                  restoreModeOnExit_.empty() ? "none" : restoreModeOnExit_.c_str());
                    gfx.drawText(48, 114, diag1, ColorRGBA(150, 210, 255, 255), 0.9f);
                    gfx.drawText(48, 132, diag2, ColorRGBA(150, 240, 190, 255), 0.9f);
                } else {
                    char diag3[128];
                    std::snprintf(diag1, sizeof(diag1), "RTC DC:%d UDP:%u DTLS:%u SRTP:%u/%u",
                                  rtc_.isDataChannelOpen() ? 1 : 0,
                                  static_cast<unsigned>(rtc_.udpPacketsReceived()),
                                  static_cast<unsigned>(rtc_.dtlsPacketsReceived()),
                                  static_cast<unsigned>(rtc_.srtpPacketsOk()),
                                  static_cast<unsigned>(rtc_.srtpPacketsFail()));
                    std::snprintf(diag2, sizeof(diag2), "NALU:%u IDR:%u AU:%u RC:%x ME:%x PIC:%u",
                                  static_cast<unsigned>(diagNalus_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagIdrs_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagAus_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagLastRc_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagMeErr_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagLastPics_.load(std::memory_order_relaxed)));
                    std::snprintf(diag3, sizeof(diag3), "SPS:%dx%d P:%02x L:%u R:%u 8x8:%u CABAC:%u",
                                  static_cast<int>(diagSpsW_.load(std::memory_order_relaxed)),
                                  static_cast<int>(diagSpsH_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagSpsProf_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagSpsLvl_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagSpsRefs_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagPps8x8_.load(std::memory_order_relaxed)),
                                  static_cast<unsigned>(diagCabac_.load(std::memory_order_relaxed)));
                    gfx.drawText(36, 110, diag1, ColorRGBA(150, 210, 255, 255), 0.9f);
                    gfx.drawText(36, 126, diag2, ColorRGBA(150, 240, 190, 255), 0.9f);
                    gfx.drawText(36, 142, diag3, ColorRGBA(255, 220, 140, 255), 0.9f);
                }
                gfx.drawText(134, 168, "Press L + R + START for Menu", ColorRGBA(160, 170, 200, 255), 0.95f);
            }
            markStreamStage("GU sync and flip");
            finishDraw(false);
            if (useWebRtc_) {
                lastVideoDrawMs = pspNowMs();
                countFrameForHud(freshPicture);
            }
        } else {
            readPad();
            // Keep WebRTC/WS alive while paused so stream never drops!
            if (disconnected) {
                pspSleepMs(8);
            } else if (!pumpMediaStep(4)) {
                onDisconnect();
                if (!useWebRtc_) break;
                continue;
            }
            if (!disconnected) releaseAllInputs();
            if (avcFrames_.pending()) latestSlot_ = avcFrames_.take();
            mapper.pause(input);
            padStats_ = {};
            lastPressMs = 0;
            drawPress = false;
            if (controls.active()) {
                controls.update(kDown, input);
                if (!controls.active() || flipPending()) continue;
                auto pal = paletteForTheme(settings.theme);
                gfx.beginFrame(pal.nightLo, false);
                controls.draw(gfx, pal);
                finishDraw(true);
                continue;
            }
            if (bannerFrames > 0) --bannerFrames;
            if (!disconnected && (kDown & PSP_CTRL_CIRCLE)) {
                paused = false;
                audioMuted_.store(false, std::memory_order_relaxed);
                continue;
            }
            if (kDown & PSP_CTRL_UP) pauseSel = (pauseSel + menuCount - 1) % menuCount;
            if (kDown & PSP_CTRL_DOWN) pauseSel = (pauseSel + 1) % menuCount;

            auto cycleRight = (kDown & (PSP_CTRL_RIGHT | PSP_CTRL_CROSS)) != 0;
            auto cycleLeft = (kDown & PSP_CTRL_LEFT) != 0;

            int idx = pauseSel;
            bool changedSettings = false;
            if (idx == 0 && (kDown & PSP_CTRL_CROSS)) {
                if (disconnected) {
                    pauseSel = reconnectRow;
                    continue;
                }
                paused = false;
                audioMuted_.store(false, std::memory_order_relaxed);
            } else if (jpeg && idx == 1 && (cycleLeft || cycleRight)) {
                qualityIdx = (qualityIdx + (cycleLeft ? kNumJpegQualities - 1 : 1)) % kNumJpegQualities;
                params_.jpegQuality = kJpegQualities[qualityIdx];
                settings.streamJpegQuality = params_.jpegQuality;
                changedSettings = true;
                sendWebSocketQuality();
            } else if (idx == resolutionRow && (cycleLeft || cycleRight)) {
                resIdx = (resIdx + (cycleLeft ? kNumResPresets - 1 : 1)) % kNumResPresets;
                const auto& selected = kResPresets[resIdx];
                settings.streamWidth = selected.w;
                settings.streamHeight = selected.h;
                changedSettings = true;
                if (useWebRtc_) {
                    pauseBanner = "Resolution applies on the next stream";
                    bannerFrames = 140;
                } else {
                    params_.width = selected.w;
                    params_.height = selected.h;
                    sendWebSocketQuality();
                }
            } else if (idx == resolutionRow + 1 && (cycleLeft || cycleRight)) {
                params_.stretchFull = !params_.stretchFull;
                settings.streamStretchFull = params_.stretchFull;
                changedSettings = true;
            } else if (idx == resolutionRow + 2 && (kDown & PSP_CTRL_CROSS)) {
                controls.open();
                continue;
            } else if (params_.supportsLiveStates && idx == saveRow) {
                if (cycleLeft) stateSlot = (stateSlot + 3) % 4;
                else if (kDown & PSP_CTRL_RIGHT) stateSlot = (stateSlot + 1) % 4;
                else if (kDown & PSP_CTRL_CROSS) {
                    auto r = api.streamSaveState(params_.platform, stateSlot, params_.container, params_.claimedAt);
                    pauseBanner = r.success ? ("Saved Server State Slot " + std::to_string(stateSlot)) : r.errorMessage;
                    bannerFrames = 140;
                }
            } else if (params_.supportsLiveStates && idx == saveRow + 1) {
                if (cycleLeft) stateSlot = (stateSlot + 3) % 4;
                else if (kDown & PSP_CTRL_RIGHT) stateSlot = (stateSlot + 1) % 4;
                else if (kDown & PSP_CTRL_CROSS) {
                    auto r = api.streamLoadState(params_.platform, stateSlot, params_.container, params_.claimedAt);
                    pauseBanner = r.success ? ("Loaded Server State Slot " + std::to_string(stateSlot)) : r.errorMessage;
                    bannerFrames = 140;
                }
            } else if (idx == hudRow && (cycleLeft || cycleRight)) {
                showHud = !showHud;
                changedSettings = true;
            } else if (useWebRtc_ && idx == reconnectRow && (kDown & PSP_CTRL_CROSS)) {
                restoreDisplay();
                std::string reason;
                bool ok = reconnectWebRtc(api, reason, progress);
                guSwapBuffersBehaviour(PSP_DISPLAY_SETBUF_NEXTVSYNC);
                disconnected = !ok && (disconnected || !rtc_.isConnected());
                pauseBanner = ok ? "Reconnected. Press O to resume." : reason;
                bannerFrames = 180;
                if (ok) {
                    pauseSel = 0;
                    redrawAfterMenu = true;
                }
                continue;
            } else if (idx == exitRow && (kDown & PSP_CTRL_CROSS)) {
                break;
            }
            if (changedSettings) {
                settingsError = !storage.saveSettings(settings);
                if (settingsError) bannerFrames = 0;
            }

            if (flipPending()) continue;
            // Render Pause Menu over live stream frame
            gfx.beginFrame(ColorRGBA(0, 0, 0, 255), false);
            if (latestSlot_ >= 0) renderVideoFrameGu(params_.stretchFull);
            gfx.fillRect(0, 0, kScreenW, kScreenH, ColorRGBA(8, 10, 22, 190));

            RommPalette pal = paletteForTheme(settings.theme);
            gfx.fillRect(58, 14, 364, 244, pal.cardSurface());
            gfx.drawRectOutline(58, 14, 364, 244, pal.romm400, 1);
            gfx.drawTextClipped(72, 22, 336, "Stream Menu - " + params_.romTitle, pal.romm200, 1.0f);
            gfx.drawHLine(66, 34, 348, pal.cardBorder());

            std::vector<std::string> items;
            items.push_back("Resume Stream");
            if (jpeg) {
                items.push_back("JPEG Quality: Q" + std::to_string(params_.jpegQuality) + "  (< / >)");
            }
            items.push_back(std::string(useWebRtc_ ? "Next stream: " : "Resolution: ") + kResPresets[resIdx].label);
            items.push_back(std::string("Screen Fit: ") + (params_.stretchFull ? "Full 480x272" : "Fit Aspect"));
            items.push_back(controls.loadFailed() ? "Controls (load failed - using defaults) >" : "Controls (All streams)  >");
            if (params_.supportsLiveStates) {
                items.push_back("Save Server State  [Slot " + std::to_string(stateSlot) + "]  (< / >)");
                items.push_back("Load Server State  [Slot " + std::to_string(stateSlot) + "]  (< / >)");
            }
            items.push_back("HUD Overlay: " + std::string(showHud ? "Shown" : "Hidden") + "  (< / >)");
            if (useWebRtc_) items.push_back("Reconnect Stream");
            items.push_back("Save & End Stream");

            int rowH = 19;
            for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                int ry = 40 + i * rowH;
                bool foc = (i == pauseSel);
                if (foc) gfx.fillRect(68, ry, 344, rowH - 2, pal.romm500);
                gfx.drawTextClipped(76, ry + 5, 328, items[static_cast<size_t>(i)],
                                    foc ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 0.95f);
            }

            if ((disconnected || bannerFrames > 0) && !pauseBanner.empty()) {
                gfx.drawTextClipped(72, 232, 336, pauseBanner, disconnected ? pal.textPrimary : pal.badgeSuccess(), 0.9f);
            } else if (settingsError) {
                gfx.drawText(72, 232, "Stream preferences not saved - check storage", pal.badgeDanger());
            } else if (previousCycle < 0) {
                gfx.drawText(72, 232, "Fast pad sampling unavailable - using default", pal.badgeDanger());
            } else {
                gfx.drawText(72, 242, "X: Select   </>: Adjust   O: Resume", pal.textSecondary, 0.85f);
            }
            finishDraw(true);
        }
    }

    const bool restorePadFailed = previousCycle >= 0 && sceCtrlSetSamplingCycle(previousCycle) < 0;
    restoreDisplay();
    // WebRTC disconnects are handled in the pause menu. Don't mask the
    // subsequent Save & End result with the previous transport error.
    if (disconnected && !useWebRtc_) res.errorMessage = "WebSocket disconnected";
    stop(closing);

    if (!serverEndReason_.empty()) res.errorMessage = serverEndReason_;
    if (stallReportFailed_) res.errorMessage += " Stall report write failed";
    if (useWebRtc_ && (disconnected || !serverEndReason_.empty())) {
        // Keep only numeric diagnostics, not URLs, credentials, or server-provided messages.
        char summary[256];
        std::snprintf(summary, sizeof(summary),
                      "seconds=%u dtls=%d heartbeat=%d server_ended=%d nack_sent=%u "
                      "srtp_ok=%u srtp_failed=%u decode_rc=%08x me=%08x\n",
                      static_cast<unsigned>((pspNowMs() - connectedAt) / 1000),
                      rtc_.lastDtlsError(), heartbeatStatus_.load(), !serverEndReason_.empty(),
                      rtc_.nacksSent(), static_cast<unsigned>(rtc_.srtpPacketsOk()),
                      static_cast<unsigned>(rtc_.srtpPacketsFail()), static_cast<unsigned>(diagLastRc_.load()),
                      static_cast<unsigned>(diagMeErr_.load()));
        res.disconnectDiagnostic = summary;
    }
    if (avcShutdownError_) {
        char message[64];
        std::snprintf(message, sizeof(message), "ME restore failed (0x%08x)", static_cast<unsigned>(avcShutdownError_));
        res.errorMessage = message;
    }

    if (!params_.isJoiner && serverEndReason_.empty()) {
        // RPCS3 has an exit-only resume state, not a live save slot.
        const bool expectsState = params_.supportsLiveStates || params_.hasAutosave ||
                                  params_.platform == "ps3" || wsCtx_.emulator == "rpcs3";
        StreamingExitStatus outcome;
        if (expectsState) {
            auto saving = [&]() { if (closing) closing("Waiting for RomM to confirm the save..."); };
            saving();
            auto save = api.streamSaveAndExit(params_.platform, 0, params_.container, params_.claimedAt, saving);
            if (save.success) outcome = save.value;
            if (!outcome.saved && res.errorMessage.empty()) {
                res.errorMessage = save.success ? "RomM did not confirm a save state" : save.errorMessage;
            }
        }
        if (!outcome.released) {
            auto releasing = [&]() { if (closing) closing("Releasing stream session..."); };
            releasing();
            outcome.released = api.releaseStreamSession(params_.platform, !outcome.saved, params_.container,
                                                        params_.claimedAt, releasing);
            if (!outcome.released && res.errorMessage.empty()) res.errorMessage = "Stream release failed";
        }
        res.savedOnExit = outcome.saved && outcome.released;
    }
    if (restorePadFailed) {
        if (!res.errorMessage.empty()) res.errorMessage += " ";
        res.errorMessage += "Controller sampling restore failed";
    }
    return res;
}

} // namespace rommpsp
