#include "emu_session_psp.hpp"
#include "static_cores.hpp"
#include "../platform/platform_psp.hpp"
#include "../stream/psp_sync.hpp"
#include "../ui/controls_menu.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <malloc.h>
#include <memory>
#include <vector>

#ifdef __PSP__
#include <pspaudio.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspkernel.h>
#endif

namespace rommpsp {
bool isCoreSessionRunning();

namespace {

constexpr int kEmuTexW = 512;
constexpr int kEmuTexH = 512;
constexpr int kAudioSamplesPerChunk = 512;
constexpr uint32_t kRingFrames = 8192; // Must be power of 2 (~185 ms buffer @ 44.1 kHz)
constexpr uint32_t kRingMask = kRingFrames - 1;

struct EmuState {
    const CoreApiVTable* core = nullptr;
    std::string systemDir;
    std::string saveDir;
    unsigned pixelFormat = RETRO_PIXEL_FORMAT_0RGB1555;
    uint32_t audioStep16 = 65536; // 16.16 fixed-point (srcRate / 44100) — zero software double FP!
    uint32_t resamplePos16 = 0;
    float aspectRatio = 4.0f / 3.0f;

    // 512x512 16-bit BGR565 (GU_PSM_5650) aligned texture buffer
    uint16_t* videoTex = nullptr;
    int frameW = 256;
    int frameH = 224;
    bool hasFrame = false;

    // Input snapshot
    uint16_t buttons = 0;

    // Audio ring buffer (stereo int16 pairs @ 44100 Hz)
    int16_t audioRing[kRingFrames * 2] = {};
    std::atomic<uint32_t> ringRead{0};
    std::atomic<uint32_t> ringWrite{0};
    std::atomic<bool> audioStop{false};
    std::atomic<bool> audioMuted{false};
    int audioChannel = -1;
    int audioThreadId = -1;
    retro_audio_buffer_status_callback_t audioBufStatusCb = nullptr;
    bool skipCurrentVideo = false;
    bool coreSkippedVideo = false;
};

static EmuState* gEmu = nullptr;

inline uint16_t rgb565ToPspBgr565(uint16_t p) {
    uint16_t r = (p >> 11) & 0x1Fu;
    uint16_t g = (p >> 5) & 0x3Fu;
    uint16_t b = p & 0x1Fu;
    return static_cast<uint16_t>((b << 11) | (g << 5) | r);
}

inline uint16_t rgb1555ToPspBgr565(uint16_t p) {
    uint16_t r = (p >> 10) & 0x1Fu;
    uint16_t g = ((p >> 5) & 0x1Fu) << 1;
    uint16_t b = p & 0x1Fu;
    return static_cast<uint16_t>((b << 11) | (g << 5) | r);
}

inline uint16_t xrgb8888ToPspBgr565(uint32_t p) {
    uint16_t r = static_cast<uint16_t>((p >> 19) & 0x1Fu);
    uint16_t g = static_cast<uint16_t>((p >> 10) & 0x3Fu);
    uint16_t b = static_cast<uint16_t>((p >> 3) & 0x1Fu);
    return static_cast<uint16_t>((b << 11) | (g << 5) | r);
}

void pushResampledAudio(const int16_t* data, size_t frames) {
    if (!gEmu || !data || frames == 0 || gEmu->audioMuted.load(std::memory_order_relaxed)) return;

    const uint32_t step16 = gEmu->audioStep16;
    uint32_t w = gEmu->ringWrite.load(std::memory_order_relaxed);
    const uint32_t r = gEmu->ringRead.load(std::memory_order_acquire);

    // Fast path: 1:1 when core is already ~44.1 kHz
    if (step16 >= 64500u && step16 <= 66600u) {
        for (size_t i = 0; i < frames; ++i) {
            if (((w + 1u) & kRingMask) == (r & kRingMask)) break;
            uint32_t idx = (w & kRingMask) * 2u;
            gEmu->audioRing[idx + 0] = data[i * 2 + 0];
            gEmu->audioRing[idx + 1] = data[i * 2 + 1];
            ++w;
        }
        gEmu->ringWrite.store(w, std::memory_order_release);
        return;
    }

    const uint32_t limit16 = static_cast<uint32_t>(frames) << 16;
    uint32_t pos16 = gEmu->resamplePos16;
    while (pos16 < limit16) {
        if (((w + 1u) & kRingMask) == (r & kRingMask)) break;
        size_t i0 = pos16 >> 16;
        size_t i1 = (i0 + 1 < frames) ? (i0 + 1) : i0;
        int32_t frac = static_cast<int32_t>((pos16 >> 8) & 0xFFu); // 8-bit linear blend
        int32_t l0 = data[i0 * 2 + 0], r0 = data[i0 * 2 + 1];
        int32_t l1 = data[i1 * 2 + 0], r1 = data[i1 * 2 + 1];
        uint32_t idx = (w & kRingMask) * 2u;
        gEmu->audioRing[idx + 0] = static_cast<int16_t>(l0 + (((l1 - l0) * frac) >> 8));
        gEmu->audioRing[idx + 1] = static_cast<int16_t>(r0 + (((r1 - r0) * frac) >> 8));
        ++w;
        pos16 += step16;
    }
    gEmu->resamplePos16 = (pos16 >= limit16) ? (pos16 - limit16) : 0;
    gEmu->ringWrite.store(w, std::memory_order_release);
}

#ifdef __PSP__
int audioThreadEntry(SceSize /*args*/, void* /*argp*/) {
    // CRITICAL: Double-buffer! sceAudioOutputBlocking returns while hardware DMA is still
    // reading the previous buffer, so writing to a single buffer causes buzzing/distortion.
    static int16_t __attribute__((aligned(64))) outBuf[2][kAudioSamplesPerChunk * 2];
    int bufIdx = 0;
    int16_t lastL = 0, lastR = 0;

    while (gEmu && !gEmu->audioStop.load(std::memory_order_relaxed)) {
        int16_t* dst = outBuf[bufIdx];
        bufIdx ^= 1;

        uint32_t r = gEmu->ringRead.load(std::memory_order_relaxed);
        uint32_t w = gEmu->ringWrite.load(std::memory_order_acquire);
        uint32_t avail = w - r;
        bool muted = gEmu->audioMuted.load(std::memory_order_relaxed);

        if (muted || avail < kAudioSamplesPerChunk) {
            // Smooth decay to zero on underrun/mute (no hard buzz/click)
            for (int i = 0; i < kAudioSamplesPerChunk; ++i) {
                lastL = static_cast<int16_t>((static_cast<int32_t>(lastL) * 3) >> 2);
                lastR = static_cast<int16_t>((static_cast<int32_t>(lastR) * 3) >> 2);
                dst[i * 2 + 0] = lastL;
                dst[i * 2 + 1] = lastR;
            }
            if (muted) gEmu->ringRead.store(w, std::memory_order_release);
        } else {
            // If ring grew very deep (> 4096 frames), skip gently to keep audio latency tight
            if (avail > 4096u) {
                r = w - 2048u;
            }
            for (uint32_t i = 0; i < kAudioSamplesPerChunk; ++i) {
                uint32_t idx = ((r + i) & kRingMask) * 2u;
                lastL = gEmu->audioRing[idx + 0];
                lastR = gEmu->audioRing[idx + 1];
                dst[i * 2 + 0] = lastL;
                dst[i * 2 + 1] = lastR;
            }
            gEmu->ringRead.store(r + kAudioSamplesPerChunk, std::memory_order_release);
        }

        if (gEmu->audioChannel >= 0) {
            sceAudioOutputBlocking(gEmu->audioChannel, PSP_AUDIO_VOLUME_MAX, dst);
        } else {
            sceKernelDelayThread(10 * 1000);
        }
    }
    return 0;
}
#endif

// Libretro callbacks
bool lrEnvironment(unsigned cmd, void* data) {
    if (!gEmu) return false;
    switch (cmd) {
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
            if (!data) return false;
            unsigned fmt = *static_cast<unsigned*>(data);
            if (fmt == RETRO_PIXEL_FORMAT_RGB565 ||
                fmt == RETRO_PIXEL_FORMAT_0RGB1555 ||
                fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
                gEmu->pixelFormat = fmt;
                return true;
            }
            return false;
        }
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: {
            if (!data) return false;
            *static_cast<const char**>(data) = gEmu->systemDir.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
            if (!data) return false;
            *static_cast<const char**>(data) = gEmu->saveDir.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_CAN_DUPE: {
            if (!data) return false;
            *static_cast<bool*>(data) = true;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: {
            if (!data) return false;
            *static_cast<bool*>(data) = false;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            if (!data) return false;
            auto* var = static_cast<struct retro_variable*>(data);
            var->value = nullptr;
            if (!var->key) return false;
            if (std::strcmp(var->key, "gambatte_audio_resampler") == 0) {
                var->value = "cc"; // PSP VFPU cosine resampler
                return true;
            }
            if (std::strcmp(var->key, "gambatte_gbc_color_correction") == 0) {
                var->value = "disabled"; // Fast & vibrant on PSP LCD
                return true;
            }
            if (std::strcmp(var->key, "snes9x_2005_frameskip") == 0) {
                var->value = "manual"; // Uses our audio buffer status callback for 100% speed!
                return true;
            }
            if (std::strcmp(var->key, "snes9x_2005_frameskip_threshold") == 0) {
                var->value = "35";
                return true;
            }
            if (std::strcmp(var->key, "pce_fast_frameskip") == 0) {
                var->value = "manual";
                return true;
            }
            if (std::strcmp(var->key, "pce_fast_frameskip_threshold") == 0) {
                var->value = "35";
                return true;
            }
            return false;
        }
        case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE: {
            if (!data) return false;
            // bit 0 = video, bit 1 = audio. When skipping a frame, tell snes9x2005 to skip its software PPU!
            *static_cast<int*>(data) = gEmu->skipCurrentVideo ? 2 : 3;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: {
            if (!data) {
                gEmu->audioBufStatusCb = nullptr;
                return true;
            }
            const auto* cb = static_cast<const struct retro_audio_buffer_status_callback*>(data);
            gEmu->audioBufStatusCb = cb->callback;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
            return false;
        case RETRO_ENVIRONMENT_SET_VARIABLES:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
        case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
        case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
        case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
            return true;
        case RETRO_ENVIRONMENT_SET_GEOMETRY: {
            if (!data) return false;
            const auto* geom = static_cast<const struct retro_game_geometry*>(data);
            if (geom->aspect_ratio > 0.1f) gEmu->aspectRatio = geom->aspect_ratio;
            else if (geom->base_width > 0 && geom->base_height > 0) {
                gEmu->aspectRatio = static_cast<float>(geom->base_width) / static_cast<float>(geom->base_height);
            }
            return true;
        }
        default:
            return false;
    }
}

void lrVideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (!gEmu || !gEmu->videoTex || width == 0 || height == 0) return;
    if (!data) {
        gEmu->coreSkippedVideo = true;
        return;
    }
    if (gEmu->skipCurrentVideo) {
        gEmu->coreSkippedVideo = true;
        return;
    }
    int w = std::min<int>(static_cast<int>(width), kEmuTexW);
    int h = std::min<int>(static_cast<int>(height), kEmuTexH);
    gEmu->frameW = w;
    gEmu->frameH = h;

    const auto* srcBytes = static_cast<const uint8_t*>(data);
    if (gEmu->pixelFormat == RETRO_PIXEL_FORMAT_RGB565) {
        const int pairs = w >> 1;
        for (int y = 0; y < h; ++y) {
            const auto* row = reinterpret_cast<const uint16_t*>(srcBytes + y * pitch);
            uint16_t* dst = gEmu->videoTex + y * kEmuTexW;
            const auto* row32 = reinterpret_cast<const uint32_t*>(row);
            auto* dst32 = reinterpret_cast<uint32_t*>(dst);
            for (int x = 0; x < pairs; ++x) {
                uint32_t p = row32[x];
                dst32[x] = ((p & 0x001F001Fu) << 11) | (p & 0x07E007E0u) | ((p & 0xF800F800u) >> 11);
            }
            if (w & 1) dst[w - 1] = rgb565ToPspBgr565(row[w - 1]);
        }
    } else if (gEmu->pixelFormat == RETRO_PIXEL_FORMAT_XRGB8888) {
        for (int y = 0; y < h; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(srcBytes + y * pitch);
            uint16_t* dst = gEmu->videoTex + y * kEmuTexW;
            for (int x = 0; x < w; ++x) dst[x] = xrgb8888ToPspBgr565(row[x]);
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const auto* row = reinterpret_cast<const uint16_t*>(srcBytes + y * pitch);
            uint16_t* dst = gEmu->videoTex + y * kEmuTexW;
            for (int x = 0; x < w; ++x) dst[x] = rgb1555ToPspBgr565(row[x]);
        }
    }
    gEmu->hasFrame = true;
}

void lrAudioSample(int16_t left, int16_t right) {
    int16_t pair[2] = {left, right};
    pushResampledAudio(pair, 1);
}

size_t lrAudioSampleBatch(const int16_t* data, size_t frames) {
    pushResampledAudio(data, frames);
    return frames;
}

void lrInputPoll(void) {}

int16_t lrInputState(unsigned port, unsigned device, unsigned /*index*/, unsigned id) {
    if (!gEmu || port != 0 || device != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return static_cast<int16_t>(gEmu->buttons);
    return id < 16 && (gEmu->buttons & (1u << id));
}

void drawEmuFrameGu(const EmuState& st, int scaleMode, bool smooth) {
#ifdef __PSP__
    if (!st.hasFrame || !st.videoTex || st.frameW <= 0 || st.frameH <= 0) return;

    // Flush ONLY the rendered rows of videoTex to RAM for GU DMA
    sceKernelDcacheWritebackRange(st.videoTex, static_cast<size_t>(st.frameH * kEmuTexW) * sizeof(uint16_t));

    int dstW = kScreenW;
    int dstH = kScreenH;
    if (scaleMode == 0) {
        // Fit Aspect
        float ar = st.aspectRatio > 0.1f ? st.aspectRatio : (static_cast<float>(st.frameW) / static_cast<float>(st.frameH));
        dstH = kScreenH;
        dstW = std::min(kScreenW, std::max(1, static_cast<int>(static_cast<float>(kScreenH) * ar + 0.5f)));
    } else if (scaleMode == 2) {
        // Integer scale
        int mult = std::max(1, std::min(kScreenW / st.frameW, kScreenH / st.frameH));
        dstW = st.frameW * mult;
        dstH = st.frameH * mult;
    }
    int dstX = (kScreenW - dstW) / 2;
    int dstY = (kScreenH - dstH) / 2;

    // CRITICAL: Disable GU_BLEND while blitting opaque GU_PSM_5650 game texture!
    // (Otherwise GU blends against vertex alpha=0 -> solid black screen!)
    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_5650, 0, 0, 0);
    sceGuTexImage(0, kEmuTexW, kEmuTexH, kEmuTexW, st.videoTex);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuTexFilter(smooth ? GU_LINEAR : GU_NEAREST, smooth ? GU_LINEAR : GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);

    // Draw in 32px vertical strips so every strip stays 100% hot inside PSP's 8 KB GU texture cache!
    struct EmuVtx { float u, v; uint32_t color; float x, y, z; };
    constexpr int kStripSrcW = 32;
    int numStrips = (st.frameW + kStripSrcW - 1) / kStripSrcW;
    auto* v = static_cast<EmuVtx*>(sceGuGetMemory(static_cast<size_t>(numStrips * 2) * sizeof(EmuVtx)));
    float scaleX = static_cast<float>(dstW) / static_cast<float>(st.frameW);
    for (int s = 0; s < numStrips; ++s) {
        int u0 = s * kStripSrcW;
        int u1 = std::min(st.frameW, u0 + kStripSrcW);
        float x0 = static_cast<float>(dstX) + static_cast<float>(u0) * scaleX;
        float x1 = static_cast<float>(dstX) + static_cast<float>(u1) * scaleX;
        v[s * 2 + 0] = {static_cast<float>(u0), 0.0f, 0xFFFFFFFFu, x0, static_cast<float>(dstY), 0.0f};
        v[s * 2 + 1] = {static_cast<float>(u1), static_cast<float>(st.frameH), 0xFFFFFFFFu, x1, static_cast<float>(dstY + dstH), 0.0f};
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, numStrips * 2, nullptr, v);
    sceGuEnable(GU_BLEND);
#else
    (void)st; (void)scaleMode; (void)smooth;
#endif
}

bool flushSramToDisk(const CoreApiVTable* core, const std::string& savePath, std::string& lastHash) {
    if (!core || savePath.empty()) return false;
    void* ptr = core->retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t sz = core->retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!ptr || sz == 0 || sz > 1024u * 1024u) return false;

    std::string md5 = Md5Hasher::hashHex(static_cast<const uint8_t*>(ptr), sz);
    if (md5 == lastHash) return false;
    if (StorageManager::writeFileAtomic(savePath, static_cast<const uint8_t*>(ptr), sz)) {
        lastHash = md5;
        return true;
    }
    return false;
}

std::string parentDirOf(const std::string& path) {
    size_t pos = path.rfind('/');
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
}

std::string statePathForSlot(const std::string& romPath, int slot) {
    size_t dot = romPath.rfind('.');
    std::string base = (dot == std::string::npos) ? romPath : romPath.substr(0, dot);
    return base + ".state" + std::to_string(slot);
}

} // namespace

EmuSessionResult EmuSessionPSP::run(
    GuGraphics& gfx,
    const RommPalette& pal,
    const std::string& romTitle,
    const std::string& romPath,
    const std::string& savePath,
    const std::string& systemDir
) {
    EmuSessionResult res;
    const CoreApiVTable* core = getLinkedCoreApi();
    if (!core) {
        res.errorMessage = "No libretro core linked";
        return res;
    }

    std::vector<uint8_t> romBytes;
    if (!StorageManager::readFileBytes(romPath, romBytes) || romBytes.empty()) {
        res.errorMessage = "Failed reading ROM file";
        return res;
    }

    auto st = std::make_unique<EmuState>();
    st->core = core;
    st->systemDir = systemDir;
    st->saveDir = parentDirOf(romPath);
    StorageManager::mkdirRecursive(st->systemDir);
    StorageManager::mkdirRecursive(st->saveDir);

#ifdef __PSP__
    st->videoTex = static_cast<uint16_t*>(memalign(64, static_cast<size_t>(kEmuTexW * kEmuTexH) * sizeof(uint16_t)));
#else
    st->videoTex = static_cast<uint16_t*>(std::malloc(static_cast<size_t>(kEmuTexW * kEmuTexH) * sizeof(uint16_t)));
#endif
    if (!st->videoTex) {
        res.errorMessage = "Out of PSP RAM for video framebuffer";
        return res;
    }
    std::memset(st->videoTex, 0, static_cast<size_t>(kEmuTexW * kEmuTexH) * sizeof(uint16_t));

    gEmu = st.get();

    core->retro_set_environment(lrEnvironment);
    core->retro_set_video_refresh(lrVideoRefresh);
    core->retro_set_audio_sample(lrAudioSample);
    core->retro_set_audio_sample_batch(lrAudioSampleBatch);
    core->retro_set_input_poll(lrInputPoll);
    core->retro_set_input_state(lrInputState);
    core->retro_init();

    struct retro_system_info sysInfo{};
    core->retro_get_system_info(&sysInfo);

    struct retro_game_info gameInfo{};
    gameInfo.path = romPath.c_str();
    gameInfo.data = sysInfo.need_fullpath ? nullptr : romBytes.data();
    gameInfo.size = sysInfo.need_fullpath ? 0 : romBytes.size();
    gameInfo.meta = nullptr;

    if (!core->retro_load_game(&gameInfo)) {
        core->retro_deinit();
        std::free(st->videoTex);
        gEmu = nullptr;
        res.errorMessage = "Core failed to load ROM";
        return res;
    }

    // Free our temporary ROM copy once the core has copied it internally (saves RAM on 32 MB PSP-1000!)
    if (!sysInfo.need_fullpath) {
        std::vector<uint8_t>().swap(romBytes);
    }

    struct retro_system_av_info avInfo{};
    core->retro_get_system_av_info(&avInfo);
    if (avInfo.timing.sample_rate > 8000.0 && avInfo.timing.sample_rate < 250000.0) {
        st->audioStep16 = static_cast<uint32_t>((avInfo.timing.sample_rate * 65536.0) / 44100.0 + 0.5);
    } else {
        st->audioStep16 = 65536u;
    }
    if (avInfo.geometry.aspect_ratio > 0.1f) st->aspectRatio = avInfo.geometry.aspect_ratio;
    else if (avInfo.geometry.base_width > 0 && avInfo.geometry.base_height > 0) {
        st->aspectRatio = static_cast<float>(avInfo.geometry.base_width) / static_cast<float>(avInfo.geometry.base_height);
    }

    // Load synced SRAM (.srm) into core memory!
    std::string initialSramMd5;
    if (!savePath.empty()) {
        void* sramPtr = core->retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
        size_t sramSz = core->retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        if (sramPtr && sramSz > 0) {
            std::vector<uint8_t> existing;
            if (StorageManager::readFileBytes(savePath, existing) && !existing.empty()) {
                size_t copyLen = std::min(existing.size(), sramSz);
                std::memcpy(sramPtr, existing.data(), copyLen);
            }
            initialSramMd5 = Md5Hasher::hashHex(static_cast<const uint8_t*>(sramPtr), sramSz);
        }
    }
    std::string lastFlushedMd5 = initialSramMd5;

#ifdef __PSP__
    // Start dedicated PSP hardware stereo audio thread
    st->audioChannel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, kAudioSamplesPerChunk, PSP_AUDIO_FORMAT_STEREO);
    st->audioThreadId = sceKernelCreateThread("RomMulusAudio", audioThreadEntry, 0x12, 0x4000, 0, nullptr);
    if (st->audioThreadId >= 0) {
        sceKernelStartThread(st->audioThreadId, 0, nullptr);
    }
#endif

    res.ran = true;
    std::time_t startEpoch = std::time(nullptr);
    bool quitRequested = false;
    bool paused = false;
    int pauseSel = 0;
    int stateSlot = 0;
    // The standalone core receives the app's bios directory, alongside data on ms0: or ef0:.
    const auto dataDir = parentDirOf(systemDir) + "/data";
    const auto videoPath = dataDir + "/local_video.json";
    LocalVideoSettings video;
    const bool videoLoaded = video.load(videoPath);
    ControlsMenu controls;
    controls.load(dataDir, core->coreId);
    PadMapper mapper;
    int skipStreak = 0;
    uint32_t nextFrameTargetUs = 0;
    constexpr uint32_t kFramePeriodUs = 16667u;
    std::string pauseBanner = videoLoaded ? "" : "Video settings unreadable - using defaults";
    int bannerFrames = videoLoaded ? 0 : 180;
    bool videoError = !videoLoaded;
    int autoFlushTicks = 0;
    uint32_t prevBtns = 0;
    int fpsFrames = 0;
    uint32_t fpsWindowStartUs = 0;
    uint32_t lastCoreUs = 0;
    char fpsText[32] = "";
#ifdef __PSP__
    fpsWindowStartUs = sceKernelGetSystemTimeLow();
    nextFrameTargetUs = fpsWindowStartUs + kFramePeriodUs;
#endif

    while (isCoreSessionRunning() && !quitRequested) {
        uint32_t btns = 0;
        int8_t ax = 0, ay = 0;
#ifdef __PSP__
        SceCtrlData pad{};
        // CRITICAL: Use non-blocking Peek (Read blocks for a full VBlank, halving FPS to 30!)
        sceCtrlPeekBufferPositive(&pad, 1);
        btns = pad.Buttons;
        ax = static_cast<int8_t>(static_cast<int>(pad.Lx) - 128);
        ay = static_cast<int8_t>(static_cast<int>(pad.Ly) - 128);
#endif
        uint32_t kDown = btns & ~prevBtns;
        prevBtns = btns;
        const auto input = padInput(btns, ax, ay);

        if (!paused) {
            // Pause hotkey: L + R + SELECT or L + R + START
            bool lrHeld = ((btns & (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER)) ==
                           (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER));
            if (lrHeld && (kDown & (PSP_CTRL_SELECT | PSP_CTRL_START))) {
                paused = true;
                pauseSel = 0;
                st->audioMuted.store(true, std::memory_order_relaxed);
                flushSramToDisk(core, savePath, lastFlushedMd5);
                continue;
            }

            st->buttons = mapper.sample(controls.layout(), input, pspNowMs()).retroButtons();

            // Inform cores like snes9x2005 / beetle_pce_fast of real audio ring occupancy so internal frameskip stays crackle-free!
            uint32_t ringAvail = st->ringWrite.load(std::memory_order_relaxed) -
                                 st->ringRead.load(std::memory_order_relaxed);
            if (st->audioBufStatusCb) {
                unsigned occ = static_cast<unsigned>(std::min<uint32_t>(100u, (ringAvail * 100u) / 2048u));
                st->audioBufStatusCb(true, occ, ringAvail < 700u);
            }

            // Monotonic clock-driven Auto Frame Skip: only skip when genuinely behind real-time!
            bool skipThisFrame = false;
            if (video.frameSkipMode == 0) {
#ifdef __PSP__
                uint32_t preUs = sceKernelGetSystemTimeLow();
                bool behindClock = static_cast<int32_t>(preUs - nextFrameTargetUs) > 0;
                if ((behindClock || ringAvail < 768u) && skipStreak < 2) {
                    skipThisFrame = true;
                    ++skipStreak;
                } else {
                    skipStreak = 0;
                }
#endif
            } else if (video.frameSkipMode == 2) {
                skipThisFrame = ((skipStreak++ % 2) == 1);
            } else if (video.frameSkipMode == 3) {
                skipThisFrame = ((skipStreak++ % 3) != 0);
            }
            st->skipCurrentVideo = skipThisFrame;
            st->coreSkippedVideo = false;

#ifdef __PSP__
            uint32_t t0 = sceKernelGetSystemTimeLow();
#endif
            core->retro_run();
#ifdef __PSP__
            uint32_t t1 = sceKernelGetSystemTimeLow();
            lastCoreUs = t1 - t0;
#endif

            if (++autoFlushTicks >= 600) {
                autoFlushTicks = 0;
                flushSramToDisk(core, savePath, lastFlushedMd5);
            }

            if (skipThisFrame || st->coreSkippedVideo) {
#ifdef __PSP__
                ++fpsFrames;
                uint32_t nowUs = sceKernelGetSystemTimeLow();
                int32_t slackUs = static_cast<int32_t>(nextFrameTargetUs - nowUs);
                if (slackUs > 500 && slackUs < 20000) {
                    sceKernelDelayThread(static_cast<SceUInt>(slackUs));
                    nowUs = sceKernelGetSystemTimeLow();
                }
                nextFrameTargetUs += kFramePeriodUs;
                if (static_cast<int32_t>(nowUs - nextFrameTargetUs) > 50000) {
                    nextFrameTargetUs = nowUs + kFramePeriodUs;
                }
#endif
                continue;
            }

            gfx.beginFrame(ColorRGBA(0, 0, 0, 255), false);
            drawEmuFrameGu(*st, video.scaleMode, video.smooth);
            if (video.showFps && fpsText[0] != '\0') {
                gfx.fillRect(4, 4, 124, 12, ColorRGBA(0, 0, 0, 160));
                gfx.drawText(8, 6, fpsText, ColorRGBA(180, 240, 180, 255), 1.0f);
            }
            gfx.flushAndSync();
            bool waitVblank = false;
#ifdef __PSP__
            ++fpsFrames;
            uint32_t nowUs = sceKernelGetSystemTimeLow();
            uint32_t guUs = nowUs - t1;
            int32_t slackUs = static_cast<int32_t>(nextFrameTargetUs - nowUs);
            // Wait for VBlank only when ahead of our 60 Hz clock; never burst faster than 60 Hz!
            if (slackUs > 1500) {
                waitVblank = true;
            } else if (slackUs > 300) {
                sceKernelDelayThread(static_cast<SceUInt>(slackUs));
            }
            nextFrameTargetUs += kFramePeriodUs;
            if (static_cast<int32_t>(nowUs - nextFrameTargetUs) > 50000) {
                nextFrameTargetUs = nowUs + kFramePeriodUs;
            }
            if (nowUs - fpsWindowStartUs >= 1000000u) {
                std::snprintf(fpsText, sizeof(fpsText), "%d FPS %u+%ums",
                              fpsFrames, static_cast<unsigned>(lastCoreUs / 1000u),
                              static_cast<unsigned>(guUs / 1000u));
                fpsFrames = 0;
                fpsWindowStartUs = nowUs;
            }
#endif
            gfx.swapBuffers(waitVblank);
        } else {
            // Pause Menu input
#ifdef __PSP__
            nextFrameTargetUs = sceKernelGetSystemTimeLow() + kFramePeriodUs;
#endif
            if (bannerFrames > 0) --bannerFrames;
            mapper.pause(input);
            if (controls.active()) {
                controls.update(kDown, input);
                if (!controls.active()) continue;
                gfx.beginFrame(pal.nightLo);
                controls.draw(gfx, pal);
                gfx.endFrame();
                continue;
            }
            constexpr int kMenuCount = 9;
            if (kDown & PSP_CTRL_CIRCLE) {
                paused = false;
                st->audioMuted.store(false, std::memory_order_relaxed);
                continue;
            }
            if (kDown & PSP_CTRL_UP) pauseSel = (pauseSel + kMenuCount - 1) % kMenuCount;
            if (kDown & PSP_CTRL_DOWN) pauseSel = (pauseSel + 1) % kMenuCount;
            if (pauseSel == 1 || pauseSel == 2) {
                if (kDown & PSP_CTRL_LEFT) stateSlot = (stateSlot + 3) % 4;
                if (kDown & PSP_CTRL_RIGHT) stateSlot = (stateSlot + 1) % 4;
            }
            if (kDown & PSP_CTRL_CROSS) {
                if (pauseSel == 1 || pauseSel == 2) videoError = false;
                switch (pauseSel) {
                    case 0: // Resume
                        paused = false;
                        st->audioMuted.store(false, std::memory_order_relaxed);
                        break;
                    case 1: { // Save State
                        size_t ssz = core->retro_serialize_size();
                        if (ssz > 0 && ssz <= 4u * 1024u * 1024u) {
                            std::vector<uint8_t> buf(ssz);
                            if (core->retro_serialize(buf.data(), buf.size()) &&
                                StorageManager::writeFileAtomic(statePathForSlot(romPath, stateSlot), buf.data(), buf.size())) {
                                pauseBanner = "Saved State Slot " + std::to_string(stateSlot);
                            } else {
                                pauseBanner = "Save State failed";
                            }
                        } else {
                            pauseBanner = "Save States unsupported by core";
                        }
                        bannerFrames = 120;
                        break;
                    }
                    case 2: { // Load State
                        std::vector<uint8_t> buf;
                        if (StorageManager::readFileBytes(statePathForSlot(romPath, stateSlot), buf) &&
                            !buf.empty() && core->retro_unserialize(buf.data(), buf.size())) {
                            paused = false;
                            st->audioMuted.store(false, std::memory_order_relaxed);
                        } else {
                            pauseBanner = "No Save State in Slot " + std::to_string(stateSlot);
                            bannerFrames = 120;
                        }
                        break;
                    }
                    case 3: // Video Scaling
                        video.scaleMode = (video.scaleMode + 1) % 3;
                        break;
                    case 4: // Sharp / Smooth Filter
                        video.smooth = !video.smooth;
                        break;
                    case 5: // Frame Skip
                        video.frameSkipMode = (video.frameSkipMode + 1) % 4;
                        break;
                    case 6: // Show FPS
                        video.showFps = !video.showFps;
                        break;
                    case 7:
                        controls.open();
                        continue;
                    case 8: // Save & Return to RomMulus
                        quitRequested = true;
                        break;
                }
                if (pauseSel >= 3 && pauseSel <= 6) {
                    videoError = !video.save(videoPath);
                    pauseBanner = videoError ? "Video settings not saved - check storage" : "Video saved for all built-in cores";
                    bannerFrames = 120;
                }
            }

            // Render frozen game frame + translucent RomMulus Pause Menu overlay
            gfx.beginFrame(ColorRGBA(0, 0, 0, 255), false);
            drawEmuFrameGu(*st, video.scaleMode, video.smooth);
            gfx.fillRect(0, 0, kScreenW, kScreenH, ColorRGBA(0, 0, 0, 170));

            int mx = 90, my = 18, mw = 300, mh = 236;
            gfx.fillRect(mx, my, mw, mh, pal.nightLo);
            gfx.drawRectOutline(mx, my, mw, mh, pal.romm400, 1);
            gfx.fillRect(mx, my, mw, 22, pal.romm600);
            gfx.drawTextClipped(mx + 10, my + 7, mw - 20, "PAUSED - " + romTitle, ColorRGBA(255, 255, 255, 255), 1.0f);

            const char* scaleNames[3] = {"Fit Aspect", "Full 16:9", "Integer"};
            const char* skipNames[4] = {"Auto", "Off", "Skip 1", "Skip 2"};
            std::string items[kMenuCount] = {
                "Resume Game",
                "Save State  < Slot " + std::to_string(stateSlot) + " >",
                "Load State  < Slot " + std::to_string(stateSlot) + " >",
                std::string("Display: ") + scaleNames[video.scaleMode],
                std::string("Filter: ") + (video.smooth ? "Smooth (Bilinear)" : "Sharp (Nearest)"),
                std::string("Frame Skip: ") + skipNames[video.frameSkipMode],
                std::string("Show FPS: ") + (video.showFps ? "ON" : "OFF"),
                controls.loadFailed() ? "Controls (load failed - defaults) >" : "Controls (This core)  >",
                "Save & Return to RomMulus"
            };
            for (int i = 0; i < kMenuCount; ++i) {
                int ry = my + 26 + i * 21;
                bool foc = (i == pauseSel);
                ColorRGBA bg = foc ? (i == kMenuCount - 1 ? pal.badgeDanger() : pal.romm500) : pal.cardSurface();
                gfx.fillRect(mx + 12, ry, mw - 24, 20, bg);
                gfx.drawRectOutline(mx + 12, ry, mw - 24, 20, foc ? pal.romm200 : pal.cardBorder(), 1);
                gfx.drawTextClipped(mx + 20, ry + 6, mw - 40, items[i],
                                    foc ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
            }

            if (bannerFrames > 0 && !pauseBanner.empty()) {
                gfx.drawTextClipped(mx + 14, my + mh - 18, mw - 28, pauseBanner,
                                    videoError ? pal.badgeDanger() : pal.badgeSuccess(), 1.0f);
            } else {
                gfx.drawText(mx + 14, my + mh - 18, "L+R+SEL: Pause   X: Select   O: Resume", pal.textSecondary, 1.0f);
            }
            gfx.endFrame();
        }
    }

    // Final SRAM flush before tearing down core
    flushSramToDisk(core, savePath, lastFlushedMd5);
    res.saveModified = (lastFlushedMd5 != initialSramMd5);
    res.durationMs = std::max<int64_t>(1000, static_cast<int64_t>(std::time(nullptr) - startEpoch) * 1000LL);

#ifdef __PSP__
    st->audioStop.store(true, std::memory_order_relaxed);
    if (st->audioThreadId >= 0) {
        sceKernelWaitThreadEnd(st->audioThreadId, nullptr);
        sceKernelDeleteThread(st->audioThreadId);
    }
    if (st->audioChannel >= 0) {
        sceAudioChRelease(st->audioChannel);
    }
#endif

    core->retro_unload_game();
    core->retro_deinit();
    std::free(st->videoTex);
    gEmu = nullptr;
    return res;
}

} // namespace rommpsp
