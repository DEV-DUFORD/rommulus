#include <3ds.h>
#include <citro2d.h>
#include <citro3d.h>
#include <opus/opus.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "log.h"
}
#include "replay.h"
#include "romm3ds/webrtc_protocol.hpp"

namespace {

constexpr const char* kResultsPath = "sdmc:/RomMulus3DSBench.csv";
constexpr int kTargetFps = 30;
constexpr unsigned kTexW = 512;
constexpr unsigned kTexH = 512;
constexpr int kAudioRate = 24000;
constexpr int kAudioSamples = kAudioRate * 20 / 1000; // 480 samples = 20 ms
constexpr int kAudioPackets = 500;                    // 10 s
constexpr int kAudioPacketBytes = 80;                 // 32 kbps CBR
constexpr size_t kVideoRtpPayloadMax = 1180;
constexpr uint32_t kVideoSsrc = 0x11223344u;
constexpr uint32_t kAudioSsrc = 0x55667788u;

struct ClipSpec {
    int width;
    int height;
    bool runCpuRgb;
    bool runStream;
};

constexpr ClipSpec kClips[] = {
    {256, 144, false, true},
    {320, 240, true,  true},
    {384, 216, false, true},
    {400, 240, true,  true},
    {480, 272, false, false},
};

char gDiagnostic[160] = {};

inline u64 ticksToUs(u64 dt) {
    return (dt * 1000000ULL) / SYSCLOCK_ARM11;
}

const char* modelName(u8 model) {
    switch (model) {
    case CFG_MODEL_3DS:    return "Old3DS";
    case CFG_MODEL_3DSXL:  return "Old3DSXL";
    case CFG_MODEL_N3DS:   return "New3DS";
    case CFG_MODEL_2DS:    return "Old2DS";
    case CFG_MODEL_N3DSXL: return "New3DSXL";
    case CFG_MODEL_N2DSXL: return "New2DSXL";
    default:               return "Unknown";
    }
}

// ---- Display + Y2R + CPU YUV->RGB565 ----

struct VideoOut {
    C3D_RenderTarget* topTarget = nullptr;
    C3D_Tex tex[2]{};
    Tex3DS_SubTexture subTex{};
    C2D_Image img{};
    int curTex = 0;
    Handle y2rEvent = 0;
    bool y2rReady = false;
    uint8_t clamp5[1024]{};
    uint8_t clamp6[1024]{};
    uint8_t mortonX[64]{};
    uint8_t mortonY[64]{};

    bool init() {
        C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
        C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
        C2D_Prepare();
        topTarget = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
        if (!topTarget) {
            log_printf("C2D_CreateScreenTarget failed");
            return false;
        }
        for (int i = 0; i < 2; ++i) {
            if (!C3D_TexInit(&tex[i], kTexW, kTexH, GPU_RGB565)) {
                log_printf("C3D_TexInit(%d) failed", i);
                return false;
            }
            C3D_TexSetFilter(&tex[i], GPU_LINEAR, GPU_LINEAR);
            C3D_TexSetWrap(&tex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            std::memset(tex[i].data, 0, kTexW * kTexH * sizeof(uint16_t));
            GSPGPU_FlushDataCache(tex[i].data, kTexW * kTexH * sizeof(uint16_t));
        }

        // LUTs for limited-range BT.601 CPU fallback comparison
        constexpr int kOff = 320;
        for (int i = 0; i < 1024; ++i) {
            int v = (i < kOff) ? 0 : (i >= kOff + 256 ? 255 : i - kOff);
            clamp5[i] = static_cast<uint8_t>(v >> 3);
            clamp6[i] = static_cast<uint8_t>(v >> 2);
        }
        for (int idx = 0; idx < 64; ++idx) {
            mortonX[idx] = static_cast<uint8_t>((idx & 1) | ((idx & 4) >> 1) | ((idx & 16) >> 2));
            mortonY[idx] = static_cast<uint8_t>(((idx & 2) >> 1) | ((idx & 8) >> 2) | ((idx & 32) >> 3));
        }

        Result rc = y2rInit();
        if (R_SUCCEEDED(rc)) {
            Y2RU_SetTransferEndInterrupt(true);
            if (R_SUCCEEDED(Y2RU_GetTransferEndEvent(&y2rEvent))) {
                y2rReady = true;
            } else {
                y2rExit();
            }
        }
        return true;
    }

    void shutdown() {
        if (y2rReady) {
            svcCloseHandle(y2rEvent);
            y2rExit();
            y2rReady = false;
        }
        for (int i = 0; i < 2; ++i) {
            if (tex[i].data) C3D_TexDelete(&tex[i]);
        }
        C2D_Fini();
        C3D_Fini();
    }

    bool convertY2r(const VdecPicture& pic) {
        if (!y2rReady || (pic.width & 7) || (pic.height & 7) ||
            pic.width > static_cast<int>(kTexW) || pic.height > static_cast<int>(kTexH)) {
            log_printf("y2r unavailable or bad size %dx%d", pic.width, pic.height);
            return false;
        }
        const int w = pic.width;
        const int h = pic.height;

        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, reinterpret_cast<u32>(pic.y),
                                 static_cast<u32>(pic.y_stride * h));
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, reinterpret_cast<u32>(pic.u),
                                 static_cast<u32>(pic.uv_stride * (h / 2)));
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, reinterpret_cast<u32>(pic.v),
                                 static_cast<u32>(pic.uv_stride * (h / 2)));

        Y2RU_SetSendingY(pic.y, static_cast<u32>(w * h),
                         static_cast<s16>(w), static_cast<s16>(pic.y_stride - w));
        Y2RU_SetSendingU(pic.u, static_cast<u32>((w / 2) * (h / 2)),
                         static_cast<s16>(w / 2), static_cast<s16>(pic.uv_stride - (w / 2)));
        Y2RU_SetSendingV(pic.v, static_cast<u32>((w / 2) * (h / 2)),
                         static_cast<s16>(w / 2), static_cast<s16>(pic.uv_stride - (w / 2)));

        Y2RU_ConversionParams params{};
        params.input_format = INPUT_YUV420_INDIV_8;
        params.output_format = OUTPUT_RGB_16_565;
        params.rotation = ROTATION_NONE;
        params.block_alignment = BLOCK_8_BY_8;
        params.input_line_width = static_cast<s16>(w);
        params.input_lines = static_cast<s16>(h);
        params.standard_coefficient = COEFFICIENT_ITU_R_BT_601_SCALING;
        params.alpha = 0xFF;
        Y2RU_SetConversionParams(&params);

        const s16 unit = static_cast<s16>(w * 8 * 2);
        const s16 gap = static_cast<s16>((static_cast<int>(kTexW) - w) * 8 * 2);
        Y2RU_SetReceiving(tex[curTex].data, static_cast<u32>(w * h * 2), unit, gap);

        svcClearEvent(y2rEvent);
        Y2RU_StartConversion();
        Result rc = svcWaitSynchronization(y2rEvent, 100 * 1000000LL);
        if (R_FAILED(rc) || rc == static_cast<Result>(0x09401BFE)) {
            Y2RU_StopConversion();
            log_printf("y2r conversion timeout/error 0x%08lX", static_cast<unsigned long>(rc));
            return false;
        }
        return true;
    }

    inline uint16_t yuvToRgb565(int y, int r, int g, int b) const {
        constexpr int kOff = 320;
        int luma = 298 * (y - 16) + 128 + kOff * 256;
        return static_cast<uint16_t>(
            (static_cast<uint16_t>(clamp5[(luma + r) >> 8]) << 11) |
            (static_cast<uint16_t>(clamp6[(luma + g) >> 8]) << 5) |
            static_cast<uint16_t>(clamp5[(luma + b) >> 8])
        );
    }

    bool convertCpu(const VdecPicture& pic) {
        const unsigned w = static_cast<unsigned>(pic.width);
        const unsigned h = static_cast<unsigned>(pic.height);
        const unsigned tilesX = w >> 3;
        const unsigned tilesY = h >> 3;
        const unsigned strideTiles = kTexW >> 3;
        auto* dstBase = static_cast<uint16_t*>(tex[curTex].data);

        // Convert each 8x8 tile directly in Morton Z-order (single pass, no temp buffer)
        for (unsigned ty = 0; ty < tilesY; ++ty) {
            const unsigned baseY = ty << 3;
            for (unsigned tx = 0; tx < tilesX; ++tx) {
                const unsigned baseX = tx << 3;
                uint16_t* tileDst = dstBase + (ty * strideTiles + tx) * 64;
                // 4x4 chroma blocks inside an 8x8 tile: 16 2x2 luma quads in Morton order
                for (unsigned q = 0; q < 16; ++q) {
                    const unsigned qx = (q & 1) | ((q & 4) >> 1);
                    const unsigned qy = ((q & 2) >> 1) | ((q & 8) >> 2);
                    const unsigned x = baseX + (qx << 1);
                    const unsigned y = baseY + (qy << 1);
                    const int cb = static_cast<int>(pic.u[(y >> 1) * pic.uv_stride + (x >> 1)]) - 128;
                    const int cr = static_cast<int>(pic.v[(y >> 1) * pic.uv_stride + (x >> 1)]) - 128;
                    const int r = 409 * cr;
                    const int g = -100 * cb - 208 * cr;
                    const int b = 516 * cb;
                    const uint8_t* row0 = pic.y + y * pic.y_stride + x;
                    const uint8_t* row1 = row0 + pic.y_stride;
                    uint16_t* out = tileDst + (q << 2);
                    out[0] = yuvToRgb565(row0[0], r, g, b);
                    out[1] = yuvToRgb565(row0[1], r, g, b);
                    out[2] = yuvToRgb565(row1[0], r, g, b);
                    out[3] = yuvToRgb565(row1[1], r, g, b);
                }
            }
        }
        GSPGPU_FlushDataCache(tex[curTex].data, tilesY * strideTiles * 64 * sizeof(uint16_t));
        return true;
    }

    void present(int w, int h) {
        subTex.width = static_cast<u16>(w);
        subTex.height = static_cast<u16>(h);
        subTex.left = 0.0f;
        subTex.top = 1.0f;
        subTex.right = static_cast<float>(w) / static_cast<float>(kTexW);
        subTex.bottom = 1.0f - (static_cast<float>(h) / static_cast<float>(kTexH));
        img.tex = &tex[curTex];
        img.subtex = &subTex;

        const float screenW = 400.0f;
        const float screenH = 240.0f;
        float aspect = static_cast<float>(w) / static_cast<float>(h);
        float drawH = screenH;
        float drawW = drawH * aspect;
        if (drawW > screenW) {
            drawW = screenW;
            drawH = drawW / aspect;
        }
        float x = (screenW - drawW) * 0.5f;
        float y = (screenH - drawH) * 0.5f;

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TargetClear(topTarget, C2D_Color32(0, 0, 0, 255));
        C2D_SceneBegin(topTarget);
        C2D_DrawImageAt(img, x, y, 0.5f, nullptr,
                        drawW / static_cast<float>(w),
                        drawH / static_cast<float>(h));
        C3D_FrameEnd(0);

        curTex ^= 1;
    }
};

// ---- SRTP + Opus Workload Helpers ----

struct SrtpFramePackets {
    uint32_t videoFirstPkt = 0;
    uint32_t videoPktCount = 0;
    uint32_t auSize = 0;
    uint32_t audioFirstPkt = 0;
    uint32_t audioPktCount = 0;
};

struct StreamWorkload {
    std::vector<std::vector<uint8_t>> videoSrtp;
    std::vector<std::vector<uint8_t>> audioSrtp;
    SrtpFramePackets frames[FRAME_COUNT]{};
    uint32_t expectedChecksum = 0;
    uint8_t masterKey[16]{};
    uint8_t masterSalt[14]{};

    static std::vector<uint8_t> wrapRtp(uint8_t pt, bool marker, uint16_t seq, uint32_t ts,
                                        uint32_t ssrc, const uint8_t* payload, size_t len) {
        std::vector<uint8_t> pkt(12 + len);
        pkt[0] = 0x80;
        pkt[1] = static_cast<uint8_t>((marker ? 0x80u : 0u) | (pt & 0x7Fu));
        pkt[2] = static_cast<uint8_t>(seq >> 8);
        pkt[3] = static_cast<uint8_t>(seq & 0xFF);
        pkt[4] = static_cast<uint8_t>(ts >> 24);
        pkt[5] = static_cast<uint8_t>(ts >> 16);
        pkt[6] = static_cast<uint8_t>(ts >> 8);
        pkt[7] = static_cast<uint8_t>(ts & 0xFF);
        pkt[8] = static_cast<uint8_t>(ssrc >> 24);
        pkt[9] = static_cast<uint8_t>(ssrc >> 16);
        pkt[10] = static_cast<uint8_t>(ssrc >> 8);
        pkt[11] = static_cast<uint8_t>(ssrc & 0xFF);
        std::memcpy(pkt.data() + 12, payload, len);
        return pkt;
    }

    bool build(const ReplayAu* aus, const uint8_t* opusData) {
        for (int i = 0; i < 16; ++i) masterKey[i] = static_cast<uint8_t>(0xA5u ^ (i * 17));
        for (int i = 0; i < 14; ++i) masterSalt[i] = static_cast<uint8_t>(0x3Cu ^ (i * 29));

        romm3ds::webrtc::SrtpContext enc;
        if (!enc.init(masterKey, masterSalt)) {
            log_printf("SRTP enc init failed");
            return false;
        }

        videoSrtp.clear();
        audioSrtp.clear();
        videoSrtp.reserve(FRAME_COUNT * 4);
        audioSrtp.reserve(kAudioPackets);

        uint16_t vSeq = 1;
        uint16_t aSeq = 1;
        for (int i = 0; i < FRAME_COUNT; ++i) {
            frames[i].videoFirstPkt = static_cast<uint32_t>(videoSrtp.size());
            frames[i].auSize = aus[i].size;
            const uint8_t* p = aus[i].data;
            size_t rem = aus[i].size;
            uint32_t vTs = static_cast<uint32_t>(i * 3000u); // 90 kHz / 30 fps
            while (rem > 0) {
                size_t chunk = std::min(rem, kVideoRtpPayloadMax);
                bool marker = (chunk == rem);
                auto rtp = wrapRtp(96, marker, vSeq++, vTs, kVideoSsrc, p, chunk);
                auto srtp = enc.protectRtp(rtp.data(), rtp.size());
                if (srtp.empty()) {
                    log_printf("SRTP protect video failed");
                    return false;
                }
                videoSrtp.push_back(std::move(srtp));
                p += chunk;
                rem -= chunk;
            }
            frames[i].videoPktCount = static_cast<uint32_t>(videoSrtp.size()) - frames[i].videoFirstPkt;

            int aStart = (i * kAudioPackets) / FRAME_COUNT;
            int aEnd = ((i + 1) * kAudioPackets) / FRAME_COUNT;
            frames[i].audioFirstPkt = static_cast<uint32_t>(audioSrtp.size());
            frames[i].audioPktCount = static_cast<uint32_t>(aEnd - aStart);
            for (int a = aStart; a < aEnd; ++a) {
                uint32_t aTs = static_cast<uint32_t>(a * 960u); // 48 kHz * 20 ms
                auto rtp = wrapRtp(111, false, aSeq++, aTs, kAudioSsrc,
                                   opusData + a * kAudioPacketBytes, kAudioPacketBytes);
                auto srtp = enc.protectRtp(rtp.data(), rtp.size());
                if (srtp.empty()) {
                    log_printf("SRTP protect audio failed");
                    return false;
                }
                audioSrtp.push_back(std::move(srtp));
            }
        }
        return true;
    }
};

// Producer/consumer ring for Core 1 SRTP + Opus offload
struct Core1Pipeline {
    static constexpr int kSlots = 4;
    struct Slot {
        std::vector<uint8_t> au;
        size_t auSize = 0;
        u64 workerTicks = 0;
        bool ok = false;
    };

    StreamWorkload* work = nullptr;
    Slot slots[kSlots]{};
    LightSemaphore emptySem{};
    LightSemaphore fullSem{};
    std::atomic<bool> failed{false};
    std::atomic<s32> ranOnCore{-1};
    Thread thread = nullptr;

    static void workerEntry(void* arg) {
        auto* self = static_cast<Core1Pipeline*>(arg);
        self->ranOnCore.store(svcGetProcessorID());

        romm3ds::webrtc::SrtpContext dec;
        if (!dec.init(self->work->masterKey, self->work->masterSalt)) {
            self->failed.store(true);
            LightSemaphore_Release(&self->fullSem, 1);
            return;
        }
        int err = 0;
        OpusDecoder* opus = opus_decoder_create(kAudioRate, 1, &err);
        if (!opus || err != OPUS_OK) {
            self->failed.store(true);
            LightSemaphore_Release(&self->fullSem, 1);
            return;
        }

        int16_t pcm[kAudioSamples];
        for (int i = 0; i < FRAME_COUNT; ++i) {
            LightSemaphore_Acquire(&self->emptySem, 1);
            Slot& slot = self->slots[i % kSlots];
            const auto& f = self->work->frames[i];
            u64 t0 = svcGetSystemTick();

            slot.au.resize(f.auSize + 64);
            size_t outPos = 0;
            bool ok = true;
            for (uint32_t k = 0; k < f.videoPktCount; ++k) {
                auto& pkt = self->work->videoSrtp[f.videoFirstPkt + k];
                romm3ds::webrtc::RtpHeaderInfo info{};
                if (!dec.unprotectRtp(pkt.data(), pkt.size(), info) ||
                    outPos + info.payloadLen > f.auSize) {
                    ok = false;
                    break;
                }
                std::memcpy(slot.au.data() + outPos, pkt.data() + info.headerLen, info.payloadLen);
                outPos += info.payloadLen;
            }
            if (ok && outPos == f.auSize) {
                std::memset(slot.au.data() + outPos, 0, 64);
                for (uint32_t k = 0; k < f.audioPktCount; ++k) {
                    auto& pkt = self->work->audioSrtp[f.audioFirstPkt + k];
                    romm3ds::webrtc::RtpHeaderInfo info{};
                    if (!dec.unprotectRtp(pkt.data(), pkt.size(), info)) {
                        ok = false;
                        break;
                    }
                    int decoded = opus_decode(opus, pkt.data() + info.headerLen,
                                              static_cast<opus_int32>(info.payloadLen),
                                              pcm, kAudioSamples, 0);
                    if (decoded != kAudioSamples) {
                        ok = false;
                        break;
                    }
                }
            } else {
                ok = false;
            }

            slot.auSize = outPos;
            slot.workerTicks = svcGetSystemTick() - t0;
            slot.ok = ok;
            if (!ok) self->failed.store(true);
            LightSemaphore_Release(&self->fullSem, 1);
            if (!ok) break;
        }

        opus_decoder_destroy(opus);
    }

    bool start(StreamWorkload* w) {
        work = w;
        failed.store(false);
        ranOnCore.store(-1);
        LightSemaphore_Init(&emptySem, kSlots, kSlots);
        LightSemaphore_Init(&fullSem, 0, kSlots);
        s32 prio = 0x30;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        thread = threadCreate(workerEntry, this, 64 * 1024, prio, 1, false);
        return thread != nullptr;
    }

    void join() {
        if (thread) {
            threadJoin(thread, U64_MAX);
            threadFree(thread);
            thread = nullptr;
        }
    }
};

// ---- CSV + Stats ----

struct RunResult {
    u64 wallUs = 0;
    unsigned fps100 = 0;
    u64 decodeAvgUs = 0;
    u64 rgbAvgUs = 0;
    u64 srtpOpusAvgUs = 0;
    u64 presentAvgUs = 0;
    u64 workP95Us = 0;
    u64 workMaxUs = 0;
    int over30 = 0;
};

bool appendCsv(const char* model, bool isNew3ds, const char* mode, int width, int height,
               int frames, const RunResult& r) {
    FILE* f = std::fopen(kResultsPath, "a");
    if (!f) {
        log_printf("Cannot open %s", kResultsPath);
        return false;
    }
    bool ok = std::fseek(f, 0, SEEK_END) == 0;
    long sz = std::ftell(f);
    if (sz == 0) {
        ok = ok && std::fprintf(
            f,
            "model,is_new3ds,mode,width,height,frames,wall_us,display_fps,"
            "decode_avg_us,rgb_avg_us,srtp_opus_avg_us,present_avg_us,"
            "work_p95_us,work_max_us,over_30fps,avg_30fps\n"
        ) > 0;
    }
    ok = ok && sz >= 0 && std::fprintf(
        f,
        "%s,%d,%s,%d,%d,%d,%llu,%u.%02u,%llu,%llu,%llu,%llu,%llu,%llu,%d,%s\n",
        model, isNew3ds ? 1 : 0, mode, width, height, frames,
        static_cast<unsigned long long>(r.wallUs),
        r.fps100 / 100, r.fps100 % 100,
        static_cast<unsigned long long>(r.decodeAvgUs),
        static_cast<unsigned long long>(r.rgbAvgUs),
        static_cast<unsigned long long>(r.srtpOpusAvgUs),
        static_cast<unsigned long long>(r.presentAvgUs),
        static_cast<unsigned long long>(r.workP95Us),
        static_cast<unsigned long long>(r.workMaxUs),
        r.over30,
        r.fps100 >= kTargetFps * 100u ? "yes" : "no"
    ) > 0;
    if (std::fclose(f) != 0 || !ok) {
        log_printf("SD write failed");
        return false;
    }
    return true;
}

bool loadAudioPackets(std::vector<uint8_t>& out) {
    FILE* f = std::fopen("romfs:/audio.bin", "rb");
    if (!f) {
        log_printf("Cannot open romfs:/audio.bin");
        return false;
    }
    out.resize(kAudioPackets * kAudioPacketBytes);
    size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) {
        log_printf("Short read on romfs:/audio.bin (%zu/%zu)", got, out.size());
        return false;
    }
    return true;
}

bool runOpusOnly(const char* model, bool isNew3ds, const std::vector<uint8_t>& audioData) {
    int err = 0;
    OpusDecoder* opus = opus_decoder_create(kAudioRate, 1, &err);
    if (!opus || err != OPUS_OK) {
        log_printf("Opus decoder init failed (%d)", err);
        return false;
    }
    std::vector<u64> costs(kAudioPackets);
    int16_t pcm[kAudioSamples];
    u64 start = svcGetSystemTick();
    for (int i = 0; i < kAudioPackets; ++i) {
        u64 t0 = svcGetSystemTick();
        int n = opus_decode(opus, audioData.data() + i * kAudioPacketBytes, kAudioPacketBytes,
                            pcm, kAudioSamples, 0);
        costs[i] = svcGetSystemTick() - t0;
        if (n != kAudioSamples) {
            opus_decoder_destroy(opus);
            log_printf("Opus decode error on pkt %d (%d)", i, n);
            return false;
        }
    }
    u64 elapsed = svcGetSystemTick() - start;
    opus_decoder_destroy(opus);

    std::sort(costs.begin(), costs.end());
    RunResult r{};
    r.wallUs = ticksToUs(elapsed);
    r.srtpOpusAvgUs = r.wallUs / kAudioPackets;
    r.workP95Us = ticksToUs(costs[kAudioPackets * 95 / 100 - 1]);
    r.workMaxUs = ticksToUs(costs.back());
    r.fps100 = static_cast<unsigned>((10000000ULL * 100ULL) / std::max<u64>(1, r.wallUs)); // % realtime speedup*100

    std::printf("Opus 24k mono: %llu us/20ms (%.1f%% CPU)\n",
                static_cast<unsigned long long>(r.srtpOpusAvgUs),
                static_cast<double>(r.wallUs) / 100000.0);
    return appendCsv(model, isNew3ds, "opus_only", 0, 0, kAudioPackets, r);
}

bool runVideoPass(const char* model, bool isNew3ds, VideoOut& vo, int width, int height,
                  bool useY2r) {
    char path[48];
    std::snprintf(path, sizeof(path), "romfs:/%dx%d.bin", width, height);
    if (!replay_open(path, width, height)) return false;

    const char* mode = useY2r ? "video_y2r" : "video_cpu";
    std::printf("%3dx%3d ", width, height);
    std::fflush(stdout);

    u64 decodeTicks = 0, rgbTicks = 0, presentTicks = 0;
    std::vector<u64> workTicks(FRAME_COUNT);
    int over30 = 0;
    const u64 budget30 = SYSCLOCK_ARM11 / kTargetFps;
    VdecPicture pic{};

    gspWaitForVBlank();
    u64 start = svcGetSystemTick();
    for (int i = 0; i < FRAME_COUNT; ++i) {
        u64 t0 = svcGetSystemTick();
        if (!replay_next(&pic)) {
            replay_close();
            return false;
        }
        u64 t1 = svcGetSystemTick();
        bool convOk = useY2r ? vo.convertY2r(pic) : vo.convertCpu(pic);
        if (!convOk) {
            replay_close();
            return false;
        }
        u64 t2 = svcGetSystemTick();
        vo.present(width, height);
        u64 t3 = svcGetSystemTick();

        decodeTicks += (t1 - t0);
        rgbTicks += (t2 - t1);
        presentTicks += (t3 - t2);
        workTicks[i] = t2 - t0;
        if (workTicks[i] > budget30) ++over30;
    }
    u64 elapsed = svcGetSystemTick() - start;
    bool verified = replay_verify(&pic);
    replay_close();
    if (!verified) return false;

    std::sort(workTicks.begin(), workTicks.end());
    RunResult r{};
    r.wallUs = ticksToUs(elapsed);
    r.fps100 = static_cast<unsigned>((static_cast<u64>(FRAME_COUNT) * SYSCLOCK_ARM11 * 100ULL) /
                                     std::max<u64>(1, elapsed));
    r.decodeAvgUs = ticksToUs(decodeTicks) / FRAME_COUNT;
    r.rgbAvgUs = ticksToUs(rgbTicks) / FRAME_COUNT;
    r.presentAvgUs = ticksToUs(presentTicks) / FRAME_COUNT;
    r.workP95Us = ticksToUs(workTicks[FRAME_COUNT * 95 / 100 - 1]);
    r.workMaxUs = ticksToUs(workTicks.back());
    r.over30 = over30;

    std::printf("%u.%02uf d%llu.%llu r%llu.%llums\n",
                r.fps100 / 100, r.fps100 % 100,
                static_cast<unsigned long long>(r.decodeAvgUs / 1000),
                static_cast<unsigned long long>((r.decodeAvgUs % 1000) / 100),
                static_cast<unsigned long long>(r.rgbAvgUs / 1000),
                static_cast<unsigned long long>((r.rgbAvgUs % 1000) / 100));
    return appendCsv(model, isNew3ds, mode, width, height, FRAME_COUNT, r);
}

bool runStreamPass(const char* model, bool isNew3ds, VideoOut& vo, int width, int height,
                   const std::vector<uint8_t>& audioData, bool useCore1) {
    char path[48];
    std::snprintf(path, sizeof(path), "romfs:/%dx%d.bin", width, height);
    if (!replay_open(path, width, height)) return false;

    ReplayAu aus[FRAME_COUNT]{};
    StreamWorkload work;
    if (!replay_index_aus(aus, FRAME_COUNT, &work.expectedChecksum) ||
        !work.build(aus, audioData.data())) {
        replay_close();
        return false;
    }

    const char* mode = useCore1 ? "stream_c1" : "stream_c0";
    std::printf("%3dx%3d ", width, height);
    std::fflush(stdout);

    u64 decodeTicks = 0, rgbTicks = 0, srtpOpusTicks = 0, presentTicks = 0;
    std::vector<u64> workTicks(FRAME_COUNT);
    int over30 = 0;
    const u64 budget30 = SYSCLOCK_ARM11 / kTargetFps;
    VdecPicture pic{};

    if (useCore1) {
        Core1Pipeline pipe;
        if (!pipe.start(&work)) {
            replay_close();
            std::printf("SKIP (no Core1)\n");
            return true;
        }
        gspWaitForVBlank();
        u64 start = svcGetSystemTick();
        bool ok = true;
        for (int i = 0; i < FRAME_COUNT; ++i) {
            u64 t0 = svcGetSystemTick();
            LightSemaphore_Acquire(&pipe.fullSem, 1);
            auto& slot = pipe.slots[i % Core1Pipeline::kSlots];
            if (!slot.ok || pipe.failed.load()) {
                ok = false;
                break;
            }
            u64 tDec0 = svcGetSystemTick();
            if (!replay_decode_au(slot.au.data(), slot.auSize, &pic)) {
                ok = false;
                break;
            }
            u64 tDec1 = svcGetSystemTick();
            srtpOpusTicks += slot.workerTicks;
            LightSemaphore_Release(&pipe.emptySem, 1);

            if (!vo.convertY2r(pic)) {
                ok = false;
                break;
            }
            u64 tRgb1 = svcGetSystemTick();
            vo.present(width, height);
            u64 tPres1 = svcGetSystemTick();

            decodeTicks += (tDec1 - tDec0);
            rgbTicks += (tRgb1 - tDec1);
            presentTicks += (tPres1 - tRgb1);
            workTicks[i] = tRgb1 - t0;
            if (workTicks[i] > budget30) ++over30;
        }
        u64 elapsed = svcGetSystemTick() - start;
        if (!ok) {
            pipe.failed.store(true);
            LightSemaphore_Release(&pipe.emptySem, Core1Pipeline::kSlots);
        }
        pipe.join();
        bool verified = ok && replay_verify_expected(&pic, work.expectedChecksum);
        replay_close();
        if (!verified) {
            if (!gDiagnostic[0]) log_printf("Core1 stream pass failed");
            return false;
        }

        std::sort(workTicks.begin(), workTicks.end());
        RunResult r{};
        r.wallUs = ticksToUs(elapsed);
        r.fps100 = static_cast<unsigned>((static_cast<u64>(FRAME_COUNT) * SYSCLOCK_ARM11 * 100ULL) /
                                         std::max<u64>(1, elapsed));
        r.decodeAvgUs = ticksToUs(decodeTicks) / FRAME_COUNT;
        r.rgbAvgUs = ticksToUs(rgbTicks) / FRAME_COUNT;
        r.srtpOpusAvgUs = ticksToUs(srtpOpusTicks) / FRAME_COUNT;
        r.presentAvgUs = ticksToUs(presentTicks) / FRAME_COUNT;
        r.workP95Us = ticksToUs(workTicks[FRAME_COUNT * 95 / 100 - 1]);
        r.workMaxUs = ticksToUs(workTicks.back());
        r.over30 = over30;

        std::printf("%u.%02uf [c%ld] so%llu.%llums\n",
                    r.fps100 / 100, r.fps100 % 100,
                    static_cast<long>(pipe.ranOnCore.load()),
                    static_cast<unsigned long long>(r.srtpOpusAvgUs / 1000),
                    static_cast<unsigned long long>((r.srtpOpusAvgUs % 1000) / 100));
        return appendCsv(model, isNew3ds, mode, width, height, FRAME_COUNT, r);
    }

    // Core 0 sequential pass: SRTP + Opus + PVAVC + Y2R + present
    romm3ds::webrtc::SrtpContext dec;
    if (!dec.init(work.masterKey, work.masterSalt)) {
        replay_close();
        log_printf("SRTP dec init failed");
        return false;
    }
    int err = 0;
    OpusDecoder* opus = opus_decoder_create(kAudioRate, 1, &err);
    if (!opus || err != OPUS_OK) {
        replay_close();
        log_printf("Opus init failed");
        return false;
    }

    std::vector<uint8_t> auBuf;
    int16_t pcm[kAudioSamples];
    gspWaitForVBlank();
    u64 start = svcGetSystemTick();
    for (int i = 0; i < FRAME_COUNT; ++i) {
        const auto& f = work.frames[i];
        u64 t0 = svcGetSystemTick();

        auBuf.resize(f.auSize + 64);
        size_t outPos = 0;
        for (uint32_t k = 0; k < f.videoPktCount; ++k) {
            auto& pkt = work.videoSrtp[f.videoFirstPkt + k];
            romm3ds::webrtc::RtpHeaderInfo info{};
            if (!dec.unprotectRtp(pkt.data(), pkt.size(), info) ||
                outPos + info.payloadLen > f.auSize) {
                opus_decoder_destroy(opus);
                replay_close();
                log_printf("SRTP video decrypt failed at frame %d", i);
                return false;
            }
            std::memcpy(auBuf.data() + outPos, pkt.data() + info.headerLen, info.payloadLen);
            outPos += info.payloadLen;
        }
        std::memset(auBuf.data() + outPos, 0, 64);

        for (uint32_t k = 0; k < f.audioPktCount; ++k) {
            auto& pkt = work.audioSrtp[f.audioFirstPkt + k];
            romm3ds::webrtc::RtpHeaderInfo info{};
            if (!dec.unprotectRtp(pkt.data(), pkt.size(), info) ||
                opus_decode(opus, pkt.data() + info.headerLen,
                            static_cast<opus_int32>(info.payloadLen),
                            pcm, kAudioSamples, 0) != kAudioSamples) {
                opus_decoder_destroy(opus);
                replay_close();
                log_printf("SRTP/Opus audio failed at frame %d", i);
                return false;
            }
        }
        u64 t1 = svcGetSystemTick();

        if (!replay_decode_au(auBuf.data(), outPos, &pic)) {
            opus_decoder_destroy(opus);
            replay_close();
            return false;
        }
        u64 t2 = svcGetSystemTick();
        if (!vo.convertY2r(pic)) {
            opus_decoder_destroy(opus);
            replay_close();
            return false;
        }
        u64 t3 = svcGetSystemTick();
        vo.present(width, height);
        u64 t4 = svcGetSystemTick();

        srtpOpusTicks += (t1 - t0);
        decodeTicks += (t2 - t1);
        rgbTicks += (t3 - t2);
        presentTicks += (t4 - t3);
        workTicks[i] = t3 - t0;
        if (workTicks[i] > budget30) ++over30;
    }
    u64 elapsed = svcGetSystemTick() - start;
    opus_decoder_destroy(opus);
    bool verified = replay_verify_expected(&pic, work.expectedChecksum);
    replay_close();
    if (!verified) return false;

    std::sort(workTicks.begin(), workTicks.end());
    RunResult r{};
    r.wallUs = ticksToUs(elapsed);
    r.fps100 = static_cast<unsigned>((static_cast<u64>(FRAME_COUNT) * SYSCLOCK_ARM11 * 100ULL) /
                                     std::max<u64>(1, elapsed));
    r.decodeAvgUs = ticksToUs(decodeTicks) / FRAME_COUNT;
    r.rgbAvgUs = ticksToUs(rgbTicks) / FRAME_COUNT;
    r.srtpOpusAvgUs = ticksToUs(srtpOpusTicks) / FRAME_COUNT;
    r.presentAvgUs = ticksToUs(presentTicks) / FRAME_COUNT;
    r.workP95Us = ticksToUs(workTicks[FRAME_COUNT * 95 / 100 - 1]);
    r.workMaxUs = ticksToUs(workTicks.back());
    r.over30 = over30;

    std::printf("%u.%02uf d%llu.%llu so%llu.%llums\n",
                r.fps100 / 100, r.fps100 % 100,
                static_cast<unsigned long long>(r.decodeAvgUs / 1000),
                static_cast<unsigned long long>((r.decodeAvgUs % 1000) / 100),
                static_cast<unsigned long long>(r.srtpOpusAvgUs / 1000),
                static_cast<unsigned long long>((r.srtpOpusAvgUs % 1000) / 100));
    return appendCsv(model, isNew3ds, mode, width, height, FRAME_COUNT, r);
}

bool checkCancel() {
    hidScanInput();
    return (hidKeysDown() & KEY_B) != 0;
}

} // namespace

extern "C" void log_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(gDiagnostic, sizeof(gDiagnostic), fmt, args);
    va_end(args);
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    gfxInitDefault();
    consoleInit(GFX_BOTTOM, nullptr);

    std::puts("RomMulus | Old 3DS AVC Bench");
    std::puts("----------------------------");

    bool isNew3ds = false;
    APT_CheckNew3DS(&isNew3ds);
    u8 modelCode = 0xFF;
    if (R_SUCCEEDED(cfguInit())) {
        CFGU_GetSystemModel(&modelCode);
        cfguExit();
    }
    const char* model = modelName(modelCode);

    // Request 30% of Core 1 (works on Old 3DS/2DS with MaxCpu 0x9E)
    Result core1Rc = APT_SetAppCpuTimeLimit(30);
    bool core1Enabled = R_SUCCEEDED(core1Rc);

    std::printf("Model: %s (268MHz, N3DS=%d)\n", model, isNew3ds ? 1 : 0);
    std::printf("Core1 30%%: %s\n", core1Enabled ? "OK" : "UNAVAILABLE");

    if (R_FAILED(romfsInit())) {
        std::puts("FAILED: romfsInit() failed.");
        goto done;
    }

    {
        VideoOut vo;
        if (!vo.init()) {
            std::printf("FAILED: %s\n", gDiagnostic);
            romfsExit();
            goto done;
        }
        std::printf("Y2R HW: %s | B=cancel\n\n", vo.y2rReady ? "OK" : "UNAVAILABLE");

        std::vector<uint8_t> audioData;
        if (!loadAudioPackets(audioData)) {
            std::printf("FAILED: %s\n", gDiagnostic);
            vo.shutdown();
            romfsExit();
            goto done;
        }

        bool ok = runOpusOnly(model, isNew3ds, audioData);

        if (ok && vo.y2rReady) {
            std::puts("\n[Pass 1] Video + Y2R HW:");
            for (const auto& c : kClips) {
                if (checkCancel()) { std::puts("Cancelled."); break; }
                if (!runVideoPass(model, isNew3ds, vo, c.width, c.height, true)) {
                    ok = false;
                    break;
                }
            }
        }

        if (ok) {
            std::puts("\n[Pass 2] Video + CPU RGB:");
            for (const auto& c : kClips) {
                if (!c.runCpuRgb) continue;
                if (checkCancel()) { std::puts("Cancelled."); break; }
                if (!runVideoPass(model, isNew3ds, vo, c.width, c.height, false)) {
                    ok = false;
                    break;
                }
            }
        }

        if (ok && vo.y2rReady) {
            std::puts("\n[Pass 3] Full (SRTP+Opus) C0:");
            for (const auto& c : kClips) {
                if (!c.runStream) continue;
                if (checkCancel()) { std::puts("Cancelled."); break; }
                if (!runStreamPass(model, isNew3ds, vo, c.width, c.height, audioData, false)) {
                    ok = false;
                    break;
                }
            }
        }

        if (ok && vo.y2rReady && core1Enabled) {
            std::puts("\n[Pass 4] Full (SRTP+Opus) C1:");
            for (const auto& c : kClips) {
                if (!c.runStream) continue;
                if (checkCancel()) { std::puts("Cancelled."); break; }
                if (!runStreamPass(model, isNew3ds, vo, c.width, c.height, audioData, true)) {
                    ok = false;
                    break;
                }
            }
        }

        vo.shutdown();
        romfsExit();

        if (!ok) {
            std::printf("\nFAILED: %s\n", gDiagnostic);
        } else {
            std::printf("\nDone! Saved:\n%s\n", kResultsPath);
        }
    }

done:
    std::puts("\nPress START to exit.");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gspWaitForVBlank();
    }
    gfxExit();
    return 0;
}
