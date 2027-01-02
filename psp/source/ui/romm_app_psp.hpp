#pragma once

#include "controls_menu.hpp"
#include "gamepad_keyboard.hpp"
#include "gu_graphics.hpp"
#include "texture_cache_psp.hpp"
#include "../platform/platform_psp.hpp"
#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/http_client.hpp"
#include "rommpsp/qr_code.hpp"
#include "rommpsp/romm_api.hpp"
#include "rommpsp/romm_theme.hpp"
#include "rommpsp/romm_types.hpp"
#include "rommpsp/save_sync.hpp"
#include "rommpsp/storage.hpp"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace rommpsp {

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
    PopsSetup,
    StreamRecovery,
    EmulatorManager,
    BiosManager
};

enum class KeyboardTarget {
    None,
    ServerUrl,
    Username,
    Password,
    Search
};

class RommAppPSP {
public:
    RommAppPSP();
    ~RommAppPSP();

    bool init(int argc, char* argv[]);
    void run();
    void shutdown();

private:
    // Lifecycle & data loading
    void configureHttpFromSettings();
    void attemptAutoLogin();
    void handlePendingReturnSync();
    bool loadInitialLibrary();
    void loadPlatformRoms(int64_t platformId, const std::string& name, int offset = 0);
    void loadCollectionRoms(int64_t collectionId, const std::string& name);
    void runSearchQuery(const std::string& term);
    void openGameDetail(const LibraryRom& rom);
    void openLocalRomDetail(const LocalScannedRom& local);
    void refreshDetailStatusCache();
    void refreshLocalLibrary();
    void backfillLocalCoverArtFromLoaded();
    void pumpFocusedLocalCoverArt();
    void refreshCoverCacheSize();
    void refreshEmulatorStatus();
    void refreshBiosList();
    bool isPlatformVisible(const std::string& slug) const;
    void filterVisibleRoms(std::vector<LibraryRom>& roms) const;
    void rebuildVisibleLibrary();

    // Auth & Wi-Fi
    bool ensureWifi();
    void enterOfflineMode(const std::string& reason);
    void startQrDeviceAuth();
    void pollQrDeviceAuthIfActive();
    void performPasswordLogin();
    void performLogout();

    // Game actions
    bool isDetailPlayableLocally() const;
    bool canStreamDetail() const;
    void ensureRequiredBiosForEmulator(const EmulatorDescriptor& emu);
    void playOrLaunchDetailGame(
        const std::string& saveSlot = kDefaultSaveSlot,
        bool startFresh = false,
        int64_t specificServerSaveId = 0
    );
    void launchDetailGame(const std::string& saveSlot, int64_t deferredPopsSaveId = 0);
    void recordGameLaunch(const std::string& saveSlot);
    enum class StreamAction { Start, Reconnect, Restart };
    void streamDetailGame(StreamAction action = StreamAction::Start);
    bool waitForStreamPoll();
    bool installDetailRom();
    void deleteDetailLocalRom();
    void syncDetailSaveNow();
    void openSavePicker();
    void handleConflictResolution(ConflictChoice choice);
    void toggleFavoriteDetail();

    // Input handlers
    void handleInput(uint32_t kDown, uint32_t kHeld, int8_t analogX, int8_t analogY);
    void handleOnboardingInput(uint32_t kDown);
    void handleLibraryInput(uint32_t kDown);
    void handleGameDetailInput(uint32_t kDown, int8_t analogX, int8_t analogY);
    void handleModalInput(uint32_t kDown);

    // Rendering (in romm_app_psp_render.cpp)
    void renderFrame();
    void renderHeaderBar(const RommPalette& pal);
    void renderOnboarding(const RommPalette& pal);
    void renderLibrary(const RommPalette& pal);
    void renderRomListSplit(
        const RommPalette& pal,
        const std::string& header,
        const std::vector<LibraryRom>& roms,
        int total,
        int& selIdx,
        int& scrollIdx,
        bool canPaginate
    );
    void renderShowcasePane(const RommPalette& pal, const LibraryRom* rom);
    void renderPlatformsTab(const RommPalette& pal);
    void renderCollectionsTab(const RommPalette& pal);
    void renderSearchTab(const RommPalette& pal);
    void renderLocalTab(const RommPalette& pal);
    void renderSettingsTab(const RommPalette& pal);
    void renderGameDetail(const RommPalette& pal);
    void renderModal(const RommPalette& pal);

    void drawProgressOverlayFrame(const std::string& title, const std::string& stage, float progress01, const std::string& detail);
    void showToast(const std::string& msg, int durationFrames = 180);
    bool pollCancelButtonDuringTransfer();

    // Subsystems
    GuGraphics gfx_;
    StorageManager storage_;
    CurlHttpClient http_;
    RommApiClient api_;
    SaveSyncCoordinator saveSync_;
    TextureCachePSP texCache_;
    GamepadKeyboard keyboard_;

    AppSettings settings_;
    PspTelemetry telemetry_;
    std::string selfEbootPath_;
    std::string storageRoot_ = "ms0:";

    // Navigation
    AppScreen screen_ = AppScreen::Onboarding;
    AppScreen returnScreen_ = AppScreen::Library;
    MainTab activeTab_ = MainTab::Home;
    ActiveModal modal_ = ActiveModal::None;
    KeyboardTarget kbTarget_ = KeyboardTarget::None;

    // Onboarding state
    std::string inputServerUrl_;
    std::string inputUsername_;
    std::string inputPassword_;
    int onboardingFocus_ = 0; // 0:URL 1:User 2:Pass 3:SignIn 4:QR 5:TLS 6:Offline
    bool qrAuthActive_ = false;
    DeviceAuthInitInfo qrInfo_;
    QrMatrix qrMatrix_;
    int qrPollCountdown_ = 0;
    std::string onboardingStatus_;

    // Library data (raw unfiltered caches enable 0 ms instant "Show Unsupported Platforms" toggling!)
    bool offlineMode_ = false;
    bool autoReconnect_ = true;
    bool reconnectFailed_ = false;
    StreamingConfig streamingConfig_;
    int homeShelfIdx_ = 0; // 0 = Continue Playing, 1 = Recently Added
    std::vector<LibraryRom> allContinueRoms_;
    std::vector<LibraryRom> allRecentRoms_;
    std::vector<PlatformSummary> allPlatforms_;
    std::vector<LibraryRom> continueRoms_;
    std::vector<LibraryRom> recentRoms_;
    std::vector<PlatformSummary> platforms_;
    std::vector<CollectionSummary> collections_;
    std::vector<LibraryRom> platformRoms_;
    int platformRomsTotal_ = 0;
    int64_t currentPlatformId_ = 0;
    std::string currentPlatformName_;
    int platformOffset_ = 0;

    std::vector<LibraryRom> collectionRoms_;
    int64_t currentCollectionId_ = 0;
    std::string currentCollectionName_;

    std::string searchQuery_;
    std::vector<LibraryRom> searchResults_;
    int searchTotal_ = 0;

    std::vector<LocalScannedRom> localScanned_;
    std::vector<CachedRomRecord> cachedRoms_;
    std::unordered_set<int64_t> attemptedLocalCoverIds_;
    std::unordered_set<std::string> attemptedLocalCoverPaths_;
    int64_t cachedCoverBytes_ = 0;
    std::unordered_set<int64_t> favoriteRomIds_;
    int64_t favoritesCollectionId_ = 0;

    // List cursors & scroll offsets
    int homeSel_ = 0, homeScroll_ = 0;
    int platSel_ = 0, platScroll_ = 0;
    int collSel_ = 0, collScroll_ = 0;
    int platRomSel_ = 0, platRomScroll_ = 0;
    int collRomSel_ = 0, collRomScroll_ = 0;
    int searchSel_ = 0, searchScroll_ = 0;
    int localSel_ = 0, localScroll_ = 0;
    static constexpr int kSettingsItemCount = 12;
    int settingsSel_ = 0, settingsScroll_ = 0;
    ControlsMenu controls_;

    // Game detail state
    RomDetail detail_;
    std::string detailLocalPath_;
    std::string detailDiscId_;
    bool detailIsFavorite_ = false;
    int detailActionIdx_ = 0;

    // Modals state
    std::vector<ServerSaveInfo> savePickerList_;
    int savePickerSel_ = 0;
    int64_t setupSaveId_ = 0;
    std::string setupSlot_;
    SaveConflictInfo activeConflict_;
    std::string conflictLocalPath_;
    std::string conflictUploadName_;
    std::string conflictEmulatorTag_;
    int conflictSel_ = 0;
    StreamingSessionClaim recoverableStream_;
    int recoverySel_ = 0;

    std::vector<EmulatorInstallStatus> emuStatusList_;
    int emuMgrSel_ = 0, emuMgrScroll_ = 0;

    std::vector<FirmwareInfo> biosList_;
    int biosMgrSel_ = 0, biosMgrScroll_ = 0;

    // Toast & telemetry tick
    std::string toastMsg_;
    int toastFrames_ = 0;
    int telemetryTick_ = 0;
    uint32_t prevButtons_ = 0;
    uint32_t repeatMask_ = 0;
    int repeatTimer_ = 0;
};

} // namespace rommpsp
