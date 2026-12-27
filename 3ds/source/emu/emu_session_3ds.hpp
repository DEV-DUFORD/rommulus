#pragma once

#include "static_cores.hpp"
#include "romm3ds/romm_types.hpp"
#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <cstdint>
#include <string>
#include <vector>

namespace romm3ds {

struct EmuLaunchConfig {
    int64_t romId = 0;
    std::string romTitle;
    std::string platformSlug;
    std::string coreId;
    std::string coreDisplayName;
    std::string romPath;
    std::string savePath;
    std::string biosDir;
    std::string saveDir;
    ControllerMapping mapping;
};

class EmuSession3DS {
public:
    EmuSession3DS();
    ~EmuSession3DS();

    bool start(const EmuLaunchConfig& config, std::string& errorOut);
    void stop(bool flushSram = true);

    bool isRunning() const { return active_; }
    const EmuLaunchConfig& config() const { return config_; }

    // Update controller mapping live (from Pause Menu -> Controls)
    void setControllerMapping(const ControllerMapping& mapping) { config_.mapping = mapping; }

    // Step one emulated frame with the current 3DS HID state (skipVideo disables PPU rendering on catch-up frames)
    void runFrame(u32 keysHeld, const circlePosition& cpad, bool fastForward = false, bool skipVideo = false);
    unsigned audioBufferOccupancyPercent() const;

    // Draw the latest emulated game frame onto the active C2D top screen target (400x240)
    void renderTopScreen(const EmulationVideoOptions& opts);

    // SRAM & Save State helpers
    bool flushSaveRam();
    bool loadSaveRam();
    bool saveStateToFile(const std::string& path);
    bool loadStateFromFile(const std::string& path);
    void resetGame();
    void setAudioPaused(bool paused);

    // Diagnostics
    float currentFps() const { return fps_; }
    unsigned frameWidth() const { return frameWidth_; }
    unsigned frameHeight() const { return frameHeight_; }
    bool audioAvailable() const { return audioReady_; }
    int64_t sessionDurationMs() const;

    // Libretro callbacks (routed via singleton active pointer)
    bool onEnvironment(unsigned cmd, void* data);
    void onVideoRefresh(const void* data, unsigned width, unsigned height, size_t pitch);
    void onAudioSample(int16_t left, int16_t right);
    size_t onAudioSampleBatch(const int16_t* data, size_t frames);
    void onInputPoll();
    int16_t onInputState(unsigned port, unsigned device, unsigned index, unsigned id);

private:
    void initAudio(double sampleRate);
    void shutdownAudio();
    void pushAudioSamples(const int16_t* stereoSamples, size_t frames);
    void ensureVideoTexture();
    void releaseVideoTexture();

    const CoreApiVTable* core_ = nullptr;
    EmuLaunchConfig config_;
    bool active_ = false;
    bool gameLoaded_ = false;

    // Video texture (512x512 RGB565 in linear FCRAM — accommodates interlaced 448/480p SNES/Genesis & PAL 288-312p!)
    static constexpr unsigned kTexWidth = 512;
    static constexpr unsigned kTexHeight = 512;
    C3D_Tex videoTex_{};
    Tex3DS_SubTexture subTex_{};
    C2D_Image videoImg_{};
    uint16_t* linearFb_ = nullptr; // 512x256 RGB565 linear staging buffer
    bool texReady_ = false;
    bool skipNextVideoUpload_ = false;
    u64 lastFrameTimeMs_ = 0;
    unsigned frameWidth_ = 256;
    unsigned frameHeight_ = 224;
    float aspectRatio_ = 4.0f / 3.0f;
    enum retro_pixel_format pixelFormat_ = RETRO_PIXEL_FORMAT_RGB565;

    // Audio (ndsp 8-buffer x 512-frame linear ring for glitch-free streaming)
    static constexpr int kAudioBufCount = 8;
    static constexpr size_t kAudioBufFrames = 512;
    bool audioReady_ = false;
    ndspWaveBuf waveBufs_[kAudioBufCount]{};
    int16_t* audioLinearBuf_ = nullptr;
    int audioWriteBuf_ = 0;
    size_t audioWriteOffset_ = 0;
    retro_audio_buffer_status_callback_t audioBuffStatusCb_ = nullptr;

    // Input snapshot
    uint16_t joypadBits_ = 0;

    // ROM memory buffer (for cores that don't require full path)
    std::vector<uint8_t> romMemory_;

    // Timing / FPS
    u64 startTickMs_ = 0;
    u64 lastFpsTickMs_ = 0;
    int fpsFrames_ = 0;
    float fps_ = 60.0f;
};

} // namespace romm3ds
