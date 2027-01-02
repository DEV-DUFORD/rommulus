#include "romm_app_psp.hpp"

#include "../stream/stream_session_psp.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/psp_formats.hpp"
#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/rom_match.hpp"
#include "rommpsp/romm_url.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#ifdef __PSP__
#include <pspctrl.h>
#include <pspkernel.h>
#else
#define PSP_CTRL_UP       0x000010
#define PSP_CTRL_RIGHT    0x000020
#define PSP_CTRL_DOWN     0x000040
#define PSP_CTRL_LEFT     0x000080
#define PSP_CTRL_LTRIGGER 0x000100
#define PSP_CTRL_RTRIGGER 0x000200
#define PSP_CTRL_TRIANGLE 0x001000
#define PSP_CTRL_CIRCLE   0x002000
#define PSP_CTRL_CROSS    0x004000
#define PSP_CTRL_SQUARE   0x008000
#define PSP_CTRL_SELECT   0x000001
#define PSP_CTRL_START    0x000008
#endif

namespace rommpsp {

namespace {

constexpr int kPlatformPageSize = 30;

} // namespace

RommAppPSP::RommAppPSP()
    : storage_("ms0:/PSP/GAME/RomMulus/data"),
      api_(http_),
      saveSync_(api_, storage_),
      texCache_(storage_, api_) {}

RommAppPSP::~RommAppPSP() {
    shutdown();
}

bool RommAppPSP::init(int argc, char* argv[]) {
    if (!PlatformPSP::initHardware(argc, argv, selfEbootPath_, storageRoot_)) {
        return false;
    }

    // Re-root StorageManager to match ms0: vs ef0: (PSP Go)
    std::string appDataDir = storageRoot_ + "/PSP/GAME/RomMulus/data";
    storage_ = StorageManager(appDataDir);
    storage_.ensureDirectories();
    PlatformPSP::clearReturnToRomMulus(storage_);

    if (!gfx_.init()) {
        return false;
    }

    settings_ = storage_.loadSettings();
    settings_.storageRoot = storageRoot_;
    settings_.selfEbootPath = selfEbootPath_;
    if (settings_.pspIsoDir.empty() || settings_.pspIsoDir.rfind(storageRoot_, 0) != 0) {
        settings_.pspIsoDir = storageRoot_ + "/ISO";
    }
    if (settings_.psxGamesDir.empty() || settings_.psxGamesDir.rfind(storageRoot_, 0) != 0) {
        settings_.psxGamesDir = storageRoot_ + "/PSP/GAME";
    }
    if (settings_.romsRootDir.empty() || settings_.romsRootDir.rfind(storageRoot_, 0) != 0) {
        settings_.romsRootDir = storageRoot_ + "/ROMS";
    }

    inputServerUrl_ = settings_.serverOrigin.empty() ? "https://" : settings_.serverOrigin;
    inputUsername_ = settings_.username;

    configureHttpFromSettings();
    http_.setNetworkCheck([this]() {
        if (offlineMode_ || reconnectFailed_) return false;
        if (!autoReconnect_) return PlatformPSP::isWifiConnected();
        return ensureWifi();
    });
    telemetry_ = PlatformPSP::readTelemetry();

    refreshLocalLibrary();
    refreshEmulatorStatus();
    attemptAutoLogin();

    return true;
}

void RommAppPSP::shutdown() {
    texCache_.clearRamCache();
    http_.closePersistentHandle();
    gfx_.shutdown();
    PlatformPSP::shutdownHardware();
}

void RommAppPSP::configureHttpFromSettings() {
    http_.setAllowInsecureTls(true); // Always allow self-signed TLS certs for configured RomM server
    std::string ca = PlatformPSP::caBundlePath(selfEbootPath_);
    if (!ca.empty()) http_.setCaBundlePath(ca);
    if (!settings_.serverOrigin.empty()) {
        api_.setOrigin(settings_.serverOrigin);
        http_.setAuthOrigin(settings_.serverOrigin);
    }
    http_.setBearerToken(settings_.bearerToken);
    http_.setSessionCookie(settings_.sessionCookie);
}

bool RommAppPSP::ensureWifi() {
    if (PlatformPSP::isWifiConnected()) return true;
    http_.closePersistentHandle();
    bool ok = PlatformPSP::connectWifi([&](const std::string& st) -> bool {
        onboardingStatus_ = st;
        drawProgressOverlayFrame("Connecting Wi-Fi", st, -1.0f, "Press O to cancel");
        if (!pollCancelButtonDuringTransfer()) return true;
        onboardingStatus_ = "Cancelled";
        return false;
    });
    telemetry_ = PlatformPSP::readTelemetry();
    if (!ok) reconnectFailed_ = true;
    return ok;
}

void RommAppPSP::enterOfflineMode(const std::string& reason) {
    reconnectFailed_ = false;
    offlineMode_ = true;
    modal_ = ActiveModal::None;
    activeTab_ = MainTab::Local;
    screen_ = AppScreen::Library;
    http_.closePersistentHandle();
    showToast(reason + " - Offline. Reconnect in Settings.", 240);
}

void RommAppPSP::attemptAutoLogin() {
    bool hasCreds = !settings_.serverOrigin.empty() &&
                    (!settings_.bearerToken.empty() || !settings_.sessionCookie.empty());
    if (!hasCreds) {
        offlineMode_ = false;
        screen_ = AppScreen::Onboarding;
        return;
    }

    offlineMode_ = false;
    drawProgressOverlayFrame("RomMulus PSP", "Connecting Wi-Fi...", -1.0f, settings_.serverOrigin);
    if (!ensureWifi()) {
        enterOfflineMode(onboardingStatus_ == "Cancelled" ? "Cancelled" : "Wi-Fi unavailable");
        return;
    }

    drawProgressOverlayFrame("RomMulus PSP", "Verifying RomM session...", -1.0f,
                             "O: Cancel   " + settings_.serverOrigin);
    auto me = api_.verifySession();
    if (!me.success) {
        if (me.authExpired) {
            onboardingStatus_ = "Session expired — please sign in again";
            screen_ = AppScreen::Onboarding;
        } else {
            enterOfflineMode(me.cancelled ? "Cancelled" : "Server unreachable");
        }
        return;
    }

    settings_.username = me.value.username;
    settings_.isAdmin = me.value.isAdmin;
    if (settings_.deviceId.empty()) {
        auto reg = api_.registerDevice("PSP", settings_.clientDeviceIdentifier);
        if (reg.success) settings_.deviceId = reg.value;
        else if (reg.cancelled) {
            enterOfflineMode("Cancelled");
            return;
        }
    }
    storage_.saveSettings(settings_);

    handlePendingReturnSync();
    if (!loadInitialLibrary()) return;
    screen_ = AppScreen::Library;
    activeTab_ = MainTab::Home;
}

void RommAppPSP::handlePendingReturnSync() {
    auto pending = storage_.loadPendingReturnSync();
    if (!pending.has_value()) return;

    drawProgressOverlayFrame("Cloud Save Sync", pending->deferredPopsSaveId > 0
        ? "Restoring PS1 cloud save..." : "Checking save changes from last session...", -1.0f, pending->romTitle);
    auto res = saveSync_.processPendingReturnSync(settings_.deviceId);
    if (res.status == SaveSyncOutcomeStatus::DownloadedFromServer) {
        showToast("Restored save for " + pending->romTitle, 240);
    } else if (res.status == SaveSyncOutcomeStatus::UploadedToServer) {
        showToast("Synced save for " + pending->romTitle, 240);
    } else if ((res.status == SaveSyncOutcomeStatus::OfflineOrFailed ||
                res.status == SaveSyncOutcomeStatus::IncompatibleSave) && !res.message.empty()) {
        showToast(res.message, 240);
    }
}

bool RommAppPSP::isPlatformVisible(const std::string& slug) const {
    if (settings_.showUnsupportedSystems) return true;
    if (EmulatorRegistry::isPlayablePlatform(slug)) return true;
    return streamingConfig_.isPlatformStreamable(slug);
}

void RommAppPSP::filterVisibleRoms(std::vector<LibraryRom>& roms) const {
    if (settings_.showUnsupportedSystems) return;
    roms.erase(
        std::remove_if(roms.begin(), roms.end(), [&](const LibraryRom& r) {
            return !isPlatformVisible(r.platformSlug);
        }),
        roms.end()
    );
}

void RommAppPSP::rebuildVisibleLibrary() {
    platforms_.clear();
    for (const auto& p : allPlatforms_) {
        if (p.romCount <= 0) continue;
        if (!isPlatformVisible(p.slug) && !isPlatformVisible(p.fsSlug)) continue;
        platforms_.push_back(p);
    }
    std::sort(platforms_.begin(), platforms_.end(), [](const PlatformSummary& a, const PlatformSummary& b) {
        auto rank = [](const std::string& s) {
            std::string c = EmulatorRegistry::canonicalSystemSlug(s);
            if (c == "psp") return 0;
            if (c == "psx") return 1;
            if (c == "gba") return 2;
            if (c == "snes") return 3;
            return 10;
        };
        int ra = rank(a.slug), rb = rank(b.slug);
        if (ra != rb) return ra < rb;
        return a.displayName < b.displayName;
    });

    continueRoms_ = allContinueRoms_;
    filterVisibleRoms(continueRoms_);
    recentRoms_ = allRecentRoms_;
    filterVisibleRoms(recentRoms_);

    if (continueRoms_.empty() && !recentRoms_.empty()) homeShelfIdx_ = 1;
    homeSel_ = homeScroll_ = 0;
    platSel_ = platScroll_ = 0;
}

bool RommAppPSP::loadInitialLibrary() {
    auto interrupted = [&](const auto& result) {
        if (result.success || (!result.cancelled && result.httpStatus != 0)) return false;
        enterOfflineMode(result.cancelled ? "Cancelled" : "Library interrupted");
        return true;
    };
    drawProgressOverlayFrame("Loading Library", "Fetching platforms & shelves...", 0.25f,
                             "O: Cancel   " + settings_.serverOrigin);

    auto pRes = api_.fetchPlatforms();
    if (interrupted(pRes)) return false;
    if (pRes.success) {
        allPlatforms_ = std::move(pRes.value);
    }

    drawProgressOverlayFrame("Loading Library", "Fetching Continue Playing...", 0.55f, "O: Cancel");
    auto cRes = api_.fetchContinuePlaying(24);
    if (interrupted(cRes)) return false;
    if (cRes.success) {
        allContinueRoms_ = std::move(cRes.value.roms);
    }

    drawProgressOverlayFrame("Loading Library", "Fetching Recently Added...", 0.80f, "O: Cancel");
    auto rRes = api_.fetchRecentlyAdded(24);
    if (interrupted(rRes)) return false;
    if (rRes.success) {
        allRecentRoms_ = std::move(rRes.value.roms);
    }

    auto colRes = api_.fetchCollections();
    if (interrupted(colRes)) return false;
    if (colRes.success) {
        collections_ = std::move(colRes.value);
        favoriteRomIds_.clear();
        favoritesCollectionId_ = 0;
        for (const auto& c : collections_) {
            if (c.isFavorite) {
                favoritesCollectionId_ = c.id;
                for (int64_t id : c.romIds) favoriteRomIds_.insert(id);
                break;
            }
        }
    }

    auto strmRes = api_.fetchStreamingConfig();
    if (interrupted(strmRes)) return false;
    if (strmRes.success) {
        streamingConfig_ = std::move(strmRes.value);
    } else {
        streamingConfig_ = StreamingConfig{};
    }

    rebuildVisibleLibrary();
    backfillLocalCoverArtFromLoaded();
    collSel_ = collScroll_ = 0;
    return true;
}

void RommAppPSP::loadPlatformRoms(int64_t platformId, const std::string& name, int offset) {
    drawProgressOverlayFrame(name, "Loading games...", -1.0f, "Page " + std::to_string(offset / kPlatformPageSize + 1));
    auto res = api_.fetchRoms(platformId, 0, "", "name", "asc", kPlatformPageSize, offset);
    if (!res.success) {
        showToast(res.errorMessage.empty() ? "Failed loading platform ROMs" : res.errorMessage);
        return;
    }
    currentPlatformId_ = platformId;
    currentPlatformName_ = name;
    platformOffset_ = offset;
    platformRoms_ = std::move(res.value.roms);
    platformRomsTotal_ = res.value.total;
    platRomSel_ = platRomScroll_ = 0;
    screen_ = AppScreen::PlatformRoms;
}

void RommAppPSP::loadCollectionRoms(int64_t collectionId, const std::string& name) {
    drawProgressOverlayFrame(name, "Loading collection...", -1.0f, "");
    auto res = api_.fetchRoms(0, collectionId, "", "name", "asc", 40, 0);
    if (!res.success) {
        showToast(res.errorMessage.empty() ? "Failed loading collection" : res.errorMessage);
        return;
    }
    currentCollectionId_ = collectionId;
    currentCollectionName_ = name;
    collectionRoms_ = std::move(res.value.roms);
    filterVisibleRoms(collectionRoms_);
    collRomSel_ = collRomScroll_ = 0;
    screen_ = AppScreen::CollectionRoms;
}

void RommAppPSP::runSearchQuery(const std::string& term) {
    searchQuery_ = term;
    if (term.empty()) {
        searchResults_.clear();
        searchTotal_ = 0;
        return;
    }
    drawProgressOverlayFrame("Searching", term, -1.0f, "");
    auto res = api_.fetchRoms(0, 0, term, "name", "asc", 30, 0);
    if (!res.success) {
        showToast(res.errorMessage.empty() ? "Search failed" : res.errorMessage);
        return;
    }
    searchResults_ = std::move(res.value.roms);
    filterVisibleRoms(searchResults_);
    searchTotal_ = static_cast<int>(searchResults_.size());
    searchSel_ = searchScroll_ = 0;
}

void RommAppPSP::openGameDetail(const LibraryRom& rom) {
    returnScreen_ = screen_;
    detail_ = RomDetail{};
    detail_.id = rom.id;
    detail_.title = rom.title;
    detail_.fsName = rom.fsName;
    detail_.fsExtension = rom.fsExtension;
    detail_.fileSizeBytes = rom.fileSizeBytes;
    detail_.platformId = rom.platformId;
    detail_.platformDisplayName = rom.platformDisplayName;
    detail_.platformSlug = rom.platformSlug;
    detail_.boxArt = rom.boxArt;

    if (!offlineMode_ && rom.id > 0) {
        drawProgressOverlayFrame(rom.title, "Loading game details...", -1.0f, rom.platformDisplayName);
        auto res = api_.fetchRomDetail(rom.id);
        if (res.success) {
            detail_ = std::move(res.value);
        }
    }

    detailActionIdx_ = 0;
    refreshDetailStatusCache();
    screen_ = AppScreen::GameDetail;
}

void RommAppPSP::openLocalRomDetail(const LocalScannedRom& local) {
    returnScreen_ = screen_;
    detail_ = RomDetail{};
    detail_.id = 0;
    detail_.title = local.headerTitle.empty() ? local.fileStem : local.headerTitle;
    detail_.fsName = local.fileName;
    detail_.platformSlug = local.platformSlug;
    detail_.platformDisplayName = local.platformSlug;
    detail_.fileSizeBytes = local.fileSizeBytes;

    // Try matching against cachedRoms_ to recover RomM ID & cached cover art (works offline!)
    for (const auto& c : cachedRoms_) {
        if (c.localPath == local.filePath) {
            detail_.id = c.romId;
            detail_.title = c.title;
            detail_.platformDisplayName = c.platformDisplayName;
            if (!c.coverPath.empty()) detail_.boxArt.coverSmall = c.coverPath;
            break;
        }
    }

    // A cached thumbnail alone doesn't include the box front or screenshots for a pending conversion.
    const bool needsPopsArt = local.platformSlug == "psx" && local.discId.empty();
    if (detail_.id > 0 && (detail_.boxArt.coverSmall.empty() || needsPopsArt) && !offlineMode_) {
        auto dRes = api_.fetchRomDetail(detail_.id);
        if (dRes.success) {
            detail_ = std::move(dRes.value);
            std::string cUrl = detail_.boxArt.bestThumbnailUrl();
            if (!cUrl.empty()) {
                if (auto rec = storage_.findCachedRom(detail_.id)) {
                    rec->coverPath = cUrl;
                    storage_.upsertCachedRom(*rec);
                    cachedRoms_ = storage_.loadCachedRoms();
                }
            }
        }
    }

    // If online and unmatched, quick-search RomM to unlock cloud save sync & box art!
    if (detail_.id == 0 && !offlineMode_) {
        std::string query = stripRomParenTags(detail_.title);
        if (query.size() >= 3) {
            auto res = api_.fetchRoms(0, 0, query, "name", "asc", 8, 0);
            if (res.success) {
                float bestScore = 0.65f;
                const LibraryRom* best = nullptr;
                for (const auto& cand : res.value.roms) {
                    if (EmulatorRegistry::canonicalSystemSlug(cand.platformSlug) !=
                        EmulatorRegistry::canonicalSystemSlug(local.platformSlug)) continue;
                    float sc = scoreRomFileMatch(cand.title, cand.fsName, local.fileStem, local.headerTitle);
                    if (sc > bestScore) {
                        bestScore = sc;
                        best = &cand;
                    }
                }
                if (best) {
                    bool idTaken = false;
                    for (const auto& c : cachedRoms_) {
                        if (c.romId == best->id) { idTaken = true; break; }
                    }
                    if (!idTaken) {
                        CachedRomRecord rec;
                        rec.romId = best->id;
                        rec.title = best->title;
                        rec.fsName = best->fsName.empty() ? local.fileName : best->fsName;
                        rec.platformSlug = best->platformSlug.empty() ? local.platformSlug : best->platformSlug;
                        rec.platformDisplayName = best->platformDisplayName;
                        rec.localPath = local.filePath;
                        rec.coverPath = best->boxArt.bestThumbnailUrl();
                        if (rec.coverPath.empty()) {
                            rec.coverPath = best->coverSmallUrl.empty() ? best->coverUrl : best->coverSmallUrl;
                        }
                        rec.discId = local.discId;
                        rec.fileSizeBytes = local.fileSizeBytes;
                        rec.isNativePspOrPsx = (local.platformSlug == "psp" || local.platformSlug == "psx");
                        if (storage_.upsertCachedRom(rec)) {
                            cachedRoms_ = storage_.loadCachedRoms();
                        }
                    }
                    openGameDetail(*best);
                    detailLocalPath_ = local.filePath;
                    detailDiscId_ = local.discId;
                    return;
                }
            }
        }
    }

    detailLocalPath_ = local.filePath;
    detailDiscId_ = local.discId;
    detailIsFavorite_ = (detail_.id > 0 && favoriteRomIds_.count(detail_.id) > 0);
    detailActionIdx_ = 0;
    screen_ = AppScreen::GameDetail;
}

void RommAppPSP::refreshDetailStatusCache() {
    detailLocalPath_.clear();
    detailDiscId_.clear();
    detailIsFavorite_ = (detail_.id > 0 && favoriteRomIds_.count(detail_.id) > 0);

    if (detail_.id > 0) {
        if (auto rec = storage_.findCachedRom(detail_.id)) {
            if (StorageManager::fileExists(rec->localPath)) {
                detailLocalPath_ = rec->localPath;
                detailDiscId_ = rec->discId;
                return;
            }
        }
    }

    // Match against scanned local Memory Stick ROMs
    std::string targetSlug = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
    float bestScore = 0.72f;
    for (const auto& loc : localScanned_) {
        if (EmulatorRegistry::canonicalSystemSlug(loc.platformSlug) != targetSlug) continue;
        float sc = scoreRomFileMatch(detail_.title, detail_.fsName, loc.fileStem, loc.headerTitle);
        if (sc > bestScore) {
            bestScore = sc;
            detailLocalPath_ = loc.filePath;
            detailDiscId_ = loc.discId;
        }
    }
}

void RommAppPSP::refreshLocalLibrary() {
    cachedRoms_ = storage_.loadCachedRoms();
    localScanned_ = PlatformPSP::scanLocalRoms(settings_);
    backfillLocalCoverArtFromLoaded();
}

void RommAppPSP::refreshCoverCacheSize() {
    cachedCoverBytes_ = storage_.totalCoverCacheBytes();
}

void RommAppPSP::backfillLocalCoverArtFromLoaded() {
    auto bestCoverOf = [](const LibraryRom& r) -> std::string {
        std::string u = r.boxArt.bestThumbnailUrl();
        if (u.empty()) u = r.coverSmallUrl.empty() ? r.coverUrl : r.coverSmallUrl;
        return u;
    };
    auto findCoverInList = [&](int64_t romId, const std::vector<LibraryRom>& list) -> std::string {
        for (const auto& r : list) {
            if (r.id == romId) {
                std::string u = bestCoverOf(r);
                if (!u.empty()) return u;
            }
        }
        return {};
    };

    bool changed = false;
    for (auto& c : cachedRoms_) {
        if (c.romId <= 0 || !c.coverPath.empty()) continue;
        std::string url = findCoverInList(c.romId, allContinueRoms_);
        if (url.empty()) url = findCoverInList(c.romId, allRecentRoms_);
        if (url.empty()) url = findCoverInList(c.romId, platformRoms_);
        if (url.empty()) url = findCoverInList(c.romId, collectionRoms_);
        if (url.empty()) url = findCoverInList(c.romId, searchResults_);
        if (!url.empty()) {
            c.coverPath = url;
            storage_.upsertCachedRom(c);
            changed = true;
        }
    }

    // Match pre-existing SD ROMs (not downloaded via RomMulus) against loaded RomM lists so
    // the Local tab displays their cover art and Home/Library reflects [INSTALLED ON SD].
    const std::vector<LibraryRom>* const lists[] = {
        &allContinueRoms_, &allRecentRoms_, &platformRoms_, &collectionRoms_, &searchResults_
    };
    for (const auto& loc : localScanned_) {
        bool alreadyCached = false;
        for (const auto& c : cachedRoms_) {
            if (c.localPath == loc.filePath) { alreadyCached = true; break; }
        }
        if (alreadyCached) continue;

        std::string locSlug = EmulatorRegistry::canonicalSystemSlug(loc.platformSlug);
        float bestScore = 0.72f;
        const LibraryRom* best = nullptr;
        for (const auto* list : lists) {
            for (const auto& cand : *list) {
                if (cand.id <= 0) continue;
                if (EmulatorRegistry::canonicalSystemSlug(cand.platformSlug) != locSlug) continue;
                float sc = scoreRomFileMatch(cand.title, cand.fsName, loc.fileStem, loc.headerTitle);
                if (sc > bestScore) {
                    bestScore = sc;
                    best = &cand;
                }
            }
        }
        if (!best) continue;

        bool idTaken = false;
        for (const auto& c : cachedRoms_) {
            if (c.romId == best->id) { idTaken = true; break; }
        }
        if (idTaken) continue;

        CachedRomRecord rec;
        rec.romId = best->id;
        rec.title = best->title;
        rec.fsName = best->fsName.empty() ? loc.fileName : best->fsName;
        rec.platformSlug = best->platformSlug.empty() ? loc.platformSlug : best->platformSlug;
        rec.platformDisplayName = best->platformDisplayName;
        rec.localPath = loc.filePath;
        rec.coverPath = bestCoverOf(*best);
        rec.discId = loc.discId;
        rec.fileSizeBytes = loc.fileSizeBytes;
        rec.isNativePspOrPsx = (loc.platformSlug == "psp" || loc.platformSlug == "psx");
        if (storage_.upsertCachedRom(rec)) {
            cachedRoms_.push_back(std::move(rec));
            changed = true;
        }
    }

    if (changed) cachedRoms_ = storage_.loadCachedRoms();
}

void RommAppPSP::pumpFocusedLocalCoverArt() {
    if (screen_ != AppScreen::Library || activeTab_ != MainTab::Local) return;
    if (offlineMode_ || !telemetry_.wifiConnected) return;
    if (localSel_ < 0 || localSel_ >= static_cast<int>(localScanned_.size())) return;

    const auto& sel = localScanned_[static_cast<size_t>(localSel_)];
    for (auto& c : cachedRoms_) {
        if (c.localPath != sel.filePath) continue;
        if (c.romId <= 0 || !c.coverPath.empty()) return;
        if (attemptedLocalCoverIds_.count(c.romId)) return;
        attemptedLocalCoverIds_.insert(c.romId);

        auto dRes = api_.fetchRomDetail(c.romId);
        if (dRes.success) {
            std::string url = dRes.value.boxArt.bestThumbnailUrl();
            if (!url.empty()) {
                c.coverPath = url;
                storage_.upsertCachedRom(c);
                texCache_.getOrRequest(url, false);
            }
        }
        return;
    }

    // Pre-existing SD ROM not yet linked to a RomM entry: try a quick RomM lookup once on focus.
    if (attemptedLocalCoverPaths_.count(sel.filePath)) return;
    attemptedLocalCoverPaths_.insert(sel.filePath);

    std::string rawTitle = sel.headerTitle.empty() ? sel.fileStem : sel.headerTitle;
    std::string query = stripRomParenTags(rawTitle);
    if (query.size() < 3) return;

    auto res = api_.fetchRoms(0, 0, query, "name", "asc", 8, 0);
    if (!res.success) return;

    std::string locSlug = EmulatorRegistry::canonicalSystemSlug(sel.platformSlug);
    float bestScore = 0.72f;
    const LibraryRom* best = nullptr;
    for (const auto& cand : res.value.roms) {
        if (cand.id <= 0) continue;
        if (EmulatorRegistry::canonicalSystemSlug(cand.platformSlug) != locSlug) continue;
        float sc = scoreRomFileMatch(cand.title, cand.fsName, sel.fileStem, sel.headerTitle);
        if (sc > bestScore) {
            bestScore = sc;
            best = &cand;
        }
    }
    if (!best) return;

    for (const auto& c : cachedRoms_) {
        if (c.romId == best->id) return;
    }

    CachedRomRecord rec;
    rec.romId = best->id;
    rec.title = best->title;
    rec.fsName = best->fsName.empty() ? sel.fileName : best->fsName;
    rec.platformSlug = best->platformSlug.empty() ? sel.platformSlug : best->platformSlug;
    rec.platformDisplayName = best->platformDisplayName;
    rec.localPath = sel.filePath;
    rec.coverPath = best->boxArt.bestThumbnailUrl();
    if (rec.coverPath.empty()) rec.coverPath = best->coverSmallUrl.empty() ? best->coverUrl : best->coverSmallUrl;
    rec.discId = sel.discId;
    rec.fileSizeBytes = sel.fileSizeBytes;
    rec.isNativePspOrPsx = (sel.platformSlug == "psp" || sel.platformSlug == "psx");
    if (storage_.upsertCachedRom(rec)) {
        cachedRoms_ = storage_.loadCachedRoms();
        if (!rec.coverPath.empty()) texCache_.getOrRequest(rec.coverPath, false);
    }
}

void RommAppPSP::refreshEmulatorStatus() {
    emuStatusList_ = EmulatorRegistry::inspectInstalledEmulators(storageRoot_);
}

void RommAppPSP::refreshBiosList() {
    biosList_.clear();
    if (offlineMode_) return;
    for (const auto& p : platforms_) {
        auto res = api_.fetchFirmware(p.id);
        if (!res.success && res.httpStatus == 0) break;
        if (res.success) {
            for (auto& fw : res.value) biosList_.push_back(std::move(fw));
        }
    }
}

void RommAppPSP::startQrDeviceAuth() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingStatus_ = norm.errorMessage;
        return;
    }
    settings_.serverOrigin = norm.origin;
    configureHttpFromSettings();
    if (!ensureWifi()) return;

    drawProgressOverlayFrame("Phone / QR Sign-In", "Requesting device code...", -1.0f, norm.origin);
    auto init = api_.initiateDeviceAuth("RomMulus PSP", settings_.clientDeviceIdentifier);
    if (!init.success) {
        onboardingStatus_ = init.errorMessage.empty() ? "QR auth unavailable on this server" : init.errorMessage;
        return;
    }
    qrInfo_ = init.value;
    qrMatrix_ = generateQrCode(qrInfo_.verificationUrl);
    qrAuthActive_ = true;
    qrPollCountdown_ = std::max(180, qrInfo_.pollIntervalSeconds * 60);
    onboardingStatus_ = "Scan QR on your phone or enter code: " + qrInfo_.userCode;
}

void RommAppPSP::pollQrDeviceAuthIfActive() {
    if (!qrAuthActive_) return;
    if (--qrPollCountdown_ > 0) return;
    qrPollCountdown_ = std::max(180, qrInfo_.pollIntervalSeconds * 60);

    auto poll = api_.pollDeviceAuth(qrInfo_.deviceCode);
    if (poll.status == DeviceAuthPollStatus::Approved) {
        qrAuthActive_ = false;
        settings_.bearerToken = poll.accessToken;
        settings_.deviceId = poll.deviceId;
        configureHttpFromSettings();
        auto me = api_.verifySession();
        if (me.success) {
            settings_.username = me.value.username;
            settings_.isAdmin = me.value.isAdmin;
        }
        if (settings_.deviceId.empty()) {
            auto reg = api_.registerDevice("PSP", settings_.clientDeviceIdentifier);
            if (reg.success) settings_.deviceId = reg.value;
        }
        storage_.saveSettings(settings_);
        offlineMode_ = false;
        handlePendingReturnSync();
        if (!loadInitialLibrary()) return;
        screen_ = AppScreen::Library;
        activeTab_ = MainTab::Home;
        showToast("Signed in as " + settings_.username, 200);
    } else if (poll.status == DeviceAuthPollStatus::Expired || poll.status == DeviceAuthPollStatus::Denied) {
        qrAuthActive_ = false;
        onboardingStatus_ = poll.errorMessage.empty() ? "QR sign-in expired" : poll.errorMessage;
    }
}

void RommAppPSP::performPasswordLogin() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingStatus_ = norm.errorMessage;
        return;
    }
    if (inputUsername_.empty() || inputPassword_.empty()) {
        onboardingStatus_ = "Enter both username and password";
        return;
    }

    settings_.serverOrigin = norm.origin;
    settings_.username = inputUsername_;
    configureHttpFromSettings();
    if (!ensureWifi()) return;

    drawProgressOverlayFrame("Signing In", "Authenticating with RomM...", -1.0f, norm.origin);
    auto login = api_.loginWithCredentials(inputUsername_, inputPassword_, "PSP", settings_.clientDeviceIdentifier);
    if (!login.success) {
        onboardingStatus_ = login.errorMessage.empty() ? "Sign-in failed" : login.errorMessage;
        return;
    }

    settings_.bearerToken = login.value.bearerToken;
    settings_.sessionCookie = http_.sessionCookie();
    settings_.deviceId = login.value.deviceId;
    settings_.username = login.value.user.username;
    settings_.isAdmin = login.value.user.isAdmin;
    settings_.serverVersion = login.value.heartbeat.version;
    inputPassword_.clear();
    storage_.saveSettings(settings_);
    configureHttpFromSettings();

    offlineMode_ = false;
    handlePendingReturnSync();
    if (!loadInitialLibrary()) return;
    screen_ = AppScreen::Library;
    activeTab_ = MainTab::Home;
    showToast("Welcome, " + settings_.username + "!", 200);
}

void RommAppPSP::performLogout() {
    settings_.bearerToken.clear();
    settings_.sessionCookie.clear();
    settings_.deviceId.clear();
    storage_.saveSettings(settings_);
    http_.setBearerToken("");
    http_.setSessionCookie("");
    qrAuthActive_ = false;
    offlineMode_ = false;
    onboardingStatus_ = "Signed out";
    screen_ = AppScreen::Onboarding;
}

void RommAppPSP::ensureRequiredBiosForEmulator(const EmulatorDescriptor& emu) {
    if (offlineMode_ || emu.biosRequirements.empty()) return;

    // Check if any required BIOS file is missing
    bool anyMissing = false;
    for (const auto& req : emu.biosRequirements) {
        if (!StorageManager::fileExists(storageRoot_ + req.destPath)) {
            anyMissing = true;
            break;
        }
    }
    if (!anyMissing) return;

    // Fetch firmware catalog once (platform-specific first, then global /api/firmware)
    if (biosList_.empty()) {
        auto fwRes = api_.fetchFirmware(detail_.platformId > 0 ? detail_.platformId : 0);
        if (fwRes.success && !fwRes.value.empty()) {
            biosList_ = std::move(fwRes.value);
        } else {
            auto allRes = api_.fetchFirmware(0);
            if (allRes.success) biosList_ = std::move(allRes.value);
        }
    }
    if (biosList_.empty()) return;

    auto lowerStr = [](std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    };

    for (const auto& req : emu.biosRequirements) {
        std::string dst = storageRoot_ + req.destPath;
        if (StorageManager::fileExists(dst)) continue;
        std::string wanted = lowerStr(req.fileName);
        for (const auto& fw : biosList_) {
            if (lowerStr(fw.fileName) == wanted) {
                std::string err;
                PlatformPSP::installBiosFromRomm(
                    api_, fw, dst,
                    [&](const std::string& stage, float p01, const std::string& det) -> bool {
                        drawProgressOverlayFrame("Auto-Installing BIOS", stage, p01, det);
                        return true;
                    },
                    err
                );
                break;
            }
        }
    }
}

void RommAppPSP::playOrLaunchDetailGame(const std::string& saveSlot, bool startFresh, int64_t specificServerSaveId) {
    // Finish legacy PSP CHD downloads before planning a launch or syncing saves.
    if (detailLocalPath_.empty() || !StorageManager::fileExists(detailLocalPath_) ||
        PlatformPSP::isPspChd(detail_.platformSlug, detailLocalPath_)) {
        if (!installDetailRom()) return;
    }

    // 2. Auto-convert any already-downloaded PS1 .chd/.bin/.img/.iso on SD into native Sony POPS EBOOT.PBP!
    std::string slug = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
    if (slug == "psx") {
        std::string lowerPath = detailLocalPath_;
        for (char& ch : lowerPath) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        auto endsWith = [&](const char* suf) {
            size_t slen = std::strlen(suf);
            return lowerPath.size() >= slen && lowerPath.compare(lowerPath.size() - slen, slen, suf) == 0;
        };
        if (endsWith(".chd") || endsWith(".bin") || endsWith(".img") || endsWith(".iso")) {
            std::string base = detailLocalPath_;
            size_t sl = base.rfind('/');
            if (sl != std::string::npos) base = base.substr(sl + 1);
            size_t dt = base.rfind('.');
            std::string stem = (dt == std::string::npos) ? base : base.substr(0, dt);

            std::string dataPsp = storageRoot_ + "/PSP/GAME/RomMulus/pops_data.psp";
            const PsxDiscTag cleanTag = parsePsxDiscTag(stem);
            std::string ebootDst = settings_.psxGamesDir + "/" +
                                   StorageManager::makePspGameFolderName(
                                       cleanTag.cleanStem.empty() ? stem : cleanTag.cleanStem
                                   ) + "/EBOOT.PBP";
            drawProgressOverlayFrame(detail_.title, "Preparing PS1 artwork...", -1.0f, "");
            auto conv = convertPsxDiscToPopsEboot(
                detailLocalPath_,
                ebootDst,
                detail_.title.empty() ? stem : detail_.title,
                dataPsp,
                !offlineMode_ ? fetchPopsArtwork(api_, detail_) : PopsArtwork{},
                [&](uint64_t done, uint64_t total, const std::string& st) -> bool {
                    PlatformPSP::keepAwake();
                    float p = (total > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : -1.0f;
                    std::string det = PlatformPSP::formatBytesShort(static_cast<int64_t>(done)) + " / " +
                                      PlatformPSP::formatBytesShort(static_cast<int64_t>(total)) + "  (O: Cancel)";
                    drawProgressOverlayFrame(detail_.title, st, p, det);
                    return !pollCancelButtonDuringTransfer();
                }
            );
            if (!conv.ok) {
                showToast(conv.errorMessage.empty() ? "PS1 POPS conversion failed" : conv.errorMessage, 260);
                return;
            }
            StorageManager::removeFile(detailLocalPath_);
            detailLocalPath_ = conv.ebootPath;
            detailDiscId_ = conv.discId;
            if (detail_.id > 0) {
                CachedRomRecord rec;
                if (auto ex = storage_.findCachedRom(detail_.id)) rec = *ex;
                rec.romId = detail_.id;
                rec.title = detail_.title;
                rec.fsName = detail_.fsName;
                rec.platformSlug = "psx";
                rec.platformDisplayName = detail_.platformDisplayName;
                rec.localPath = detailLocalPath_;
                rec.discId = detailDiscId_;
                rec.fileSizeBytes = StorageManager::fileSize(detailLocalPath_);
                rec.isNativePspOrPsx = true;
                if (rec.coverPath.empty()) rec.coverPath = detail_.boxArt.bestThumbnailUrl();
                storage_.upsertCachedRom(rec);
            }
            refreshLocalLibrary();
        }
    }

    // 3. Auto-provision any missing BIOS files (e.g. gba_bios.bin for TempGBA4PSP-mod) from RomM!
    if (const EmulatorDescriptor* pref = EmulatorRegistry::primaryEmulatorForPlatform(slug, settings_)) {
        ensureRequiredBiosForEmulator(*pref);
    }

    // 3. Plan launch & verify emulator exists
    auto plan = EmulatorRegistry::planLaunch(slug, detailLocalPath_, settings_, detailDiscId_);
    if (!plan.ok || !plan.descriptor) {
        showToast(plan.errorMessage.empty() ? "Emulator missing — open Settings -> Emulator Manager" : plan.errorMessage, 260);
        return;
    }

    // 3. Cloud Save Sync before launch
    if (!offlineMode_ && (settings_.autoSyncSaves || specificServerSaveId > 0) &&
        detail_.id > 0 && !plan.savePath.empty() && !startFresh) {
        std::string uploadName = EmulatorRegistry::cloudSaveFileName(
            *plan.descriptor, plan.savePath, detailLocalPath_, plan.discId
        );
        SaveSyncOutcome outcome;
        if (specificServerSaveId > 0) {
            drawProgressOverlayFrame(detail_.title, "Downloading selected cloud save...", -1.0f, saveSlot);
            outcome = plan.isDirectorySave
                ? saveSync_.pullServerPspSavedata(settings_.deviceId, detail_.id, saveSlot,
                                                  plan.descriptor->emulatorTag, specificServerSaveId,
                                                  plan.savePath, plan.discId)
                : saveSync_.pullServerSave(settings_.deviceId, detail_.id, saveSlot,
                                           plan.descriptor->emulatorTag, specificServerSaveId, plan.savePath);
        } else {
            drawProgressOverlayFrame(detail_.title, "Syncing cloud save...", -1.0f, saveSlot);
            outcome = plan.isDirectorySave
                ? saveSync_.syncPspSavedataFolder(settings_.deviceId, detail_.id, detail_.title, saveSlot,
                                                  plan.descriptor->emulatorTag, plan.savePath, plan.discId, uploadName)
                : saveSync_.syncSaveFile(settings_.deviceId, detail_.id, detail_.title, saveSlot,
                                         plan.descriptor->emulatorTag, plan.savePath, uploadName);
        }

        if (outcome.status == SaveSyncOutcomeStatus::NeedsPopsSetup) {
            setupSaveId_ = outcome.deferredPopsSaveId;
            setupSlot_ = saveSlot;
            modal_ = ActiveModal::PopsSetup;
            return;
        }
        if (outcome.status == SaveSyncOutcomeStatus::IncompatibleSave ||
            ((plan.isDirectorySave || plan.strategy == LaunchStrategy::NativePsxPops) &&
             (outcome.status == SaveSyncOutcomeStatus::OfflineOrFailed ||
              outcome.status == SaveSyncOutcomeStatus::AuthExpired))) {
            showToast(outcome.message, 260);
            return;
        }
        if (outcome.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
            activeConflict_ = outcome.conflict;
            conflictLocalPath_ = plan.savePath;
            conflictUploadName_ = uploadName;
            conflictEmulatorTag_ = plan.descriptor->emulatorTag;
            conflictSel_ = 0;
            modal_ = ActiveModal::SaveConflict;
            return;
        }
    }

    drawProgressOverlayFrame(detail_.title, "Launching via " + plan.descriptor->displayName + "...", 1.0f, "");
    launchDetailGame(saveSlot);
}

void RommAppPSP::recordGameLaunch(const std::string& saveSlot) {
    if (offlineMode_ || detail_.id <= 0) return;
    const bool wasAutoReconnect = autoReconnect_;
    autoReconnect_ = false;
    const bool recorded = api_.reportGameLaunch(
        settings_.deviceId, detail_.id, saveSlot.empty() ? kDefaultSaveSlot : saveSlot, std::time(nullptr)
    );
    autoReconnect_ = wasAutoReconnect;
    if (!recorded) {
        drawProgressOverlayFrame(detail_.title, "Launching game...", 1.0f, "Play history update failed");
    }
}

void RommAppPSP::launchDetailGame(const std::string& saveSlot, int64_t deferredPopsSaveId) {
    texCache_.clearRamCache();
    auto beforeHandoff = [&]() {
        recordGameLaunch(saveSlot);
        http_.closePersistentHandle();
        gfx_.shutdown();
    };

    std::string err;
    if (!PlatformPSP::launchPreparedRom(storage_, settings_, detail_, detailLocalPath_, detailDiscId_,
                                         saveSlot, err, deferredPopsSaveId, beforeHandoff)) {
        gfx_.init();
        showToast(err.empty() ? "Launch failed" : err, 260);
    }
}

bool RommAppPSP::isDetailPlayableLocally() const {
    return EmulatorRegistry::isPlayablePlatform(detail_.platformSlug);
}

bool RommAppPSP::canStreamDetail() const {
    return !offlineMode_ && detail_.id > 0 && streamingConfig_.isPlatformStreamable(detail_.platformSlug);
}

bool RommAppPSP::waitForStreamPoll() {
    for (int i = 0; i < 10; ++i) {
        if (!PlatformPSP::isRunning() || pollCancelButtonDuringTransfer()) return false;
        pspSleepMs(50);
    }
    return !pollCancelButtonDuringTransfer();
}

void RommAppPSP::streamDetailGame(StreamAction action) {
    if (!canStreamDetail()) {
        showToast("Streaming unavailable for this game");
        return;
    }
    if (!ensureWifi()) {
        showToast("Wi-Fi unavailable");
        return;
    }

    const StreamingContainerConfig* cfg = streamingConfig_.containerForPlatform(detail_.platformSlug);
    if (!cfg) {
        showToast("No streaming container configured for " + detail_.platformSlug);
        return;
    }

    const bool resuming = action == StreamAction::Reconnect;
    StreamingSessionClaim claim;
    if (action != StreamAction::Start) {
        claim = std::move(recoverableStream_);
        if (claim.claimedAt.empty() || claim.platform != detail_.platformSlug) {
            showToast("Stream changed. Please try again.");
            return;
        }
        if (!resuming) {
            drawProgressOverlayFrame(detail_.title, "Ending previous stream...", -1.0f, claim.romName);
            if (!api_.releaseStreamSession(claim.platform, true, claim.container, claim.claimedAt)) {
                showToast("Could not end the previous stream", 240);
                return;
            }
        }
    }
    if (!resuming) {
        const uint64_t deadline = pspNowMs() + 30000;
        for (;;) {
            drawProgressOverlayFrame(detail_.title, "Claiming streaming container...", 0.08f, cfg->label + "  (O: Cancel)");
            StreamingClaimConflict conflict;
            auto result = api_.claimStreamSession(detail_.id, 0, 0, false, &conflict);
            if (result.success) {
                claim = std::move(result.value);
                break;
            }
            // DELETE starts background teardown. Only a definite draining
            // response is safe to retry, never an ambiguous POST failure.
            if (conflict.draining && pspNowMs() < deadline) {
                drawProgressOverlayFrame(detail_.title, "Waiting for stream to close...", -1.0f, "O: Cancel");
                if (waitForStreamPoll()) continue;
                showToast("Stream cancelled");
                return;
            }
            if (!conflict.claimedAt.empty()) {
                auto owned = api_.findOwnedStream(detail_.platformSlug, conflict);
                if (owned.success) {
                    recoverableStream_ = std::move(owned.value);
                    recoverySel_ = 0;
                    modal_ = ActiveModal::StreamRecovery;
                } else {
                    showToast(owned.errorMessage, 260);
                }
            } else {
                showToast(result.errorMessage, 260);
            }
            return;
        }
    }

    // Poll /api/streaming/sessions/{platform}/status until RomM populates `host` (with ?token=...)
    const std::string title = resuming ? (claim.romName.empty() ? "Active stream" : claim.romName) : detail_.title;
    drawProgressOverlayFrame(title, resuming ? "Reconnecting to stream..." : "Starting stream...", 0.1f, "O: Cancel");
    std::string roomHost;
    std::string failure = "Streaming container timed out";
    const uint64_t launchDeadline = pspNowMs() + 90000;
    for (int poll = 0; pspNowMs() < launchDeadline; ++poll) {
        PlatformPSP::keepAwake();
        if (!PlatformPSP::isRunning() || pollCancelButtonDuringTransfer() || (poll && !waitForStreamPoll())) {
            failure = "Stream cancelled";
            break;
        }
        auto stRes = api_.fetchStreamStatus(claim.platform, claim.claimedAt);
        if (!stRes.success) {
            failure = stRes.errorMessage;
            break;
        }
        const auto& st = stRes.value;
        if (st.status == "ended" || st.status == "error" || st.status == "failed") {
            failure = st.terminationReason.empty() ? ("Container ended: " + st.status) : st.terminationReason;
            break;
        }
        if (!st.host.empty()) {
            roomHost = st.host;
            break;
        }
        std::string sub = st.extractionPhase.empty() ? ("Status: " + st.status) : ("Extracting: " + st.extractionPhase);
        drawProgressOverlayFrame(title, "Starting " + cfg->label + "...",
                                 std::min(0.84f, 0.12f + static_cast<float>(poll) * 0.015f),
                                 sub + "  (O: Cancel)");
    }

    if (roomHost.empty()) {
        if (!resuming) {
            drawProgressOverlayFrame(title, "Closing stream request...", -1.0f, failure);
            if (!api_.releaseStreamSession(claim.platform, false, claim.container, claim.claimedAt)) {
                failure += " (release not confirmed)";
            }
        }
        showToast(failure, 220);
        return;
    }

    // The server has started the game. Reconnecting is not another launch.
    if (!resuming) recordGameLaunch(kDefaultSaveSlot);
    StreamLaunchParams lp;
    lp.romId = resuming ? 0 : detail_.id;
    lp.romTitle = title;
    lp.platform = claim.platform;
    lp.container = claim.container;
    lp.claimedAt = claim.claimedAt;
    lp.emulatorLabel = cfg->label;
    lp.roomUrl = streaming::resolveRoomUrl(settings_.serverOrigin, roomHost);
    lp.serverOrigin = settings_.serverOrigin;
    lp.cookieHeader = http_.sessionCookie();
    lp.bearerToken = settings_.bearerToken;
    lp.caBundlePath = PlatformPSP::caBundlePath(selfEbootPath_);
    lp.stallReportPath = storage_.baseDir() + "/last_stream_stall.txt";
    lp.avcModulePath = selfEbootPath_.substr(0, selfEbootPath_.find_last_of('/') + 1) + "rommulus_avc.prx";
    lp.supportsLiveStates = cfg->supportsLiveStates;
    lp.hasAutosave = cfg->capabilities.hasAutosave;
    lp.maxSlots = cfg->capabilities.maxSlots;
    lp.width = (settings_.streamWidth > 0 && settings_.streamWidth <= 480) ? settings_.streamWidth : 480;
    lp.height = (settings_.streamHeight > 0 && settings_.streamHeight <= 272) ? settings_.streamHeight : 272;
    lp.jpegQuality = settings_.streamJpegQuality;
    lp.stretchFull = settings_.streamStretchFull;
    lp.allowInsecureTls = settings_.allowInsecureTls;

    // Free cover RAM & persistent TLS socket so Media Engine + Opus + WebRTC have max PSP-1000 headroom!
    texCache_.clearRamCache();
    http_.closePersistentHandle();

    StreamSessionPSP session;
    // Playback has its own reconnect menu and display-buffer ownership.
    autoReconnect_ = false;
    uint64_t closingSince = 0, lastCloseDraw = 0;
    std::string lastCloseStage;
    auto res = session.runInteractive(
        gfx_, api_, settings_, storage_, lp,
        [&](const std::string& stage, float frac, const std::string& det) -> bool {
            drawProgressOverlayFrame(title, stage, frac, det + "  (O: Cancel)");
            return !pollCancelButtonDuringTransfer();
        },
        [&](const char* stage) {
            PlatformPSP::keepAwake();
            uint64_t now = pspNowMs();
            if (!closingSince) closingSince = now;
            if (lastCloseStage == stage && now - lastCloseDraw < 150) return;
            lastCloseStage = stage;
            lastCloseDraw = now;
            drawProgressOverlayFrame(title, stage, -1.0f,
                "Closing stream: " + std::to_string((now - closingSince) / 1000) + "s elapsed");
        }
    );

    autoReconnect_ = true;
    if (!res.disconnectDiagnostic.empty() &&
        !StorageManager::writeFileAtomic(storage_.baseDir() + "/last_stream_disconnect.txt", res.disconnectDiagnostic)) {
        res.errorMessage += " (diagnostic write failed)";
    }
    if (!res.ran) {
        if (res.errorMessage.empty()) res.errorMessage = "Stream connection failed";
        if (!resuming && !api_.releaseStreamSession(claim.platform, false, claim.container, claim.claimedAt)) {
            res.errorMessage += " (release not confirmed)";
        }
        showToast(res.errorMessage, 280);
    } else if (!res.errorMessage.empty()) {
        showToast(res.errorMessage, 280);
    } else {
        showToast(res.savedOnExit ? "Stream ended (save persisted)" : "Stream ended", 200);
    }
}

bool RommAppPSP::installDetailRom() {
    const bool localChd = PlatformPSP::isPspChd(detail_.platformSlug, detailLocalPath_) &&
                          StorageManager::fileExists(detailLocalPath_);
    if (!localChd && (offlineMode_ || detail_.id <= 0)) {
        showToast("Connect to RomM to download games");
        return false;
    }
    if (!localChd && !ensureWifi()) {
        showToast("Wi-Fi unavailable");
        return false;
    }

    if (EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "psp") texCache_.clearRamCache();
    std::string installedPath, discId, err;
    InstallProgressFn progress = [&](const std::string& stage, float p01, const std::string& det) {
        drawProgressOverlayFrame(detail_.title, stage, p01, det + "  (O: Cancel)");
        return !pollCancelButtonDuringTransfer();
    };
    bool ok = localChd
        ? PlatformPSP::convertPspChd(detailLocalPath_, progress, installedPath, discId, err)
        : PlatformPSP::installRomFromRomm(api_, storage_, settings_, detail_, progress, installedPath, discId, err);

    if (!ok) {
        if (!localChd && EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "psp") {
            refreshLocalLibrary();
            refreshDetailStatusCache();
        }
        showToast(err.empty() ? "Install failed" : err, 240);
        return false;
    }

    CachedRomRecord rec;
    rec.romId = detail_.id;
    rec.title = detail_.title;
    rec.fsName = detail_.fsName;
    rec.platformSlug = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
    rec.platformDisplayName = detail_.platformDisplayName;
    rec.localPath = installedPath;
    rec.coverPath = detail_.boxArt.bestThumbnailUrl();
    rec.discId = discId;
    rec.fileSizeBytes = StorageManager::fileSize(installedPath);
    rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
    rec.isNativePspOrPsx = (rec.platformSlug == "psp" || rec.platformSlug == "psx");
    const bool cached = rec.romId <= 0 || storage_.upsertCachedRom(rec);
    // For multi-disc PS1 sibling sets, link every disc's RomM ID to the shared EBOOT.PBP and Disc 1 ID.
    if (rec.platformSlug == "psx") {
        for (const auto& sib : collectPsxSiblingDiscs(detail_)) {
            if (sib.romId <= 0 || sib.romId == rec.romId) continue;
            CachedRomRecord sibRec = rec;
            sibRec.romId = sib.romId;
            if (!sib.fsNameNoExt.empty()) sibRec.fsName = sib.fsNameNoExt;
            storage_.upsertCachedRom(sibRec);
        }
    }
    // Warm local .ptex cover cache right away so Local tab shows art even offline!
    if (!rec.coverPath.empty()) texCache_.getOrRequest(rec.coverPath, true);

    refreshLocalLibrary();
    detailLocalPath_ = installedPath;
    detailDiscId_ = discId;
    if (!cached) {
        showToast("ROM saved but library update failed", 240);
        return false;
    }
    showToast("Installed: " + detail_.title, 200);
    return true;
}

void RommAppPSP::deleteDetailLocalRom() {
    if (detailLocalPath_.empty()) return;
    StorageManager::removeFile(detailLocalPath_);
    // For PS1 EBOOTs in ms0:/PSP/GAME/<folder>/EBOOT.PBP, also clean up POPS_LOG.TXT and the now-empty
    // parent folder so Sony XMB does not display a "Corrupted Data" icon for the removed game.
    const std::string psxPrefix = settings_.psxGamesDir + "/";
    if (detailLocalPath_.rfind(psxPrefix, 0) == 0) {
        size_t lastSlash = detailLocalPath_.rfind('/');
        if (lastSlash != std::string::npos && lastSlash > psxPrefix.size()) {
            std::string gameDir = detailLocalPath_.substr(0, lastSlash);
            std::string folder = gameDir.substr(psxPrefix.size());
            if (!folder.empty() && folder.find('/') == std::string::npos && folder != "RomMulus") {
                StorageManager::removeFile(gameDir + "/POPS_LOG.TXT");
                StorageManager::removeEmptyDirectory(gameDir);
            }
        }
    }
    if (detail_.id > 0) storage_.removeCachedRom(detail_.id);
    if (EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "psx") {
        for (const auto& sib : collectPsxSiblingDiscs(detail_)) {
            if (sib.romId > 0) storage_.removeCachedRom(sib.romId);
        }
    }
    refreshLocalLibrary();
    detailLocalPath_.clear();
    detailDiscId_.clear();
    showToast("Deleted local ROM");
}

void RommAppPSP::syncDetailSaveNow() {
    if (offlineMode_ || detail_.id <= 0 || detailLocalPath_.empty() ||
        PlatformPSP::isPspChd(detail_.platformSlug, detailLocalPath_)) {
        showToast("Install ROM and connect online to sync saves");
        return;
    }
    std::string slug = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
    auto plan = EmulatorRegistry::planLaunch(slug, detailLocalPath_, settings_, detailDiscId_);
    if (!plan.descriptor || plan.savePath.empty()) {
        showToast("This system has no synced save file");
        return;
    }
    std::string uploadName = EmulatorRegistry::cloudSaveFileName(
        *plan.descriptor, plan.savePath, detailLocalPath_, plan.discId
    );
    drawProgressOverlayFrame(detail_.title, "Syncing save with RomM...", -1.0f, uploadName);
    SaveSyncOutcome res = plan.isDirectorySave
        ? saveSync_.syncPspSavedataFolder(settings_.deviceId, detail_.id, detail_.title, kDefaultSaveSlot,
                                          plan.descriptor->emulatorTag, plan.savePath, plan.discId, uploadName)
        : saveSync_.syncSaveFile(settings_.deviceId, detail_.id, detail_.title, kDefaultSaveSlot,
                                 plan.descriptor->emulatorTag, plan.savePath, uploadName);

    if (res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
        activeConflict_ = res.conflict;
        conflictLocalPath_ = plan.savePath;
        conflictUploadName_ = uploadName;
        conflictEmulatorTag_ = plan.descriptor->emulatorTag;
        conflictSel_ = 0;
        modal_ = ActiveModal::SaveConflict;
    } else {
        showToast(res.message.empty() ? "Save synced" : res.message, 220);
    }
}

void RommAppPSP::openSavePicker() {
    if (offlineMode_ || detail_.id <= 0) {
        showToast("Connect online to browse cloud saves");
        return;
    }
    drawProgressOverlayFrame(detail_.title, "Fetching cloud saves...", -1.0f, "");
    auto res = api_.fetchSavesForRom(detail_.id);
    if (!res.success) {
        showToast("Failed fetching saves");
        return;
    }
    savePickerList_ = std::move(res.value);
    savePickerSel_ = 0;
    modal_ = ActiveModal::SavePicker;
}

void RommAppPSP::handleConflictResolution(ConflictChoice choice) {
    drawProgressOverlayFrame(activeConflict_.romTitle,
                             choice == ConflictChoice::KeepLocal ? "Uploading local save..." : "Downloading cloud save...",
                             -1.0f, "");
    auto res = saveSync_.resolveConflict(
        settings_.deviceId, activeConflict_, conflictEmulatorTag_,
        conflictLocalPath_, conflictUploadName_, choice
    );
    modal_ = ActiveModal::None;
    showToast(res.message.empty() ? "Conflict resolved" : res.message, 200);
}

void RommAppPSP::toggleFavoriteDetail() {
    if (offlineMode_ || detail_.id <= 0) {
        showToast("Favorites unavailable offline");
        return;
    }
    bool add = !detailIsFavorite_;
    auto res = api_.toggleFavoriteCollection(detail_.id, add);
    if (res.success) {
        if (add) favoriteRomIds_.insert(detail_.id);
        else favoriteRomIds_.erase(detail_.id);
        detailIsFavorite_ = add;
        showToast(add ? "Added to Favorites" : "Removed from Favorites");
    } else {
        showToast("Failed updating Favorites");
    }
}

void RommAppPSP::showToast(const std::string& msg, int durationFrames) {
    toastMsg_ = msg;
    toastFrames_ = durationFrames;
}

bool RommAppPSP::pollCancelButtonDuringTransfer() {
#ifdef __PSP__
    SceCtrlData pad{};
    sceCtrlPeekBufferPositive(&pad, 1);
    return (pad.Buttons & PSP_CTRL_CIRCLE) != 0;
#else
    return false;
#endif
}

void RommAppPSP::run() {
    while (PlatformPSP::isRunning()) {
        uint32_t buttons = 0;
        int8_t analogX = 0;
        int8_t analogY = 0;
#ifdef __PSP__
        SceCtrlData pad{};
        sceCtrlPeekBufferPositive(&pad, 1);
        buttons = pad.Buttons;
        analogX = static_cast<int8_t>(static_cast<int>(pad.Lx) - 128);
        analogY = static_cast<int8_t>(static_cast<int>(pad.Ly) - 128);
#endif
        uint32_t kDown = buttons & ~prevButtons_;
        // Smooth key repeat on D-pad
        uint32_t navHeld = buttons & (PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT);
        if (navHeld != 0 && navHeld == repeatMask_) {
            if (++repeatTimer_ >= 16 && (repeatTimer_ % 4 == 0)) {
                kDown |= navHeld;
            }
        } else {
            repeatMask_ = navHeld;
            repeatTimer_ = 0;
        }
        prevButtons_ = buttons;

        if (++telemetryTick_ >= 60) {
            telemetryTick_ = 0;
            telemetry_ = PlatformPSP::readTelemetry();
        }
        if (toastFrames_ > 0) --toastFrames_;

        handleInput(kDown, buttons, analogX, analogY);
        if (screen_ == AppScreen::Onboarding) {
            pollQrDeviceAuthIfActive();
        }
        if (reconnectFailed_) {
            if (screen_ == AppScreen::Onboarding) {
                qrAuthActive_ = false;
                reconnectFailed_ = false;
            } else {
                enterOfflineMode(onboardingStatus_ == "Cancelled" ? "Cancelled" : "Wi-Fi unavailable");
            }
        }

        // Pause cover-art network/SD I/O on Settings tab so Settings navigation is silky 60 FPS!
        if (!offlineMode_ && !(screen_ == AppScreen::Library && activeTab_ == MainTab::Settings)) {
            autoReconnect_ = false;
            pumpFocusedLocalCoverArt();
            texCache_.pumpNetworkFetch(telemetry_.wifiConnected, 10);
            autoReconnect_ = true;
        }
        renderFrame();
    }
}

void RommAppPSP::handleInput(uint32_t kDown, uint32_t kHeld, int8_t analogX, int8_t analogY) {
    if (controls_.active()) {
        controls_.update(kDown, padInput(kHeld, analogX, analogY));
        return;
    }
    if (keyboard_.isOpen()) {
        auto ev = keyboard_.handleInput(kDown);
        if (ev == KeyboardEvent::Confirmed) {
            std::string val = keyboard_.value();
            if (kbTarget_ == KeyboardTarget::ServerUrl) inputServerUrl_ = val;
            else if (kbTarget_ == KeyboardTarget::Username) inputUsername_ = val;
            else if (kbTarget_ == KeyboardTarget::Password) inputPassword_ = val;
            else if (kbTarget_ == KeyboardTarget::Search) runSearchQuery(val);
            kbTarget_ = KeyboardTarget::None;
        } else if (ev == KeyboardEvent::Cancelled) {
            kbTarget_ = KeyboardTarget::None;
        }
        return;
    }

    if (modal_ != ActiveModal::None) {
        handleModalInput(kDown);
        return;
    }

    switch (screen_) {
        case AppScreen::Onboarding:
            handleOnboardingInput(kDown);
            break;
        case AppScreen::Library:
        case AppScreen::PlatformRoms:
        case AppScreen::CollectionRoms:
            handleLibraryInput(kDown);
            break;
        case AppScreen::GameDetail:
            handleGameDetailInput(kDown, analogX, analogY);
            break;
    }
}

void RommAppPSP::handleOnboardingInput(uint32_t kDown) {
    if (kDown & PSP_CTRL_UP) onboardingFocus_ = (onboardingFocus_ + 5) % 6;
    if (kDown & PSP_CTRL_DOWN) onboardingFocus_ = (onboardingFocus_ + 1) % 6;
    if (kDown & PSP_CTRL_CIRCLE && qrAuthActive_) {
        qrAuthActive_ = false;
        onboardingStatus_.clear();
        return;
    }
    if (kDown & PSP_CTRL_CROSS) {
        switch (onboardingFocus_) {
            case 0:
                kbTarget_ = KeyboardTarget::ServerUrl;
                keyboard_.open("RomM Server URL", inputServerUrl_, false, true);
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
                offlineMode_ = true;
                activeTab_ = MainTab::Local;
                screen_ = AppScreen::Library;
                refreshLocalLibrary();
                break;
        }
    }
}

void RommAppPSP::handleLibraryInput(uint32_t kDown) {
    if (kDown & (PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
        texCache_.notifyNavigationMoved();
    }

    // Sub-screens: PlatformRoms & CollectionRoms
    if (screen_ == AppScreen::PlatformRoms) {
        if (kDown & PSP_CTRL_CIRCLE) {
            screen_ = AppScreen::Library;
            return;
        }
        int n = static_cast<int>(platformRoms_.size());
        if (n > 0) {
            if (kDown & PSP_CTRL_UP) platRomSel_ = (platRomSel_ + n - 1) % n;
            if (kDown & PSP_CTRL_DOWN) platRomSel_ = (platRomSel_ + 1) % n;
            if (kDown & PSP_CTRL_CROSS) openGameDetail(platformRoms_[static_cast<size_t>(platRomSel_)]);
        }
        if ((kDown & PSP_CTRL_LTRIGGER) && platformOffset_ >= kPlatformPageSize) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformOffset_ - kPlatformPageSize);
        }
        if ((kDown & PSP_CTRL_RTRIGGER) && platformOffset_ + kPlatformPageSize < platformRomsTotal_) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformOffset_ + kPlatformPageSize);
        }
        return;
    }

    if (screen_ == AppScreen::CollectionRoms) {
        if (kDown & PSP_CTRL_CIRCLE) {
            screen_ = AppScreen::Library;
            return;
        }
        int n = static_cast<int>(collectionRoms_.size());
        if (n > 0) {
            if (kDown & PSP_CTRL_UP) collRomSel_ = (collRomSel_ + n - 1) % n;
            if (kDown & PSP_CTRL_DOWN) collRomSel_ = (collRomSel_ + 1) % n;
            if (kDown & PSP_CTRL_CROSS) openGameDetail(collectionRoms_[static_cast<size_t>(collRomSel_)]);
        }
        return;
    }

    // Main 6-tab switching with L / R
    if (kDown & PSP_CTRL_LTRIGGER) {
        activeTab_ = static_cast<MainTab>((static_cast<int>(activeTab_) + 5) % 6);
        if (activeTab_ == MainTab::Settings) refreshCoverCacheSize();
        texCache_.notifyNavigationMoved();
        return;
    }
    if (kDown & PSP_CTRL_RTRIGGER) {
        activeTab_ = static_cast<MainTab>((static_cast<int>(activeTab_) + 1) % 6);
        if (activeTab_ == MainTab::Settings) refreshCoverCacheSize();
        texCache_.notifyNavigationMoved();
        return;
    }
    if (kDown & PSP_CTRL_SQUARE) {
        activeTab_ = MainTab::Search;
        kbTarget_ = KeyboardTarget::Search;
        keyboard_.open("Search RomM Library", searchQuery_, false, false);
        return;
    }

    switch (activeTab_) {
        case MainTab::Home: {
            if (kDown & PSP_CTRL_TRIANGLE) {
                homeShelfIdx_ = 1 - homeShelfIdx_;
                homeSel_ = homeScroll_ = 0;
                return;
            }
            const auto& list = (homeShelfIdx_ == 0) ? continueRoms_ : recentRoms_;
            int n = static_cast<int>(list.size());
            if (n > 0) {
                if (kDown & PSP_CTRL_UP) homeSel_ = (homeSel_ + n - 1) % n;
                if (kDown & PSP_CTRL_DOWN) homeSel_ = (homeSel_ + 1) % n;
                if (kDown & PSP_CTRL_CROSS) openGameDetail(list[static_cast<size_t>(homeSel_)]);
            }
            break;
        }
        case MainTab::Platforms: {
            int n = static_cast<int>(platforms_.size());
            if (n > 0) {
                if (kDown & PSP_CTRL_UP) platSel_ = (platSel_ + n - 1) % n;
                if (kDown & PSP_CTRL_DOWN) platSel_ = (platSel_ + 1) % n;
                if (kDown & PSP_CTRL_CROSS) {
                    const auto& p = platforms_[static_cast<size_t>(platSel_)];
                    loadPlatformRoms(p.id, p.displayName, 0);
                }
            }
            break;
        }
        case MainTab::Collections: {
            int n = static_cast<int>(collections_.size());
            if (n > 0) {
                if (kDown & PSP_CTRL_UP) collSel_ = (collSel_ + n - 1) % n;
                if (kDown & PSP_CTRL_DOWN) collSel_ = (collSel_ + 1) % n;
                if (kDown & PSP_CTRL_CROSS) {
                    const auto& c = collections_[static_cast<size_t>(collSel_)];
                    loadCollectionRoms(c.id, c.name);
                }
            }
            break;
        }
        case MainTab::Search: {
            int n = static_cast<int>(searchResults_.size());
            if (kDown & PSP_CTRL_TRIANGLE) {
                kbTarget_ = KeyboardTarget::Search;
                keyboard_.open("Search RomM Library", searchQuery_, false, false);
                return;
            }
            if (n > 0) {
                if (kDown & PSP_CTRL_UP) searchSel_ = (searchSel_ + n - 1) % n;
                if (kDown & PSP_CTRL_DOWN) searchSel_ = (searchSel_ + 1) % n;
                if (kDown & PSP_CTRL_CROSS) openGameDetail(searchResults_[static_cast<size_t>(searchSel_)]);
            } else if (kDown & PSP_CTRL_CROSS) {
                kbTarget_ = KeyboardTarget::Search;
                keyboard_.open("Search RomM Library", searchQuery_, false, false);
            }
            break;
        }
        case MainTab::Local: {
            if (kDown & PSP_CTRL_TRIANGLE) {
                refreshLocalLibrary();
                showToast("Rescanned SD (" + std::to_string(localScanned_.size()) + " ROMs)");
                return;
            }
            int n = static_cast<int>(localScanned_.size());
            if (n > 0) {
                if (kDown & PSP_CTRL_UP) localSel_ = (localSel_ + n - 1) % n;
                if (kDown & PSP_CTRL_DOWN) localSel_ = (localSel_ + 1) % n;
                if (kDown & PSP_CTRL_CROSS) openLocalRomDetail(localScanned_[static_cast<size_t>(localSel_)]);
            }
            break;
        }
        case MainTab::Settings: {
            if (kDown & PSP_CTRL_UP) settingsSel_ = (settingsSel_ + kSettingsItemCount - 1) % kSettingsItemCount;
            if (kDown & PSP_CTRL_DOWN) settingsSel_ = (settingsSel_ + 1) % kSettingsItemCount;
            if (kDown & PSP_CTRL_CROSS) {
                switch (settingsSel_) {
                    case 0: // Theme
                        settings_.theme = static_cast<RommTheme>((static_cast<int>(settings_.theme) + 1) % 6);
                        storage_.saveSettings(settings_);
                        break;
                    case 1: // Auto-sync saves
                        settings_.autoSyncSaves = !settings_.autoSyncSaves;
                        storage_.saveSettings(settings_);
                        break;
                    case 2: // Show unsupported systems (0 ms instant in-RAM filter!)
                        settings_.showUnsupportedSystems = !settings_.showUnsupportedSystems;
                        storage_.saveSettings(settings_);
                        rebuildVisibleLibrary();
                        showToast(settings_.showUnsupportedSystems ? "Showing all platforms" : "Showing PSP-playable platforms");
                        break;
                    case 3: // GBA emulator preference
                        settings_.preferStandaloneGba = !settings_.preferStandaloneGba;
                        storage_.saveSettings(settings_);
                        break;
                    case 4: // Genesis emulator preference
                        settings_.preferStandaloneGenesis = !settings_.preferStandaloneGenesis;
                        storage_.saveSettings(settings_);
                        break;
                    case 5: // NES emulator preference
                        settings_.preferQuickNes = !settings_.preferQuickNes;
                        storage_.saveSettings(settings_);
                        break;
                    case 6: // Emulator Manager
                        refreshEmulatorStatus();
                        emuMgrSel_ = emuMgrScroll_ = 0;
                        modal_ = ActiveModal::EmulatorManager;
                        break;
                    case 7: // BIOS / Firmware Manager
                        drawProgressOverlayFrame("BIOS Manager", "Fetching firmware list...", -1.0f, "");
                        refreshBiosList();
                        biosMgrSel_ = biosMgrScroll_ = 0;
                        modal_ = ActiveModal::BiosManager;
                        break;
                    case 8:
                        controls_.openPicker(storage_.baseDir(), settings_.streamSwapFaceButtons);
                        break;
                    case 9: // Clear cover cache
                        texCache_.clearRamCache();
                        storage_.clearCoverCache();
                        refreshCoverCacheSize();
                        showToast("Cleared cover art cache");
                        break;
                    case 10: // Reconnect Wi-Fi
                        http_.closePersistentHandle();
                        if (ensureWifi()) attemptAutoLogin();
                        break;
                    case 11: // Sign Out
                        performLogout();
                        break;
                }
            }
            break;
        }
    }
}

void RommAppPSP::handleGameDetailInput(uint32_t kDown, int8_t /*analogX*/, int8_t /*analogY*/) {
    if (kDown & PSP_CTRL_CIRCLE) {
        screen_ = returnScreen_;
        return;
    }

    bool playable = isDetailPlayableLocally();
    bool streamable = canStreamDetail();
    enum class Act { Play, Stream, DownloadOrDelete, SyncSave, ChooseSave, Favorite };
    std::vector<Act> acts;
    if (playable) acts.push_back(Act::Play);
    if (streamable) acts.push_back(Act::Stream);
    if (playable) {
        acts.push_back(Act::DownloadOrDelete);
        acts.push_back(Act::SyncSave);
        acts.push_back(Act::ChooseSave);
    }
    acts.push_back(Act::Favorite);

    int n = static_cast<int>(acts.size());
    if (detailActionIdx_ >= n) detailActionIdx_ = 0;
    if (kDown & PSP_CTRL_UP) detailActionIdx_ = (detailActionIdx_ + n - 1) % n;
    if (kDown & PSP_CTRL_DOWN) detailActionIdx_ = (detailActionIdx_ + 1) % n;

    if (kDown & PSP_CTRL_CROSS) {
        switch (acts[static_cast<size_t>(detailActionIdx_)]) {
            case Act::Play: playOrLaunchDetailGame(); break;
            case Act::Stream: streamDetailGame(); break;
            case Act::DownloadOrDelete:
                if (!detailLocalPath_.empty()) deleteDetailLocalRom();
                else installDetailRom();
                break;
            case Act::SyncSave: syncDetailSaveNow(); break;
            case Act::ChooseSave: openSavePicker(); break;
            case Act::Favorite: toggleFavoriteDetail(); break;
        }
    }
}

void RommAppPSP::handleModalInput(uint32_t kDown) {
    if (kDown & PSP_CTRL_CIRCLE) {
        modal_ = ActiveModal::None;
        return;
    }

    switch (modal_) {
        case ActiveModal::PopsSetup:
            if (kDown & PSP_CTRL_CROSS) {
                modal_ = ActiveModal::None;
                launchDetailGame(setupSlot_, setupSaveId_);
            }
            break;
        case ActiveModal::StreamRecovery:
            if (kDown & (PSP_CTRL_UP | PSP_CTRL_DOWN)) recoverySel_ = 1 - recoverySel_;
            if (kDown & PSP_CTRL_CROSS) {
                modal_ = ActiveModal::None;
                streamDetailGame(recoverySel_ == 0 ? StreamAction::Reconnect : StreamAction::Restart);
            }
            break;
        case ActiveModal::SavePicker: {
            int total = 2 + static_cast<int>(savePickerList_.size()); // Latest, Start Fresh, + server saves
            if (kDown & PSP_CTRL_UP) savePickerSel_ = (savePickerSel_ + total - 1) % total;
            if (kDown & PSP_CTRL_DOWN) savePickerSel_ = (savePickerSel_ + 1) % total;
            if (kDown & PSP_CTRL_CROSS) {
                modal_ = ActiveModal::None;
                if (savePickerSel_ == 0) {
                    playOrLaunchDetailGame(kDefaultSaveSlot, false, 0);
                } else if (savePickerSel_ == 1) {
                    playOrLaunchDetailGame(kDefaultSaveSlot, true, 0);
                } else {
                    const auto& sv = savePickerList_[static_cast<size_t>(savePickerSel_ - 2)];
                    playOrLaunchDetailGame(sv.slot.empty() ? kDefaultSaveSlot : sv.slot, false, sv.saveId);
                }
            }
            break;
        }
        case ActiveModal::SaveConflict: {
            if (kDown & (PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
                conflictSel_ = 1 - conflictSel_;
            }
            if (kDown & PSP_CTRL_CROSS) {
                handleConflictResolution(conflictSel_ == 0 ? ConflictChoice::KeepLocal : ConflictChoice::KeepServer);
            }
            break;
        }
        case ActiveModal::EmulatorManager: {
            int n = static_cast<int>(emuStatusList_.size());
            if (n == 0) return;
            if (kDown & PSP_CTRL_UP) emuMgrSel_ = (emuMgrSel_ + n - 1) % n;
            if (kDown & PSP_CTRL_DOWN) emuMgrSel_ = (emuMgrSel_ + 1) % n;
            if (kDown & PSP_CTRL_CROSS) {
                const auto& st = emuStatusList_[static_cast<size_t>(emuMgrSel_)];
                if (!st.descriptor || st.descriptor->isBuiltInHardware) {
                    showToast("Built into PSP CFW — ready to use!");
                    return;
                }
                if (offlineMode_ || !ensureWifi()) {
                    showToast("Wi-Fi needed to download emulator");
                    return;
                }
                std::string err;
                bool ok = PlatformPSP::downloadAndInstallEmulator(
                    api_, storage_, settings_, *st.descriptor,
                    [&](const std::string& stage, float p01, const std::string& det) -> bool {
                        drawProgressOverlayFrame(st.descriptor->displayName, stage, p01, det + "  (O: Cancel)");
                        return !pollCancelButtonDuringTransfer();
                    },
                    err
                );
                refreshEmulatorStatus();
                showToast(ok ? ("Installed " + st.descriptor->displayName) : err, ok ? 220 : 360);
            }
            break;
        }
        case ActiveModal::BiosManager: {
            int n = static_cast<int>(biosList_.size());
            if (n == 0) return;
            if (kDown & PSP_CTRL_UP) biosMgrSel_ = (biosMgrSel_ + n - 1) % n;
            if (kDown & PSP_CTRL_DOWN) biosMgrSel_ = (biosMgrSel_ + 1) % n;
            if (kDown & PSP_CTRL_CROSS) {
                const auto& fw = biosList_[static_cast<size_t>(biosMgrSel_)];
                std::string dst = storageRoot_ + "/PSP/RETROARCH/SYSTEM/" + fw.fileName;
                // Also match specific standalone emulator BIOS requirements (e.g. gba_bios.bin -> TempGBA4PSP)
                for (const auto& emu : EmulatorRegistry::allEmulators()) {
                    for (const auto& req : emu.biosRequirements) {
                        if (req.fileName == fw.fileName) {
                            dst = storageRoot_ + req.destPath;
                            break;
                        }
                    }
                }
                std::string err;
                bool ok = PlatformPSP::installBiosFromRomm(
                    api_, fw, dst,
                    [&](const std::string& stage, float p01, const std::string& det) -> bool {
                        drawProgressOverlayFrame("BIOS Download", stage, p01, det);
                        return !pollCancelButtonDuringTransfer();
                    },
                    err
                );
                showToast(ok ? ("Installed BIOS: " + fw.fileName) : err, 220);
            }
            break;
        }
        case ActiveModal::None:
            break;
    }
}

} // namespace rommpsp
