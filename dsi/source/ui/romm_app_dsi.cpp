#include "romm_app_dsi.hpp"
#include "../stream/transport.hpp"
#include "rommdsi/archive_extract.hpp"
#include "rommdsi/rom_match.hpp"
#include "rommdsi/romm_url.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <nds.h>

namespace rommdsi {

namespace {
constexpr int kPageSize = 25;
constexpr int kVisibleListRows = 6;
constexpr int kTabBarHeight = 24;
constexpr int kTabBarY = FbCanvas::kHeight - kTabBarHeight;
} // namespace

RommAppDSi::RommAppDSi()
    : storage_("sd:/_nds/rommulus"),
      http_(),
      api_(http_),
      saveSync_(api_, storage_),
      texCache_(storage_, api_) {}

RommAppDSi::~RommAppDSi() {
    shutdown();
}

void RommAppDSi::initVideoEngines() {
    // Explicitly restore power, LCD orientation, and clear master brightness/blends
    // (recovers cleanly from warm resets after emulators like S8DS that dim/sleep a screen!)
    powerOn(POWER_ALL_2D);
    powerOn(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
    lcdMainOnTop();
    setBrightness(3, 0);
    REG_BLDCNT = 0;
    REG_BLDCNT_SUB = 0;

    // Clean, tear-free dual 256x192 ABGR1555 2D framebuffers (zero 3D GX overhead!):
    //   Main Engine (Top Screen) -> VRAM_A (128 KB)
    //   Sub Engine (Bottom Screen) -> VRAM_C (128 KB)
    //   (Leaves VRAM_D free for nds-bootloader ARM7 staging at 0x06020000!)
    videoSetMode(MODE_5_2D | DISPLAY_BG2_ACTIVE);
    videoSetModeSub(MODE_5_2D | DISPLAY_BG2_ACTIVE);

    vramSetBankA(VRAM_A_MAIN_BG_0x06000000);
    vramSetBankC(VRAM_C_SUB_BG);

    topHudBg_ = bgInit(2, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    bgSetPriority(topHudBg_, 0);

    bottomBg_ = bgInitSub(2, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    bgSetPriority(bottomBg_, 0);

    topHudBuf_.assign(FbCanvas::kWidth * FbCanvas::kHeight, 0);
    bottomBuf_.assign(FbCanvas::kWidth * FbCanvas::kHeight, 0);
    topHud_.setBuffer(topHudBuf_.data());
    bottomFb_.setBuffer(bottomBuf_.data());

    texCache_.init();
}

bool RommAppDSi::init(int argc, char* argv[]) {
    PlatformDSi::initHardware(argc, argv, selfNdsPath_);
    initVideoEngines();

    storage_.ensureDirectories();
    settings_ = storage_.loadSettings();
    if (!selfNdsPath_.empty()) {
        settings_.selfNdsPath = selfNdsPath_;
    } else if (settings_.selfNdsPath.empty()) {
        settings_.selfNdsPath = isDSiMode() ? "sd:/RomMulus.nds" : "fat:/RomMulus.nds";
    } else if (settings_.selfNdsPath.rfind("sd:/sdmc:/", 0) == 0) {
        settings_.selfNdsPath = "sd:/" + settings_.selfNdsPath.substr(10);
    } else if (settings_.selfNdsPath.rfind("sdmc:/", 0) == 0) {
        settings_.selfNdsPath = "sd:/" + settings_.selfNdsPath.substr(6);
    }

    inputServerUrl_ = settings_.serverOrigin;
    inputUsername_ = settings_.username;
    telemetry_ = PlatformDSi::readTelemetry();

    // Connect DSi WPA2/WEP Wi-Fi with live progress overlay
    drawProgressOverlayFrame("RomMulus DSi", "Connecting to Wi-Fi...", 0.25f, "Using DSi System Wi-Fi settings");
    bool wifiOk = PlatformDSi::connectWifi([&](const std::string& st) -> bool {
        scanKeys();
        if (keysDown() & KEY_B) return false;
        drawProgressOverlayFrame("RomMulus DSi", st, 0.45f, "Press B to continue offline");
        return true;
    });

    telemetry_ = PlatformDSi::readTelemetry();
    configureHttpFromSettings();
    refreshLocalLibrary();
    refreshEmulatorStatus();

    if (wifiOk) {
        attemptAutoLogin();
    } else if (!settings_.serverOrigin.empty() && (!settings_.bearerToken.empty() || !settings_.sessionCookie.empty())) {
        // Offline mode: jump straight into Local SD library so already-downloaded games stay playable!
        screen_ = AppScreen::Library;
        activeTab_ = MainTab::Local;
        showToast("Offline mode - showing Local SD library");
    } else {
        screen_ = AppScreen::Onboarding;
        onboardingError_ = "Wi-Fi not connected (check DSi Settings)";
    }

    return true;
}

void RommAppDSi::shutdown() {
    texCache_.shutdown();
    http_.closePersistentHandle();
    PlatformDSi::shutdownHardware();
}

void RommAppDSi::configureHttpFromSettings() {
    api_.setOrigin(settings_.serverOrigin);
    http_.setBearerToken(settings_.bearerToken);
    http_.setSessionCookie(settings_.sessionCookie);
    http_.setAllowInsecureTls(settings_.allowInsecureTls);
    http_.setCaBundlePath(PlatformDSi::caBundlePath());
}

void RommAppDSi::attemptAutoLogin() {
    if (settings_.serverOrigin.empty() || (settings_.bearerToken.empty() && settings_.sessionCookie.empty())) {
        screen_ = AppScreen::Onboarding;
        return;
    }

    drawProgressOverlayFrame("RomMulus DSi", "Verifying RomM session...", 0.65f, settings_.serverOrigin);
    auto me = api_.verifySession();
    if (!me.success) {
        if (me.authExpired) {
            settings_.bearerToken.clear();
            settings_.sessionCookie.clear();
            settings_.deviceId.clear();
            configureHttpFromSettings();
            http_.closePersistentHandle();
            storage_.saveSettings(settings_);
            screen_ = AppScreen::Onboarding;
            onboardingError_ = "Session expired — please sign in again";
            return;
        }
        // Server unreachable right now -> let user still play local SD games!
        screen_ = AppScreen::Library;
        activeTab_ = MainTab::Local;
        showToast("Server offline - Local SD mode");
        return;
    }

    settings_.username = me.value.username;
    settings_.isAdmin = me.value.isAdmin;
    if (settings_.deviceId.empty()) {
        auto dev = api_.registerDevice("Nintendo DSi", settings_.clientDeviceIdentifier);
        if (dev.success) settings_.deviceId = dev.value;
    }
    storage_.saveSettings(settings_);

    // Automatically sync any save modified by nds-bootstrap or a third-party emulator!
    handlePendingReturnSync();

    screen_ = AppScreen::Library;
    loadInitialLibrary();
}

void RommAppDSi::handlePendingReturnSync() {
    auto pend = storage_.loadPendingReturnSync();
    if (!pend || !pend->active) return;
    if (!settings_.autoSyncSaves) {
        if (!settings_.deviceId.empty() && pend->romId > 0) {
            std::string endIso = StorageManager::currentIso8601Utc();
            api_.reportPlaySession(settings_.deviceId, pend->romId, pend->slot, pend->launchedAtIso, endIso, 60000);
        }
        storage_.clearPendingReturnSync();
        return;
    }

    drawProgressOverlayFrame("Auto Save Sync", "Syncing " + pend->romTitle + "...", 0.8f, pend->emulatorTag);
    auto out = saveSync_.processPendingReturnSync(settings_.deviceId);
    if (out.status == SaveSyncOutcomeStatus::UploadedToServer ||
        out.status == SaveSyncOutcomeStatus::DownloadedFromServer) {
        showToast(out.message, 240);
    } else if (out.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
        pendingConflict_ = out.conflict;
        pendingConflictLocalPath_ = pend->savePath;
        pendingConflictUploadName_ = EmulatorRegistry::cloudSaveFileName(
            pend->uploadFileName.empty() ? pend->savePath : pend->uploadFileName
        );
        pendingConflictEmuTag_ = pend->emulatorTag;
        pendingConflictLaunchAfter_ = false;
        conflictSel_ = 0;
        modal_ = ActiveModal::SaveConflict;
        showToast("Save conflict on return - choose version", 240);
    } else if (out.status == SaveSyncOutcomeStatus::OfflineOrFailed && !out.message.empty()) {
        showToast("Sync err: " + out.message, 300);
    }
}

void RommAppDSi::loadInitialLibrary() {
    drawProgressOverlayFrame("RomMulus DSi", "Loading RomM library...", 0.85f, settings_.serverOrigin);

    streamConfig_ = {};
    if (isDSiMode()) {
        auto config = stream::Sessions(http_, settings_.serverOrigin).config();
        if (config.success) streamConfig_ = std::move(config.value);
        else showToast("Streaming unavailable: " + config.errorMessage);
    }
    auto plats = api_.fetchPlatforms();
    if (plats.success) {
        platforms_.clear();
        for (auto& p : plats.value) {
            if (p.romCount > 0 && isPlatformVisible(p.slug)) {
                platforms_.push_back(std::move(p));
            }
        }
        std::sort(platforms_.begin(), platforms_.end(), [](const PlatformSummary& a, const PlatformSummary& b) {
            bool aDs = (EmulatorRegistry::canonicalSystemSlug(a.slug) == "nds");
            bool bDs = (EmulatorRegistry::canonicalSystemSlug(b.slug) == "nds");
            if (aDs != bDs) return aDs;
            bool aPlay = EmulatorRegistry::isPlayablePlatform(a.slug);
            bool bPlay = EmulatorRegistry::isPlayablePlatform(b.slug);
            if (aPlay != bPlay) return aPlay;
            return a.displayName < b.displayName;
        });
    }

    auto cp = api_.fetchContinuePlaying(16);
    if (cp.success) {
        continuePlaying_ = std::move(cp.value.roms);
        filterVisibleRoms(continuePlaying_);
    }

    auto rec = api_.fetchRecentlyAdded(16);
    if (rec.success) {
        recentlyAdded_ = std::move(rec.value.roms);
        filterVisibleRoms(recentlyAdded_);
    }

    auto cols = api_.fetchCollections();
    if (cols.success) {
        collections_ = std::move(cols.value);
    }

    // Default to Recently Added if Continue Playing is empty
    if (continuePlaying_.empty() && !recentlyAdded_.empty()) {
        homeShelf_ = 1;
    }
    homeSel_ = 0; homeScroll_ = 0;
    platSel_ = 0; platScroll_ = 0;
    colSel_ = 0; colScroll_ = 0;
    refreshLocalLibrary();
    cachedCoverBytes_ = storage_.totalCoverCacheBytes();
}

void RommAppDSi::loadPlatformRoms(int64_t platformId, const std::string& name, int offset) {
    int nextOffset = std::max(0, offset);
    drawProgressOverlayFrame(name, "Loading ROMs...", 0.5f, "Page " + std::to_string(nextOffset / kPageSize + 1));
    auto page = api_.fetchRoms(platformId, 0, "", "name", "asc", kPageSize, nextOffset);
    if (page.success) {
        currentPlatformId_ = platformId;
        currentPlatformName_ = name;
        platformRomsOffset_ = nextOffset;
        platformRoms_ = std::move(page.value.roms);
        platformRomsTotal_ = page.value.total;
        platRomSel_ = 0;
        platRomScroll_ = 0;
        screen_ = AppScreen::PlatformRoms;
    } else {
        showToast("Failed loading platform ROMs");
    }
}

void RommAppDSi::loadCollectionRoms(int64_t collectionId, const std::string& name) {
    drawProgressOverlayFrame(name, "Loading Collection...", 0.5f, "");
    auto page = api_.fetchRoms(0, collectionId, "", "name", "asc", 40, 0);
    if (page.success) {
        currentCollectionId_ = collectionId;
        currentCollectionName_ = name;
        collectionRoms_ = std::move(page.value.roms);
        filterVisibleRoms(collectionRoms_);
        colRomSel_ = 0;
        colRomScroll_ = 0;
        screen_ = AppScreen::CollectionRoms;
    } else {
        showToast("Failed loading collection");
    }
}

void RommAppDSi::runSearchQuery(const std::string& term) {
    searchQuery_ = term;
    if (term.empty()) {
        searchResults_.clear();
        searchTotal_ = 0;
        return;
    }
    drawProgressOverlayFrame("Search", "Searching RomM...", 0.5f, term);
    auto page = api_.fetchRoms(0, 0, term, "name", "asc", 30, 0);
    if (page.success) {
        searchResults_ = std::move(page.value.roms);
        filterVisibleRoms(searchResults_);
        searchTotal_ = static_cast<int>(searchResults_.size());
        searchSel_ = 0;
        searchScroll_ = 0;
    } else {
        showToast("Search failed");
    }
}

void RommAppDSi::refreshDetailStatusCache() {
    detailHasLocal_ = !detailLocalPath_.empty() && StorageManager::fileExists(detailLocalPath_);
    auto plan = EmulatorRegistry::planLaunch(
        detail_.platformSlug,
        detailLocalPath_.empty() ? "sd:/roms/x.rom" : detailLocalPath_,
        settings_,
        "sd:"
    );
    detailPlanOk_ = plan.ok;
    detailPrimaryEmu_ = plan.descriptor
        ? plan.descriptor
        : EmulatorRegistry::primaryEmulatorForPlatform(detail_.platformSlug, settings_);
}

void RommAppDSi::openGameDetail(const LibraryRom& rom) {
    returnScreen_ = screen_;
    if (rom.id > 0 && telemetry_.wifiConnected && !settings_.serverOrigin.empty()) {
        if (openGameDetailById(rom.id)) {
            return;
        }
        // Server unreachable: fall through to local offline detail if ROM is cached on SD!
        if (!storage_.findCachedRom(rom.id).has_value()) {
            return;
        }
    }

    // Offline local ROM detail fallback
    detail_ = RomDetail{};
    detail_.id = rom.id;
    detail_.title = rom.title;
    detail_.fsName = rom.fsName;
    detail_.platformSlug = rom.platformSlug;
    detail_.platformDisplayName = rom.platformDisplayName;
    detail_.fileSizeBytes = rom.fileSizeBytes;
    detail_.boxArt = rom.boxArt;
    if (detail_.boxArt.coverSmall.empty()) {
        detail_.boxArt.coverSmall = rom.coverSmallUrl.empty() ? rom.coverUrl : rom.coverSmallUrl;
    }
    if (detail_.boxArt.coverLarge.empty()) {
        detail_.boxArt.coverLarge = rom.coverUrl;
    }
    detailIsFavorite_ = false;

    detailLocalPath_.clear();
    if (rom.id > 0) {
        if (auto cached = storage_.findCachedRom(rom.id)) {
            detailLocalPath_ = cached->localPath;
        }
    } else {
        // Purely local SD-scanned ROM (negative synthetic ID)
        int scanIdx = static_cast<int>(-rom.id - 1);
        if (scanIdx >= 0 && scanIdx < static_cast<int>(scannedSdRoms_.size())) {
            detailLocalPath_ = scannedSdRoms_[static_cast<size_t>(scanIdx)].filePath;
        }
    }

    detailActionSel_ = 0;
    refreshDetailStatusCache();
    screen_ = AppScreen::GameDetail;
}

bool RommAppDSi::openGameDetailById(int64_t romId) {
    drawProgressOverlayFrame("Loading Game", "Fetching metadata...", 0.5f, "ROM #" + std::to_string(romId));
    auto res = api_.fetchRomDetail(romId);
    if (!res.success) {
        showToast("Server unreachable - using local data");
        return false;
    }
    detail_ = std::move(res.value);
    detailLocalPath_.clear();

    // Check cached ROMs index first (ignoring stale unextracted .7z/.zip entries), then pre-existing SD files!
    if (auto cached = storage_.findCachedRom(detail_.id)) {
        if (StorageManager::fileExists(cached->localPath) && !isArchiveExtension(cached->localPath)) {
            detailLocalPath_ = cached->localPath;
            // Backfill coverPath if this ROM was cached before cover URLs were saved
            std::string covUrl = !detail_.boxArt.coverSmall.empty() ? detail_.boxArt.coverSmall : detail_.boxArt.coverLarge;
            if (cached->coverPath.empty() && !covUrl.empty()) {
                CachedRomRecord updated = *cached;
                updated.coverPath = covUrl;
                storage_.upsertCachedRom(updated);
            }
        }
    }
    if (detailLocalPath_.empty()) {
        std::string canonical = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
        float bestScore = 0.0f;
        for (const auto& sc : scannedSdRoms_) {
            if (sc.platformSlug != canonical) continue;
            float s = scoreRomFileMatch(detail_.title, detail_.fsName, sc.fileStem, sc.headerTitle);
            if (s > bestScore) {
                bestScore = s;
                detailLocalPath_ = sc.filePath;
            }
        }
        if (bestScore < 0.85f) detailLocalPath_.clear();
    }

    // Check favorite status
    detailIsFavorite_ = false;
    for (const auto& c : collections_) {
        if (c.isFavorite) {
            if (std::find(c.romIds.begin(), c.romIds.end(), detail_.id) != c.romIds.end()) {
                detailIsFavorite_ = true;
            }
            break;
        }
    }

    detailActionSel_ = 0;
    refreshDetailStatusCache();
    screen_ = AppScreen::GameDetail;
    return true;
}

void RommAppDSi::refreshLocalLibrary() {
    localRoms_ = storage_.loadCachedRoms();
    scannedSdRoms_ = PlatformDSi::scanLocalRoms(settings_);
    localRomIds_.clear();
    localDisplayRoms_.clear();

    auto findCoverInLoadedShelves = [&](int64_t romId) -> std::string {
        const std::vector<LibraryRom>* lists[4] = {&continuePlaying_, &recentlyAdded_, &platformRoms_, &searchResults_};
        for (const auto* lst : lists) {
            for (const auto& item : *lst) {
                if (item.id == romId) {
                    if (!item.coverSmallUrl.empty()) return item.coverSmallUrl;
                    if (!item.coverUrl.empty()) return item.coverUrl;
                }
            }
        }
        return {};
    };

    std::unordered_set<std::string> knownPaths;
    for (const auto& r : localRoms_) {
        localRomIds_.insert(r.romId);
        knownPaths.insert(r.localPath);
        LibraryRom lr;
        lr.id = r.romId;
        lr.title = r.title;
        lr.fsName = r.fsName;
        lr.platformSlug = r.platformSlug;
        lr.platformDisplayName = r.platformDisplayName;
        lr.fileSizeBytes = r.fileSizeBytes;
        std::string cov = r.coverPath;
        if (cov.empty()) cov = findCoverInLoadedShelves(r.romId);
        lr.coverSmallUrl = cov;
        lr.coverUrl = cov;
        localDisplayRoms_.push_back(std::move(lr));
    }

    // Also include pre-existing ROMs found on SD card (e.g. sd:/roms/nds/, sd:/roms/gba/, etc.)
    for (size_t i = 0; i < scannedSdRoms_.size(); ++i) {
        const auto& sc = scannedSdRoms_[i];
        if (knownPaths.count(sc.filePath)) continue;
        LibraryRom lr;
        lr.id = -static_cast<int64_t>(i + 1); // Synthetic negative ID for unlinked local SD ROM
        lr.title = sc.fileStem;
        lr.fsName = sc.fileName;
        lr.platformSlug = sc.platformSlug;
        lr.platformDisplayName = sc.platformSlug;
        lr.fileSizeBytes = sc.fileSizeBytes;
        localDisplayRoms_.push_back(std::move(lr));
    }
}

void RommAppDSi::refreshEmulatorStatus() {
    emuStatuses_ = EmulatorRegistry::inspectInstalledEmulators("sd:");
}

void RommAppDSi::refreshBiosList() {
    biosItems_.clear();
    std::vector<FirmwareInfo> serverFw;
    if (telemetry_.wifiConnected && !settings_.serverOrigin.empty()) {
        drawProgressOverlayFrame("BIOS Manager", "Fetching RomM firmware...", 0.5f, "");
        auto fwRes = api_.fetchFirmware(0);
        if (fwRes.success) serverFw = std::move(fwRes.value);
    }

    for (const auto& emu : EmulatorRegistry::allEmulators()) {
        for (const auto& req : emu.biosRequirements) {
            BiosItem item;
            item.emuName = emu.displayName;
            item.req = req;
            item.installed = StorageManager::fileExists(req.destPath);
            for (const auto& fw : serverFw) {
                std::string lowFw = fw.fileName;
                std::string lowReq = req.fileName;
                for (char& c : lowFw) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                for (char& c : lowReq) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                if (lowFw == lowReq || (lowReq == "gba_bios.bin" && lowFw == "bios.bin")) {
                    item.matchedFw = fw;
                    break;
                }
            }
            biosItems_.push_back(std::move(item));
        }
    }
    biosMgrSel_ = 0;
    biosMgrScroll_ = 0;
}

bool RommAppDSi::isPlatformVisible(const std::string& slug) const {
    if (settings_.showUnsupportedSystems) return true;
    return EmulatorRegistry::isPlayablePlatform(slug) ||
           (settings_.showStreamableGames && streamConfig_.isPlatformStreamable(slug));
}

bool RommAppDSi::canStreamDetail() const {
    return detail_.id > 0 && telemetry_.wifiConnected && streamConfig_.isPlatformStreamable(detail_.platformSlug);
}

void RommAppDSi::filterVisibleRoms(std::vector<LibraryRom>& roms) const {
    if (settings_.showUnsupportedSystems) return;
    roms.erase(
        std::remove_if(roms.begin(), roms.end(), [&](const LibraryRom& r) {
            return !isPlatformVisible(r.platformSlug);
        }),
        roms.end()
    );
}

bool RommAppDSi::ensureWifiForAuth() {
    if (PlatformDSi::isWifiConnected()) {
        telemetry_ = PlatformDSi::readTelemetry();
        return true;
    }
    drawProgressOverlayFrame("Connecting Wi-Fi", "Enabling DSi Wi-Fi...", 0.35f, "Press B to cancel");
    bool ok = PlatformDSi::connectWifi([&](const std::string& st) -> bool {
        scanKeys();
        if (keysDown() & KEY_B) return false;
        drawProgressOverlayFrame("Connecting Wi-Fi", st, 0.5f, "Press B to cancel");
        return true;
    });
    telemetry_ = PlatformDSi::readTelemetry();
    if (ok) {
        texCache_.clearTransientFailures();
        return true;
    }
    onboardingError_ = "Wi-Fi not connected (check DSi Settings)";
    return false;
}

void RommAppDSi::startQrDeviceAuth() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingError_ = norm.errorMessage;
        return;
    }
    if (!ensureWifiForAuth()) return;
    if (norm.origin != settings_.serverOrigin) {
        settings_.deviceId.clear();
    }
    settings_.serverOrigin = norm.origin;
    configureHttpFromSettings();

    drawProgressOverlayFrame("QR Sign-In", "Requesting pairing code...", 0.5f, norm.origin);
    auto init = api_.initiateDeviceAuth("Nintendo DSi", settings_.clientDeviceIdentifier);
    if (!init.success) {
        onboardingError_ = init.errorMessage;
        qrActive_ = false;
        return;
    }
    qrInfo_ = init.value;
    qrMatrix_ = generateQrCode(qrInfo_.verificationUrl);
    qrActive_ = true;
    qrNextPollFrame_ = frameCounter_ + static_cast<uint32_t>(qrInfo_.pollIntervalSeconds * 60);
    onboardingError_.clear();
}

void RommAppDSi::pollQrDeviceAuthIfActive() {
    if (!qrActive_ || screen_ != AppScreen::Onboarding) return;
    if (frameCounter_ < qrNextPollFrame_) return;

    auto res = api_.pollDeviceAuth(qrInfo_.deviceCode);
    if (res.status == DeviceAuthPollStatus::Approved) {
        qrActive_ = false;
        settings_.bearerToken = res.accessToken;
        settings_.sessionCookie.clear();
        if (!res.deviceId.empty()) settings_.deviceId = res.deviceId;
        configureHttpFromSettings();
        auto me = api_.verifySession();
        if (me.success) {
            settings_.username = me.value.username;
            settings_.isAdmin = me.value.isAdmin;
        }
        if (settings_.deviceId.empty()) {
            auto dev = api_.registerDevice("Nintendo DSi", settings_.clientDeviceIdentifier);
            if (dev.success) settings_.deviceId = dev.value;
        }
        storage_.saveSettings(settings_);
        texCache_.clearTransientFailures();
        handlePendingReturnSync();
        activeTab_ = MainTab::Home;
        screen_ = AppScreen::Library;
        loadInitialLibrary();
        showToast("Signed in via QR!");
        return;
    }
    if (res.status == DeviceAuthPollStatus::Pending) {
        qrNextPollFrame_ = frameCounter_ + static_cast<uint32_t>(qrInfo_.pollIntervalSeconds * 60);
        return;
    }
    if (res.status == DeviceAuthPollStatus::SlowDown) {
        qrInfo_.pollIntervalSeconds += 3;
        qrNextPollFrame_ = frameCounter_ + static_cast<uint32_t>(qrInfo_.pollIntervalSeconds * 60);
        return;
    }
    qrActive_ = false;
    onboardingError_ = res.errorMessage.empty() ? "QR pairing expired or denied" : res.errorMessage;
}

void RommAppDSi::performPasswordLogin() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingError_ = norm.errorMessage;
        return;
    }
    if (inputUsername_.empty() || inputPassword_.empty()) {
        onboardingError_ = "Enter username and password";
        return;
    }
    if (!ensureWifiForAuth()) return;

    if (norm.origin != settings_.serverOrigin) {
        settings_.deviceId.clear();
    }
    settings_.serverOrigin = norm.origin;
    settings_.username = inputUsername_;
    configureHttpFromSettings();

    drawProgressOverlayFrame("Signing In", "Authenticating with RomM...", 0.5f, norm.origin);
    auto login = api_.loginWithCredentials(
        inputUsername_, inputPassword_, "Nintendo DSi", settings_.clientDeviceIdentifier
    );
    if (!login.success) {
        onboardingError_ = login.tlsError
            ? "TLS error (enable Insecure TLS for self-signed)"
            : login.errorMessage;
        return;
    }

    settings_.username = login.value.user.username;
    settings_.isAdmin = login.value.user.isAdmin;
    settings_.serverVersion = login.value.heartbeat.version;
    settings_.deviceId = login.value.deviceId;
    settings_.bearerToken = login.value.bearerToken;
    settings_.sessionCookie = http_.sessionCookie();
    inputPassword_.clear();
    storage_.saveSettings(settings_);

    texCache_.clearTransientFailures();
    handlePendingReturnSync();
    activeTab_ = MainTab::Home;
    screen_ = AppScreen::Library;
    loadInitialLibrary();
    showToast("Welcome, " + settings_.username + "!");
}

void RommAppDSi::performLogout() {
    streamConfig_ = {};
    settings_.username.clear();
    settings_.bearerToken.clear();
    settings_.sessionCookie.clear();
    settings_.deviceId.clear();
    settings_.isAdmin = false;
    storage_.saveSettings(settings_);
    http_.setBearerToken("");
    http_.setSessionCookie("");
    http_.closePersistentHandle();
    texCache_.clearAll();
    platforms_.clear();
    continuePlaying_.clear();
    recentlyAdded_.clear();
    collections_.clear();
    platformRoms_.clear();
    collectionRoms_.clear();
    searchResults_.clear();
    searchQuery_.clear();
    searchTotal_ = 0;
    platformRomsTotal_ = 0;
    platformRomsOffset_ = 0;
    homeSel_ = 0; homeScroll_ = 0;
    platSel_ = 0; platScroll_ = 0;
    platRomSel_ = 0; platRomScroll_ = 0;
    colSel_ = 0; colScroll_ = 0;
    colRomSel_ = 0; colRomScroll_ = 0;
    searchSel_ = 0; searchScroll_ = 0;
    localSel_ = 0; localScroll_ = 0;
    settingsSel_ = 0; settingsScroll_ = 0;
    activeTab_ = MainTab::Home;
    onboardingError_.clear();
    inputUsername_.clear();
    inputPassword_.clear();
    qrActive_ = false;
    screen_ = AppScreen::Onboarding;
    showToast("Signed out");
}

void RommAppDSi::playOrLaunchDetailGame(
    const std::string& saveSlot,
    bool startFresh,
    int64_t specificServerSaveId
) {
    if (!EmulatorRegistry::isPlayablePlatform(detail_.platformSlug)) {
        showToast("Unsupported platform on DSi");
        return;
    }

    // 1. Ensure emulator binary is installed on SD before downloading ROM
    auto prePlan = EmulatorRegistry::planLaunch(detail_.platformSlug, "sd:/roms/check.rom", settings_, "sd:");
    if (!prePlan.ok) {
        showToast(prePlan.errorMessage, 240);
        refreshEmulatorStatus();
        emuMgrSel_ = 0;
        emuMgrScroll_ = 0;
        modal_ = ActiveModal::EmulatorManager;
        return;
    }

    // 2. Download ROM if not already on SD card
    if (detailLocalPath_.empty() || !StorageManager::fileExists(detailLocalPath_)) {
        if (detail_.id <= 0 || !telemetry_.wifiConnected || settings_.serverOrigin.empty()) {
            showToast(detail_.id <= 0 ? "ROM not on SD (not linked to RomM)" : "Connect Wi-Fi to download ROM");
            return;
        }
        std::string installedPath;
        std::string err;
        bool ok = PlatformDSi::installRomFromRomm(
            api_, storage_, settings_, detail_,
            [&](const std::string& stage, float frac, const std::string& det) -> bool {
                scanKeys();
                if (keysDown() & KEY_B) return false;
                drawProgressOverlayFrame(detail_.title, stage, frac, det);
                return true;
            },
            installedPath, err
        );
        if (!ok) {
            showToast(err.empty() ? "Install failed" : err, 240);
            return;
        }
        detailLocalPath_ = installedPath;

        CachedRomRecord rec;
        rec.romId = detail_.id;
        rec.title = detail_.title;
        rec.fsName = detail_.fsName;
        rec.platformSlug = detail_.platformSlug;
        rec.platformDisplayName = detail_.platformDisplayName;
        rec.localPath = installedPath;
        rec.coverPath = !detail_.boxArt.coverSmall.empty() ? detail_.boxArt.coverSmall : detail_.boxArt.coverLarge;
        rec.fileSizeBytes = StorageManager::fileSize(installedPath);
        rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
        rec.isInstalledNds = (EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "nds");
        storage_.upsertCachedRom(rec);
        refreshLocalLibrary();
        refreshDetailStatusCache();
    }

    // 3. Plan exact launch + resolve save path
    auto plan = EmulatorRegistry::planLaunch(detail_.platformSlug, detailLocalPath_, settings_, "sd:");
    if (!plan.ok || !plan.descriptor) {
        showToast(plan.errorMessage, 240);
        return;
    }

    // 4. Sync cloud save DOWN before launching (handle startFresh and explicit Save Picker picks cleanly!)
    if (!plan.savePath.empty()) {
        std::string uploadName = EmulatorRegistry::cloudSaveFileName(plan.savePath);

        if (startFresh) {
            if (detail_.id > 0) saveSync_.backupExistingFile(detail_.id, plan.savePath, "fresh");
            StorageManager::removeFile(plan.savePath);
        } else if (specificServerSaveId > 0) {
            if (!telemetry_.wifiConnected || settings_.serverOrigin.empty()) {
                showToast("Wi-Fi required to download selected save", 240);
                return;
            }
            drawProgressOverlayFrame(detail_.title, "Pulling cloud save...", 0.7f, plan.descriptor->displayName);
            auto pulled = saveSync_.pullServerSave(
                settings_.deviceId, detail_.id, saveSlot, plan.descriptor->emulatorTag,
                specificServerSaveId, plan.savePath
            );
            if (pulled.status != SaveSyncOutcomeStatus::DownloadedFromServer) {
                showToast(pulled.status == SaveSyncOutcomeStatus::AuthExpired
                              ? "Session expired — sign in again"
                              : ("Save pull failed: " + pulled.message), 240);
                return;
            }
        } else if (detail_.id > 0 && telemetry_.wifiConnected && !settings_.deviceId.empty() && settings_.autoSyncSaves) {
            drawProgressOverlayFrame(detail_.title, "Syncing cloud save...", 0.75f, plan.descriptor->displayName);
            auto out = saveSync_.syncSaveFile(
                settings_.deviceId, detail_.id, detail_.title, saveSlot,
                plan.descriptor->emulatorTag, plan.savePath, uploadName
            );
            if (out.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
                pendingConflict_ = out.conflict;
                pendingConflictLocalPath_ = plan.savePath;
                pendingConflictUploadName_ = uploadName;
                pendingConflictEmuTag_ = plan.descriptor->emulatorTag;
                pendingConflictLaunchAfter_ = true;
                conflictSel_ = 0;
                modal_ = ActiveModal::SaveConflict;
                return;
            }
        }
    }

    // 5. Chainload into nds-bootstrap or third-party DS/DSi emulator!
    drawProgressOverlayFrame(
        detail_.title,
        "Launching " + plan.descriptor->displayName + "...",
        0.95f,
        plan.descriptor->strategy == LaunchStrategy::NdsBootstrapRetail ? "QUIT_PATH -> RomMulus" : "Direct argv boot"
    );
    std::string launchErr;
    if (!PlatformDSi::launchPreparedRom(storage_, settings_, detail_, detailLocalPath_, saveSlot, launchErr)) {
        showToast("Launch failed: " + launchErr, 260);
    }
}

void RommAppDSi::downloadDetailRomOnly() {
    if (detail_.id <= 0) {
        showToast("Local-only SD ROM");
        return;
    }
    if (!telemetry_.wifiConnected || settings_.serverOrigin.empty()) {
        showToast("Connect Wi-Fi to download ROM");
        return;
    }
    std::string installedPath;
    std::string err;
    bool ok = PlatformDSi::installRomFromRomm(
        api_, storage_, settings_, detail_,
        [&](const std::string& stage, float frac, const std::string& det) -> bool {
            scanKeys();
            if (keysDown() & KEY_B) return false;
            drawProgressOverlayFrame(detail_.title, stage, frac, det);
            return true;
        },
        installedPath, err
    );
    if (!ok) {
        showToast(err.empty() ? "Download failed" : err, 240);
        return;
    }
    detailLocalPath_ = installedPath;
    CachedRomRecord rec;
    rec.romId = detail_.id;
    rec.title = detail_.title;
    rec.fsName = detail_.fsName;
    rec.platformSlug = detail_.platformSlug;
    rec.platformDisplayName = detail_.platformDisplayName;
    rec.localPath = installedPath;
    rec.coverPath = !detail_.boxArt.coverSmall.empty() ? detail_.boxArt.coverSmall : detail_.boxArt.coverLarge;
    rec.fileSizeBytes = StorageManager::fileSize(installedPath);
    rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
    rec.isInstalledNds = (EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "nds");
    storage_.upsertCachedRom(rec);
    refreshLocalLibrary();
    refreshDetailStatusCache();
    showToast("Downloaded to SD!");
}

void RommAppDSi::deleteDetailLocalRom() {
    if (detailLocalPath_.empty()) return;
    StorageManager::removeFile(detailLocalPath_);
    if (detail_.id > 0) storage_.removeCachedRom(detail_.id);
    detailLocalPath_.clear();
    refreshLocalLibrary();
    refreshDetailStatusCache();
    showToast("Removed ROM from SD (saves kept)");
}

void RommAppDSi::syncDetailSaveNow() {
    if (detail_.id <= 0 || detailLocalPath_.empty()) {
        showToast("Download ROM first to sync save");
        return;
    }
    if (!telemetry_.wifiConnected || settings_.serverOrigin.empty() || settings_.deviceId.empty()) {
        showToast("Sign in online to sync saves");
        return;
    }
    auto plan = EmulatorRegistry::planLaunch(detail_.platformSlug, detailLocalPath_, settings_, "sd:");
    const auto* emu = plan.descriptor ? plan.descriptor : EmulatorRegistry::primaryEmulatorForPlatform(detail_.platformSlug, settings_);
    if (!emu || emu->saveLayout == SaveLayout::None) {
        showToast("This platform has no battery SRAM");
        return;
    }
    std::string savPath = EmulatorRegistry::resolveSavePath(*emu, detailLocalPath_, settings_);
    std::string uploadName = EmulatorRegistry::cloudSaveFileName(savPath);

    drawProgressOverlayFrame(detail_.title, "Syncing Save...", 0.6f, emu->displayName);
    auto out = saveSync_.syncSaveFile(
        settings_.deviceId, detail_.id, detail_.title, kDefaultSaveSlot,
        emu->emulatorTag, savPath, uploadName
    );
    if (out.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
        pendingConflict_ = out.conflict;
        pendingConflictLocalPath_ = savPath;
        pendingConflictUploadName_ = uploadName;
        pendingConflictEmuTag_ = emu->emulatorTag;
        pendingConflictLaunchAfter_ = false;
        conflictSel_ = 0;
        modal_ = ActiveModal::SaveConflict;
        return;
    }
    showToast(out.message.empty() ? "Save synced!" : out.message, 200);
}

void RommAppDSi::openSavePicker() {
    if (detail_.id <= 0 || !telemetry_.wifiConnected || settings_.serverOrigin.empty()) {
        showToast("Save picker requires online RomM");
        return;
    }
    drawProgressOverlayFrame(detail_.title, "Loading cloud saves...", 0.5f, "");
    auto res = api_.fetchSavesForRom(detail_.id);
    if (!res.success) {
        showToast("Could not fetch cloud saves");
        return;
    }
    savePickerList_ = std::move(res.value);
    savePickerSel_ = 0;
    savePickerScroll_ = 0;
    modal_ = ActiveModal::SavePicker;
}

void RommAppDSi::handleConflictResolution(ConflictChoice choice) {
    modal_ = ActiveModal::None;
    drawProgressOverlayFrame(pendingConflict_.romTitle, "Resolving save conflict...", 0.6f,
                             choice == ConflictChoice::KeepLocal ? "Uploading local" : "Pulling cloud");
    auto out = saveSync_.resolveConflict(
        settings_.deviceId, pendingConflict_, pendingConflictEmuTag_,
        pendingConflictLocalPath_, pendingConflictUploadName_, choice
    );
    showToast(out.message.empty() ? "Conflict resolved" : out.message, 200);

    bool resolved = (out.status == SaveSyncOutcomeStatus::UploadedToServer ||
                     out.status == SaveSyncOutcomeStatus::DownloadedFromServer ||
                     out.status == SaveSyncOutcomeStatus::SyncedUpToDate);
    if (resolved) {
        if (auto pend = storage_.loadPendingReturnSync();
            pend && pend->active && pend->romId == pendingConflict_.romId) {
            storage_.clearPendingReturnSync();
        }
    }

    if (pendingConflictLaunchAfter_ && resolved) {
        pendingConflictLaunchAfter_ = false;
        std::string launchErr;
        if (!PlatformDSi::launchPreparedRom(storage_, settings_, detail_, detailLocalPath_, pendingConflict_.slot, launchErr)) {
            showToast("Launch failed: " + launchErr, 240);
        }
    }
}

void RommAppDSi::toggleFavoriteDetail() {
    if (detail_.id <= 0 || !telemetry_.wifiConnected || settings_.serverOrigin.empty()) {
        showToast("Favorites require online RomM");
        return;
    }
    bool next = !detailIsFavorite_;
    auto res = api_.toggleFavoriteCollection(detail_.id, next);
    if (res.success) {
        detailIsFavorite_ = next;
        showToast(next ? "Added to Favorites" : "Removed from Favorites");
        auto cols = api_.fetchCollections();
        if (cols.success) {
            collections_ = std::move(cols.value);
            colSel_ = std::min(colSel_, std::max(0, static_cast<int>(collections_.size()) - 1));
            colScroll_ = std::min(colScroll_, std::max(0, static_cast<int>(collections_.size()) - kVisibleListRows));
        }
    } else {
        showToast("Favorite update failed");
    }
}

void RommAppDSi::run() {
    // Disable ARM7 uncoordinated auto-sleep so closing the DSi lid never pulls IRQs out
    // from under an active dswifi WPA2 + lwIP connection! We handle KEY_LID cleanly below.
    disableSleep();
    keysSetRepeat(18, 5); // ~0.30s initial hold delay, then 12 rows/sec smooth repeat
    bool prevTouch = false;
    int lidClosedFrames = 0;
    while (running_) {
        ++frameCounter_;
        scanKeys();
        uint32_t kDown = keysDown();
        uint32_t kRepeat = keysDownRepeat();
        uint32_t kHeld = keysHeld();

        // Coordinated Wi-Fi-safe hardware sleep when the DSi lid is closed (~0.25s debounce)
        if (kHeld & KEY_LID) {
            if (++lidClosedFrames >= 15) {
                lidClosedFrames = 0;
                wantWifiOnWake_ = wantWifiOnWake_ || PlatformDSi::isWifiConnected();
                http_.closePersistentHandle();
                // Always power down DSi Atheros Wi-Fi (waits for ath6k_deinit_hw() + irqDisableAUX(IRQ_WIFI_SDIO))
                // so DSi REG_IE2 cannot immediately wake ARM7 back out of swiSleep()!
                PlatformDSi::disconnectWifi();

                // Re-check lid state after radio teardown so reopening quickly never sleeps with lid open!
                scanKeys();
                if (keysHeld() & KEY_LID) {
                    powerOff(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
                    // Keep ARM7 auto-sleep disabled (PM_REQ_SLEEP from ARM9 always runs swiSleep() directly
                    // without racing ARM7 inputGetAndSend()).
                    systemSleep();

                    // Wait a few VBlanks for ARM7 to send fresh post-wake REG_KEYXY
                    for (int i = 0; i < 10; ++i) {
                        scanKeys();
                        swiWaitForVBlank();
                    }
                    // If a stray IRQ woke ARM7 while lid is still closed, wait quietly with backlights off
                    // instead of spamming FIFO_PM!
                    while (keysHeld() & KEY_LID) {
                        scanKeys();
                        swiWaitForVBlank();
                    }
                }

                // Restore display power & backlights cleanly after wake
                powerOn(POWER_ALL_2D);
                powerOn(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
                lcdMainOnTop();
                setBrightness(3, 0);
                for (int i = 0; i < 6; ++i) {
                    scanKeys();
                    swiWaitForVBlank();
                }
                if (wantWifiOnWake_ && !(keysHeld() & KEY_LID)) {
                    bool userCancelled = false;
                    drawProgressOverlayFrame("Waking Up", "Reconnecting DSi Wi-Fi...", 0.5f, "");
                    if (PlatformDSi::connectWifi([&](const std::string& st) -> bool {
                            scanKeys();
                            if (keysDown() & KEY_B) { userCancelled = true; return false; }
                            if (keysHeld() & KEY_LID) return false;
                            drawProgressOverlayFrame("Waking Up", st, 0.7f, "B: offline");
                            return true;
                        })) {
                        wantWifiOnWake_ = false;
                        texCache_.clearTransientFailures();
                    } else if (userCancelled) {
                        wantWifiOnWake_ = false;
                    }
                }
                telemetry_ = PlatformDSi::readTelemetry();
                scanKeys();
                prevTouch = (keysHeld() & KEY_TOUCH) != 0;
                continue;
            }
        } else {
            lidClosedFrames = 0;
        }

        // Allow smooth D-Pad hold-to-repeat while keeping action buttons (A/B/X/Y/L/R/START) single-press!
        uint32_t kNav = kDown | (kRepeat & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT));

        touchPosition tp{};
        touchRead(&tp);
        bool touchHeld = (kHeld & KEY_TOUCH) != 0;
        bool tap = touchHeld && !prevTouch;
        prevTouch = touchHeld;

        if ((frameCounter_ % 60) == 0) {
            telemetry_ = PlatformDSi::readTelemetry();
        }

        if (toastFrames_ > 0) --toastFrames_;

        pollQrDeviceAuthIfActive();
        handleInput(kNav, kHeld, tp.px, tp.py, tap, touchHeld);

        // Only fetch the single focused coverSmall (~45 KB) after scrolling settles (~0.3s)
        bool inputIdle = (kNav == 0 && !(kHeld & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT)) &&
                          !tap && !touchHeld && modal_ == ActiveModal::None && !keyboard_.isActive() &&
                          screen_ != AppScreen::Onboarding);
        texCache_.pumpFocusFetch(telemetry_.wifiConnected, inputIdle);

        renderFrame();
        swiWaitForVBlank();
    }
}

void RommAppDSi::handleInput(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap, bool touchHeld) {
    // On-screen keyboard intercepts all input while active
    if (keyboard_.isActive()) {
        auto kr = keyboard_.update(kDown, tx, ty, tap);
        if (kr == KeyboardResult::Confirmed) {
            std::string val = keyboard_.value();
            KeyboardTarget tgt = kbTarget_;
            kbTarget_ = KeyboardTarget::None;
            if (tgt == KeyboardTarget::ServerUrl) inputServerUrl_ = val;
            else if (tgt == KeyboardTarget::Username) inputUsername_ = val;
            else if (tgt == KeyboardTarget::Password) inputPassword_ = val;
            else if (tgt == KeyboardTarget::Search) runSearchQuery(val);
        } else if (kr == KeyboardResult::Cancelled) {
            kbTarget_ = KeyboardTarget::None;
        }
        return;
    }

    if (modal_ != ActiveModal::None) {
        handleModalInput(kDown, kHeld, tx, ty, tap);
        return;
    }

    switch (screen_) {
        case AppScreen::Onboarding:
            handleOnboardingInput(kDown, tx, ty, tap);
            break;
        case AppScreen::Library:
        case AppScreen::PlatformRoms:
        case AppScreen::CollectionRoms:
            handleLibraryInput(kDown, tx, ty, tap);
            break;
        case AppScreen::GameDetail:
            handleGameDetailInput(kDown, kHeld, tx, ty, tap, touchHeld);
            break;
    }
}

void RommAppDSi::handleOnboardingInput(uint32_t kDown, int tx, int ty, bool tap) {
    if (kDown & KEY_UP) onboardingFocus_ = (onboardingFocus_ + 5) % 6;
    if (kDown & KEY_DOWN) onboardingFocus_ = (onboardingFocus_ + 1) % 6;

    auto triggerFocus = [&](int idx) {
        switch (idx) {
            case 0:
                kbTarget_ = KeyboardTarget::ServerUrl;
                keyboard_.open("RomM Server URL", inputServerUrl_.empty() ? "https://" : inputServerUrl_, false, true);
                break;
            case 1:
                kbTarget_ = KeyboardTarget::Username;
                keyboard_.open("Username", inputUsername_, false, false);
                break;
            case 2:
                kbTarget_ = KeyboardTarget::Password;
                keyboard_.open("Password", inputPassword_, true, false);
                break;
            case 3:
                performPasswordLogin();
                break;
            case 4:
                startQrDeviceAuth();
                break;
            case 5:
                settings_.allowInsecureTls = !settings_.allowInsecureTls;
                configureHttpFromSettings();
                storage_.saveSettings(settings_);
                break;
        }
    };

    if (kDown & KEY_A) triggerFocus(onboardingFocus_);
    if (kDown & KEY_X) {
        // Offline Local SD jump
        screen_ = AppScreen::Library;
        activeTab_ = MainTab::Local;
    }
    if (kDown & KEY_START) running_ = false;

    if (tap) {
        if (RectI{10, 24, 236, 22}.contains(tx, ty)) { onboardingFocus_ = 0; triggerFocus(0); }
        else if (RectI{10, 50, 236, 22}.contains(tx, ty)) { onboardingFocus_ = 1; triggerFocus(1); }
        else if (RectI{10, 76, 236, 22}.contains(tx, ty)) { onboardingFocus_ = 2; triggerFocus(2); }
        else if (RectI{10, 104, 114, 24}.contains(tx, ty)) { onboardingFocus_ = 3; triggerFocus(3); }
        else if (RectI{132, 104, 114, 24}.contains(tx, ty)) { onboardingFocus_ = 4; triggerFocus(4); }
        else if (RectI{10, 134, 146, 20}.contains(tx, ty)) { onboardingFocus_ = 5; triggerFocus(5); }
        else if (RectI{162, 134, 84, 20}.contains(tx, ty)) {
            screen_ = AppScreen::Library;
            activeTab_ = MainTab::Local;
        }
    }
}

void RommAppDSi::handleLibraryInput(uint32_t kDown, int tx, int ty, bool tap) {
    // Bottom tab bar touch (y >= kTabBarY)
    if (tap && ty >= kTabBarY) {
        int tabIdx = std::clamp(tx / (FbCanvas::kWidth / 6), 0, 5);
        activeTab_ = static_cast<MainTab>(tabIdx);
        screen_ = AppScreen::Library;
        if (activeTab_ == MainTab::Local) refreshLocalLibrary();
        if (activeTab_ == MainTab::Settings) cachedCoverBytes_ = storage_.totalCoverCacheBytes();
        if (activeTab_ == MainTab::Search && searchQuery_.empty()) {
            kbTarget_ = KeyboardTarget::Search;
            keyboard_.open("Search RomM Library", searchQuery_, false, false);
        }
        return;
    }

    if (kDown & KEY_START) {
        running_ = false;
        return;
    }

    // L/R switches tabs in Library, or paginates in PlatformRoms
    if (screen_ == AppScreen::PlatformRoms) {
        if (kDown & KEY_B) {
            screen_ = AppScreen::Library;
            activeTab_ = MainTab::Platforms;
            return;
        }
        if ((kDown & KEY_R) && platformRomsOffset_ + kPageSize < platformRomsTotal_) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformRomsOffset_ + kPageSize);
            return;
        }
        if ((kDown & KEY_L) && platformRomsOffset_ > 0) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, std::max(0, platformRomsOffset_ - kPageSize));
            return;
        }
    } else if (screen_ == AppScreen::CollectionRoms) {
        if (kDown & KEY_B) {
            screen_ = AppScreen::Library;
            activeTab_ = MainTab::Collections;
            return;
        }
    } else {
        if (kDown & KEY_L) {
            activeTab_ = static_cast<MainTab>((static_cast<int>(activeTab_) + 5) % 6);
            if (activeTab_ == MainTab::Local) refreshLocalLibrary();
            if (activeTab_ == MainTab::Settings) cachedCoverBytes_ = storage_.totalCoverCacheBytes();
            return;
        }
        if (kDown & KEY_R) {
            activeTab_ = static_cast<MainTab>((static_cast<int>(activeTab_) + 1) % 6);
            if (activeTab_ == MainTab::Local) refreshLocalLibrary();
            if (activeTab_ == MainTab::Settings) cachedCoverBytes_ = storage_.totalCoverCacheBytes();
            return;
        }
        if (kDown & KEY_Y) {
            activeTab_ = MainTab::Search;
            kbTarget_ = KeyboardTarget::Search;
            keyboard_.open("Search RomM Library", searchQuery_, false, false);
            return;
        }
    }

    auto navigateRomList = [&](const std::vector<LibraryRom>& list, int& sel, int& scroll) {
        int n = static_cast<int>(list.size());
        if (n == 0) { sel = 0; scroll = 0; return; }
        sel = std::clamp(sel, 0, n - 1);
        scroll = std::clamp(scroll, 0, std::max(0, n - kVisibleListRows));
        if (kDown & (KEY_DOWN | KEY_RIGHT)) sel = (sel + 1) % n;
        if (kDown & (KEY_UP | KEY_LEFT))    sel = (sel + n - 1) % n;
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + kVisibleListRows) scroll = sel - kVisibleListRows + 1;

        if (kDown & KEY_A) {
            openGameDetail(list[static_cast<size_t>(sel)]);
            return;
        }
        if (tap && ty >= 26 && ty < 26 + kVisibleListRows * 23) {
            int row = (ty - 26) / 23;
            int idx = scroll + row;
            if (row >= 0 && row < kVisibleListRows && idx >= 0 && idx < n) {
                if (idx == sel) openGameDetail(list[static_cast<size_t>(idx)]);
                else sel = idx;
            }
        }
    };

    if (screen_ == AppScreen::PlatformRoms) {
        navigateRomList(platformRoms_, platRomSel_, platRomScroll_);
        return;
    }
    if (screen_ == AppScreen::CollectionRoms) {
        navigateRomList(collectionRoms_, colRomSel_, colRomScroll_);
        return;
    }

    // Active tab input
    switch (activeTab_) {
        case MainTab::Home: {
            if (kDown & KEY_X) {
                homeShelf_ = (homeShelf_ + 1) % 3;
                homeSel_ = 0;
                homeScroll_ = 0;
            }
            if (tap && ty >= 4 && ty < 24) {
                homeShelf_ = (homeShelf_ + 1) % 3;
                homeSel_ = 0;
                homeScroll_ = 0;
                return;
            }
            const auto& shelf = (homeShelf_ == 0) ? continuePlaying_
                              : (homeShelf_ == 1) ? recentlyAdded_
                              : localDisplayRoms_;
            navigateRomList(shelf, homeSel_, homeScroll_);
            break;
        }
        case MainTab::Platforms: {
            int n = static_cast<int>(platforms_.size());
            if (n == 0) { platSel_ = 0; platScroll_ = 0; break; }
            platSel_ = std::clamp(platSel_, 0, n - 1);
            platScroll_ = std::clamp(platScroll_, 0, std::max(0, n - kVisibleListRows));
            if (kDown & KEY_DOWN) platSel_ = (platSel_ + 1) % n;
            if (kDown & KEY_UP)   platSel_ = (platSel_ + n - 1) % n;
            if (platSel_ < platScroll_) platScroll_ = platSel_;
            if (platSel_ >= platScroll_ + kVisibleListRows) platScroll_ = platSel_ - kVisibleListRows + 1;
            if (kDown & KEY_A) {
                const auto& p = platforms_[static_cast<size_t>(platSel_)];
                loadPlatformRoms(p.id, p.displayName, 0);
            } else if (tap && ty >= 26 && ty < 26 + kVisibleListRows * 23) {
                int row = (ty - 26) / 23;
                int idx = platScroll_ + row;
                if (row >= 0 && row < kVisibleListRows && idx >= 0 && idx < n) {
                    if (idx == platSel_) {
                        const auto& p = platforms_[static_cast<size_t>(idx)];
                        loadPlatformRoms(p.id, p.displayName, 0);
                    } else {
                        platSel_ = idx;
                    }
                }
            }
            break;
        }
        case MainTab::Collections: {
            int n = static_cast<int>(collections_.size());
            if (n == 0) { colSel_ = 0; colScroll_ = 0; break; }
            colSel_ = std::clamp(colSel_, 0, n - 1);
            colScroll_ = std::clamp(colScroll_, 0, std::max(0, n - kVisibleListRows));
            if (kDown & KEY_DOWN) colSel_ = (colSel_ + 1) % n;
            if (kDown & KEY_UP)   colSel_ = (colSel_ + n - 1) % n;
            if (colSel_ < colScroll_) colScroll_ = colSel_;
            if (colSel_ >= colScroll_ + kVisibleListRows) colScroll_ = colSel_ - kVisibleListRows + 1;
            if (kDown & KEY_A) {
                const auto& c = collections_[static_cast<size_t>(colSel_)];
                loadCollectionRoms(c.id, c.name);
            } else if (tap && ty >= 26 && ty < 26 + kVisibleListRows * 23) {
                int row = (ty - 26) / 23;
                int idx = colScroll_ + row;
                if (row >= 0 && row < kVisibleListRows && idx >= 0 && idx < n) {
                    if (idx == colSel_) {
                        const auto& c = collections_[static_cast<size_t>(idx)];
                        loadCollectionRoms(c.id, c.name);
                    } else {
                        colSel_ = idx;
                    }
                }
            }
            break;
        }
        case MainTab::Search: {
            if (tap && ty >= 4 && ty < 24) {
                kbTarget_ = KeyboardTarget::Search;
                keyboard_.open("Search RomM Library", searchQuery_, false, false);
                return;
            }
            if ((kDown & KEY_X) || (searchResults_.empty() && (kDown & KEY_A))) {
                kbTarget_ = KeyboardTarget::Search;
                keyboard_.open("Search RomM Library", searchQuery_, false, false);
                return;
            }
            navigateRomList(searchResults_, searchSel_, searchScroll_);
            break;
        }
        case MainTab::Local: {
            if (kDown & KEY_X) {
                refreshLocalLibrary();
                showToast("Rescanned SD card ROMs");
            }
            navigateRomList(localDisplayRoms_, localSel_, localScroll_);
            break;
        }
        case MainTab::Settings: {
            constexpr int kSettingsCount = 13;
            settingsSel_ = std::clamp(settingsSel_, 0, kSettingsCount - 1);
            settingsScroll_ = std::clamp(settingsScroll_, 0, std::max(0, kSettingsCount - kVisibleListRows));
            if (kDown & KEY_DOWN) settingsSel_ = (settingsSel_ + 1) % kSettingsCount;
            if (kDown & KEY_UP)   settingsSel_ = (settingsSel_ + kSettingsCount - 1) % kSettingsCount;
            if (settingsSel_ < settingsScroll_) settingsScroll_ = settingsSel_;
            if (settingsSel_ >= settingsScroll_ + kVisibleListRows) settingsScroll_ = settingsSel_ - kVisibleListRows + 1;

            auto activateSetting = [&](int idx) {
                switch (idx) {
                    case 0: // Theme
                        settings_.theme = static_cast<RommTheme>((static_cast<int>(settings_.theme) + 1) % 6);
                        storage_.saveSettings(settings_);
                        break;
                    case 1: // Stream Controls
                        streamControlsMenu_.load(storage_.baseDir());
                        streamControlsMenu_.open();
                        modal_ = ActiveModal::StreamControls;
                        break;
                    case 2: // Emulator Manager
                        refreshEmulatorStatus();
                        emuMgrSel_ = 0;
                        emuMgrScroll_ = 0;
                        modal_ = ActiveModal::EmulatorManager;
                        break;
                    case 3: // BIOS Manager
                        refreshBiosList();
                        modal_ = ActiveModal::BiosManager;
                        break;
                    case 4: // Auto-Sync Saves
                        settings_.autoSyncSaves = !settings_.autoSyncSaves;
                        storage_.saveSettings(settings_);
                        break;
                    case 5: // Show Streamable Games
                        settings_.showStreamableGames = !settings_.showStreamableGames;
                        storage_.saveSettings(settings_);
                        if (telemetry_.wifiConnected) loadInitialLibrary();
                        break;
                    case 6: // Show Unsupported Systems
                        settings_.showUnsupportedSystems = !settings_.showUnsupportedSystems;
                        storage_.saveSettings(settings_);
                        if (telemetry_.wifiConnected) loadInitialLibrary();
                        break;
                    case 7: // nds-bootstrap CPU Boost (133 MHz)
                        settings_.ndsBoostCpu = !settings_.ndsBoostCpu;
                        storage_.saveSettings(settings_);
                        break;
                    case 8: // nds-bootstrap VRAM Boost
                        settings_.ndsBoostVram = !settings_.ndsBoostVram;
                        storage_.saveSettings(settings_);
                        break;
                    case 9: // Genesis Emulator preference
                        settings_.preferPicoDriveForMd = !settings_.preferPicoDriveForMd;
                        storage_.saveSettings(settings_);
                        break;
                    case 10: // Clear Cover Cache
                        texCache_.clearAll();
                        storage_.clearCoverCache();
                        cachedCoverBytes_ = 0;
                        showToast("Cover cache cleared");
                        break;
                    case 11: // Reconnect Wi-Fi
                        http_.closePersistentHandle();
                        PlatformDSi::disconnectWifi();
                        if (PlatformDSi::connectWifi([&](const std::string& st) -> bool {
                            scanKeys();
                            if (keysDown() & KEY_B) return false;
                            drawProgressOverlayFrame("Wi-Fi", st, 0.5f, "Press B to cancel");
                            return true;
                        })) {
                            telemetry_ = PlatformDSi::readTelemetry();
                            texCache_.clearTransientFailures();
                            showToast("Wi-Fi: " + telemetry_.ipAddress);
                            if (platforms_.empty() && !settings_.serverOrigin.empty() &&
                                (!settings_.bearerToken.empty() || !settings_.sessionCookie.empty())) {
                                attemptAutoLogin();
                            }
                        } else {
                            telemetry_ = PlatformDSi::readTelemetry();
                            showToast("Wi-Fi connection failed");
                        }
                        break;
                    case 12: // Sign Out
                        performLogout();
                        break;
                }
            };

            if (kDown & KEY_A) {
                activateSetting(settingsSel_);
            } else if (tap && ty >= 26 && ty < 26 + kVisibleListRows * 23) {
                int row = (ty - 26) / 23;
                int idx = settingsScroll_ + row;
                if (row >= 0 && row < kVisibleListRows && idx >= 0 && idx < kSettingsCount) {
                    settingsSel_ = idx;
                    activateSetting(idx);
                }
            }
            break;
        }
    }
}

void RommAppDSi::handleGameDetailInput(uint32_t kDown, uint32_t /*kHeld*/, int tx, int ty, bool tap, bool /*touchHeld*/) {
    if (kDown & KEY_B) {
        screen_ = returnScreen_;
        return;
    }

    const bool streamable = canStreamDetail();
    const bool streamOnly = streamable && !detailPrimaryEmu_;
    const int kNumActions = streamOnly ? 2 : streamable ? 6 : 5;
    if (detailActionSel_ >= kNumActions) detailActionSel_ = 0;
    if (kDown & (KEY_DOWN | KEY_RIGHT)) detailActionSel_ = (detailActionSel_ + 1) % kNumActions;
    if (kDown & (KEY_UP | KEY_LEFT))    detailActionSel_ = (detailActionSel_ + kNumActions - 1) % kNumActions;

    auto runAction = [&](int act) {
        if (streamOnly) {
            if (act == 0) streamDetail();
            else toggleFavoriteDetail();
            return;
        }
        switch (act) {
            case 0: playOrLaunchDetailGame(); break;
            case 1:
                if (detailHasLocal_) deleteDetailLocalRom();
                else downloadDetailRomOnly();
                break;
            case 2: syncDetailSaveNow(); break;
            case 3: openSavePicker(); break;
            case 4: toggleFavoriteDetail(); break;
            case 5: streamDetail(); break;
        }
    };

    if (streamable && (kDown & KEY_X)) {
        streamDetail();
        return;
    }
    if (kDown & KEY_A) {
        runAction(detailActionSel_);
        return;
    }

    if (tap) {
        if (streamOnly) {
            if (RectI{8, 72, 240, 28}.contains(tx, ty)) runAction(0);
            else if (RectI{8, 106, 240, 24}.contains(tx, ty)) runAction(1);
            else if (RectI{8, 166, 72, 20}.contains(tx, ty)) screen_ = returnScreen_;
            return;
        }
        if (streamable && RectI{88, 166, 160, 20}.contains(tx, ty)) {
            runAction(5);
            return;
        }
        if (RectI{8, 72, 240, 28}.contains(tx, ty))      { detailActionSel_ = 0; runAction(0); }
        else if (RectI{8, 106, 116, 24}.contains(tx, ty)) { detailActionSel_ = 1; runAction(1); }
        else if (RectI{132, 106, 116, 24}.contains(tx, ty)) { detailActionSel_ = 2; runAction(2); }
        else if (RectI{8, 136, 116, 24}.contains(tx, ty)) { detailActionSel_ = 3; runAction(3); }
        else if (RectI{132, 136, 116, 24}.contains(tx, ty)) { detailActionSel_ = 4; runAction(4); }
        else if (RectI{8, 166, 72, 20}.contains(tx, ty))  { screen_ = returnScreen_; }
    }
}

void RommAppDSi::handleModalInput(uint32_t kDown, uint32_t kHeld, int tx, int ty, bool tap) {
    if (modal_ == ActiveModal::StreamControls) {
        streamControlsMenu_.update(kDown, kHeld, tx, ty, tap, stream::nowMs());
        if (!streamControlsMenu_.active()) modal_ = ActiveModal::None;
        return;
    }
    if (kDown & KEY_B) {
        modal_ = ActiveModal::None;
        return;
    }

    switch (modal_) {
        case ActiveModal::SaveConflict: {
            if (kDown & (KEY_LEFT | KEY_UP))    conflictSel_ = 0;
            if (kDown & (KEY_RIGHT | KEY_DOWN)) conflictSel_ = 1;
            if (kDown & KEY_A) {
                handleConflictResolution(conflictSel_ == 0 ? ConflictChoice::KeepServer : ConflictChoice::KeepLocal);
            } else if (tap) {
                if (RectI{14, 130, 108, 28}.contains(tx, ty)) handleConflictResolution(ConflictChoice::KeepServer);
                else if (RectI{134, 130, 108, 28}.contains(tx, ty)) handleConflictResolution(ConflictChoice::KeepLocal);
            }
            break;
        }
        case ActiveModal::SavePicker: {
            int total = static_cast<int>(savePickerList_.size()) + 1; // +1 for "Start Fresh"
            savePickerSel_ = std::clamp(savePickerSel_, 0, total - 1);
            savePickerScroll_ = std::clamp(savePickerScroll_, 0, std::max(0, total - 5));
            if (kDown & KEY_DOWN) savePickerSel_ = (savePickerSel_ + 1) % total;
            if (kDown & KEY_UP)   savePickerSel_ = (savePickerSel_ + total - 1) % total;
            if (savePickerSel_ < savePickerScroll_) savePickerScroll_ = savePickerSel_;
            if (savePickerSel_ >= savePickerScroll_ + 5) savePickerScroll_ = savePickerSel_ - 4;

            auto pick = [&](int idx) {
                modal_ = ActiveModal::None;
                if (idx == 0) {
                    playOrLaunchDetailGame(kDefaultSaveSlot, true, 0);
                } else {
                    const auto& sv = savePickerList_[static_cast<size_t>(idx - 1)];
                    playOrLaunchDetailGame(sv.slot.empty() ? kDefaultSaveSlot : sv.slot, false, sv.saveId);
                }
            };

            if (kDown & KEY_A) pick(savePickerSel_);
            else if (tap && tx >= 14 && tx < 242 && ty >= 34 && ty < 34 + 5 * 24) {
                int row = (ty - 34) / 24;
                int idx = savePickerScroll_ + row;
                if (row >= 0 && row < 5 && idx >= 0 && idx < total) pick(idx);
            }
            break;
        }
        case ActiveModal::EmulatorManager: {
            int n = static_cast<int>(emuStatuses_.size());
            if (n == 0) break;
            emuMgrSel_ = std::clamp(emuMgrSel_, 0, n - 1);
            emuMgrScroll_ = std::clamp(emuMgrScroll_, 0, std::max(0, n - 5));
            if (kDown & KEY_DOWN) emuMgrSel_ = (emuMgrSel_ + 1) % n;
            if (kDown & KEY_UP)   emuMgrSel_ = (emuMgrSel_ + n - 1) % n;
            if (emuMgrSel_ < emuMgrScroll_) emuMgrScroll_ = emuMgrSel_;
            if (emuMgrSel_ >= emuMgrScroll_ + 5) emuMgrScroll_ = emuMgrSel_ - 4;

            auto installIdx = [&](int idx) {
                const auto* desc = emuStatuses_[static_cast<size_t>(idx)].descriptor;
                if (!desc) return;
                std::string dispName = desc->displayName; // Copy BEFORE refreshEmulatorStatus() mutates vector!
                if (!telemetry_.wifiConnected) {
                    showToast("Connect Wi-Fi to download emulators");
                    return;
                }
                std::string err;
                bool ok = PlatformDSi::downloadAndInstallEmulator(
                    api_, storage_, *desc,
                    [&](const std::string& stage, float frac, const std::string& det) -> bool {
                        drawProgressOverlayFrame("Emulator Manager", stage, frac, det);
                        return true;
                    },
                    err
                );
                refreshEmulatorStatus();
                if (screen_ == AppScreen::GameDetail) refreshDetailStatusCache();
                showToast(ok ? (dispName + " installed!") : err, 220);
            };

            if (kDown & KEY_A) installIdx(emuMgrSel_);
            else if (tap && tx >= 14 && tx < 242 && ty >= 34 && ty < 34 + 5 * 24) {
                int row = (ty - 34) / 24;
                int idx = emuMgrScroll_ + row;
                if (row >= 0 && row < 5 && idx >= 0 && idx < n) {
                    if (idx == emuMgrSel_) installIdx(idx);
                    else emuMgrSel_ = idx;
                }
            }
            break;
        }
        case ActiveModal::BiosManager: {
            int n = static_cast<int>(biosItems_.size());
            if (n == 0) break;
            biosMgrSel_ = std::clamp(biosMgrSel_, 0, n - 1);
            biosMgrScroll_ = std::clamp(biosMgrScroll_, 0, std::max(0, n - 5));
            if (kDown & KEY_DOWN) biosMgrSel_ = (biosMgrSel_ + 1) % n;
            if (kDown & KEY_UP)   biosMgrSel_ = (biosMgrSel_ + n - 1) % n;
            if (biosMgrSel_ < biosMgrScroll_) biosMgrScroll_ = biosMgrSel_;
            if (biosMgrSel_ >= biosMgrScroll_ + 5) biosMgrScroll_ = biosMgrSel_ - 4;

            auto downloadIdx = [&](int idx) {
                // Copy fields BEFORE refreshBiosList() replaces biosItems_!
                FirmwareInfo fw = biosItems_[static_cast<size_t>(idx)].matchedFw;
                std::string destPath = biosItems_[static_cast<size_t>(idx)].req.destPath;
                std::string fileName = biosItems_[static_cast<size_t>(idx)].req.fileName;
                if (fw.firmwareId <= 0) {
                    showToast("Not found on RomM server");
                    return;
                }
                if (!telemetry_.wifiConnected) {
                    showToast("Connect Wi-Fi to download BIOS");
                    return;
                }
                std::string err;
                bool ok = PlatformDSi::installBiosFromRomm(
                    api_, fw, destPath,
                    [&](const std::string& stage, float frac, const std::string& det) -> bool {
                        drawProgressOverlayFrame("BIOS Manager", stage, frac, det);
                        return true;
                    },
                    err
                );
                refreshBiosList();
                showToast(ok ? ("Installed " + fileName) : err, 200);
            };

            if (kDown & KEY_A) downloadIdx(biosMgrSel_);
            else if (tap && tx >= 14 && tx < 242 && ty >= 34 && ty < 34 + 5 * 24) {
                int row = (ty - 34) / 24;
                int idx = biosMgrScroll_ + row;
                if (row >= 0 && row < 5 && idx >= 0 && idx < n) {
                    if (idx == biosMgrSel_) downloadIdx(idx);
                    else biosMgrSel_ = idx;
                }
            }
            break;
        }
        case ActiveModal::StreamControls:
        case ActiveModal::None:
            break;
    }
}

void RommAppDSi::showToast(const std::string& msg, int durationFrames) {
    toastText_ = msg;
    toastFrames_ = durationFrames;
}

} // namespace rommdsi
