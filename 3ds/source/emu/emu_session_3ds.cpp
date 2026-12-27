#include "emu_session_3ds.hpp"
#include "romm3ds/storage.hpp"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace romm3ds {

namespace {

EmuSession3DS* gActiveSession = nullptr;

bool cbEnvironment(unsigned cmd, void* data) {
    return gActiveSession ? gActiveSession->onEnvironment(cmd, data) : false;
}
void cbVideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (gActiveSession) gActiveSession->onVideoRefresh(data, width, height, pitch);
}
void cbAudioSample(int16_t left, int16_t right) {
    if (gActiveSession) gActiveSession->onAudioSample(left, right);
}
size_t cbAudioSampleBatch(const int16_t* data, size_t frames) {
    return gActiveSession ? gActiveSession->onAudioSampleBatch(data, frames) : frames;
}
void cbInputPoll(void) {
    if (gActiveSession) gActiveSession->onInputPoll();
}
int16_t cbInputState(unsigned port, unsigned device, unsigned index, unsigned id) {
    return gActiveSession ? gActiveSession->onInputState(port, device, index, id) : 0;
}
void cbLogPrintf(enum retro_log_level, const char*, ...) {}

inline uint16_t xrgb8888ToRgb565(uint32_t px) {
    uint16_t r = static_cast<uint16_t>((px >> 19) & 0x1F);
    uint16_t g = static_cast<uint16_t>((px >> 10) & 0x3F);
    uint16_t b = static_cast<uint16_t>((px >> 3) & 0x1F);
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

inline uint16_t rgb1555ToRgb565(uint16_t px) {
    uint16_t r = (px >> 10) & 0x1F;
    uint16_t g = (px >> 5) & 0x1F;
    uint16_t b = px & 0x1F;
    return static_cast<uint16_t>((r << 11) | (g << 6) | ((g >> 4) << 5) | b);
}

} // namespace

EmuSession3DS::EmuSession3DS() = default;

EmuSession3DS::~EmuSession3DS() {
    stop(false);
}

void EmuSession3DS::ensureVideoTexture() {
    if (texReady_) return;
    // Linear FCRAM Morton-tiled RGB565 texture updated directly by CPU (zero C3D_SyncDisplayTransfer / VBlank stall!)
    if (!C3D_TexInit(&videoTex_, kTexWidth, kTexHeight, GPU_RGB565)) return;
    C3D_TexSetFilter(&videoTex_, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&videoTex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    std::memset(videoTex_.data, 0, kTexWidth * kTexHeight * sizeof(uint16_t));
    GSPGPU_FlushDataCache(videoTex_.data, kTexWidth * kTexHeight * sizeof(uint16_t));

    videoImg_.tex = &videoTex_;
    videoImg_.subtex = &subTex_;
    texReady_ = true;
}

void EmuSession3DS::releaseVideoTexture() {
    if (linearFb_) {
        linearFree(linearFb_);
        linearFb_ = nullptr;
    }
    if (texReady_) {
        C3D_TexDelete(&videoTex_);
        texReady_ = false;
    }
}

void EmuSession3DS::initAudio(double sampleRate) {
    shutdownAudio();
    if (sampleRate < 8000.0 || sampleRate > 96000.0) sampleRate = 44100.0;

    if (R_FAILED(ndspInit())) {
        audioReady_ = false;
        return;
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, static_cast<float>(sampleRate));
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);

    float mix[12] = {1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ndspChnSetMix(0, mix);

    size_t totalSamples = kAudioBufCount * kAudioBufFrames * 2;
    audioLinearBuf_ = static_cast<int16_t*>(linearAlloc(totalSamples * sizeof(int16_t)));
    if (!audioLinearBuf_) {
        ndspExit();
        audioReady_ = false;
        return;
    }
    std::memset(audioLinearBuf_, 0, totalSamples * sizeof(int16_t));

    for (int i = 0; i < kAudioBufCount; ++i) {
        std::memset(&waveBufs_[i], 0, sizeof(ndspWaveBuf));
        waveBufs_[i].data_vaddr = audioLinearBuf_ + i * kAudioBufFrames * 2;
        waveBufs_[i].nsamples = kAudioBufFrames;
        waveBufs_[i].status = NDSP_WBUF_DONE;
    }
    audioWriteBuf_ = 0;
    audioWriteOffset_ = 0;
    audioReady_ = true;
}

void EmuSession3DS::shutdownAudio() {
    if (!audioReady_) return;
    ndspChnWaveBufClear(0);
    ndspChnReset(0);
    if (audioLinearBuf_) {
        linearFree(audioLinearBuf_);
        audioLinearBuf_ = nullptr;
    }
    ndspExit();
    audioReady_ = false;
}

void EmuSession3DS::setAudioPaused(bool paused) {
    if (!audioReady_) return;
    ndspChnSetPaused(0, paused);
}

unsigned EmuSession3DS::audioBufferOccupancyPercent() const {
    if (!audioReady_) return 100;
    int queued = 0;
    for (int i = 0; i < kAudioBufCount; ++i) {
        if (waveBufs_[i].status == NDSP_WBUF_QUEUED || waveBufs_[i].status == NDSP_WBUF_PLAYING) {
            ++queued;
        }
    }
    return static_cast<unsigned>((queued * 100) / kAudioBufCount);
}

void EmuSession3DS::pushAudioSamples(const int16_t* stereoSamples, size_t frames) {
    if (!audioReady_ || !stereoSamples || frames == 0) return;

    size_t idx = 0;
    while (idx < frames) {
        ndspWaveBuf& wb = waveBufs_[audioWriteBuf_];
        if (wb.status != NDSP_WBUF_DONE && wb.status != NDSP_WBUF_FREE) {
            // Ring full — drop excess samples rather than stalling emulation frame
            return;
        }
        size_t space = kAudioBufFrames - audioWriteOffset_;
        size_t copyFrames = std::min(space, frames - idx);
        int16_t* dst = audioLinearBuf_ + (audioWriteBuf_ * kAudioBufFrames + audioWriteOffset_) * 2;
        std::memcpy(dst, stereoSamples + idx * 2, copyFrames * 2 * sizeof(int16_t));
        audioWriteOffset_ += copyFrames;
        idx += copyFrames;

        if (audioWriteOffset_ >= kAudioBufFrames) {
            int16_t* bufBase = audioLinearBuf_ + audioWriteBuf_ * kAudioBufFrames * 2;
            DSP_FlushDataCache(bufBase, kAudioBufFrames * 2 * sizeof(int16_t));
            wb.data_vaddr = bufBase;
            wb.nsamples = kAudioBufFrames;
            wb.looping = false;
            ndspChnWaveBufAdd(0, &wb);
            audioWriteBuf_ = (audioWriteBuf_ + 1) % kAudioBufCount;
            audioWriteOffset_ = 0;
        }
    }
}

bool EmuSession3DS::start(const EmuLaunchConfig& config, std::string& errorOut) {
    stop(false);
    config_ = config;
    core_ = findStaticCore(config.coreId);
    if (!core_) {
        errorOut = "Libretro core not available on 3DS: " + config.coreId;
        return false;
    }

    if (!config_.saveDir.empty()) {
        StorageManager::mkdirRecursive(config_.saveDir);
    }

    ensureVideoTexture();
    if (!texReady_) {
        errorOut = "Failed to allocate 3DS GPU video texture";
        return false;
    }

    gActiveSession = this;
    pixelFormat_ = RETRO_PIXEL_FORMAT_RGB565;

    core_->retro_set_environment(cbEnvironment);
    core_->retro_set_video_refresh(cbVideoRefresh);
    core_->retro_set_audio_sample(cbAudioSample);
    core_->retro_set_audio_sample_batch(cbAudioSampleBatch);
    core_->retro_set_input_poll(cbInputPoll);
    core_->retro_set_input_state(cbInputState);

    core_->retro_init();

    struct retro_system_info sysInfo{};
    core_->retro_get_system_info(&sysInfo);

    struct retro_game_info gameInfo{};
    gameInfo.path = config_.romPath.c_str();
    romMemory_.clear();
    // Let mGBA open ROMs directly via VFileOpen(path) instead of holding a duplicate 16-32 MB
    // buffer in regular heap (critical for 64 MB Old 3DS / Old 2DS!).
    const bool useDirectPath = sysInfo.need_fullpath || (config_.coreId == "mgba");
    if (!useDirectPath) {
        if (!StorageManager::readFileBytes(config_.romPath, romMemory_) || romMemory_.empty()) {
            romMemory_.clear();
            romMemory_.shrink_to_fit();
            audioBuffStatusCb_ = nullptr;
            core_->retro_deinit();
            core_ = nullptr;
            releaseVideoTexture();
            gActiveSession = nullptr;
            errorOut = "Failed to read ROM file: " + config_.romPath;
            return false;
        }
        gameInfo.data = romMemory_.data();
        gameInfo.size = romMemory_.size();
    }

    if (!core_->retro_load_game(&gameInfo)) {
        romMemory_.clear();
        romMemory_.shrink_to_fit();
        audioBuffStatusCb_ = nullptr;
        core_->retro_deinit();
        core_ = nullptr;
        releaseVideoTexture();
        gActiveSession = nullptr;
        errorOut = "Core failed to load ROM (" + config_.coreId + ")";
        return false;
    }

    // Release temporary ROM copy for cores that copy game->data into their own ROM buffer
    // (e.g. snes9x2002 copies into Memory.ROM -> frees 4 MB immediately on 64 MB Old 2DS!)
    if (!sysInfo.need_fullpath && (config_.coreId == "snes9x2002" || config_.coreId == "snes9x" || config_.coreId == "gpsp")) {
        romMemory_.clear();
        romMemory_.shrink_to_fit();
    }

    core_->retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);

    struct retro_system_av_info avInfo{};
    core_->retro_get_system_av_info(&avInfo);
    if (avInfo.geometry.base_width > 0 && avInfo.geometry.base_height > 0) {
        frameWidth_ = std::min<unsigned>(avInfo.geometry.base_width, kTexWidth);
        frameHeight_ = std::min<unsigned>(avInfo.geometry.base_height, kTexHeight);
    }
    if (avInfo.geometry.aspect_ratio > 0.1f) {
        aspectRatio_ = avInfo.geometry.aspect_ratio;
    } else if (frameHeight_ > 0) {
        aspectRatio_ = static_cast<float>(frameWidth_) / static_cast<float>(frameHeight_);
    }

    initAudio(avInfo.timing.sample_rate);
    loadSaveRam();

    gameLoaded_ = true;
    active_ = true;
    startTickMs_ = osGetTime();
    lastFpsTickMs_ = startTickMs_;
    fpsFrames_ = 0;
    fps_ = static_cast<float>(avInfo.timing.fps > 1.0 ? avInfo.timing.fps : 60.0);
    return true;
}

void EmuSession3DS::stop(bool flushSram) {
    if (!active_) return;
    if (flushSram) {
        flushSaveRam();
    }
    audioBuffStatusCb_ = nullptr;
    shutdownAudio();
    if (core_) {
        if (gameLoaded_) {
            core_->retro_unload_game();
            gameLoaded_ = false;
        }
        core_->retro_deinit();
        core_ = nullptr;
    }
    romMemory_.clear();
    romMemory_.shrink_to_fit();
    releaseVideoTexture();
    if (gActiveSession == this) gActiveSession = nullptr;
    active_ = false;
}

int64_t EmuSession3DS::sessionDurationMs() const {
    if (!active_ || startTickMs_ == 0) return 0;
    u64 now = osGetTime();
    return now >= startTickMs_ ? static_cast<int64_t>(now - startTickMs_) : 0;
}

void EmuSession3DS::runFrame(u32 keysHeld, const circlePosition& cpad, bool fastForward, bool skipVideo) {
    if (!active_ || !core_) return;

    // Build libretro RETRO_DEVICE_ID_JOYPAD bitmask using per-console button mapping
    uint16_t bits = 0;
    auto setBit = [&](int id) {
        if (id >= 0 && id < 16) bits |= static_cast<uint16_t>(1U << id);
    };

    const auto& m = config_.mapping;
    if ((keysHeld & KEY_DUP) || cpad.dy > 48)    setBit(RETRO_DEVICE_ID_JOYPAD_UP);
    if ((keysHeld & KEY_DDOWN) || cpad.dy < -48) setBit(RETRO_DEVICE_ID_JOYPAD_DOWN);
    if ((keysHeld & KEY_DLEFT) || cpad.dx < -48) setBit(RETRO_DEVICE_ID_JOYPAD_LEFT);
    if ((keysHeld & KEY_DRIGHT) || cpad.dx > 48) setBit(RETRO_DEVICE_ID_JOYPAD_RIGHT);

    if (keysHeld & KEY_A)      setBit(m.mapA);
    if (keysHeld & KEY_B)      setBit(m.mapB);
    if (keysHeld & KEY_X)      setBit(m.mapX);
    if (keysHeld & KEY_Y)      setBit(m.mapY);
    if (keysHeld & KEY_L)      setBit(m.mapL);
    if (keysHeld & KEY_R)      setBit(m.mapR);
    if (keysHeld & KEY_ZL)     setBit(m.mapZL);
    if (keysHeld & KEY_ZR)     setBit(m.mapZR);
    if (keysHeld & KEY_SELECT) setBit(m.mapSelect);
    if (keysHeld & KEY_START)  setBit(m.mapStart);

    joypadBits_ = bits;

    // Report live ndsp audio buffer occupancy so mGBA's built-in smart PPU frameskipper
    // skips expensive software PPU scanline rendering on catch-up frames!
    auto reportAudioStatus = [&](bool forceUnderrun) {
        if (!audioBuffStatusCb_) return;
        unsigned occ = forceUnderrun ? 0U : audioBufferOccupancyPercent();
        audioBuffStatusCb_(audioReady_, occ, forceUnderrun || (occ <= 35U));
    };

    skipNextVideoUpload_ = skipVideo;
    reportAudioStatus(skipVideo);
    core_->retro_run();
    skipNextVideoUpload_ = false;
    ++fpsFrames_;

    if (fastForward) {
        skipNextVideoUpload_ = true;
        reportAudioStatus(true);
        core_->retro_run();
        skipNextVideoUpload_ = false;
        ++fpsFrames_;
    }

    u64 now = osGetTime();
    if (now - lastFpsTickMs_ >= 1000) {
        fps_ = static_cast<float>(fpsFrames_) * 1000.0f / static_cast<float>(now - lastFpsTickMs_);
        fpsFrames_ = 0;
        lastFpsTickMs_ = now;
    }
}

void EmuSession3DS::renderTopScreen(const EmulationVideoOptions& opts) {
    if (!texReady_ || frameWidth_ == 0 || frameHeight_ == 0) return;

    C3D_TexSetFilter(
        &videoTex_,
        opts.sharpFilter ? GPU_NEAREST : GPU_LINEAR,
        opts.sharpFilter ? GPU_NEAREST : GPU_LINEAR
    );

    const float screenW = 400.0f;
    const float screenH = 240.0f;
    float drawW = screenW;
    float drawH = screenH;

    if (opts.stretchFull) {
        drawW = screenW;
        drawH = screenH;
    } else if (opts.integerScaling) {
        int scaleX = static_cast<int>(screenW) / static_cast<int>(frameWidth_);
        int scaleY = static_cast<int>(screenH) / static_cast<int>(frameHeight_);
        int scale = std::max(1, std::min(scaleX, scaleY));
        drawW = static_cast<float>(frameWidth_ * scale);
        drawH = static_cast<float>(frameHeight_ * scale);
        if (drawW > screenW || drawH > screenH) {
            float s = std::min(screenW / static_cast<float>(frameWidth_), screenH / static_cast<float>(frameHeight_));
            drawW = static_cast<float>(frameWidth_) * s;
            drawH = static_cast<float>(frameHeight_) * s;
        }
    } else {
        float targetAspect = aspectRatio_ > 0.1f ? aspectRatio_ : (static_cast<float>(frameWidth_) / static_cast<float>(frameHeight_));
        drawH = screenH;
        drawW = drawH * targetAspect;
        if (drawW > screenW) {
            drawW = screenW;
            drawH = drawW / targetAspect;
        }
    }

    float x = (screenW - drawW) * 0.5f;
    float y = (screenH - drawH) * 0.5f;

    subTex_.width = static_cast<u16>(frameWidth_);
    subTex_.height = static_cast<u16>(frameHeight_);
    subTex_.left = 0.0f;
    subTex_.top = 1.0f;
    subTex_.right = static_cast<float>(frameWidth_) / static_cast<float>(kTexWidth);
    subTex_.bottom = 1.0f - (static_cast<float>(frameHeight_) / static_cast<float>(kTexHeight));

    float scaleX = drawW / static_cast<float>(frameWidth_);
    float scaleY = drawH / static_cast<float>(frameHeight_);
    C2D_DrawImageAt(videoImg_, x, y, 0.5f, nullptr, scaleX, scaleY);

    // Optional lightweight CRT scanlines overlay
    if (opts.scanlinesEnabled) {
        u32 lineCol = C2D_Color32(0, 0, 0, 68);
        for (float sy = y; sy < y + drawH; sy += 2.0f) {
            C2D_DrawRectSolid(x, sy, 0.6f, drawW, 1.0f, lineCol);
        }
    }
}

bool EmuSession3DS::flushSaveRam() {
    if (!active_ || !core_ || config_.savePath.empty()) return false;
    size_t sz = core_->retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void* ptr = core_->retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!ptr || sz == 0) return true;
    return StorageManager::writeFileAtomic(config_.savePath, static_cast<const uint8_t*>(ptr), sz);
}

bool EmuSession3DS::loadSaveRam() {
    if (!core_ || config_.savePath.empty()) return false;
    size_t sz = core_->retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void* ptr = core_->retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!ptr || sz == 0) return false;

    std::vector<uint8_t> bytes;
    if (!StorageManager::readFileBytes(config_.savePath, bytes) || bytes.empty()) return false;
    size_t copyLen = std::min(sz, bytes.size());
    std::memcpy(ptr, bytes.data(), copyLen);
    return true;
}

bool EmuSession3DS::saveStateToFile(const std::string& path) {
    if (!active_ || !core_) return false;
    size_t sz = core_->retro_serialize_size();
    if (sz == 0) return false;
    std::vector<uint8_t> buf(sz);
    if (!core_->retro_serialize(buf.data(), buf.size())) return false;
    return StorageManager::writeFileAtomic(path, buf.data(), buf.size());
}

bool EmuSession3DS::loadStateFromFile(const std::string& path) {
    if (!active_ || !core_) return false;
    std::vector<uint8_t> buf;
    if (!StorageManager::readFileBytes(path, buf) || buf.empty()) return false;
    return core_->retro_unserialize(buf.data(), buf.size());
}

void EmuSession3DS::resetGame() {
    if (active_ && core_) core_->retro_reset();
}

bool EmuSession3DS::onEnvironment(unsigned cmd, void* data) {
    switch (cmd) {
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
            auto fmt = *static_cast<const enum retro_pixel_format*>(data);
            if (fmt == RETRO_PIXEL_FORMAT_RGB565 ||
                fmt == RETRO_PIXEL_FORMAT_0RGB1555 ||
                fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
                pixelFormat_ = fmt;
                return true;
            }
            return false;
        }
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: {
            *static_cast<const char**>(data) = config_.biosDir.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
            *static_cast<const char**>(data) = config_.saveDir.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_CAN_DUPE: {
            *static_cast<bool*>(data) = true;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
            auto* cb = static_cast<struct retro_log_callback*>(data);
            cb->log = cbLogPrintf;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: {
            if (data) {
                auto* cb = static_cast<const struct retro_audio_buffer_status_callback*>(data);
                audioBuffStatusCb_ = cb->callback;
            } else {
                audioBuffStatusCb_ = nullptr;
            }
            return true;
        }
        case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE: {
            // Bit 0 = Video PPU enabled, Bit 1 = Audio enabled.
            // During audio catch-up frames (skipNextVideoUpload_), disable PPU rendering inside
            // cores like Snes9x (IPPU.RenderThisFrame = false) so the catch-up frame takes ~4ms!
            if (data) {
                *static_cast<int*>(data) = skipNextVideoUpload_ ? 2 : 3;
            }
            return true;
        }
        case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY: {
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            auto* var = static_cast<struct retro_variable*>(data);
            if (!var || !var->key) return false;
            // Core-specific New 3DS tuning options for smooth full-speed audio & gameplay
            if (std::strcmp(var->key, "mgba_frameskip") == 0) {
                var->value = "auto_threshold";
                return true;
            }
            if (std::strcmp(var->key, "mgba_frameskip_interval") == 0) {
                var->value = "1";
                return true;
            }
            if (std::strcmp(var->key, "mgba_frameskip_threshold") == 0) {
                var->value = "50";
                return true;
            }
            if (std::strcmp(var->key, "mgba_idle_optimization") == 0) {
                var->value = "Detect and Remove";
                return true;
            }
            if (std::strcmp(var->key, "mgba_audio_low_pass_filter") == 0) {
                var->value = "disabled";
                return true;
            }
            if (std::strcmp(var->key, "mgba_color_correction") == 0) {
                var->value = "OFF";
                return true;
            }
            if (std::strcmp(var->key, "gpsp_drc") == 0) {
                var->value = "enabled";
                return true;
            }
            if (std::strcmp(var->key, "gpsp_bios") == 0) {
                var->value = "auto";
                return true;
            }
            if (std::strcmp(var->key, "gpsp_frameskip") == 0) {
                var->value = "auto_threshold";
                return true;
            }
            if (std::strcmp(var->key, "gpsp_frameskip_threshold") == 0) {
                var->value = "33";
                return true;
            }
            if (std::strcmp(var->key, "gpsp_sound_rate") == 0) {
                var->value = "32768";
                return true;
            }
            if (std::strcmp(var->key, "snes9x2002_frameskip") == 0) {
                var->value = "auto_threshold";
                return true;
            }
            if (std::strcmp(var->key, "snes9x2002_frameskip_threshold") == 0) {
                var->value = "33";
                return true;
            }
            if (std::strcmp(var->key, "pce_fast_frameskip") == 0) {
                var->value = "auto";
                return true;
            }
            if (std::strcmp(var->key, "pce_fast_frameskip_threshold") == 0) {
                var->value = "33";
                return true;
            }
            if (std::strcmp(var->key, "mgba_interframe_blending") == 0) {
                var->value = "OFF";
                return true;
            }
            if (std::strcmp(var->key, "snes9x_audio_interpolation") == 0) {
                var->value = "none";
                return true;
            }
            if (std::strcmp(var->key, "snes9x_gfx_hires") == 0) {
                var->value = "disabled";
                return true;
            }
            if (std::strcmp(var->key, "snes9x_blargg") == 0) {
                var->value = "disabled";
                return true;
            }
            if (std::strcmp(var->key, "snes9x_reduce_sprite_flicker") == 0) {
                var->value = "disabled";
                return true;
            }
            var->value = nullptr;
            return false;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: {
            *static_cast<bool*>(data) = false;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_GEOMETRY: {
            const auto* geo = static_cast<const struct retro_game_geometry*>(data);
            if (geo && geo->base_width > 0 && geo->base_height > 0) {
                frameWidth_ = std::min<unsigned>(geo->base_width, kTexWidth);
                frameHeight_ = std::min<unsigned>(geo->base_height, kTexHeight);
                if (geo->aspect_ratio > 0.1f) aspectRatio_ = geo->aspect_ratio;
            }
            return true;
        }
        case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: {
            const auto* av = static_cast<const struct retro_system_av_info*>(data);
            if (av) {
                if (av->geometry.base_width > 0 && av->geometry.base_height > 0) {
                    frameWidth_ = std::min<unsigned>(av->geometry.base_width, kTexWidth);
                    frameHeight_ = std::min<unsigned>(av->geometry.base_height, kTexHeight);
                }
                if (av->geometry.aspect_ratio > 0.1f) {
                    aspectRatio_ = av->geometry.aspect_ratio;
                } else if (frameHeight_ > 0) {
                    aspectRatio_ = static_cast<float>(frameWidth_) / static_cast<float>(frameHeight_);
                }
                if (audioReady_ && av->timing.sample_rate >= 8000.0 && av->timing.sample_rate <= 96000.0) {
                    ndspChnSetRate(0, static_cast<float>(av->timing.sample_rate));
                }
            }
            return true;
        }
        case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        case RETRO_ENVIRONMENT_SET_VARIABLES:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
        case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
        case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
        case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
            return true;
        case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: {
            *static_cast<unsigned*>(data) = 0;
            return true;
        }
        default:
            return false;
    }
}

void EmuSession3DS::onVideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch) {
    if (!data || !texReady_ || !videoTex_.data || width == 0 || height == 0 || skipNextVideoUpload_) return;

    // Fast PICA200 8x8 Morton Z-order swizzle directly into RGB565 C3D_Tex (no GX DMA / PPF VBlank stall!)
    static const uint8_t kMortonX[64] = {
        0,1,0,1,2,3,2,3, 0,1,0,1,2,3,2,3,
        4,5,4,5,6,7,6,7, 4,5,4,5,6,7,6,7,
        0,1,0,1,2,3,2,3, 0,1,0,1,2,3,2,3,
        4,5,4,5,6,7,6,7, 4,5,4,5,6,7,6,7
    };
    static const uint8_t kMortonY[64] = {
        0,0,1,1,0,0,1,1, 2,2,3,3,2,2,3,3,
        0,0,1,1,0,0,1,1, 2,2,3,3,2,2,3,3,
        4,4,5,5,4,4,5,5, 6,6,7,7,6,6,7,7,
        4,4,5,5,4,4,5,5, 6,6,7,7,6,6,7,7
    };

    unsigned copyW = std::min(width, kTexWidth);
    unsigned copyH = std::min(height, kTexHeight);
    frameWidth_ = copyW;
    frameHeight_ = copyH;

    auto* dstBase = static_cast<uint16_t*>(videoTex_.data);
    const auto* srcBytes = static_cast<const uint8_t*>(data);
    const unsigned tilesX = (copyW + 7) >> 3;
    const unsigned tilesY = (copyH + 7) >> 3;
    const unsigned strideTiles = kTexWidth >> 3;

    if (pixelFormat_ == RETRO_PIXEL_FORMAT_RGB565) {
        for (unsigned ty = 0; ty < tilesY; ++ty) {
            unsigned baseY = ty << 3;
            for (unsigned tx = 0; tx < tilesX; ++tx) {
                unsigned baseX = tx << 3;
                uint16_t* tileDst = dstBase + (ty * strideTiles + tx) * 64;
                if (baseX + 8 <= copyW && baseY + 8 <= copyH) {
                    const uint16_t* r0 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 0) * pitch) + baseX;
                    const uint16_t* r1 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 1) * pitch) + baseX;
                    const uint16_t* r2 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 2) * pitch) + baseX;
                    const uint16_t* r3 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 3) * pitch) + baseX;
                    const uint16_t* r4 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 4) * pitch) + baseX;
                    const uint16_t* r5 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 5) * pitch) + baseX;
                    const uint16_t* r6 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 6) * pitch) + baseX;
                    const uint16_t* r7 = reinterpret_cast<const uint16_t*>(srcBytes + (baseY + 7) * pitch) + baseX;
                    // Fast unrolled 8x8 Morton tile write (zero bounds checks!)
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
                } else {
                    for (int i = 0; i < 64; ++i) {
                        unsigned px = baseX + kMortonX[i];
                        unsigned py = baseY + kMortonY[i];
                        tileDst[i] = (px < copyW && py < copyH)
                            ? reinterpret_cast<const uint16_t*>(srcBytes + py * pitch)[px]
                            : 0;
                    }
                }
            }
        }
    } else if (pixelFormat_ == RETRO_PIXEL_FORMAT_0RGB1555) {
        for (unsigned ty = 0; ty < tilesY; ++ty) {
            unsigned baseY = ty << 3;
            for (unsigned tx = 0; tx < tilesX; ++tx) {
                unsigned baseX = tx << 3;
                uint16_t* tileDst = dstBase + (ty * strideTiles + tx) * 64;
                for (int i = 0; i < 64; ++i) {
                    unsigned px = baseX + kMortonX[i];
                    unsigned py = baseY + kMortonY[i];
                    tileDst[i] = (px < copyW && py < copyH)
                        ? rgb1555ToRgb565(reinterpret_cast<const uint16_t*>(srcBytes + py * pitch)[px])
                        : 0;
                }
            }
        }
    } else if (pixelFormat_ == RETRO_PIXEL_FORMAT_XRGB8888) {
        for (unsigned ty = 0; ty < tilesY; ++ty) {
            unsigned baseY = ty << 3;
            for (unsigned tx = 0; tx < tilesX; ++tx) {
                unsigned baseX = tx << 3;
                uint16_t* tileDst = dstBase + (ty * strideTiles + tx) * 64;
                for (int i = 0; i < 64; ++i) {
                    unsigned px = baseX + kMortonX[i];
                    unsigned py = baseY + kMortonY[i];
                    tileDst[i] = (px < copyW && py < copyH)
                        ? xrgb8888ToRgb565(reinterpret_cast<const uint32_t*>(srcBytes + py * pitch)[px])
                        : 0;
                }
            }
        }
    }

    GSPGPU_FlushDataCache(dstBase, tilesY * strideTiles * 64 * sizeof(uint16_t));
}

void EmuSession3DS::onAudioSample(int16_t left, int16_t right) {
    int16_t frame[2] = {left, right};
    pushAudioSamples(frame, 1);
}

size_t EmuSession3DS::onAudioSampleBatch(const int16_t* data, size_t frames) {
    pushAudioSamples(data, frames);
    return frames;
}

void EmuSession3DS::onInputPoll() {}

int16_t EmuSession3DS::onInputState(unsigned port, unsigned device, unsigned index, unsigned id) {
    (void)index;
    if (port != 0) return 0;
    if (device == RETRO_DEVICE_JOYPAD && id < 16) {
        return (joypadBits_ & (1U << id)) ? 1 : 0;
    }
    return 0;
}

} // namespace romm3ds
