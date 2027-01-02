#pragma once

#include "box3d_renderer.hpp"
#include "texture_cache.hpp"
#include "../emu/emu_session_3ds.hpp"
#include "../platform/platform_3ds.hpp"
#include "../stream/stream_session_3ds.hpp"
#include "romm3ds/core_manifest.hpp"
#include "romm3ds/http_client.hpp"
#include "romm3ds/qr_code.hpp"
#include "romm3ds/romm_api.hpp"
#include "romm3ds/romm_theme.hpp"
#include "romm3ds/romm_types.hpp"
#include "romm3ds/save_sync.hpp"
#include "romm3ds/storage.hpp"

#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <string>
#include <unordered_set>
#include <vector>

namespace romm3ds {

enum class MainTab : int {
    Home = 0,
    Platforms = 1,
    Collections = 2,
    Search = 3,
    Local = 4,
    Settings = 5
};

enum class AppScreen {
    Onboarding,
    Library,
    PlatformRoms,
    CollectionRoms,
    GameDetail,
    Emulating,
    Streaming
};

enum class ActiveModal {
    None,
    SavePicker,
    SaveConflict,
    BiosManager,
    VideoOptions,
    ControlsRemap,
    StreamControlsRemap,
    ProgressOverlay
};

struct TouchRect {
    float x, y, w, h;
    bool contains(float px, float py) const {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

// Shared 320x240 bottom-screen hit & render rects for the unpaused streaming decks
namespace stream_deck {
inline constexpr TouchRect kInfo   = {  8.0f,   6.0f, 188.0f,  46.0f};
inline constexpr TouchRect kPause  = {202.0f,   6.0f,  60.0f,  46.0f};
inline constexpr TouchRect kDim    = {268.0f,   6.0f,  44.0f,  46.0f};
// New 3DS / New 2DS XL L3/R3 deck (has physical ZL/ZR + C-Stick)
inline constexpr TouchRect kL3     = {  8.0f,  58.0f, 116.0f, 132.0f};
inline constexpr TouchRect kL3R3   = {130.0f,  58.0f,  60.0f, 132.0f};
inline constexpr TouchRect kR3     = {196.0f,  58.0f, 116.0f, 132.0f};
inline constexpr TouchRect kLockL3 = {  8.0f, 196.0f, 116.0f,  38.0f};
inline constexpr TouchRect kUnlock = {130.0f, 196.0f,  60.0f,  38.0f};
inline constexpr TouchRect kLockR3 = {196.0f, 196.0f, 116.0f,  38.0f};
// Old 3DS / Old 2DS full companion deck (ZL/ZR triggers + L3/R3 + stylus Right Stick)
inline constexpr TouchRect kO3dsZL     = {  8.0f,  58.0f,  84.0f,  76.0f};
inline constexpr TouchRect kO3dsL3     = {  8.0f, 140.0f,  84.0f,  54.0f};
inline constexpr TouchRect kO3dsRStick = { 98.0f,  58.0f, 124.0f, 136.0f};
inline constexpr TouchRect kO3dsZR     = {228.0f,  58.0f,  84.0f,  76.0f};
inline constexpr TouchRect kO3dsR3     = {228.0f, 140.0f,  84.0f,  54.0f};
inline constexpr TouchRect kO3dsLockZL = {  8.0f, 200.0f,  62.0f,  34.0f};
inline constexpr TouchRect kO3dsLockL3 = { 74.0f, 200.0f,  54.0f,  34.0f};
inline constexpr TouchRect kO3dsUnlock = {132.0f, 200.0f,  56.0f,  34.0f};
inline constexpr TouchRect kO3dsLockR3 = {192.0f, 200.0f,  54.0f,  34.0f};
inline constexpr TouchRect kO3dsLockZR = {250.0f, 200.0f,  62.0f,  34.0f};
} // namespace stream_deck

namespace stream_presets {
inline constexpr int kNewBitrates[6] = {750, 1000, 1250, 1500, 1750, 2000};
inline constexpr const char* kNewBitrateLabels[6] = {
    "0.75 Mbps", "1.0 Mbps", "1.25 Mbps", "1.5 Mbps", "1.75 Mbps", "2.0 Mbps"
};
inline constexpr int kNewResW[4] = {640, 720, 640, 480};
inline constexpr int kNewResH[4] = {368, 416, 480, 272};
inline constexpr const char* kNewResLabels[4] = {
    "640x368 (16:9 Sharp)", "720x416 (16:9 Ultra)", "640x480 (4:3 Classic)", "480x272 (16:9 Smooth)"
};

inline constexpr int kOldBitrates[4] = {250, 350, 450, 550};
inline constexpr const char* kOldBitrateLabels[4] = {
    "250 kbps", "350 kbps", "450 kbps", "550 kbps"
};
inline constexpr int kOldResW[4] = {400, 384, 320, 256};
inline constexpr int kOldResH[4] = {240, 224, 240, 144};
inline constexpr const char* kOldResLabels[4] = {
    "400x240 (Native)", "384x224 (16:9)", "320x240 (4:3)", "256x144 (16:9 Fast)"
};

inline int bitrateCount(bool isNew3ds) { return isNew3ds ? 6 : 4; }
inline int bitrateKbps(bool isNew3ds, int idx) {
    return isNew3ds ? kNewBitrates[idx % 6] : kOldBitrates[idx % 4];
}
inline const char* bitrateLabel(bool isNew3ds, int idx) {
    return isNew3ds ? kNewBitrateLabels[idx % 6] : kOldBitrateLabels[idx % 4];
}
inline int resW(bool isNew3ds, int idx) { return isNew3ds ? kNewResW[idx % 4] : kOldResW[idx % 4]; }
inline int resH(bool isNew3ds, int idx) { return isNew3ds ? kNewResH[idx % 4] : kOldResH[idx % 4]; }
inline const char* resLabel(bool isNew3ds, int idx) {
    return isNew3ds ? kNewResLabels[idx % 4] : kOldResLabels[idx % 4];
}
} // namespace stream_presets

class RommApp3DS {
public:
    RommApp3DS();
    ~RommApp3DS();

    bool init();
    void run();
    void shutdown();

private:
    // Lifecycle & data loading
    static void aptHookCallback(APT_HookType hook, void* param);
    void onAptHook(APT_HookType hook);
    void configureHttpFromSettings();
    void attemptAutoLogin();
    void loadInitialLibrary();
    void loadPlatformRoms(int64_t platformId, const std::string& name, int offset = 0);
    void loadCollectionRoms(int64_t collectionId, const std::string& name);
    void runSearchQuery(const std::string& term);
    void openGameDetail(const LibraryRom& rom);
    void openGameDetailById(int64_t romId);
    void refreshLocalLibrary(bool forceRescanTitles = false);
    void syncPreinstalledTitlesToLocal();
    void refreshBiosStatus();
    void autoDownloadAvailableBios();
    StreamButtonMapping activeStreamMapping() const;

    // Onboarding & Auth
    void startQrDeviceAuth();
    void pollQrDeviceAuthIfActive();
    void performPasswordLogin();
    void performLogout();

    // Game Actions (Retro Play/Download, 3DS Install/Launch/SaveSync, DS Install/Launch/SaveSync)
    bool downloadRetroRomToCache(
        const RomDetail& rom,
        const std::string& progressPrefix,
        std::string& outRomPath,
        std::string& errorOut,
        bool& outCancelled
    );
    void downloadRetroGame();
    void runBatchDownload(const std::vector<LibraryRom>& sourceList);
    void launchRetroGame(
        const std::string& saveSlot,
        bool startFresh,
        int64_t specificServerSaveId = 0,
        const std::string& specificServerUpdatedAt = "",
        const std::string& specificServerFileName = ""
    );
    void install3dsGame();
    void launchInstalled3dsGame();
    void doLaunch3dsTitleNow();
    void sync3dsGameSave();
    void uninstall3dsGame();
    void installNdsGame();
    void launchInstalledNdsGame();
    void doLaunchNdsNow();
    void syncNdsGameSave();
    void openSavePicker();
    void handleConflictResolution(ConflictChoice choice);

    // Emulation Pause Menu actions
    void finishEmulationAndExit(bool syncSave);
    void syncActiveEmuSaveNow();

    // Remote Container Streaming actions (New 3DS H.264 mvdstd + Opus)
    void launchRemoteStream();
    void finishStreamingAndExit(bool saveAndExit);
    void handleStreamingInput(u32 kDown, u32 kHeld, float tx, float ty, bool tap, bool touchHeld, const circlePosition& cpad, const circlePosition& cstick);
    void renderBottomStreaming();

    // Input handling
    void handleInput(u32 kDown, u32 kHeld, const touchPosition& touch, bool touchPressed, bool touchHeld, const circlePosition& cpad, const circlePosition& cstick);
    void handleOnboardingInput(u32 kDown, float tx, float ty, bool tap);
    void handleLibraryInput(u32 kDown, float tx, float ty, bool tap, const circlePosition& cpad, const circlePosition& cstick);
    void handleGameDetailInput(u32 kDown, u32 kHeld, float tx, float ty, bool tap, bool touchHeld, const circlePosition& cpad, const circlePosition& cstick);
    void handleEmulatingInput(u32 kDown, u32 kHeld, float tx, float ty, bool tap, const circlePosition& cpad);
    void handleModalInput(u32 kDown, float tx, float ty, bool tap);
    bool isPlatformPlayable(const std::string& slug) const;
    void filterVisibleRoms(std::vector<LibraryRom>& roms) const;

    // Rendering (defined in romm_app_render.cpp)
    void setTopScreenWideMode(bool wide);
    void renderFrame(bool nonBlocking = false);
    void renderTopEye(C3D_RenderTarget* target, float iod);
    void renderTopOnboarding(C3D_RenderTarget* target, float iod);
    void renderTopLibraryShowcase(C3D_RenderTarget* target, float iod);
    void renderTopGameDetail3D(C3D_RenderTarget* target, float iod);
    void renderTopStatusBar(float stereoShift);
    void renderBottomScreen();
    void renderBottomOnboarding();
    void renderBottomTabBar();
    void renderBottomHome();
    void renderBottomPlatforms();
    void renderBottomRomList(const std::string& header, const std::vector<LibraryRom>& roms, int total, int& selectedIdx, int& scrollIdx, bool canPaginate);
    void renderBottomCollections();
    void renderBottomSearch();
    void renderBottomLocal();
    void renderBottomSettings();
    void renderBottomGameDetail();
    void renderBottomEmulating();
    void renderBottomModal();

    // Drawing helpers (in romm_app_render.cpp)
    void drawText(float x, float y, float z, float scale, ColorRGBA color, const std::string& text, float maxWidth = 0.0f);
    void drawTextCentered(float cx, float y, float z, float scale, ColorRGBA color, const std::string& text);
    void drawButton(const TouchRect& r, const std::string& label, bool focused, ColorRGBA bg, ColorRGBA fg);
    void drawProgressOverlayFrame(const std::string& title, const std::string& stage, float progress01, const std::string& detail, bool forceRedraw = true);
    void runWithSpinner(const std::string& title, const std::string& stage, float progress01, const std::string& detail, std::function<void()> work);
    void showToast(const std::string& msg, int durationFrames = 180);

    // Core subsystems
    StorageManager storage_;
    CurlHttpClient http_;
    RommApiClient api_;
    SaveSyncCoordinator saveSync_;
    TextureCache3DS texCache_;
    Box3DRenderer box3d_;
    EmuSession3DS emu_;
    StreamSession3DS stream_;
    StreamingConfig streamingConfig_;

    // Active streaming UI state
    bool streamPaused_ = false;
    bool streamWaitForNeutralInput_ = false;
    bool streamWaitForTouchRelease_ = false;
    bool streamTouchL3_ = false;
    bool streamTouchR3_ = false;
    bool streamLockL3_ = false;
    bool streamLockR3_ = false;
    bool streamTouchZL_ = false;
    bool streamTouchZR_ = false;
    bool streamLockZL_ = false;
    bool streamLockZR_ = false;
    bool streamTouchRStick_ = false;
    s16 streamTouchRStickX_ = 0; // -140..+140 (matches C-Stick scale)
    s16 streamTouchRStickY_ = 0; // -140..+140 (+up, matches C-Stick convention)
    bool streamBottomDirty_ = false;
    int streamPauseSel_ = 0;
    int streamStateSlot_ = 1;
    int streamBitrateIdx_ = 3; // Adjusted for Old 3DS in init()
    int streamResIdx_ = 0;
    int streamTargetFps_ = 60; // Adjusted to 30 for Old 3DS in init()
    bool streamStretchFull_ = false;
    bool topWideMode_ = false;

    AppSettings settings_;
    SystemTelemetry telemetry_;
    u32 telemetryFrameCounter_ = 0;

    // Graphics targets & text buffer
    C3D_RenderTarget* topLeft_ = nullptr;
    C3D_RenderTarget* topRight_ = nullptr;
    C3D_RenderTarget* bottom_ = nullptr;
    C2D_TextBuf textBuf_ = nullptr;

    // App Navigation State
    AppScreen screen_ = AppScreen::Onboarding;
    AppScreen returnScreen_ = AppScreen::Library;
    MainTab activeTab_ = MainTab::Home;
    ActiveModal modal_ = ActiveModal::None;
    bool running_ = true;
    bool shutDown_ = false;
    bool aptHookRegistered_ = false;
    aptHookCookie aptHookCookie_{};

    // Onboarding state
    std::string inputServerUrl_;
    std::string inputUsername_;
    std::string inputPassword_;
    std::string onboardingError_;
    int onboardingFocus_ = 0;
    bool qrActive_ = false;
    DeviceAuthInitInfo qrInfo_;
    QrMatrix qrMatrix_;
    u64 qrNextPollMs_ = 0;

    // Library data
    std::vector<PlatformSummary> platforms_;
    std::vector<LibraryRom> continuePlaying_;
    std::vector<LibraryRom> recentlyAdded_;
    std::vector<CollectionSummary> collections_;
    std::vector<LibraryRom> platformRoms_;
    int platformRomsTotal_ = 0;
    int platformRomsOffset_ = 0;
    int64_t currentPlatformId_ = 0;
    std::string currentPlatformName_;

    std::vector<LibraryRom> collectionRoms_;
    int64_t currentCollectionId_ = 0;
    std::string currentCollectionName_;

    std::string searchQuery_;
    std::vector<LibraryRom> searchResults_;
    int searchTotal_ = 0;

    std::vector<CachedRomRecord> localRoms_;
    std::unordered_set<int64_t> localRomIds_;

    // Multi-select batch download state (Platform & Collection ROM lists)
    bool batchSelectMode_ = false;
    std::unordered_set<int64_t> batchSelectedRomIds_;

    // Selection & scroll indices
    int homeShelf_ = 0; // 0 = Continue Playing, 1 = Recently Added, 2 = Local Installed
    int homeSel_ = 0;
    int homeScroll_ = 0;
    int platSel_ = 0;
    int platScroll_ = 0;
    int platRomSel_ = 0;
    int platRomScroll_ = 0;
    int colSel_ = 0;
    int colScroll_ = 0;
    int colRomSel_ = 0;
    int colRomScroll_ = 0;
    int searchSel_ = 0;
    int searchScroll_ = 0;
    int localSel_ = 0;
    int localScroll_ = 0;
    int settingsSel_ = 0;
    int settingsScroll_ = 0;

    // Game Detail & 3D Box Interactive state
    RomDetail detail_;
    bool detailLoaded_ = false;
    bool detail3dsInstalled_ = false;
    uint64_t detail3dsTitleId_ = 0;
    FS_MediaType detail3dsMediaType_ = MEDIATYPE_SD;
    bool detailNdsInstalled_ = false;
    std::string detailNdsPath_;
    bool detailRetroCached_ = false;
    bool detailIsFavorite_ = false;
    int detailActionSel_ = 0;

    // Interactive 3D game case rotation/zoom state
    float boxRotY_ = 0.35f;
    float boxRotX_ = 0.08f;
    float boxZoom_ = 1.0f;
    bool boxAutoSpin_ = true;
    float listBoxRotY_ = 0.28f;
    float listBoxRotX_ = 0.06f;
    bool listBoxManualSpin_ = false;
    int64_t listBoxRomId_ = 0;
    float listBoxFocusTime_ = 0.0f;
    bool dspHintShown_ = false;
    bool showScreenshotMode_ = false;
    int screenshotIdx_ = 0;
    bool touchDraggingBox_ = false;
    float lastTouchX_ = 0.0f;
    float lastTouchY_ = 0.0f;
    float animTime_ = 0.0f;
    int controlsRemapScroll_ = 0;
    int streamRemapSel_ = 0;
    int streamRemapScroll_ = 0;

    // Save Picker & Conflict state
    std::vector<ServerSaveInfo> detailServerSaves_;
    int savePickerSel_ = 0;
    int savePickerScroll_ = 0;
    SaveConflictInfo pendingConflict_;
    std::string pendingConflictLocalPath_;
    std::string pendingConflictUploadName_;
    std::string pendingConflictEmuTag_;
    bool pendingConflictIs3ds_ = false;
    bool pendingConflictLaunch3ds_ = false;
    bool pendingConflictLaunchNds_ = false;
    uint64_t pendingConflict3dsTid_ = 0;
    uint64_t last3dsSyncWarnTid_ = 0;
    u64 last3dsSyncWarnMs_ = 0;

    // BIOS manager state
    struct BiosRow {
        std::string fileName;
        std::string systemLabel;
        bool required;
        bool installed;
        int64_t firmwareId = 0;
    };
    std::vector<BiosRow> biosRows_;
    int biosSel_ = 0;

    // Emulation Pause & State
    bool emuPaused_ = false;
    bool emuFastForward_ = false;
    int emuPauseSel_ = 0;
    int emuStateSlot_ = 0;
    int texCacheBusyHold_ = 0;
    int videoOptSel_ = 0;
    int controlsRemapSel_ = 0;
    std::string activeSaveSlot_ = kDefaultSaveSlot;
    std::string activeSessionStartIso_;

    // Toast notification
    std::string toastText_;
    int toastFrames_ = 0;

    // Progress overlay state (rendered synchronously during blocking transfers)
    std::string progressTitle_;
    std::string progressStage_;
    std::string progressDetail_;
    float progressValue_ = 0.0f;
};

} // namespace romm3ds
