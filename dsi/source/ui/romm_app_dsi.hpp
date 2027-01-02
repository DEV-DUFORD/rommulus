#pragma once

#include "fb_graphics.hpp"
#include "stream_controls_menu.hpp"
#include "texture_cache_dsi.hpp"
#include "touch_keyboard.hpp"
#include "../platform/platform_dsi.hpp"
#include "rommdsi/emulator_registry.hpp"
#include "rommdsi/http_client.hpp"
#include "rommdsi/qr_code.hpp"
#include "rommdsi/romm_api.hpp"
#include "rommdsi/romm_theme.hpp"
#include "rommdsi/romm_types.hpp"
#include "rommdsi/save_sync.hpp"
#include "rommdsi/storage.hpp"
#include "rommdsi/stream.hpp"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace rommdsi {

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
    GameDetail
};

enum class ActiveModal {
    None,
    SavePicker,
    SaveConflict,
    EmulatorManager,
    BiosManager,
    StreamControls
};

enum class KeyboardTarget {
    None,
    ServerUrl,
    Username,
    Password,
    Search
};

class RommAppDSi {
public:
    RommAppDSi();
    ~RommAppDSi();

    bool init(int argc, char* argv[]);
    void run();
    void shutdown();

private:
    // Lifecycle & data loading
    void initVideoEngines();
    void configureHttpFromSettings();
    void attemptAutoLogin();
    void handlePendingReturnSync();
    void loadInitialLibrary();
    void loadPlatformRoms(int64_t platformId, const std::string& name, int offset = 0);
    void loadCollectionRoms(int64_t collectionId, const std::string& name);
    void runSearchQuery(const std::string& term);
    void openGameDetail(const LibraryRom& rom);
    bool openGameDetailById(int64_t romId);
    void refreshDetailStatusCache();
    void refreshLocalLibrary();
    void refreshEmulatorStatus();
    void refreshBiosList();
    bool isPlatformVisible(const std::string& slug) const;
    bool canStreamDetail() const;
    void streamDetail();
    void runStreamSession();
    void drawStreamControls(const stream::StreamStats& stats, bool audioEnabled, bool playing,
                            stream::HudMode hud, const stream::TouchDeckState& deckState,
                            const stream::TouchShoulders& shoulders, bool statsOnly = false);
    void drawStreamStick(const stream::TouchRect& pad, const stream::TouchDeckState& state,
                         int previousX, int previousY);
    void drawStreamMenu(int sel, bool audioEnabled, stream::HudMode hud,
                        stream::TouchDeck deck, bool controlsLoadFailed);
    void drawStreamDimmed();
    void filterVisibleRoms(std::vector<LibraryRom>& roms) const;

    // Onboarding & Auth
    bool ensureWifiForAuth();
    void startQrDeviceAuth();
    void pollQrDeviceAuthIfActive();
    void performPasswordLogin();
    void performLogout();

    // Game actions (Download, Save Sync, Launch via nds-bootstrap or Third-Party Emulator)
    void playOrLaunchDetailGame(const std::string& saveSlot = kDefaultSaveSlot, bool startFresh = false, int64_t specificServerSaveId = 0);
    void downloadDetailRomOnly();
    void deleteDetailLocalRom();
    void syncDetailSaveNow();
    void openSavePicker();
    void handleConflictResolution(ConflictChoice choice);
    void toggleFavoriteDetail();

    // Input handlers
    void handleInput(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap, bool touchHeld);
    void handleOnboardingInput(uint32_t kDown, int tx, int ty, bool tap);
    void handleLibraryInput(uint32_t kDown, int tx, int ty, bool tap);
    void handleGameDetailInput(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap, bool touchHeld);
    void handleModalInput(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap);

    // Rendering (implemented in romm_app_dsi_render.cpp)
    void renderFrame();
    void renderTopScreen();
    void renderTopStatusBar(const RommPalette& pal);
    void renderBottomScreen();
    void renderBottomOnboarding(const RommPalette& pal);
    void renderBottomTabBar(const RommPalette& pal);
    void renderBottomHome(const RommPalette& pal);
    void renderBottomPlatforms(const RommPalette& pal);
    void renderBottomRomList(
        const RommPalette& pal,
        const std::string& header,
        const std::vector<LibraryRom>& roms,
        int total,
        int& selIdx,
        int& scrollIdx,
        bool canPaginate
    );
    void renderBottomCollections(const RommPalette& pal);
    void renderBottomSearch(const RommPalette& pal);
    void renderBottomLocal(const RommPalette& pal);
    void renderBottomSettings(const RommPalette& pal);
    void renderBottomGameDetail(const RommPalette& pal);
    void renderBottomModal(const RommPalette& pal);

    void drawButton(const RectI& r, const std::string& label, bool focused, ColorRGBA bg, ColorRGBA fg);
    void drawProgressOverlayFrame(const std::string& title, const std::string& stage, float progress01, const std::string& detail);
    void showToast(const std::string& msg, int durationFrames = 180);

    // Core subsystems
    StorageManager storage_;
    CurlHttpClient http_;
    RommApiClient api_;
    stream::StreamingConfig streamConfig_;
    SaveSyncCoordinator saveSync_;
    TextureCacheDSi texCache_;
    TouchKeyboard keyboard_;
    StreamControlsMenu streamControlsMenu_;

    AppSettings settings_;
    DsiTelemetry telemetry_;
    std::string selfNdsPath_;

    // Framebuffers (256x192 ABGR1555 each = 96 KB x 2 in DSi's 16 MB RAM)
    std::vector<uint16_t> topHudBuf_;
    std::vector<uint16_t> bottomBuf_;
    FbCanvas topHud_;
    FbCanvas bottomFb_;
    int topHudBg_ = -1;
    int bottomBg_ = -1;

    // Navigation & state
    AppScreen screen_ = AppScreen::Onboarding;
    AppScreen returnScreen_ = AppScreen::Library;
    MainTab activeTab_ = MainTab::Home;
    ActiveModal modal_ = ActiveModal::None;
    KeyboardTarget kbTarget_ = KeyboardTarget::None;
    bool running_ = true;
    uint32_t frameCounter_ = 0;

    // Onboarding
    std::string inputServerUrl_;
    std::string inputUsername_;
    std::string inputPassword_;
    std::string onboardingError_;
    int onboardingFocus_ = 0;
    bool qrActive_ = false;
    DeviceAuthInitInfo qrInfo_;
    QrMatrix qrMatrix_;
    uint32_t qrNextPollFrame_ = 0;

    // Library shelves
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
    std::vector<LocalScannedRom> scannedSdRoms_;
    std::vector<LibraryRom> localDisplayRoms_;
    std::unordered_set<int64_t> localRomIds_;

    // Selection & scroll indices
    int homeShelf_ = 0; // 0 = Continue Playing, 1 = Recently Added, 2 = Local SD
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

    // Game Detail state (cached SD status so renderFrame() does zero 60 Hz SD stat() calls!)
    RomDetail detail_;
    std::string detailLocalPath_;
    bool detailHasLocal_ = false;
    bool detailPlanOk_ = false;
    const EmulatorDescriptor* detailPrimaryEmu_ = nullptr;
    bool detailIsFavorite_ = false;
    int detailActionSel_ = 0;

    // Cached cover cache bytes for Settings (avoid 60 Hz opendir/stat!)
    int64_t cachedCoverBytes_ = 0;
    bool wantWifiOnWake_ = false;

    // Modal state
    std::vector<ServerSaveInfo> savePickerList_;
    int savePickerSel_ = 0;
    int savePickerScroll_ = 0;

    SaveConflictInfo pendingConflict_;
    std::string pendingConflictLocalPath_;
    std::string pendingConflictUploadName_;
    std::string pendingConflictEmuTag_;
    bool pendingConflictLaunchAfter_ = false;
    int conflictSel_ = 0;

    std::vector<EmulatorInstallStatus> emuStatuses_;
    int emuMgrSel_ = 0;
    int emuMgrScroll_ = 0;

    struct BiosItem {
        std::string emuName;
        BiosRequirement req;
        bool installed = false;
        FirmwareInfo matchedFw;
    };
    std::vector<BiosItem> biosItems_;
    int biosMgrSel_ = 0;
    int biosMgrScroll_ = 0;

    // Toast overlay
    std::string toastText_;
    int toastFrames_ = 0;
};

} // namespace rommdsi
