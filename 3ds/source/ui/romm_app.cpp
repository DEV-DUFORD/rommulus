#include "romm_app.hpp"
#include "romm3ds/archive_extract.hpp"
#include "romm3ds/crypto_utils.hpp"
#include "romm3ds/rom_match.hpp"
#include "romm3ds/romm_url.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <unordered_set>

namespace romm3ds {

namespace {

constexpr int kPageSize = 30;

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

RommApp3DS::RommApp3DS()
    : storage_("sdmc:/3ds/rommulus"),
      http_(),
      api_(http_),
      saveSync_(api_, storage_),
      texCache_(api_, storage_, 24) {}

RommApp3DS::~RommApp3DS() {
    shutdown();
}

bool RommApp3DS::init() {
    auto logBoot = [](const char* step) {
        FILE* f = std::fopen("sdmc:/3ds/rommulus/boot.log", "a");
        if (f) {
            std::fprintf(f, "%s\n", step);
            std::fclose(f);
        }
    };

    // Initialize graphics first so real 3DS screens come up immediately
    gfxInitDefault();

    storage_.ensureDirectories();
    std::remove("sdmc:/3ds/rommulus/boot.log");
    logBoot("1:gfx_ok");

    Platform3DS::initServices();
    const bool has3d = Platform3DS::has3dScreen();
    gfxSet3D(has3d); // Only allocate right-eye 3D framebuffer on 3D-capable models (saves ~576 KB on 2DS!)
    logBoot("2:services_ok");

    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();

    topLeft_  = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    topRight_ = has3d ? C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT) : nullptr;
    bottom_   = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    textBuf_  = C2D_TextBufNew(4096);
    logBoot("3:c3d_c2d_ok");

    box3d_.init();
    // Load persisted settings, saved cover-cache size & CA bundle from romfs:/cacert.pem
    settings_ = storage_.loadSettings();
    gfxSet3D(has3d && settings_.video.enableStereo3dUi);
    storage_.loadSavedCoverCacheBytes();
    http_.setCaBundlePath("romfs:/cacert.pem");
    configureHttpFromSettings();
    texCache_.startWorker();
    aptHook(&aptHookCookie_, aptHookCallback, this);
    aptHookRegistered_ = true;
    logBoot("4:box3d_worker_ok");

    telemetry_ = Platform3DS::getTelemetry();
    texCache_.setMaxTextures(telemetry_.isNew3ds ? 48 : 12);
    if (!telemetry_.isNew3ds) {
        streamBitrateIdx_ = 3; // 550 kbps default/max for Old 3DS/2DS
        streamResIdx_ = 0;     // 400x240 native top screen
        streamTargetFps_ = 30; // Locked 30 FPS cap on Old 3DS/2DS
    }
    logBoot("5:settings_ok");

    if (!settings_.serverOrigin.empty()) {
        inputServerUrl_ = settings_.serverOrigin;
    }
    if (!settings_.username.empty()) {
        inputUsername_ = settings_.username;
    }

    refreshLocalLibrary();
    attemptAutoLogin();
    logBoot("6:ready");
    return true;
}

void RommApp3DS::aptHookCallback(APT_HookType hook, void* param) {
    auto* self = static_cast<RommApp3DS*>(param);
    if (self) self->onAptHook(hook);
}

void RommApp3DS::onAptHook(APT_HookType hook) {
    switch (hook) {
        case APTHOOK_ONSLEEP:
        case APTHOOK_ONSUSPEND:
            texCache_.setPaused(true);
            http_.tryClosePersistentHandle();
            if (emu_.isRunning()) {
                emu_.setAudioPaused(true);
                emu_.flushSaveRam();
            }
            if (screen_ == AppScreen::Streaming && stream_.isActive()) {
                streamTouchL3_ = false;
                streamTouchR3_ = false;
                streamTouchZL_ = false;
                streamTouchZR_ = false;
                streamTouchRStick_ = false;
                streamTouchRStickX_ = 0;
                streamTouchRStickY_ = 0;
                stream_.releaseAllInputs();
            }
            Platform3DS::setBottomBacklight(true);
            break;
        case APTHOOK_ONWAKEUP:
        case APTHOOK_ONRESTORE:
            Platform3DS::ensureWifiConnectedAsync();
            http_.tryClosePersistentHandle();
            texCache_.resetHttpHandle();
            if (screen_ != AppScreen::Streaming && screen_ != AppScreen::Emulating && texCacheBusyHold_ <= 0) {
                texCache_.setPaused(false);
            }
            if (screen_ == AppScreen::Streaming) {
                streamBottomDirty_ = true;
            }
            if (emu_.isRunning() && !emuPaused_) {
                emu_.setAudioPaused(false);
                if (settings_.video.dimBottomScreen) {
                    Platform3DS::setBottomBacklight(false);
                }
            }
            break;
        case APTHOOK_ONEXIT:
            running_ = false;
            http_.requestAbort();
            texCache_.requestStop();
            break;
        default:
            break;
    }
}

void RommApp3DS::setTopScreenWideMode(bool wide) {
    if (topWideMode_ == wide) return;
    C3D_FrameSync();
    if (topLeft_)  { C3D_RenderTargetDelete(topLeft_);  topLeft_ = nullptr; }
    if (topRight_) { C3D_RenderTargetDelete(topRight_); topRight_ = nullptr; }
    if (wide) {
        gfxSet3D(false);
        gfxSetWide(true);
        topLeft_ = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    } else {
        const bool has3d = Platform3DS::has3dScreen();
        gfxSetWide(false);
        gfxSet3D(has3d && settings_.video.enableStereo3dUi);
        topLeft_  = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
        topRight_ = has3d ? C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT) : nullptr;
    }
    topWideMode_ = wide;
}

void RommApp3DS::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;

    // Immediately abort any in-flight HTTP / cover downloads so worker threads exit cleanly before teardown!
    http_.requestAbort();
    texCache_.requestStop();

    if (aptHookRegistered_) {
        aptUnhook(&aptHookCookie_);
        aptHookRegistered_ = false;
    }

    stream_.stop();
    emu_.stop(true);
    Platform3DS::setBottomBacklight(true);

    // Stop cover-art worker thread & close Keep-Alive curl handles BEFORE tearing down GPU or soc:U!
    texCache_.stopWorker();
    storage_.saveCoverCacheBytes();
    http_.closePersistentHandle();
    box3d_.shutdown();
    // Release all GPU textures without GSP/VBlank waits (HOME Menu owns GSP rights during exit!)
    texCache_.releaseAllGpuResources();

    if (textBuf_) {
        C2D_TextBufDelete(textBuf_);
        textBuf_ = nullptr;
    }
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    Platform3DS::exitServices();
}

void RommApp3DS::configureHttpFromSettings() {
    api_.setOrigin(settings_.serverOrigin);
    http_.setBearerToken(settings_.bearerToken);
    http_.setSessionCookie(settings_.sessionCookie);
    http_.setAllowInsecureTls(settings_.allowInsecureTls);
    texCache_.configureAuth(
        settings_.serverOrigin,
        settings_.bearerToken,
        settings_.sessionCookie,
        settings_.allowInsecureTls
    );
}

void RommApp3DS::showToast(const std::string& msg, int durationFrames) {
    toastText_ = msg;
    toastFrames_ = durationFrames;
}

void RommApp3DS::runWithSpinner(
    const std::string& title,
    const std::string& stage,
    float progress01,
    const std::string& detail,
    std::function<void()> work
) {
    struct SpinnerJob {
        std::function<void()> fn;
        volatile bool done = false;
    };
    SpinnerJob job{std::move(work), false};

    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s32 workerPrio = (prio > 0x18) ? (prio - 1) : prio;

    Thread th = threadCreate(
        [](void* arg) {
            auto* j = static_cast<SpinnerJob*>(arg);
            j->fn();
            j->done = true;
        },
        &job,
        64 * 1024,
        workerPrio,
        -2,
        false
    );

    if (!th) {
        drawProgressOverlayFrame(title, stage, progress01, detail, true);
        job.fn();
        return;
    }

    // Keep PICA200 rendering the 8-dot spinner at 60 FPS on the main thread while work runs off-thread!
    while (!job.done && aptMainLoop()) {
        drawProgressOverlayFrame(title, stage, progress01, detail, true);
    }
    threadJoin(th, U64_MAX);
    threadFree(th);
}

void RommApp3DS::attemptAutoLogin() {
    if (settings_.serverOrigin.empty() || (settings_.bearerToken.empty() && settings_.sessionCookie.empty())) {
        screen_ = AppScreen::Onboarding;
        return;
    }

    // After a reboot / dead battery, 3DS Wi-Fi can take 2-5 seconds to reconnect.
    // Wait briefly for ac:u Wi-Fi before verifying so we never kick a logged-in user back to Onboarding!
    telemetry_ = Platform3DS::getTelemetry();
    if (!telemetry_.wifiConnected) {
        u64 waitEnd = osGetTime() + 5000ULL;
        while (osGetTime() < waitEnd && aptMainLoop()) {
            drawProgressOverlayFrame("RomMulus 3DS", "Waiting for Wi-Fi...", 0.20f, settings_.serverOrigin);
            svcSleepThread(250000000LL);
            telemetry_ = Platform3DS::getTelemetry();
            if (telemetry_.wifiConnected) break;
        }
    }

    ApiResult<VerifiedUser> me;
    runWithSpinner("RomMulus 3DS", "Connecting to RomM...", 0.35f, settings_.serverOrigin, [&]() {
        me = api_.verifySession();
        if (!me.success && !me.authExpired && running_) {
            svcSleepThread(600000000LL);
            me = api_.verifySession();
        }
    });
    if (!running_) return;
    if (me.success) {
        runWithSpinner("RomMulus 3DS", "Finishing sign-in...", 0.50f, me.value.username, [&]() {
            bool dirty = false;
            if (settings_.username != me.value.username) { settings_.username = me.value.username; dirty = true; }
            if (settings_.isAdmin != me.value.isAdmin)   { settings_.isAdmin = me.value.isAdmin;   dirty = true; }
            if (settings_.serverVersion.empty()) {
                auto hb = api_.fetchHeartbeat();
                if (hb.success && !hb.value.version.empty()) {
                    settings_.serverVersion = hb.value.version;
                    dirty = true;
                }
            }
            if (settings_.deviceId.empty()) {
                auto dev = api_.registerDevice(telemetry_.isNew3ds ? "New Nintendo 3DS" : "Nintendo 3DS", settings_.clientDeviceIdentifier);
                if (dev.success && !dev.value.empty()) { settings_.deviceId = dev.value; dirty = true; }
            }
            if (settings_.bearerToken.empty()) {
                auto tok = api_.mintClientToken("RomMulus 3DS", me.value.oauthScopes);
                if (tok.success && !tok.value.empty()) {
                    settings_.bearerToken = tok.value;
                    http_.setBearerToken(tok.value);
                    dirty = true;
                }
            }
            std::string curCookie = http_.sessionCookie();
            if (settings_.sessionCookie != curCookie) {
                settings_.sessionCookie = curCookie;
                dirty = true;
            }
            configureHttpFromSettings();
            if (dirty) {
                storage_.saveSettings(settings_);
            }
        });
        if (!running_) return;
        loadInitialLibrary();
        if (!running_) return;
        screen_ = AppScreen::Library;
        showToast("Connected as " + settings_.username);
    } else if (!localRoms_.empty() && !me.authExpired) {
        // Offline mode: let user browse & play cached local games!
        screen_ = AppScreen::Library;
        activeTab_ = MainTab::Local;
        showToast("Offline mode — local library ready", 240);
    } else {
        screen_ = AppScreen::Onboarding;
        onboardingError_ = me.authExpired ? "Session expired — please sign in" : ("Offline: " + me.errorMessage);
    }
}

bool RommApp3DS::isPlatformPlayable(const std::string& slug) const {
    return (CoreManifest::classifySystem(slug) != SystemKind::Unsupported) ||
           streamingConfig_.isPlatformStreamable(slug);
}

void RommApp3DS::filterVisibleRoms(std::vector<LibraryRom>& roms) const {
    if (settings_.showUnsupportedSystems) return;
    roms.erase(
        std::remove_if(roms.begin(), roms.end(), [&](const LibraryRom& r) {
            return !isPlatformPlayable(r.platformSlug);
        }),
        roms.end()
    );
}

void RommApp3DS::loadInitialLibrary() {
    runWithSpinner("RomMulus 3DS", "Loading library...", 0.65f, settings_.serverOrigin, [&]() {
        auto scfg = api_.fetchStreamingConfig();
        if (scfg.success) {
            streamingConfig_ = std::move(scfg.value);
        }

        auto plats = api_.fetchPlatforms();
        if (plats.success) {
            platforms_.clear();
            for (const auto& p : plats.value) {
                if (p.romCount <= 0) continue;
                if (!settings_.showUnsupportedSystems && !isPlatformPlayable(p.slug)) {
                    continue;
                }
                platforms_.push_back(p);
            }
            // Sort with Nintendo 3DS, Nintendo DS, native retro cores, then streamable consoles!
            std::sort(platforms_.begin(), platforms_.end(), [&](const PlatformSummary& a, const PlatformSummary& b) {
                auto rank = [&](const std::string& slug) -> int {
                    auto k = CoreManifest::classifySystem(slug);
                    if (k == SystemKind::Nintendo3DS) return 0;
                    if (k == SystemKind::NintendoDS) return 1;
                    if (k == SystemKind::NativeRetro) return 2;
                    if (streamingConfig_.isPlatformStreamable(slug)) return 3;
                    return 4;
                };
                int ra = rank(a.slug), rb = rank(b.slug);
                if (ra != rb) return ra < rb;
                return a.displayName < b.displayName;
            });
        }

        // Keep initial shelf fetches at 20 so Old 2DS (268 MHz) parses JSON quickly at boot!
        constexpr int kShelfLimit = 20;
        auto recent = api_.fetchRecentlyAdded(kShelfLimit);
        if (recent.success) {
            recentlyAdded_ = std::move(recent.value.roms);
            filterVisibleRoms(recentlyAdded_);
        }

        auto cont = api_.fetchContinuePlaying(kShelfLimit);
        if (cont.success) {
            continuePlaying_ = std::move(cont.value.roms);
            filterVisibleRoms(continuePlaying_);
        }

        auto cols = api_.fetchCollections();
        if (cols.success) collections_ = std::move(cols.value);
    });
    if (!running_) return;

    // Automatically download any missing retro BIOS files available on the user's RomM server
    autoDownloadAvailableBios();
    if (!running_) return;
    // Auto-detect pre-installed 3DS titles & TWiLight Menu++ DS ROMs into the Local library
    syncPreinstalledTitlesToLocal();
    if (!running_) return;

    // Default to Recently Added if Continue Playing is empty
    homeShelf_ = continuePlaying_.empty() ? 1 : 0;
    homeSel_ = 0;
    homeScroll_ = 0;
    platSel_ = 0;
    platScroll_ = 0;
    colSel_ = 0;
    colScroll_ = 0;
}

void RommApp3DS::loadPlatformRoms(int64_t platformId, const std::string& name, int offset) {
    ApiResult<RomPage> res;
    runWithSpinner(name, "Loading games...", 0.5f, "Page " + std::to_string((offset / kPageSize) + 1), [&]() {
        res = api_.fetchRoms(platformId, 0, "", "name", "asc", kPageSize, offset);
    });
    if (res.success) {
        currentPlatformId_ = platformId;
        currentPlatformName_ = name;
        platformRomsOffset_ = offset;
        platformRoms_ = std::move(res.value.roms);
        platformRomsTotal_ = res.value.total;
        platRomSel_ = 0;
        platRomScroll_ = 0;
        screen_ = AppScreen::PlatformRoms;
    } else {
        showToast("Failed loading games: " + res.errorMessage);
    }
}

void RommApp3DS::loadCollectionRoms(int64_t collectionId, const std::string& name) {
    ApiResult<RomPage> res;
    runWithSpinner(name, "Loading collection...", 0.5f, "", [&]() {
        res = api_.fetchRoms(0, collectionId, "", "name", "asc", 60, 0);
    });
    if (res.success) {
        currentCollectionId_ = collectionId;
        currentCollectionName_ = name;
        collectionRoms_ = std::move(res.value.roms);
        filterVisibleRoms(collectionRoms_);
        colRomSel_ = 0;
        colRomScroll_ = 0;
        screen_ = AppScreen::CollectionRoms;
    } else {
        showToast("Failed loading collection: " + res.errorMessage);
    }
}

void RommApp3DS::runSearchQuery(const std::string& term) {
    searchQuery_ = term;
    if (term.empty()) {
        searchResults_.clear();
        searchTotal_ = 0;
        return;
    }
    ApiResult<RomPage> res;
    runWithSpinner("Search", "Searching RomM...", 0.5f, term, [&]() {
        res = api_.fetchRoms(0, 0, term, "name", "asc", settings_.showUnsupportedSystems ? 40 : 60, 0);
    });
    if (res.success) {
        searchResults_ = std::move(res.value.roms);
        filterVisibleRoms(searchResults_);
        searchTotal_ = settings_.showUnsupportedSystems ? res.value.total : static_cast<int>(searchResults_.size());
        searchSel_ = 0;
        searchScroll_ = 0;
    } else {
        showToast("Search error: " + res.errorMessage);
    }
}

void RommApp3DS::refreshLocalLibrary(bool /*forceRescanTitles*/) {
    // Always use the fast 3ms AM_GetTitleList check (ZERO slow SMDH file opens!) so startup
    // and tab switching are instant while still immediately pruning externally deleted 3DS titles!
    std::vector<uint64_t> liveSdTids = Platform3DS::listInstalled3dsTitles();

    auto loaded = storage_.loadCachedRoms();
    std::vector<CachedRomRecord> valid;
    valid.reserve(loaded.size());
    for (const auto& rec : loaded) {
        if (rec.isInstalled3ds) {
            uint64_t tid = 0;
            bool okTid = false;
            if (!rec.titleId.empty()) {
                char* end = nullptr;
                tid = std::strtoull(rec.titleId.c_str(), &end, 16);
                okTid = (end && *end == '\0' && tid != 0);
            }
            if (okTid) {
                bool stillInstalled = (std::find(liveSdTids.begin(), liveSdTids.end(), tid) != liveSdTids.end());
                if (!stillInstalled) {
                    storage_.removeCachedRom(rec.romId);
                    continue;
                }
            }
        } else if (rec.isInstalledNds || !rec.localPath.empty()) {
            if (!rec.localPath.empty() && !StorageManager::fileExists(rec.localPath)) {
                storage_.removeCachedRom(rec.romId);
                continue;
            }
        }
        valid.push_back(rec);
    }

    // Sort alphabetically (case-insensitive) so large Downloads lists are easy to browse A-Z!
    std::sort(valid.begin(), valid.end(), [](const CachedRomRecord& a, const CachedRomRecord& b) {
        size_t n = std::min(a.title.size(), b.title.size());
        for (size_t i = 0; i < n; ++i) {
            int ca = std::tolower(static_cast<unsigned char>(a.title[i]));
            int cb = std::tolower(static_cast<unsigned char>(b.title[i]));
            if (ca != cb) return ca < cb;
        }
        return a.title.size() < b.title.size();
    });

    localRoms_ = std::move(valid);
    localRomIds_.clear();
    localRomIds_.reserve(localRoms_.size());
    for (const auto& rec : localRoms_) {
        localRomIds_.insert(rec.romId);
    }
    if (localRoms_.empty()) {
        localSel_ = 0;
        localScroll_ = 0;
    } else if (localSel_ >= static_cast<int>(localRoms_.size())) {
        localSel_ = static_cast<int>(localRoms_.size()) - 1;
    }
    if (homeShelf_ == 2) {
        if (localRoms_.empty()) {
            homeSel_ = 0;
            homeScroll_ = 0;
        } else if (homeSel_ >= static_cast<int>(localRoms_.size())) {
            homeSel_ = static_cast<int>(localRoms_.size()) - 1;
            homeScroll_ = std::min(homeScroll_, homeSel_);
        }
    }
}

void RommApp3DS::syncPreinstalledTitlesToLocal() {
    int64_t plat3dsId = 0;
    int64_t plat3dsRomCount = 0;
    int64_t platNdsId = 0;
    for (const auto& p : platforms_) {
        if (plat3dsId == 0 && CoreManifest::isNintendo3DS(p.slug)) {
            plat3dsId = p.id;
            plat3dsRomCount = p.romCount;
        }
        if (platNdsId == 0 && CoreManifest::isNintendoDS(p.slug)) platNdsId = p.id;
    }
    if (plat3dsId == 0 && platNdsId == 0) {
        refreshLocalLibrary(false);
        return;
    }

    // Fast 5ms scan: list SD 3DS Title IDs via AM_GetTitleList (NO slow SMDH reads!) and list
    // DS filenames via opendir (NO opening every .nds header!). Full SMDH / NDS header reads
    // happen ONLY when new/unmatched titles actually need matching!
    std::vector<uint64_t> sdAppTids;
    std::vector<InstalledNdsRomInfo> installedNds;
    if (plat3dsId != 0) {
        for (uint64_t tid : Platform3DS::listInstalled3dsTitles()) {
            if ((tid >> 32) != 0x00040000ULL) continue;
            if (tid == 0x0004000000F53D00ULL) continue;
            sdAppTids.push_back(tid);
        }
    }
    if (platNdsId != 0) {
        installedNds = Platform3DS::scanInstalledNdsRoms(settings_.ndsRomsDir, true, false);
    }

    // Build in-memory sets of already-recorded ROM IDs, Title IDs & DS paths (eliminates O(N^2) SD reads!)
    auto existing = storage_.loadCachedRoms();
    std::unordered_set<int64_t> knownRomIds;
    std::unordered_set<uint64_t> knownTids;
    std::unordered_set<std::string> knownNdsPaths;
    for (const auto& rec : existing) {
        knownRomIds.insert(rec.romId);
        if (rec.isInstalled3ds && !rec.titleId.empty()) {
            uint64_t tid = std::strtoull(rec.titleId.c_str(), nullptr, 16);
            if (tid != 0) knownTids.insert(tid);
        }
        if (rec.isInstalledNds && !rec.localPath.empty()) {
            bool existsOnDisk = false;
            for (const auto& n : installedNds) {
                if (n.fullPath == rec.localPath) {
                    existsOnDisk = true;
                    break;
                }
            }
            if (!existsOnDisk) {
                continue;
            }
            knownNdsPaths.insert(rec.localPath);
        }
    }

    auto cleanSearchTerm = [](const std::string& raw) -> std::string {
        std::string s;
        for (char c : raw) {
            if (c == '\n' || c == '\r') break;
            if (c == '(' || c == '[') break;
            unsigned char uc = static_cast<unsigned char>(c);
            if (uc >= 32 && uc < 127) {
                if (std::isalnum(uc) || c == ' ' || c == '\'' || c == '-' || c == ':') {
                    s.push_back(c);
                } else {
                    s.push_back(' ');
                }
            }
        }
        while (!s.empty() && s.front() == ' ') s.erase(s.begin());
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (s.size() > 28) {
            size_t sp = s.rfind(' ', 28);
            s.resize(sp != std::string::npos && sp >= 6 ? sp : 28);
        }
        return s;
    };

    // 1. Match ALL unmatched SD-installed 3DS titles by exact 64-bit Title ID (with product-code / SMDH fallback)!
    //    Checks cached TID signature FIRST so repeat boots skip both SMDH disk reads AND API calls (0ms)!
    std::vector<uint64_t> unmatched3dsTids;
    for (uint64_t tid : sdAppTids) {
        if (knownTids.count(tid) == 0) unmatched3dsTids.push_back(tid);
    }
    std::sort(unmatched3dsTids.begin(), unmatched3dsTids.end());

    auto build3dsSig = [&](const std::vector<uint64_t>& tids) -> std::string {
        std::string sig = std::to_string(plat3dsId) + ":" + std::to_string(plat3dsRomCount) + ":";
        char buf[20];
        for (uint64_t tid : tids) {
            std::snprintf(buf, sizeof(buf), "%016llx,", static_cast<unsigned long long>(tid));
            sig += buf;
        }
        return sig;
    };

    const std::string sigPath = storage_.baseDir() + "/scanned_3ds_sig.txt";
    std::string prevSig;
    StorageManager::readFileText(sigPath, prevSig);
    std::string curSig = build3dsSig(unmatched3dsTids);

    if (plat3dsId != 0 && !unmatched3dsTids.empty() && curSig != prevSig) {
        std::vector<Installed3dsTitleInfo> installed3ds;
        runWithSpinner("RomMulus 3DS", "Scanning installed 3DS titles...", 0.72f, "Reading title metadata...", [&]() {
            installed3ds = Platform3DS::scanInstalled3dsTitles(true);
        });
        std::unordered_map<uint64_t, const Installed3dsTitleInfo*> unmatched3dsByTid;
        for (const auto& t : installed3ds) {
            if (t.mediaType != MEDIATYPE_SD) continue;
            if (knownTids.count(t.titleId) == 0) unmatched3dsByTid[t.titleId] = &t;
        }

        struct Best3dsMatch {
            LibraryRom rom;
            float score = 0.0f;
        };
        std::unordered_map<uint64_t, Best3dsMatch> bestPerTid;
        const int kSweepPage = telemetry_.isNew3ds ? 100 : 50;
        const int kMaxSweepPages = telemetry_.isNew3ds ? 25 : 50; // up to 2,500 3DS ROMs with smaller JSON peaks on Old 2DS
        int total3ds = static_cast<int>(std::max<int64_t>(plat3dsRomCount, kSweepPage));
        bool sweepComplete = true;

        for (int pageIdx = 0; pageIdx < kMaxSweepPages; ++pageIdx) {
            int offset = pageIdx * kSweepPage;
            if (pageIdx > 0 && offset >= total3ds) break;
            int totalPages = std::max(1, (total3ds + kSweepPage - 1) / kSweepPage);
            float frac = 0.72f + 0.16f * static_cast<float>(pageIdx + 1) / static_cast<float>(std::min(totalPages, kMaxSweepPages));
            ApiResult<RomPage> res;
            runWithSpinner("RomMulus 3DS", "Matching installed 3DS games...", frac,
                           "Scanning 3DS catalog (" + std::to_string(pageIdx + 1) + "/" + std::to_string(totalPages) + ")...", [&]() {
                res = api_.fetchRoms(plat3dsId, 0, "", "name", "asc", kSweepPage, offset);
            });
            if (!res.success) {
                sweepComplete = false;
                break;
            }
            if (res.value.total > 0) total3ds = res.value.total;
            if (res.value.roms.empty()) break;

            for (const auto& r : res.value.roms) {
                if (knownRomIds.count(r.id) > 0) continue;
                uint64_t romTid = 0;
                if (!r.titleId.empty()) {
                    char* end = nullptr;
                    romTid = std::strtoull(r.titleId.c_str(), &end, 16);
                    if (!end || *end != '\0') romTid = 0;
                }
                if (romTid != 0) {
                    auto it = unmatched3dsByTid.find(romTid);
                    if (it != unmatched3dsByTid.end()) {
                        float sc = 3.00f;
                        RomFileTags tags = extractRomFileTags(r.fsName);
                        if (tags.variants.empty()) sc += 0.50f; // Prefer retail over Demo/Beta if same TID
                        sc += regionBonusFor3dsProductCode(r.fsName, it->second->productCode);
                        if (tags.revision.empty()) sc += 0.02f;
                        auto& slot = bestPerTid[romTid];
                        if (sc > slot.score) {
                            slot.rom = r;
                            slot.score = sc;
                        }
                        continue;
                    }
                }
                // Fallback for 3DS ROMs without title_id in RomM: product code or SMDH match
                for (const auto& kv : unmatched3dsByTid) {
                    if (kv.second->shortTitle.empty() && kv.second->longTitle.empty() && kv.second->productCode.empty()) {
                        continue;
                    }
                    float sc = Platform3DS::scoreMatchingInstalled3dsTitle(r, *kv.second);
                    if (sc >= 0.75f) {
                        auto& slot = bestPerTid[kv.first];
                        if (sc > slot.score) {
                            slot.rom = r;
                            slot.score = sc;
                        }
                    }
                }
            }

            if (offset + static_cast<int>(res.value.roms.size()) >= total3ds) break;
        }

        for (const auto& kv : bestPerTid) {
            const uint64_t tid = kv.first;
            const LibraryRom& r = kv.second.rom;
            if (r.id <= 0 || knownRomIds.count(r.id) > 0) continue;
            CachedRomRecord rec;
            rec.romId = r.id;
            rec.title = r.title;
            rec.fsName = r.fsName;
            rec.platformSlug = r.platformSlug;
            rec.platformDisplayName = r.platformDisplayName;
            rec.coverPath = r.boxArt.bestFrontUrl();
            if (rec.coverPath.empty()) rec.coverPath = r.coverUrl.empty() ? r.coverSmallUrl : r.coverUrl;
            rec.fileSizeBytes = r.fileSizeBytes;
            rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
            rec.isInstalled3ds = true;
            char tidBuf[24];
            std::snprintf(tidBuf, sizeof(tidBuf), "%016llx", static_cast<unsigned long long>(tid));
            rec.titleId = tidBuf;
            storage_.upsertCachedRom(rec);
            knownRomIds.insert(r.id);
            knownTids.insert(tid);
        }

        if (sweepComplete) {
            // Recompute signature of remaining unmatched (homebrew/non-RomM) TIDs so repeat boots take 0ms!
            std::vector<uint64_t> remainingTids;
            for (uint64_t tid : unmatched3dsTids) {
                if (bestPerTid.find(tid) == bestPerTid.end()) remainingTids.push_back(tid);
            }
            StorageManager::writeFileAtomic(sigPath, build3dsSig(remainingTids));
        }
    }

    std::vector<InstalledNdsRomInfo*> unmatchedNds;
    for (auto& n : installedNds) {
        if (knownNdsPaths.count(n.fullPath) == 0) unmatchedNds.push_back(&n);
    }
    int totalWork = static_cast<int>(unmatchedNds.size());
    int doneWork = 0;

    // 2. Match ONLY unmatched pre-existing TWiLight Menu++ DS ROMs by targeted RomM search (works A-Z!)
    //    Reads the 16-byte NDS header lazily ONLY for unmatched files (0ms on repeat boots!).
    for (auto* n : unmatchedNds) {
        ++doneWork;
        Platform3DS::readNdsRomHeader(*n);
        std::string q = cleanSearchTerm(n->fileStem);
        if (q.size() < 2) continue;
        float frac = 0.88f + 0.10f * static_cast<float>(doneWork) / static_cast<float>(std::max(1, totalWork));
        ApiResult<RomPage> res;
        runWithSpinner("RomMulus 3DS", "Matching installed DS games...", frac,
                       std::to_string(doneWork) + "/" + std::to_string(totalWork) + "  " + q, [&]() {
            res = api_.fetchRoms(platNdsId, 0, q, "name", "asc", 50, 0);
        });
        if (!res.success) continue;
        float bestScore = 0.0f;
        const LibraryRom* bestRom = nullptr;
        for (const auto& r : res.value.roms) {
            if (knownRomIds.count(r.id) > 0) continue;
            float sc = scoreNdsRomMatch(r.title, r.fsName, n->fileStem, n->headerTitle);
            if (sc > bestScore) {
                bestScore = sc;
                bestRom = &r;
            }
        }
        if (bestRom && bestScore >= 0.80f) {
            CachedRomRecord rec;
            rec.romId = bestRom->id;
            rec.title = bestRom->title;
            rec.fsName = bestRom->fsName;
            rec.platformSlug = bestRom->platformSlug;
            rec.platformDisplayName = bestRom->platformDisplayName;
            rec.localPath = n->fullPath;
            rec.coverPath = bestRom->boxArt.bestFrontUrl();
            if (rec.coverPath.empty()) rec.coverPath = bestRom->coverUrl.empty() ? bestRom->coverSmallUrl : bestRom->coverUrl;
            rec.fileSizeBytes = bestRom->fileSizeBytes;
            rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
            rec.isInstalledNds = true;
            storage_.upsertCachedRom(rec);
            knownRomIds.insert(bestRom->id);
            knownNdsPaths.insert(n->fullPath);
        }
    }

    refreshLocalLibrary(false);
}

void RommApp3DS::openGameDetail(const LibraryRom& rom) {
    openGameDetailById(rom.id);
}

void RommApp3DS::openGameDetailById(int64_t romId) {
    returnScreen_ = screen_;
    ApiResult<RomDetail> res;
    runWithSpinner("RomMulus", "Loading game details...", 0.5f, "", [&]() {
        res = api_.fetchRomDetail(romId);
    });
    if (res.success) {
        detail_ = std::move(res.value);
        detailLoaded_ = true;
    } else {
        // Offline fallback from cached record if available
        auto cached = storage_.findCachedRom(romId);
        if (!cached) {
            showToast("Failed loading game: " + res.errorMessage);
            return;
        }
        detail_ = RomDetail{};
        detail_.id = cached->romId;
        detail_.title = cached->title;
        detail_.platformSlug = cached->platformSlug;
        detail_.platformDisplayName = cached->platformDisplayName;
        detail_.fileSizeBytes = cached->fileSizeBytes;
        detail_.titleId = cached->titleId;
        detailLoaded_ = true;
    }

    // Flush stale browse/search cover queue and prioritize Game Detail's front cover at position #0!
    texCache_.clearPending();
    if (detail_.boxArt.hasSideArt()) texCache_.getOrQueue(detail_.boxArt.box2dSide);
    if (detail_.boxArt.hasBackArt()) texCache_.getOrQueue(detail_.boxArt.box2dBack);
    if (!detail_.boxArt.bestFrontUrl().empty()) texCache_.getOrQueue(detail_.boxArt.bestFrontUrl());

    // Check installed / cached status across 3DS, DS, and Retro
    detail3dsInstalled_ = false;
    detail3dsTitleId_ = 0;
    detail3dsMediaType_ = MEDIATYPE_SD;
    detailNdsInstalled_ = false;
    detailNdsPath_.clear();
    detailRetroCached_ = false;

    auto cached = storage_.findCachedRom(detail_.id);
    if (cached && cached->coverPath.empty() && !detail_.boxArt.bestFrontUrl().empty()) {
        CachedRomRecord updated = *cached;
        updated.coverPath = detail_.boxArt.bestFrontUrl();
        storage_.upsertCachedRom(updated);
        refreshLocalLibrary();
    }
    if (CoreManifest::isNintendo3DS(detail_.platformSlug)) {
        Installed3dsTitleInfo match;
        if (Platform3DS::findMatchingInstalled3dsTitle(detail_, cached ? cached->titleId : "", match)) {
            detail3dsInstalled_ = true;
            detail3dsTitleId_ = match.titleId;
            detail3dsMediaType_ = match.mediaType;
            if (!cached && match.mediaType == MEDIATYPE_SD) {
                CachedRomRecord rec;
                rec.romId = detail_.id;
                rec.title = detail_.title;
                rec.fsName = detail_.fsName;
                rec.platformSlug = detail_.platformSlug;
                rec.platformDisplayName = detail_.platformDisplayName;
                rec.coverPath = detail_.boxArt.bestFrontUrl();
                rec.fileSizeBytes = detail_.fileSizeBytes;
                rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
                rec.isInstalled3ds = true;
                char tidBuf[24];
                std::snprintf(tidBuf, sizeof(tidBuf), "%016llx", static_cast<unsigned long long>(match.titleId));
                rec.titleId = tidBuf;
                storage_.upsertCachedRom(rec);
                refreshLocalLibrary();
            }
        }
    } else if (CoreManifest::isNintendoDS(detail_.platformSlug)) {
        if (cached && cached->isInstalledNds && StorageManager::fileExists(cached->localPath)) {
            detailNdsInstalled_ = true;
            detailNdsPath_ = cached->localPath;
        } else {
            std::string foundNds;
            if (Platform3DS::findMatchingInstalledNdsRom(detail_.title, detail_.fsName, settings_.ndsRomsDir, foundNds)) {
                detailNdsInstalled_ = true;
                detailNdsPath_ = foundNds;
                CachedRomRecord rec;
                rec.romId = detail_.id;
                rec.title = detail_.title;
                rec.fsName = detail_.fsName;
                rec.platformSlug = detail_.platformSlug;
                rec.platformDisplayName = detail_.platformDisplayName;
                rec.localPath = foundNds;
                rec.coverPath = detail_.boxArt.bestFrontUrl();
                rec.fileSizeBytes = detail_.fileSizeBytes;
                rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
                rec.isInstalledNds = true;
                storage_.upsertCachedRom(rec);
                refreshLocalLibrary();
            }
        }
    } else if (cached && StorageManager::fileExists(cached->localPath)) {
        detailRetroCached_ = true;
    }

    detailIsFavorite_ = false;
    for (const auto& c : collections_) {
        if (c.isFavorite && std::find(c.romIds.begin(), c.romIds.end(), detail_.id) != c.romIds.end()) {
            detailIsFavorite_ = true;
            break;
        }
    }

    detailActionSel_ = 0;
    boxRotY_ = 0.35f;
    boxRotX_ = 0.08f;
    boxZoom_ = 1.0f;
    boxAutoSpin_ = true;
    showScreenshotMode_ = false;
    screenshotIdx_ = 0;
    screen_ = AppScreen::GameDetail;
}

void RommApp3DS::startQrDeviceAuth() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingError_ = norm.errorMessage;
        return;
    }
    settings_.serverOrigin = norm.origin;
    settings_.bearerToken.clear();
    settings_.sessionCookie.clear();
    configureHttpFromSettings();
    onboardingError_.clear();

    drawProgressOverlayFrame("QR Sign-In", "Contacting RomM server...", 0.4f, norm.origin);
    auto init = api_.initiateDeviceAuth(
        telemetry_.isNew3ds ? "New Nintendo 3DS" : "Nintendo 3DS",
        settings_.clientDeviceIdentifier
    );
    if (!init.success) {
        onboardingError_ = init.errorMessage;
        qrActive_ = false;
        return;
    }
    qrInfo_ = init.value;
    if (!encodeQrCode(qrInfo_.verificationUrl, qrMatrix_)) {
        onboardingError_ = "Verification URL too long for QR code";
        qrActive_ = false;
        return;
    }
    qrActive_ = true;
    qrNextPollMs_ = osGetTime() + static_cast<u64>(qrInfo_.pollIntervalSeconds) * 1000ULL;
    showToast("Scan QR code on your phone!");
}

void RommApp3DS::pollQrDeviceAuthIfActive() {
    if (!qrActive_) return;
    u64 now = osGetTime();
    if (now < qrNextPollMs_) return;

    auto res = api_.pollDeviceAuth(qrInfo_.deviceCode);
    switch (res.status) {
        case DeviceAuthPollStatus::Pending:
            qrNextPollMs_ = now + static_cast<u64>(qrInfo_.pollIntervalSeconds) * 1000ULL;
            break;
        case DeviceAuthPollStatus::SlowDown:
            qrInfo_.pollIntervalSeconds += 2;
            qrNextPollMs_ = now + static_cast<u64>(qrInfo_.pollIntervalSeconds) * 1000ULL;
            break;
        case DeviceAuthPollStatus::Approved: {
            qrActive_ = false;
            settings_.bearerToken = res.accessToken;
            settings_.deviceId = res.deviceId;
            configureHttpFromSettings();
            auto me = api_.verifySession();
            if (me.success) {
                settings_.username = me.value.username;
                settings_.isAdmin = me.value.isAdmin;
            }
            auto hb = api_.fetchHeartbeat();
            if (hb.success) settings_.serverVersion = hb.value.version;
            storage_.saveSettings(settings_);
            loadInitialLibrary();
            screen_ = AppScreen::Library;
            showToast("Signed in via QR!");
            break;
        }
        case DeviceAuthPollStatus::Denied:
            qrActive_ = false;
            onboardingError_ = "Sign-in request was denied";
            break;
        case DeviceAuthPollStatus::Expired:
            qrActive_ = false;
            onboardingError_ = "QR code expired — tap to retry";
            break;
        case DeviceAuthPollStatus::Error:
            qrActive_ = false;
            onboardingError_ = "QR poll error: " + res.errorMessage;
            break;
    }
}

void RommApp3DS::performPasswordLogin() {
    auto norm = normalizeServerAddress(inputServerUrl_);
    if (!norm.valid) {
        onboardingError_ = norm.errorMessage;
        return;
    }
    if (inputUsername_.empty() || inputPassword_.empty()) {
        onboardingError_ = "Enter username and password first";
        return;
    }

    settings_.serverOrigin = norm.origin;
    settings_.bearerToken.clear();
    settings_.sessionCookie.clear();
    configureHttpFromSettings();
    onboardingError_.clear();

    ApiResult<LoginSuccess> login;
    runWithSpinner("Sign In", "Signing in to RomM...", 0.5f, norm.origin, [&]() {
        login = api_.loginWithCredentials(
            inputUsername_,
            inputPassword_,
            telemetry_.isNew3ds ? "New Nintendo 3DS" : "Nintendo 3DS",
            settings_.clientDeviceIdentifier
        );
    });
    if (!login.success) {
        onboardingError_ = login.tlsError
            ? "TLS certificate error (enable Allow Self-Signed TLS if homelab)"
            : login.errorMessage;
        return;
    }

    settings_.username = login.value.user.username;
    settings_.isAdmin = login.value.user.isAdmin;
    settings_.serverVersion = login.value.heartbeat.version;
    settings_.deviceId = login.value.deviceId;
    settings_.bearerToken = login.value.bearerToken;
    settings_.sessionCookie = http_.sessionCookie();
    configureHttpFromSettings();
    inputPassword_.clear();
    storage_.saveSettings(settings_);

    loadInitialLibrary();
    screen_ = AppScreen::Library;
    showToast("Welcome, " + settings_.username + "!");
}

void RommApp3DS::performLogout() {
    texCache_.waitUntilIdle();
    texCache_.clearPending();
    texCache_.clearGpuCache();
    settings_.bearerToken.clear();
    settings_.sessionCookie.clear();
    settings_.username.clear();
    settings_.isAdmin = false;
    storage_.saveSettings(settings_);
    configureHttpFromSettings();
    texCache_.setPaused(false);
    platforms_.clear();
    continuePlaying_.clear();
    recentlyAdded_.clear();
    collections_.clear();
    platSel_ = platScroll_ = 0;
    colSel_ = colScroll_ = 0;
    homeSel_ = homeScroll_ = 0;
    batchSelectMode_ = false;
    batchSelectedRomIds_.clear();
    qrActive_ = false;
    screen_ = AppScreen::Onboarding;
    showToast("Signed out");
}

void RommApp3DS::refreshBiosStatus() {
    biosRows_.clear();
    struct KnownBios { const char* file; const char* sys; bool req; };
    static const KnownBios kKnown[] = {
        {"bios_CD_U.bin", "Sega CD (USA)", true},
        {"bios_CD_E.bin", "Sega CD (EUR)", true},
        {"bios_CD_J.bin", "Sega CD (JPN)", true},
        {"gba_bios.bin",  "Game Boy Advance", false},
        {"gb_bios.bin",   "Game Boy", false},
        {"gbc_bios.bin",  "Game Boy Color", false},
        {"disksys.rom",   "Famicom Disk System", false},
        {"syscard3.pce",  "PC Engine CD", false},
        {"lynxboot.img",  "Atari Lynx", false}
    };

    auto fwRes = api_.fetchFirmware();
    for (const auto& kb : kKnown) {
        BiosRow row;
        row.fileName = kb.file;
        row.systemLabel = kb.sys;
        row.required = kb.req;
        row.installed = storage_.hasBiosFile(kb.file);
        if (fwRes.success) {
            for (const auto& fw : fwRes.value) {
                if (toLowerCopy(fw.fileName) == toLowerCopy(kb.file)) {
                    row.firmwareId = fw.firmwareId;
                    break;
                }
            }
        }
        biosRows_.push_back(std::move(row));
    }
    biosSel_ = 0;
}

void RommApp3DS::autoDownloadAvailableBios() {
    // Fast local check first: if all known retro BIOS files are already on SD, skip network completely!
    static const char* kAllBios[] = {
        "bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin",
        "gba_bios.bin", "gb_bios.bin", "gbc_bios.bin",
        "disksys.rom", "syscard3.pce", "lynxboot.img"
    };
    bool anyMissing = false;
    for (const char* f : kAllBios) {
        if (!storage_.hasBiosFile(f)) { anyMissing = true; break; }
    }
    if (!anyMissing) return;

    runWithSpinner("RomMulus 3DS", "Checking BIOS files...", 0.70f, settings_.serverOrigin, [&]() {
        refreshBiosStatus();
    });
    int toDownload = 0;
    for (const auto& r : biosRows_) {
        if (!r.installed && r.firmwareId > 0) ++toDownload;
    }
    if (toDownload == 0) return;

    int done = 0;
    int downloaded = 0;
    for (auto& r : biosRows_) {
        if (r.installed || r.firmwareId <= 0) continue;
        float frac = static_cast<float>(done) / static_cast<float>(toDownload);
        HttpResponse resp;
        runWithSpinner("BIOS Auto-Sync", "Downloading " + r.fileName + "...", frac, r.systemLabel, [&]() {
            resp = api_.downloadFirmware(r.firmwareId, r.fileName, storage_.biosFilePath(r.fileName));
        });
        if (resp.ok()) {
            r.installed = true;
            ++downloaded;
        }
        ++done;
    }
    if (downloaded > 0) {
        showToast("Auto-installed " + std::to_string(downloaded) + " BIOS file(s) from RomM", 220);
    }
}

StreamButtonMapping RommApp3DS::activeStreamMapping() const {
    std::string key = CoreManifest::canonicalSystemSlug(stream_.params().platform);
    if (key.empty()) key = stream_.params().platform;
    auto it = settings_.streamMappings.find(key);
    if (it != settings_.streamMappings.end()) return it->second;
    return StreamButtonMapping::defaultForPlatform(key);
}

void RommApp3DS::openSavePicker() {
    ApiResult<std::vector<ServerSaveInfo>> res;
    runWithSpinner(detail_.title, "Fetching cloud saves...", 0.5f, "", [&]() {
        res = api_.fetchSavesForRom(detail_.id);
    });
    detailServerSaves_.clear();
    if (res.success) {
        detailServerSaves_ = std::move(res.value);
    }
    savePickerSel_ = 0;
    savePickerScroll_ = 0;
    modal_ = ActiveModal::SavePicker;
}

bool RommApp3DS::downloadRetroRomToCache(
    const RomDetail& rom,
    const std::string& progressPrefix,
    std::string& outRomPath,
    std::string& errorOut,
    bool& outCancelled
) {
    outCancelled = false;
    const auto* core = CoreManifest::coreForPlatformSlug(rom.platformSlug);
    if (!core) {
        errorOut = "No built-in 3DS core for " + rom.platformDisplayName;
        return false;
    }

    auto cached = storage_.findCachedRom(rom.id);
    if (cached && StorageManager::fileExists(cached->localPath)) {
        outRomPath = cached->localPath;
        return true;
    }

    std::string fileName = rom.fsName;
    if (fileName.empty() && !rom.files.empty()) fileName = rom.files[0].fileName;
    if (fileName.empty()) {
        errorOut = "No downloadable file on RomM";
        return false;
    }
    // Multi-file ROMs (e.g. Sega CD / PCE-CD cue+bin directories) are served by RomM as <fsName>.zip
    if (rom.hasMultipleFiles && !isArchiveExtension(fileName)) {
        fileName += ".zip";
    }

    std::string cacheDir = storage_.romCacheDir(rom.id);
    StorageManager::mkdirRecursive(cacheDir);
    std::string dlPath = cacheDir + "/" + StorageManager::sanitizeFileName(fileName);

    std::string dlStage = progressPrefix.empty() ? "Downloading ROM..." : (progressPrefix + " Downloading...");
    u64 dlStartMs = osGetTime();
    auto dlResp = api_.downloadRomFile(rom.id, fileName, dlPath, [&](int64_t dl, int64_t tot) -> bool {
        if (!aptMainLoop() || !running_) return false;
        int64_t denom = tot > 0 ? tot : rom.fileSizeBytes;
        float p = denom > 0 ? static_cast<float>(dl) / static_cast<float>(denom) : 0.0f;
        u64 elapsedMs = std::max<u64>(1, osGetTime() - dlStartMs);
        double kbps = (static_cast<double>(dl) / 1024.0) / (static_cast<double>(elapsedMs) / 1000.0);
        char spd[64];
        if (kbps >= 1024.0) std::snprintf(spd, sizeof(spd), "%.2f MB/s  |  %.1f MB (B: cancel)", kbps / 1024.0, dl / (1024.0 * 1024.0));
        else std::snprintf(spd, sizeof(spd), "%.0f KB/s  |  %.1f MB (B: cancel)", kbps, dl / (1024.0 * 1024.0));
        drawProgressOverlayFrame(rom.title, dlStage, p, spd, false);
        hidScanInput();
        return !(hidKeysDown() & KEY_B);
    });
    if (!dlResp.ok()) {
        StorageManager::removeDirectoryRecursive(cacheDir);
        outCancelled = dlResp.cancelled;
        errorOut = dlResp.cancelled ? "Download cancelled" : dlResp.errorMessage;
        return false;
    }

    std::string romPath = dlPath;
    if (isArchiveExtension(dlPath)) {
        // Free HTTP TLS buffers and GPU covers so libarchive 7z/LZMA2 gets max contiguous heap on Old 2DS!
        ++texCacheBusyHold_;
        texCache_.waitUntilIdle();
        texCache_.clearPending();
        texCache_.clearGpuCache();
        http_.closePersistentHandle();
        std::string extStage = progressPrefix.empty() ? "Extracting archive..." : (progressPrefix + " Extracting...");
        drawProgressOverlayFrame(rom.title, extStage, 0.85f, fileName);
        auto ext = extractArchive(dlPath, cacheDir + "/extracted", core->supportedExtensions);
        StorageManager::removeFile(dlPath);
        --texCacheBusyHold_;
        if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);
        if (!ext.success || ext.primaryRomPath.empty()) {
            StorageManager::removeDirectoryRecursive(cacheDir);
            errorOut = "Extract failed: " + ext.errorMessage;
            return false;
        }
        romPath = ext.primaryRomPath;
    }

    CachedRomRecord rec;
    rec.romId = rom.id;
    rec.title = rom.title;
    rec.fsName = rom.fsName;
    rec.platformSlug = rom.platformSlug;
    rec.platformDisplayName = rom.platformDisplayName;
    rec.localPath = romPath;
    rec.coverPath = rom.boxArt.bestFrontUrl();
    rec.fileSizeBytes = std::max<int64_t>(StorageManager::fileSize(romPath), rom.fileSizeBytes);
    rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
    storage_.upsertCachedRom(rec);

    outRomPath = romPath;
    return true;
}

void RommApp3DS::downloadRetroGame() {
    std::string romPath;
    std::string err;
    bool cancelled = false;
    if (!downloadRetroRomToCache(detail_, "", romPath, err, cancelled)) {
        showToast(cancelled ? "Download cancelled" : ("Download failed: " + err), 240);
        return;
    }

    detailRetroCached_ = true;
    refreshLocalLibrary();

    // If auto-sync is enabled and there is no local save yet, pre-pull the latest cloud save
    // so the game is immediately ready for offline play with your current progress!
    bool pulledSave = false;
    const auto* core = CoreManifest::coreForPlatformSlug(detail_.platformSlug);
    if (core && settings_.autoSyncSaves && !settings_.deviceId.empty()) {
        std::string localSavePath = storage_.savePath(detail_.id, kDefaultSaveSlot);
        if (!StorageManager::fileExists(localSavePath)) {
            drawProgressOverlayFrame(detail_.title, "Syncing cloud save...", 0.95f, "Preparing offline save...");
            auto outcome = saveSync_.syncSaveFile(
                settings_.deviceId,
                detail_.id,
                detail_.title,
                kDefaultSaveSlot,
                core->coreId,
                localSavePath,
                StorageManager::sanitizeFileName(detail_.title) + ".srm"
            );
            pulledSave = (outcome.status == SaveSyncOutcomeStatus::DownloadedFromServer);
        }
    }

    showToast(pulledSave ? "Downloaded + cloud save ready!" : "Downloaded for offline play!", 220);
}

void RommApp3DS::runBatchDownload(const std::vector<LibraryRom>& sourceList) {
    std::vector<LibraryRom> queue;
    for (const auto& r : sourceList) {
        if (batchSelectedRomIds_.count(r.id) > 0) {
            queue.push_back(r);
        }
    }
    batchSelectMode_ = false;
    batchSelectedRomIds_.clear();

    if (queue.empty()) {
        showToast("No games selected");
        return;
    }

    int completed = 0;
    int skipped = 0;
    int failed = 0;
    bool cancelled = false;
    const int total = static_cast<int>(queue.size());

    ++texCacheBusyHold_;
    texCache_.waitUntilIdle();
    texCache_.clearPending();
    texCache_.clearGpuCache();
    http_.closePersistentHandle();

    for (int i = 0; i < total; ++i) {
        if (!aptMainLoop() || !running_) {
            cancelled = true;
            break;
        }
        const auto& item = queue[i];
        std::string prefix = "[" + std::to_string(i + 1) + "/" + std::to_string(total) + "]";

        if (localRomIds_.count(item.id) > 0) {
            ++skipped;
            continue;
        }

        drawProgressOverlayFrame(item.title, prefix + " Loading metadata...", 0.05f, "(B: stop queue)");
        hidScanInput();
        if (hidKeysDown() & KEY_B) {
            cancelled = true;
            break;
        }

        auto detRes = api_.fetchRomDetail(item.id);
        if (!running_) { cancelled = true; break; }
        if (!detRes.success) {
            ++failed;
            continue;
        }
        const RomDetail& rom = detRes.value;
        SystemKind kind = CoreManifest::classifySystem(rom.platformSlug);

        if (kind == SystemKind::NativeRetro) {
            std::string romPath, err;
            bool itemCancelled = false;
            if (downloadRetroRomToCache(rom, prefix, romPath, err, itemCancelled)) {
                ++completed;
                // Pre-pull cloud save if none exists locally yet
                const auto* core = CoreManifest::coreForPlatformSlug(rom.platformSlug);
                if (core && settings_.autoSyncSaves && !settings_.deviceId.empty() && running_) {
                    std::string savPath = storage_.savePath(rom.id, kDefaultSaveSlot);
                    if (!StorageManager::fileExists(savPath)) {
                        saveSync_.syncSaveFile(
                            settings_.deviceId, rom.id, rom.title, kDefaultSaveSlot,
                            core->coreId, savPath, StorageManager::sanitizeFileName(rom.title) + ".srm"
                        );
                    }
                }
            } else if (itemCancelled || !running_) {
                cancelled = true;
                break;
            } else {
                ++failed;
            }
        } else if (kind == SystemKind::NintendoDS) {
            std::string installedPath, err;
            bool itemCancelled = false;
            bool ok = Platform3DS::installNdsGameFromRomm(
                api_, storage_, settings_, rom,
                [&](const std::string& stage, float frac, const std::string& det) -> bool {
                    if (!aptMainLoop() || !running_) { itemCancelled = true; return false; }
                    drawProgressOverlayFrame(rom.title, prefix + " " + stage, frac, det, false);
                    hidScanInput();
                    if (hidKeysDown() & KEY_B) { itemCancelled = true; return false; }
                    return true;
                },
                installedPath, err
            );
            if (ok) {
                CachedRomRecord rec;
                rec.romId = rom.id;
                rec.title = rom.title;
                rec.fsName = rom.fsName;
                rec.platformSlug = rom.platformSlug;
                rec.platformDisplayName = rom.platformDisplayName;
                rec.localPath = installedPath;
                rec.coverPath = rom.boxArt.bestFrontUrl();
                rec.fileSizeBytes = std::max<int64_t>(StorageManager::fileSize(installedPath), rom.fileSizeBytes);
                rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
                rec.isInstalledNds = true;
                storage_.upsertCachedRom(rec);
                ++completed;
            } else if (itemCancelled || !running_) {
                cancelled = true;
                break;
            } else {
                ++failed;
            }
        } else if (kind == SystemKind::Nintendo3DS) {
            uint64_t installedTid = 0;
            std::string err;
            bool itemCancelled = false;
            u64 lastDrawMs = 0;
            std::string lastStage;
            bool ok = Platform3DS::install3dsGameFromRomm(
                api_, storage_, rom,
                [&](const std::string& stage, float frac, const std::string& det) -> bool {
                    if (!aptMainLoop() || !running_) { itemCancelled = true; return false; }
                    u64 nowMs = osGetTime();
                    if (stage != lastStage || (nowMs - lastDrawMs) >= 90) {
                        lastStage = stage;
                        lastDrawMs = nowMs;
                        drawProgressOverlayFrame(rom.title, prefix + " " + stage, frac, det, false);
                    }
                    hidScanInput();
                    if (hidKeysDown() & KEY_B) { itemCancelled = true; return false; }
                    return true;
                },
                err, &installedTid
            );
            if (ok) {
                Platform3DS::scanInstalled3dsTitles(true);
                CachedRomRecord rec;
                rec.romId = rom.id;
                rec.title = rom.title;
                rec.fsName = rom.fsName;
                rec.platformSlug = rom.platformSlug;
                rec.platformDisplayName = rom.platformDisplayName;
                rec.coverPath = rom.boxArt.bestFrontUrl();
                rec.fileSizeBytes = rom.fileSizeBytes;
                rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
                rec.isInstalled3ds = true;
                rec.titleId = installedTid != 0 ? uint64ToHex16(installedTid) : rom.titleId;
                storage_.upsertCachedRom(rec);
                ++completed;
            } else if (itemCancelled) {
                cancelled = true;
                break;
            } else {
                ++failed;
            }
        } else {
            ++skipped;
        }
    }

    --texCacheBusyHold_;
    if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);
    refreshLocalLibrary();

    std::string summary;
    if (cancelled) {
        summary = "Queue stopped (" + std::to_string(completed) + " downloaded)";
    } else if (failed > 0) {
        summary = "Downloaded " + std::to_string(completed) + " (" + std::to_string(failed) + " failed)";
    } else if (completed > 0) {
        summary = "Downloaded " + std::to_string(completed) + (completed == 1 ? " game!" : " games!");
    } else if (skipped > 0) {
        summary = "Selected games already on SD";
    } else {
        summary = "Nothing downloaded";
    }
    showToast(summary, 240);
}

void RommApp3DS::launchRetroGame(
    const std::string& saveSlot,
    bool startFresh,
    int64_t specificServerSaveId,
    const std::string& specificServerUpdatedAt,
    const std::string& specificServerFileName
) {
    const auto* core = CoreManifest::coreForPlatformSlug(detail_.platformSlug);
    if (!core) {
        showToast("No built-in 3DS core for " + detail_.platformDisplayName);
        return;
    }

    // Check required BIOS (e.g. Sega CD)
    auto missingBios = storage_.missingBiosFiles(detail_.platformSlug);
    if (!missingBios.empty()) {
        showToast("Missing BIOS: " + missingBios[0] + " (Settings -> BIOS)", 240);
        return;
    }

    // Locate or download + extract ROM via shared helper
    std::string romPath;
    auto cached = storage_.findCachedRom(detail_.id);
    if (cached && StorageManager::fileExists(cached->localPath)) {
        romPath = cached->localPath;
    } else {
        std::string dlErr;
        bool cancelled = false;
        if (!downloadRetroRomToCache(detail_, "", romPath, dlErr, cancelled)) {
            showToast(cancelled ? "Download cancelled" : ("Download failed: " + dlErr));
            return;
        }
        detailRetroCached_ = true;
        refreshLocalLibrary();
    }

    // Prepare local save file & negotiate RomM cloud save sync
    activeSaveSlot_ = saveSlot.empty() ? kDefaultSaveSlot : saveSlot;
    std::string localSavePath = storage_.savePath(detail_.id, activeSaveSlot_);

    if (startFresh) {
        saveSync_.backupExistingFile(detail_.id, localSavePath, "start_fresh");
        StorageManager::removeFile(localSavePath);
    } else if (specificServerSaveId > 0) {
        drawProgressOverlayFrame(detail_.title, "Downloading selected cloud save...", 0.9f, "");
        auto pull = saveSync_.pullServerSave(
            settings_.deviceId, detail_.id, activeSaveSlot_, core->coreId,
            specificServerSaveId, localSavePath, 0,
            specificServerUpdatedAt, specificServerFileName
        );
        if (pull.status != SaveSyncOutcomeStatus::DownloadedFromServer) {
            showToast(pull.message, 240);
            return;
        }
    } else if (settings_.autoSyncSaves && !settings_.deviceId.empty()) {
        drawProgressOverlayFrame(detail_.title, "Syncing cloud save...", 0.9f, "Slot: " + activeSaveSlot_);
        auto outcome = saveSync_.syncSaveFile(
            settings_.deviceId,
            detail_.id,
            detail_.title,
            activeSaveSlot_,
            core->coreId,
            localSavePath,
            StorageManager::sanitizeFileName(detail_.title) + ".srm"
        );
        if (outcome.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
            pendingConflict_ = outcome.conflict;
            pendingConflictLocalPath_ = localSavePath;
            pendingConflictUploadName_ = StorageManager::sanitizeFileName(detail_.title) + ".srm";
            pendingConflictEmuTag_ = core->coreId;
            pendingConflictIs3ds_ = false;
            pendingConflictLaunch3ds_ = false;
            pendingConflictLaunchNds_ = false;
            modal_ = ActiveModal::SaveConflict;
            return;
        }
    }

    // Launch statically linked libretro core!
    EmuLaunchConfig cfg;
    cfg.romId = detail_.id;
    cfg.romTitle = detail_.title;
    cfg.platformSlug = detail_.platformSlug;
    // On Old 3DS/2DS (268 MHz), always use ARM11-optimized gpSP (JIT) for GBA and Snes9x 2002 for SNES
    // for locked 60 FPS gameplay with identical .srm save compatibility.
    // On New 3DS/2DS, honor the user's Settings toggles (defaulting to gpSP / Snes9x 2002 for speed)!
    cfg.coreId = core->coreId;
    cfg.coreDisplayName = core->displayName;
    if (cfg.coreId == "mgba" && (!telemetry_.isNew3ds || settings_.preferGpspOnNew3ds)) {
        cfg.coreId = "gpsp";
        cfg.coreDisplayName = "gpSP";
    } else if (cfg.coreId == "snes9x" && (!telemetry_.isNew3ds || settings_.preferSnes9x2002OnNew3ds)) {
        cfg.coreId = "snes9x2002";
        cfg.coreDisplayName = "Snes9x 2002";
    }
    cfg.romPath = romPath;
    cfg.savePath = localSavePath;
    cfg.biosDir = storage_.biosDir();
    cfg.saveDir = storage_.saveDir(detail_.id);

    std::string canonical = CoreManifest::canonicalSystemSlug(detail_.platformSlug);
    auto mapIt = settings_.controllerMappings.find(canonical);
    cfg.mapping = (mapIt != settings_.controllerMappings.end())
        ? mapIt->second
        : CoreManifest::defaultMappingForSystem(canonical);

    drawProgressOverlayFrame(detail_.title, "Starting " + cfg.coreDisplayName + "...", 1.0f, "");
    // Stop cover worker & free GPU cover textures before launching native core so Old 3DS/2DS
    // has full linear & regular heap (e.g. snes9x2002's 4MB linear framebuffer)!
    ++texCacheBusyHold_;
    texCache_.waitUntilIdle();
    texCache_.clearPending();
    texCache_.clearGpuCache();

    std::string err;
    if (!emu_.start(cfg, err)) {
        --texCacheBusyHold_;
        if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);
        showToast("Launch failed: " + err, 240);
        return;
    }
    --texCacheBusyHold_;

    // Disable stereoscopic parallax barrier during 2D native emulation so the right eye
    // never stays frozen on the previous Game Detail 3D box if the physical 3D slider is up!
    if (Platform3DS::has3dScreen()) {
        C3D_FrameSync();
        gfxSet3D(false);
    }

    emuPaused_ = false;
    emuFastForward_ = false;
    emuPauseSel_ = 0;
    activeSessionStartIso_ = StorageManager::currentIso8601Utc();
    // Report minimal launch play session immediately (matches Android/iOS GameLaunchRecorder
    // so the title appears in RomM's "Continue Playing" row right away!)
    if (!settings_.deviceId.empty()) {
        api_.reportPlaySession(
            settings_.deviceId,
            detail_.id,
            activeSaveSlot_,
            StorageManager::currentIso8601Utc(-1),
            activeSessionStartIso_,
            1000
        );
    }
    if (settings_.video.dimBottomScreen) {
        Platform3DS::setBottomBacklight(false);
    }
    screen_ = AppScreen::Emulating;
    if (!emu_.audioAvailable() && !dspHintShown_) {
        dspHintShown_ = true;
        showToast("No DSP audio: Rosalina (L+Down+Sel) -> Misc -> Dump DSP", 360);
    }
}

void RommApp3DS::install3dsGame() {
    uint64_t installedTid = 0;
    std::string err;
    u64 lastDrawMs = 0;
    std::string lastStage;
    ++texCacheBusyHold_;
    texCache_.waitUntilIdle();
    texCache_.clearPending();
    texCache_.clearGpuCache();
    http_.closePersistentHandle();
    bool ok = Platform3DS::install3dsGameFromRomm(
        api_,
        storage_,
        detail_,
        [&](const std::string& stage, float frac, const std::string& det) -> bool {
            if (!aptMainLoop() || !running_) return false;
            u64 nowMs = osGetTime();
            if (stage != lastStage || (nowMs - lastDrawMs) >= 90) {
                lastStage = stage;
                lastDrawMs = nowMs;
                drawProgressOverlayFrame(detail_.title, stage, frac, det, false);
            }
            hidScanInput();
            return !(hidKeysDown() & KEY_B);
        },
        err,
        &installedTid
    );
    --texCacheBusyHold_;
    if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);

    if (!ok) {
        showToast("3DS Install failed: " + err, 720);
        return;
    }

    if (installedTid != 0) detail3dsTitleId_ = installedTid;
    Platform3DS::scanInstalled3dsTitles(true);
    if (detail3dsTitleId_ == 0) {
        Installed3dsTitleInfo matched{};
        if (Platform3DS::findMatchingInstalled3dsTitle(detail_, detail_.titleId, matched)) {
            detail3dsTitleId_ = matched.titleId;
            detail3dsMediaType_ = matched.mediaType;
        }
    }
    detail3dsInstalled_ = (detail3dsTitleId_ != 0) ? Platform3DS::is3dsTitleInstalled(detail3dsTitleId_) : true;
    if (detail3dsTitleId_ != 0 && detail3dsMediaType_ != MEDIATYPE_GAME_CARD) {
        detail3dsMediaType_ = MEDIATYPE_SD;
    }

    CachedRomRecord rec;
    rec.romId = detail_.id;
    rec.title = detail_.title;
    rec.fsName = detail_.fsName;
    rec.platformSlug = detail_.platformSlug;
    rec.platformDisplayName = detail_.platformDisplayName;
    rec.coverPath = detail_.boxArt.bestFrontUrl();
    rec.fileSizeBytes = detail_.fileSizeBytes;
    rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
    rec.isInstalled3ds = true;
    rec.titleId = detail3dsTitleId_ != 0 ? uint64ToHex16(detail3dsTitleId_) : detail_.titleId;
    storage_.upsertCachedRom(rec);
    refreshLocalLibrary();
    showToast("Installed to 3DS HOME Menu!", 240);
}

void RommApp3DS::doLaunch3dsTitleNow() {
    if (!settings_.deviceId.empty()) {
        api_.reportPlaySession(
            settings_.deviceId,
            detail_.id,
            kDefaultSaveSlot,
            StorageManager::currentIso8601Utc(-1),
            StorageManager::currentIso8601Utc(),
            1000
        );
    }
    showToast("Launching 3DS title...");
    if (!Platform3DS::launch3dsTitle(detail3dsTitleId_, detail3dsMediaType_)) {
        showToast("Launch failed — launch from HOME Menu");
    }
}

void RommApp3DS::launchInstalled3dsGame() {
    if (detail3dsTitleId_ == 0) {
        showToast("Unknown 3DS Title ID");
        return;
    }

    // Automatically sync cloud save before jumping to the installed 3DS title (respecting Auto-Sync setting)
    if (settings_.autoSyncSaves && !settings_.deviceId.empty()) {
        SaveSyncOutcome res;
        runWithSpinner(detail_.title, "Syncing 3DS Save...", 0.45f, uint64ToHex16(detail3dsTitleId_), [&]() {
            res = Platform3DS::sync3dsTitleSave(
                saveSync_, storage_, settings_.deviceId, detail_, detail3dsTitleId_, kDefaultSaveSlot,
                detail3dsMediaType_, settings_.azaharCompat3dsSaves
            );
        });
        if (!running_) return;
        if (res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
            pendingConflict_ = res.conflict;
            pendingConflictLocalPath_ = storage_.savePath(detail_.id, kDefaultSaveSlot) + ".zip";
            std::string azBase = detail_.fsName.empty() ? detail_.title : detail_.fsName;
            size_t dot = azBase.find_last_of('.');
            if (dot != std::string::npos && dot > 0) azBase = azBase.substr(0, dot);
            pendingConflictUploadName_ = settings_.azaharCompat3dsSaves
                ? (StorageManager::sanitizeFileName(azBase) + ".saves.zip")
                : (uint64ToHex16(detail3dsTitleId_) + "_save.zip");
            pendingConflictEmuTag_ = settings_.azaharCompat3dsSaves ? "azahar" : "3ds-native";
            pendingConflictIs3ds_ = true;
            pendingConflictLaunch3ds_ = true;
            pendingConflict3dsTid_ = detail3dsTitleId_;
            modal_ = ActiveModal::SaveConflict;
            return;
        }
        if (res.status == SaveSyncOutcomeStatus::OfflineOrFailed) {
            u64 nowMs = osGetTime();
            bool allowOfflineLaunch =
                (res.message.find("import failed") == std::string::npos) &&
                (last3dsSyncWarnTid_ == detail3dsTitleId_) &&
                ((nowMs - last3dsSyncWarnMs_) < 15000ULL);
            if (!allowOfflineLaunch) {
                last3dsSyncWarnTid_ = detail3dsTitleId_;
                last3dsSyncWarnMs_ = nowMs;
                showToast("Save sync failed: " + res.message + " (press Launch again for offline)", 360);
                return;
            }
        }
        last3dsSyncWarnTid_ = 0;
        if (res.status == SaveSyncOutcomeStatus::DownloadedFromServer) {
            drawProgressOverlayFrame(detail_.title, "Cloud save restored! Launching...", 1.0f, uint64ToHex16(detail3dsTitleId_));
        }
    }

    doLaunch3dsTitleNow();
}

void RommApp3DS::sync3dsGameSave() {
    if (detail3dsTitleId_ == 0) {
        showToast("No 3DS Title ID to sync");
        return;
    }
    SaveSyncOutcome res;
    runWithSpinner(detail_.title, "Syncing 3DS Save Archive...", 0.5f, uint64ToHex16(detail3dsTitleId_), [&]() {
        res = Platform3DS::sync3dsTitleSave(
            saveSync_, storage_, settings_.deviceId, detail_, detail3dsTitleId_, kDefaultSaveSlot,
            detail3dsMediaType_, settings_.azaharCompat3dsSaves
        );
    });
    if (res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
        pendingConflict_ = res.conflict;
        pendingConflictLocalPath_ = storage_.savePath(detail_.id, kDefaultSaveSlot) + ".zip";
        std::string azBase = detail_.fsName.empty() ? detail_.title : detail_.fsName;
        size_t dot = azBase.find_last_of('.');
        if (dot != std::string::npos && dot > 0) azBase = azBase.substr(0, dot);
        pendingConflictUploadName_ = settings_.azaharCompat3dsSaves
            ? (StorageManager::sanitizeFileName(azBase) + ".saves.zip")
            : (uint64ToHex16(detail3dsTitleId_) + "_save.zip");
        pendingConflictEmuTag_ = settings_.azaharCompat3dsSaves ? "azahar" : "3ds-native";
        pendingConflictIs3ds_ = true;
        pendingConflictLaunch3ds_ = false;
        pendingConflict3dsTid_ = detail3dsTitleId_;
        modal_ = ActiveModal::SaveConflict;
        return;
    }
    showToast(res.message, 220);
}

void RommApp3DS::uninstall3dsGame() {
    if (detail3dsTitleId_ == 0) return;
    std::string err;
    if (Platform3DS::uninstall3dsTitle(detail3dsTitleId_, err)) {
        detail3dsInstalled_ = false;
        storage_.removeCachedRom(detail_.id);
        refreshLocalLibrary();
        showToast("Uninstalled from 3DS");
    } else {
        showToast("Uninstall failed: " + err);
    }
}

void RommApp3DS::installNdsGame() {
    std::string installedPath;
    std::string err;
    ++texCacheBusyHold_;
    texCache_.waitUntilIdle();
    texCache_.clearPending();
    texCache_.clearGpuCache();
    http_.closePersistentHandle();
    bool ok = Platform3DS::installNdsGameFromRomm(
        api_,
        storage_,
        settings_,
        detail_,
        [&](const std::string& stage, float frac, const std::string& det) -> bool {
            if (!aptMainLoop() || !running_) return false;
            drawProgressOverlayFrame(detail_.title, stage, frac, det, false);
            hidScanInput();
            return !(hidKeysDown() & KEY_B);
        },
        installedPath,
        err
    );
    --texCacheBusyHold_;
    if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);
    if (!ok) {
        showToast("DS Install failed: " + err, 260);
        return;
    }

    detailNdsInstalled_ = true;
    detailNdsPath_ = installedPath;

    CachedRomRecord rec;
    rec.romId = detail_.id;
    rec.title = detail_.title;
    rec.fsName = detail_.fsName;
    rec.platformSlug = detail_.platformSlug;
    rec.platformDisplayName = detail_.platformDisplayName;
    rec.localPath = installedPath;
    rec.coverPath = detail_.boxArt.bestFrontUrl();
    rec.fileSizeBytes = std::max<int64_t>(StorageManager::fileSize(installedPath), detail_.fileSizeBytes);
    rec.cachedAtEpoch = static_cast<int64_t>(std::time(nullptr));
    rec.isInstalledNds = true;
    storage_.upsertCachedRom(rec);
    refreshLocalLibrary();
    showToast("Installed DS ROM for TWiLight Menu++!", 240);
}

void RommApp3DS::doLaunchNdsNow() {
    if (detailNdsPath_.empty()) return;
    if (!settings_.deviceId.empty()) {
        api_.reportPlaySession(
            settings_.deviceId,
            detail_.id,
            kDefaultSaveSlot,
            StorageManager::currentIso8601Utc(-1),
            StorageManager::currentIso8601Utc(),
            1000
        );
    }
    drawProgressOverlayFrame(detail_.title, "Direct-booting DS game...", 0.9f, "nds-bootstrap", true);
    std::string err;
    std::string resolvedSav = Platform3DS::ndsSavePathForRom(settings_, detailNdsPath_);
    if (!Platform3DS::launchNdsViaTwilightMenu(detailNdsPath_, err, resolvedSav)) {
        showToast(err, 280);
    }
}

void RommApp3DS::launchInstalledNdsGame() {
    if (detailNdsPath_.empty()) return;
    // Automatically sync cloud .sav before direct-booting into the DS game via nds-bootstrap!
    if (settings_.autoSyncSaves && !settings_.deviceId.empty()) {
        SaveSyncOutcome res;
        runWithSpinner(detail_.title, "Syncing DS Save before launch...", 0.4f, detailNdsPath_, [&]() {
            res = Platform3DS::syncNdsGameSave(saveSync_, settings_, settings_.deviceId, detail_, detailNdsPath_, kDefaultSaveSlot);
        });
        if (!running_) return;
        if (res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
            pendingConflict_ = res.conflict;
            pendingConflictLocalPath_ = Platform3DS::ndsSavePathForRom(settings_, detailNdsPath_);
            pendingConflictUploadName_ = StorageManager::sanitizeFileName(detail_.title) + ".sav";
            pendingConflictEmuTag_ = "nds-bootstrap";
            pendingConflictIs3ds_ = false;
            pendingConflictLaunch3ds_ = false;
            pendingConflictLaunchNds_ = true;
            modal_ = ActiveModal::SaveConflict;
            return;
        }
    }
    doLaunchNdsNow();
}

void RommApp3DS::syncNdsGameSave() {
    if (detailNdsPath_.empty()) {
        showToast("Install DS game first");
        return;
    }
    SaveSyncOutcome res;
    runWithSpinner(detail_.title, "Syncing DS Save (.sav)...", 0.5f, detailNdsPath_, [&]() {
        res = Platform3DS::syncNdsGameSave(saveSync_, settings_, settings_.deviceId, detail_, detailNdsPath_, kDefaultSaveSlot);
    });
    if (res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice) {
        pendingConflict_ = res.conflict;
        pendingConflictLocalPath_ = Platform3DS::ndsSavePathForRom(settings_, detailNdsPath_);
        pendingConflictUploadName_ = StorageManager::sanitizeFileName(detail_.title) + ".sav";
        pendingConflictEmuTag_ = "nds-bootstrap";
        pendingConflictIs3ds_ = false;
        pendingConflictLaunch3ds_ = false;
        pendingConflictLaunchNds_ = false;
        modal_ = ActiveModal::SaveConflict;
        return;
    }
    showToast(res.message, 220);
}

void RommApp3DS::handleConflictResolution(ConflictChoice choice) {
    modal_ = ActiveModal::None;
    SaveSyncOutcome res;
    PostDownloadApplyFn apply3dsImport;
    if (pendingConflictIs3ds_ && choice == ConflictChoice::KeepServer) {
        apply3dsImport = [&](const std::string& zipPath, std::string& canonicalLocalMd5Out, std::string& errOut) -> bool {
            std::vector<uint8_t> zipBytes;
            if (!StorageManager::readFileBytes(zipPath, zipBytes) || zipBytes.empty()) {
                errOut = "Downloaded cloud save archive is empty";
                StorageManager::removeFile(zipPath);
                return false;
            }
            std::string impErr;
            if (!Platform3DS::import3dsTitleSaveFromZip(pendingConflict3dsTid_, zipBytes.data(), zipBytes.size(), impErr, detail3dsMediaType_)) {
                StorageManager::removeFile(zipPath);
                errOut = "3DS save restore failed: " + impErr;
                return false;
            }
            std::vector<uint8_t> reExport;
            std::string reErr;
            if (Platform3DS::export3dsTitleSaveToZip(
                    pendingConflict3dsTid_, reExport, reErr, detail3dsMediaType_,
                    settings_.azaharCompat3dsSaves, pendingConflict_.romId, pendingConflict_.romTitle) && !reExport.empty()) {
                canonicalLocalMd5Out = Md5Hasher::hashHex(reExport.data(), reExport.size());
            }
            return true;
        };
    }

    runWithSpinner(
        pendingConflict_.romTitle,
        "Resolving save conflict...",
        0.6f,
        choice == ConflictChoice::KeepLocal ? "Uploading local save..." : "Downloading cloud save...",
        [&]() {
            res = saveSync_.resolveConflict(
                settings_.deviceId,
                pendingConflict_,
                pendingConflictEmuTag_,
                pendingConflictLocalPath_,
                pendingConflictUploadName_,
                choice,
                apply3dsImport
            );
        }
    );
    if (!running_) return;

    bool launch3dsAfter = pendingConflictIs3ds_ && pendingConflictLaunch3ds_;
    bool launchNdsAfter = !pendingConflictIs3ds_ && pendingConflictLaunchNds_;
    pendingConflictLaunch3ds_ = false;
    pendingConflictLaunchNds_ = false;

    // Never launch a game with an unresolved save if conflict upload/download/import failed!
    if (res.status == SaveSyncOutcomeStatus::OfflineOrFailed ||
        res.status == SaveSyncOutcomeStatus::AuthExpired) {
        showToast(res.message, 240);
        return;
    }

    if (pendingConflictIs3ds_ && choice == ConflictChoice::KeepServer &&
        res.status == SaveSyncOutcomeStatus::DownloadedFromServer) {
        showToast("Cloud save restored to 3DS!", 220);
        if (launch3dsAfter) doLaunch3dsTitleNow();
        return;
    }

    showToast(res.message, 200);
    if (launch3dsAfter) {
        doLaunch3dsTitleNow();
        return;
    }
    if (launchNdsAfter) {
        doLaunchNdsNow();
        return;
    }
    // If this was a retro game pre-launch conflict, launch now!
    if (!pendingConflictIs3ds_ && CoreManifest::isNativelyEmulated(detail_.platformSlug)) {
        launchRetroGame(pendingConflict_.slot, false, 0);
    }
}

void RommApp3DS::syncActiveEmuSaveNow() {
    if (!emu_.isRunning()) return;
    emu_.flushSaveRam();
    if (settings_.deviceId.empty()) {
        showToast("Saved locally (offline)");
        return;
    }
    SaveSyncOutcome res;
    runWithSpinner(emu_.config().romTitle, "Uploading save to RomM...", 0.7f, activeSaveSlot_, [&]() {
        res = saveSync_.pushSaveFile(
            settings_.deviceId,
            emu_.config().romId,
            activeSaveSlot_,
            emu_.config().coreId,
            emu_.config().savePath,
            StorageManager::sanitizeFileName(emu_.config().romTitle) + ".srm"
        );
    });
    showToast(res.message, 180);
}

void RommApp3DS::finishEmulationAndExit(bool syncSave) {
    Platform3DS::setBottomBacklight(true);
    int64_t durationMs = emu_.sessionDurationMs();
    EmuLaunchConfig cfg = emu_.config();
    emu_.stop(true);

    if (syncSave && !settings_.deviceId.empty()) {
        SaveSyncOutcome res;
        runWithSpinner(cfg.romTitle, "Syncing save to RomM...", 0.75f, activeSaveSlot_, [&]() {
            res = saveSync_.pushSaveFile(
                settings_.deviceId,
                cfg.romId,
                activeSaveSlot_,
                cfg.coreId,
                cfg.savePath,
                StorageManager::sanitizeFileName(cfg.romTitle) + ".srm",
                0,
                true // skip redundant upload if SRAM bytes didn't change during this session
            );
            if (durationMs >= 3000) {
                api_.reportPlaySession(
                    settings_.deviceId,
                    cfg.romId,
                    activeSaveSlot_,
                    activeSessionStartIso_,
                    StorageManager::currentIso8601Utc(),
                    durationMs
                );
            }
            auto cont = api_.fetchContinuePlaying(20);
            if (cont.success) {
                continuePlaying_ = std::move(cont.value.roms);
                filterVisibleRoms(continuePlaying_);
            }
        });
        if (!running_) return;
        showToast(res.message, 180);
    }

    if (homeShelf_ == 0) {
        if (continuePlaying_.empty()) {
            homeSel_ = 0;
            homeScroll_ = 0;
        } else if (homeSel_ >= static_cast<int>(continuePlaying_.size())) {
            homeSel_ = static_cast<int>(continuePlaying_.size()) - 1;
            homeScroll_ = std::min(homeScroll_, homeSel_);
        }
    }

    if (running_ && Platform3DS::has3dScreen()) {
        C3D_FrameSync();
        gfxSet3D(settings_.video.enableStereo3dUi);
    }

    emuPaused_ = false;
    modal_ = ActiveModal::None;
    screen_ = AppScreen::GameDetail;
    if (texCacheBusyHold_ <= 0) {
        texCache_.setPaused(false);
    }
}

void RommApp3DS::launchRemoteStream() {
    const auto* container = streamingConfig_.containerForPlatform(detail_.platformSlug);
    if (!container) {
        showToast("Streaming not configured on RomM for " + detail_.platformDisplayName, 220);
        return;
    }

    drawProgressOverlayFrame(detail_.title, "Claiming " + container->label + " container...", 0.15f, detail_.platformDisplayName, true);
    auto claimRes = api_.claimStreamSession(detail_.id, 0, 0, false);
    if (!claimRes.success) {
        showToast(claimRes.errorMessage, 240);
        return;
    }
    const auto& claim = claimRes.value;

    // Poll /api/streaming/sessions/{platform}/status until container is ready (up to 60s, B cancels)
    std::string roomHost = container->host;
    bool ready = false;
    u64 startMs = osGetTime();
    while (aptMainLoop() && (osGetTime() - startMs) < 60000ULL) {
        hidScanInput();
        if (hidKeysDown() & KEY_B) {
            api_.releaseStreamSession(claim.platform, false, claim.container, claim.claimedAt);
            showToast("Stream launch cancelled");
            return;
        }

        auto st = api_.fetchStreamStatus(claim.platform, claim.claimedAt);
        if (st.success) {
            std::string s = st.value.status;
            if (s == "ended" || s == "error" || s == "failed") {
                showToast("Container ended: " + (st.value.terminationReason.empty() ? s : st.value.terminationReason), 240);
                return;
            }
            // Match RomM Desktop/iOS: RomM populates `host` (with `?token=...`) once the container room is ready.
            if (!st.value.host.empty()) {
                roomHost = st.value.host;
                ready = true;
                break;
            }
            std::string phase = st.value.extractionPhase.empty() ? s : st.value.extractionPhase;
            float elapsed = static_cast<float>(osGetTime() - startMs) / 15000.0f;
            drawProgressOverlayFrame(detail_.title, "Starting " + container->label + "...", std::min(0.84f, 0.25f + elapsed * 0.5f), phase, true);
        }
        svcSleepThread(500000000LL); // 500ms
    }

    if (!ready) {
        api_.releaseStreamSession(claim.platform, false, claim.container, claim.claimedAt);
        showToast("Timed out waiting for streaming container", 240);
        return;
    }

    std::string roomUrl = streaming::resolveRoomUrl(settings_.serverOrigin, roomHost);
    // Free cached cover-art GPU textures so linear heap has maximum contiguous space for H.264 / Y2R!
    texCache_.clearGpuCache();

    const int brCount = stream_presets::bitrateCount(telemetry_.isNew3ds);
    if (streamBitrateIdx_ < 0 || streamBitrateIdx_ >= brCount) {
        streamBitrateIdx_ = 3;
    }
    if (streamResIdx_ < 0 || streamResIdx_ >= 4) {
        streamResIdx_ = 0;
    }

    StreamLaunchParams lp;
    lp.romId = detail_.id;
    lp.romTitle = detail_.title;
    lp.platform = claim.platform;
    lp.container = claim.container;
    lp.claimedAt = claim.claimedAt;
    lp.emulatorLabel = container->label;
    lp.roomUrl = roomUrl;
    lp.serverOrigin = settings_.serverOrigin;
    lp.cookieHeader = http_.sessionCookie();
    lp.bearerToken = settings_.bearerToken;
    lp.supportsLiveStates = container->supportsLiveStates;
    lp.maxSlots = std::max(1, container->capabilities.maxSlots);
    lp.width = stream_presets::resW(telemetry_.isNew3ds, streamResIdx_);
    lp.height = stream_presets::resH(telemetry_.isNew3ds, streamResIdx_);
    lp.bitrateKbps = stream_presets::bitrateKbps(telemetry_.isNew3ds, streamBitrateIdx_);
    lp.targetFps = telemetry_.isNew3ds ? streamTargetFps_ : 30;
    lp.isNew3ds = telemetry_.isNew3ds;
    lp.allowInsecureTls = settings_.allowInsecureTls;

    std::string err;
    auto onStreamProgress = [&](const std::string& stage, float frac, const std::string& det) -> bool {
        if (!aptMainLoop() || !running_) return false;
        drawProgressOverlayFrame(detail_.title, stage, frac, det + " (B: cancel)", true);
        hidScanInput();
        return !(hidKeysDown() & KEY_B);
    };
    // Wait for any in-flight cover download to stop & flush stale sockets before WebRTC ICE/DTLS + MVD!
    ++texCacheBusyHold_;
    texCache_.waitUntilIdle();
    texCache_.resetHttpHandle();
    texCache_.clearPending();
    texCache_.clearGpuCache();
    http_.tryClosePersistentHandle();
    if (!stream_.start(api_, lp, err, onStreamProgress)) {
        --texCacheBusyHold_;
        if (texCacheBusyHold_ <= 0) texCache_.setPaused(false);
        api_.releaseStreamSession(claim.platform, false, claim.container, claim.claimedAt);
        showToast("Stream failed: " + err, 300);
        return;
    }
    --texCacheBusyHold_;

    streamPaused_ = false;
    streamWaitForNeutralInput_ = false;
    streamWaitForTouchRelease_ = true;
    streamTouchL3_ = false;
    streamTouchR3_ = false;
    streamLockL3_ = false;
    streamLockR3_ = false;
    streamTouchZL_ = false;
    streamTouchZR_ = false;
    streamLockZL_ = false;
    streamLockZR_ = false;
    streamTouchRStick_ = false;
    streamTouchRStickX_ = 0;
    streamTouchRStickY_ = 0;
    streamBottomDirty_ = true;
    streamPauseSel_ = 0;
    streamStateSlot_ = 1;
    if (telemetry_.isNew3ds) {
        setTopScreenWideMode(true); // 800x240 native physical pixels = 2x sharper text on New 3DS!
    } else {
        gfxSet3D(false); // Old 3DS/2DS stays in crisp 400x240 2D mode (Old 2DS lacks Wide Mode)
    }
    screen_ = AppScreen::Streaming;
    if (!Platform3DS::hasDspFirmware() && !dspHintShown_) {
        dspHintShown_ = true;
        showToast("No DSP audio: Rosalina (L+Down+Sel) -> Misc -> Dump DSP", 360);
    } else if (stream_.usingSoftwareH264()) {
        showToast(stream_.usingHardwareY2r() ? "Streaming 400x240 (PVAVC + Y2R)" : "Streaming (PVAVC SW)");
    } else {
        showToast(stream_.usingHardwareH264() ? "Streaming 800x240 Wide (H.264 HW)" : "Streaming (JPEG Fallback)");
    }
}

void RommApp3DS::finishStreamingAndExit(bool saveAndExit) {
    streamTouchL3_ = false;
    streamTouchR3_ = false;
    streamLockL3_ = false;
    streamLockR3_ = false;
    streamTouchZL_ = false;
    streamTouchZR_ = false;
    streamLockZL_ = false;
    streamLockZR_ = false;
    streamTouchRStick_ = false;
    streamTouchRStickX_ = 0;
    streamTouchRStickY_ = 0;
    streamWaitForTouchRelease_ = false;
    streamBottomDirty_ = false;
    Platform3DS::setBottomBacklight(true);
    if (topWideMode_) {
        setTopScreenWideMode(false); // Restore stereoscopic 3D Top Screen for 3D game boxes!
    } else {
        gfxSet3D(Platform3DS::has3dScreen() && settings_.video.enableStereo3dUi);
    }
    StreamLaunchParams p = stream_.params();
    stream_.stop();
    texCache_.setPaused(false);

    if (saveAndExit) {
        drawProgressOverlayFrame(p.romTitle, "Saving & closing stream...", 0.7f, p.emulatorLabel, true);
        auto res = api_.streamSaveAndExit(p.platform, 0, p.container, p.claimedAt);
        if (!res.success) {
            api_.releaseStreamSession(p.platform, true, p.container, p.claimedAt);
        }
        showToast("Stream saved & closed");
    } else {
        drawProgressOverlayFrame(p.romTitle, "Closing stream (no save)...", 0.7f, p.emulatorLabel, true);
        api_.releaseStreamSession(p.platform, false, p.container, p.claimedAt);
        showToast("Stream exited without saving");
    }

    streamPaused_ = false;
    modal_ = ActiveModal::None;
    screen_ = AppScreen::GameDetail;
}

void RommApp3DS::run() {
    bool prevTouch = false;
    u64 emuLastTickMs = 0;
    double emuAccumMs = 0.0;
    u32 dpadRepeatDir = 0;
    int dpadRepeatTimer = 0;

    while (aptMainLoop() && running_) {
        hidScanInput();
        u32 kDown = hidKeysDown();
        u32 kHeld = hidKeysHeld();

        // Modern UI hold-to-repeat for D-Pad (~330ms initial delay, then 12 items/sec) across
        // all lists, menus, modals, and pause menus without affecting active gameplay input!
        bool inUiNav = (modal_ != ActiveModal::None) ||
                       (screen_ != AppScreen::Emulating && screen_ != AppScreen::Streaming) ||
                       (screen_ == AppScreen::Emulating && emuPaused_) ||
                       (screen_ == AppScreen::Streaming && streamPaused_);
        if (inUiNav) {
            constexpr u32 kDpadMask = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT;
            u32 heldDir = kHeld & kDpadMask;
            if (heldDir == 0 || heldDir != dpadRepeatDir) {
                dpadRepeatDir = heldDir;
                dpadRepeatTimer = 0;
            } else {
                ++dpadRepeatTimer;
                if (dpadRepeatTimer >= 20 && ((dpadRepeatTimer - 20) % 5) == 0) {
                    kDown |= heldDir;
                }
            }
        } else {
            dpadRepeatDir = 0;
            dpadRepeatTimer = 0;
        }

        touchPosition touch{};
        hidTouchRead(&touch);
        bool touchHeld = (kHeld & KEY_TOUCH) != 0;
        bool touchPressed = (kDown & KEY_TOUCH) != 0;

        circlePosition cpad{};
        hidCircleRead(&cpad);
        circlePosition cstick{};
        hidCstickRead(&cstick);

        // Refresh system telemetry every 2 seconds (skip during active emulation so IPC doesn't jitter frame pacing)
        if (screen_ != AppScreen::Emulating && ++telemetryFrameCounter_ >= 120) {
            telemetryFrameCounter_ = 0;
            bool wasConnected = telemetry_.wifiConnected;
            telemetry_ = Platform3DS::getTelemetry();
            if (!telemetry_.wifiConnected) {
                Platform3DS::ensureWifiConnectedAsync();
            } else if (!wasConnected) {
                // Wi-Fi just re-associated: flush stale keep-alive sockets & DNS cache
                http_.tryClosePersistentHandle();
                texCache_.resetHttpHandle();
            }
        }

        if (toastFrames_ > 0) --toastFrames_;
        animTime_ += 1.0f / 60.0f;

        if (screen_ == AppScreen::Onboarding && qrActive_) {
            pollQrDeviceAuthIfActive();
        }

        handleInput(kDown, kHeld, touch, touchPressed, touchHeld, cpad, cstick);

        bool useNonBlockingRender = false;
        if (screen_ == AppScreen::Emulating && !emuPaused_ && modal_ == ActiveModal::None) {
            u64 nowMs = osGetTime();
            if (emuLastTickMs == 0 || nowMs < emuLastTickMs || (nowMs - emuLastTickMs) > 100) {
                emuLastTickMs = nowMs;
                emuAccumMs = 16.6667;
            } else {
                emuAccumMs += static_cast<double>(nowMs - emuLastTickMs);
                emuLastTickMs = nowMs;
                if (emuAccumMs > 66.6667) emuAccumMs = 66.6667;
            }

            constexpr double kFrameMs = 16.6666667;
            constexpr int kMaxCatchUpSteps = 3;
            int steps = 0;
            while (emuAccumMs >= kFrameMs && steps < kMaxCatchUpSteps) {
                emuAccumMs -= kFrameMs;
                // Skip PPU rendering ONLY on intermediate catch-up steps — NEVER on the final step
                // (steps + 1 == kMaxCatchUpSteps), otherwise slow cores clamped at 66.67ms skip 100% of video!
                bool isCatchUp = (emuAccumMs >= kFrameMs) && (steps + 1 < kMaxCatchUpSteps);
                emu_.runFrame(kHeld, cpad, emuFastForward_, isCatchUp);
                ++steps;
            }
            if (steps == 0) {
                // Slightly ahead of 60Hz (fast 8-bit cores like GB/NES): run 1 normal VSynced frame
                emu_.runFrame(kHeld, cpad, emuFastForward_, false);
                emuAccumMs = 0.0;
            } else {
                // Check if our step took longer than one VBlank — if behind, NEVER stall idle on VBlank!
                u64 afterMs = osGetTime();
                if ((afterMs - nowMs) >= 14 || emuAccumMs >= kFrameMs * 0.5) {
                    useNonBlockingRender = true;
                }
            }
        } else {
            emuLastTickMs = 0;
            emuAccumMs = 0.0;
            if (screen_ == AppScreen::Streaming) {
                // Use VSync (C3D_FRAME_SYNCDRAW) during streaming so the main thread sleeps on VBlank
                // instead of spinning Core 0 and starving mediaThread_'s UDP receive socket!
                useNonBlockingRender = false;
                stream_.tickHeartbeat(api_);
                if (!stream_.isActive()) {
                    std::string why = stream_.disconnectReason();
                    finishStreamingAndExit(false);
                    if (!why.empty()) {
                        showToast("Stream ended: " + why, 600);
                    }
                } else if (!streamPaused_ && modal_ == ActiveModal::None) {
                    if (streamWaitForNeutralInput_) {
                        if ((kHeld & ~KEY_TOUCH) == 0) {
                            streamWaitForNeutralInput_ = false;
                        }
                    } else {
                        StreamButtonMapping sm = activeStreamMapping();
                        uint32_t extraButtonsMask = 0;
                        if (streamTouchL3_ || streamLockL3_) extraButtonsMask |= (1u << 10);
                        if (streamTouchR3_ || streamLockR3_) extraButtonsMask |= (1u << 11);
                        if ((streamTouchZL_ || streamLockZL_) && sm.mapZL >= 0 && sm.mapZL < 16) {
                            extraButtonsMask |= (1u << sm.mapZL);
                        }
                        if ((streamTouchZR_ || streamLockZR_) && sm.mapZR >= 0 && sm.mapZR < 16) {
                            extraButtonsMask |= (1u << sm.mapZR);
                        }
                        circlePosition effectiveCstick = cstick;
                        if (!telemetry_.isNew3ds && streamTouchRStick_) {
                            effectiveCstick.dx = streamTouchRStickX_;
                            effectiveCstick.dy = streamTouchRStickY_;
                        }
                        stream_.pushInput(kHeld, cpad, effectiveCstick, sm, extraButtonsMask);
                    }
                }
            }
        }

        // Advance 3D box auto-spin once per frame (not per-eye, preventing stereo disparity & 2x speed!)
        if (screen_ == AppScreen::GameDetail && boxAutoSpin_ && !showScreenshotMode_ && modal_ == ActiveModal::None) {
            boxRotY_ += 0.012f;
        }

        renderFrame(useNonBlockingRender);
        prevTouch = touchHeld;
        (void)prevTouch;
    }
}

void RommApp3DS::handleInput(
    u32 kDown,
    u32 kHeld,
    const touchPosition& touch,
    bool touchPressed,
    bool touchHeld,
    const circlePosition& cpad,
    const circlePosition& cstick
) {
    float tx = static_cast<float>(touch.px);
    float ty = static_cast<float>(touch.py);

    if (modal_ != ActiveModal::None) {
        handleModalInput(kDown, tx, ty, touchPressed);
        return;
    }

    switch (screen_) {
        case AppScreen::Onboarding:
            handleOnboardingInput(kDown, tx, ty, touchPressed);
            break;
        case AppScreen::Library:
        case AppScreen::PlatformRoms:
        case AppScreen::CollectionRoms:
            handleLibraryInput(kDown, tx, ty, touchPressed, cpad, cstick);
            break;
        case AppScreen::GameDetail:
            handleGameDetailInput(kDown, kHeld, tx, ty, touchPressed, touchHeld, cpad, cstick);
            break;
        case AppScreen::Emulating:
            handleEmulatingInput(kDown, kHeld, tx, ty, touchPressed, cpad);
            break;
        case AppScreen::Streaming:
            handleStreamingInput(kDown, kHeld, tx, ty, touchPressed, touchHeld, cpad, cstick);
            break;
    }
}

void RommApp3DS::handleOnboardingInput(u32 kDown, float tx, float ty, bool tap) {
    // Intuitive 2D spatial D-Pad navigation matching the visual layout:
    //   [       0: Server URL        ]
    //   [ 1: Username ] [ 2: Password ]
    //   [ 3: Sign In  ] [ 4: QR Login ]
    if (kDown & KEY_DUP) {
        if (onboardingFocus_ == 0) onboardingFocus_ = 3;
        else if (onboardingFocus_ == 1 || onboardingFocus_ == 2) onboardingFocus_ = 0;
        else if (onboardingFocus_ == 3) onboardingFocus_ = 1;
        else if (onboardingFocus_ == 4) onboardingFocus_ = 2;
    }
    if (kDown & KEY_DDOWN) {
        if (onboardingFocus_ == 0) onboardingFocus_ = 1;
        else if (onboardingFocus_ == 1) onboardingFocus_ = 3;
        else if (onboardingFocus_ == 2) onboardingFocus_ = 4;
        else onboardingFocus_ = 0;
    }
    if (kDown & KEY_DLEFT) {
        if (onboardingFocus_ == 2) onboardingFocus_ = 1;
        else if (onboardingFocus_ == 4) onboardingFocus_ = 3;
    }
    if (kDown & KEY_DRIGHT) {
        if (onboardingFocus_ == 1) onboardingFocus_ = 2;
        else if (onboardingFocus_ == 3) onboardingFocus_ = 4;
    }

    // Touch buttons matching renderBottomOnboarding layout
    const TouchRect rServer  = {16,  42, 288, 30};
    const TouchRect rUser    = {16,  80, 140, 30};
    const TouchRect rPass    = {164, 80, 140, 30};
    const TouchRect rLogin   = {16, 124, 140, 38};
    const TouchRect rQr      = {164,124, 140, 38};

    int triggered = -1;
    if (tap) {
        if (rServer.contains(tx, ty)) triggered = 0;
        else if (rUser.contains(tx, ty)) triggered = 1;
        else if (rPass.contains(tx, ty)) triggered = 2;
        else if (rLogin.contains(tx, ty)) triggered = 3;
        else if (rQr.contains(tx, ty)) triggered = 4;
        if (triggered >= 0) onboardingFocus_ = triggered;
    } else if (kDown & KEY_A) {
        triggered = onboardingFocus_;
    }

    if (triggered == 0) {
        std::string val;
        if (Platform3DS::showKeyboard("RomM Server URL", inputServerUrl_, false, 160, val)) {
            inputServerUrl_ = val;
        }
    } else if (triggered == 1) {
        std::string val;
        if (Platform3DS::showKeyboard("Username", inputUsername_, false, 64, val)) {
            inputUsername_ = val;
        }
    } else if (triggered == 2) {
        std::string val;
        if (Platform3DS::showKeyboard("Password", "", true, 64, val)) {
            inputPassword_ = val;
        }
    } else if (triggered == 3) {
        performPasswordLogin();
    } else if (triggered == 4) {
        startQrDeviceAuth();
    }

    if (kDown & KEY_START) running_ = false;
}

void RommApp3DS::handleLibraryInput(u32 kDown, float tx, float ty, bool tap, const circlePosition& cpad, const circlePosition& cstick) {
    (void)cpad;
    // On New 3DS, allow C-Stick (right stick) to interactively spin the 3D game case while browsing lists!
    if (telemetry_.isNew3ds) {
        if (std::abs(cstick.dx) > 12 || std::abs(cstick.dy) > 12) {
            listBoxManualSpin_ = true;
            listBoxRotY_ += (static_cast<float>(cstick.dx) / 140.0f) * 0.085f;
            listBoxRotX_ = std::clamp(listBoxRotX_ - (static_cast<float>(cstick.dy) / 140.0f) * 0.06f, -0.85f, 0.85f);
        }
    }

    auto onTabChanged = [&]() {
        batchSelectMode_ = false;
        batchSelectedRomIds_.clear();
        if (activeTab_ == MainTab::Local) {
            refreshLocalLibrary(true);
        }
    };

    // Bottom persistent Tab Bar (y = 208..240, 6 tabs of 53.3px width)
    if (tap && ty >= 208.0f) {
        int tabIdx = std::clamp(static_cast<int>(tx / (320.0f / 6.0f)), 0, 5);
        activeTab_ = static_cast<MainTab>(tabIdx);
        screen_ = AppScreen::Library;
        onTabChanged();
        return;
    }

    // L / R switch main tabs cleanly
    if (screen_ == AppScreen::Library) {
        if (kDown & KEY_L) {
            int t = (static_cast<int>(activeTab_) + 5) % 6;
            activeTab_ = static_cast<MainTab>(t);
            onTabChanged();
            return;
        }
        if (kDown & KEY_R) {
            int t = (static_cast<int>(activeTab_) + 1) % 6;
            activeTab_ = static_cast<MainTab>(t);
            onTabChanged();
            return;
        }
    }

    // Sub-screen: Platform ROMs list (with X / Select batch download mode!)
    if (screen_ == AppScreen::PlatformRoms) {
        auto toggleBatchItem = [&](const LibraryRom& r) {
            if (CoreManifest::classifySystem(r.platformSlug) == SystemKind::Unsupported) {
                showToast("Browse-only system cannot be downloaded to 3DS");
                return;
            }
            if (localRomIds_.count(r.id) > 0) {
                showToast("Already downloaded on SD");
                return;
            }
            if (batchSelectedRomIds_.count(r.id) > 0) batchSelectedRomIds_.erase(r.id);
            else batchSelectedRomIds_.insert(r.id);
        };

        if (kDown & KEY_B) {
            if (batchSelectMode_) {
                batchSelectMode_ = false;
                batchSelectedRomIds_.clear();
                return;
            }
            screen_ = AppScreen::Library;
            return;
        }
        if (kDown & KEY_X) {
            batchSelectMode_ = !batchSelectMode_;
            if (!batchSelectMode_) batchSelectedRomIds_.clear();
            return;
        }
        if (batchSelectMode_ && (kDown & KEY_Y)) {
            runBatchDownload(platformRoms_);
            return;
        }
        int count = static_cast<int>(platformRoms_.size());
        if (kDown & KEY_DUP && platRomSel_ > 0) --platRomSel_;
        if (kDown & KEY_DDOWN && platRomSel_ + 1 < count) ++platRomSel_;
        if (!batchSelectMode_ && (kDown & KEY_L) && platformRomsOffset_ >= kPageSize) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformRomsOffset_ - kPageSize);
            return;
        }
        if (!batchSelectMode_ && (kDown & KEY_R) && platformRomsOffset_ + kPageSize < platformRomsTotal_) {
            loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformRomsOffset_ + kPageSize);
            return;
        }
        if (tap) {
            if (ty < 28.0f && tx < 64.0f) {
                if (batchSelectMode_) {
                    batchSelectMode_ = false;
                    batchSelectedRomIds_.clear();
                } else {
                    screen_ = AppScreen::Library;
                }
                return;
            }
            if (batchSelectMode_) {
                if (ty < 28.0f && tx >= 200.0f) {
                    runBatchDownload(platformRoms_);
                    return;
                }
            } else {
                bool hasNext = (platformRomsOffset_ + kPageSize < platformRomsTotal_);
                if (ty < 28.0f && hasNext && tx >= 254.0f) {
                    loadPlatformRoms(currentPlatformId_, currentPlatformName_, platformRomsOffset_ + kPageSize);
                    return;
                }
                if (ty < 28.0f && ((hasNext && tx >= 194.0f && tx < 252.0f) || (!hasNext && tx >= 252.0f))) {
                    batchSelectMode_ = true;
                    batchSelectedRomIds_.clear();
                    return;
                }
            }
            if (ty >= 30.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 30.0f) / 28.0f) + platRomScroll_;
                if (row >= 0 && row < count) {
                    if (batchSelectMode_) {
                        platRomSel_ = row;
                        toggleBatchItem(platformRoms_[row]);
                    } else if (row == platRomSel_) {
                        openGameDetail(platformRoms_[row]);
                    } else {
                        platRomSel_ = row;
                    }
                }
            }
        }
        if ((kDown & KEY_A) && platRomSel_ >= 0 && platRomSel_ < count) {
            if (batchSelectMode_) toggleBatchItem(platformRoms_[platRomSel_]);
            else openGameDetail(platformRoms_[platRomSel_]);
        }
        return;
    }

    // Sub-screen: Collection ROMs list (with X / Select batch download mode!)
    if (screen_ == AppScreen::CollectionRoms) {
        auto toggleBatchItem = [&](const LibraryRom& r) {
            if (CoreManifest::classifySystem(r.platformSlug) == SystemKind::Unsupported) {
                showToast("Browse-only system cannot be downloaded to 3DS");
                return;
            }
            if (localRomIds_.count(r.id) > 0) {
                showToast("Already downloaded on SD");
                return;
            }
            if (batchSelectedRomIds_.count(r.id) > 0) batchSelectedRomIds_.erase(r.id);
            else batchSelectedRomIds_.insert(r.id);
        };

        if (kDown & KEY_B) {
            if (batchSelectMode_) {
                batchSelectMode_ = false;
                batchSelectedRomIds_.clear();
                return;
            }
            screen_ = AppScreen::Library;
            return;
        }
        if (kDown & KEY_X) {
            batchSelectMode_ = !batchSelectMode_;
            if (!batchSelectMode_) batchSelectedRomIds_.clear();
            return;
        }
        if (batchSelectMode_ && (kDown & KEY_Y)) {
            runBatchDownload(collectionRoms_);
            return;
        }
        int count = static_cast<int>(collectionRoms_.size());
        if (kDown & KEY_DUP && colRomSel_ > 0) --colRomSel_;
        if (kDown & KEY_DDOWN && colRomSel_ + 1 < count) ++colRomSel_;
        if (tap) {
            if (ty < 28.0f && tx < 64.0f) {
                if (batchSelectMode_) {
                    batchSelectMode_ = false;
                    batchSelectedRomIds_.clear();
                } else {
                    screen_ = AppScreen::Library;
                }
                return;
            }
            if (batchSelectMode_) {
                if (ty < 28.0f && tx >= 200.0f) {
                    runBatchDownload(collectionRoms_);
                    return;
                }
            } else if (ty < 28.0f && tx >= 252.0f) {
                batchSelectMode_ = true;
                batchSelectedRomIds_.clear();
                return;
            }
            if (ty >= 30.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 30.0f) / 28.0f) + colRomScroll_;
                if (row >= 0 && row < count) {
                    if (batchSelectMode_) {
                        colRomSel_ = row;
                        toggleBatchItem(collectionRoms_[row]);
                    } else if (row == colRomSel_) {
                        openGameDetail(collectionRoms_[row]);
                    } else {
                        colRomSel_ = row;
                    }
                }
            }
        }
        if ((kDown & KEY_A) && colRomSel_ >= 0 && colRomSel_ < count) {
            if (batchSelectMode_) toggleBatchItem(collectionRoms_[colRomSel_]);
            else openGameDetail(collectionRoms_[colRomSel_]);
        }
        return;
    }

    // Main Tabs
    switch (activeTab_) {
        case MainTab::Home: {
            if (tap && ty >= 26.0f && ty <= 50.0f) {
                int sh = std::clamp(static_cast<int>(tx / 106.0f), 0, 2);
                homeShelf_ = sh;
                homeSel_ = 0;
                homeScroll_ = 0;
                if (homeShelf_ == 2) refreshLocalLibrary(true);
                return;
            }
            if (kDown & KEY_X) {
                homeShelf_ = (homeShelf_ + 1) % 3;
                homeSel_ = 0;
                homeScroll_ = 0;
                if (homeShelf_ == 2) refreshLocalLibrary(true);
                return;
            }
            int count = (homeShelf_ == 0) ? static_cast<int>(continuePlaying_.size())
                      : (homeShelf_ == 1) ? static_cast<int>(recentlyAdded_.size())
                                          : static_cast<int>(localRoms_.size());
            if ((kDown & KEY_DUP || kDown & KEY_DLEFT) && homeSel_ > 0) --homeSel_;
            if ((kDown & KEY_DDOWN || kDown & KEY_DRIGHT) && homeSel_ + 1 < count) ++homeSel_;
            if (tap && ty >= 54.0f && ty < 194.0f) {
                int row = static_cast<int>((ty - 54.0f) / 28.0f) + homeScroll_;
                if (row >= 0 && row < count) {
                    if (row == homeSel_) {
                        if (homeShelf_ == 0) openGameDetail(continuePlaying_[row]);
                        else if (homeShelf_ == 1) openGameDetail(recentlyAdded_[row]);
                        else openGameDetailById(localRoms_[row].romId);
                    } else {
                        homeSel_ = row;
                    }
                }
            }
            if ((kDown & KEY_A) && homeSel_ >= 0 && homeSel_ < count) {
                if (homeShelf_ == 0) openGameDetail(continuePlaying_[homeSel_]);
                else if (homeShelf_ == 1) openGameDetail(recentlyAdded_[homeSel_]);
                else openGameDetailById(localRoms_[homeSel_].romId);
            }
            break;
        }
        case MainTab::Platforms: {
            int count = static_cast<int>(platforms_.size());
            if (kDown & KEY_DUP && platSel_ > 0) --platSel_;
            if (kDown & KEY_DDOWN && platSel_ + 1 < count) ++platSel_;
            if (tap && ty >= 30.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 30.0f) / 28.0f) + platScroll_;
                if (row >= 0 && row < count) {
                    if (row == platSel_) loadPlatformRoms(platforms_[row].id, platforms_[row].displayName, 0);
                    else platSel_ = row;
                }
            }
            if ((kDown & KEY_A) && platSel_ >= 0 && platSel_ < count) {
                loadPlatformRoms(platforms_[platSel_].id, platforms_[platSel_].displayName, 0);
            }
            break;
        }
        case MainTab::Collections: {
            int count = static_cast<int>(collections_.size());
            if (kDown & KEY_DUP && colSel_ > 0) --colSel_;
            if (kDown & KEY_DDOWN && colSel_ + 1 < count) ++colSel_;
            if (tap && ty >= 30.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 30.0f) / 28.0f) + colScroll_;
                if (row >= 0 && row < count) {
                    if (row == colSel_) loadCollectionRoms(collections_[row].id, collections_[row].name);
                    else colSel_ = row;
                }
            }
            if ((kDown & KEY_A) && colSel_ >= 0 && colSel_ < count) {
                loadCollectionRoms(collections_[colSel_].id, collections_[colSel_].name);
            }
            break;
        }
        case MainTab::Search: {
            TouchRect rSearchBar = {10, 28, 300, 26};
            if ((tap && rSearchBar.contains(tx, ty)) || (kDown & KEY_Y)) {
                std::string term;
                if (Platform3DS::showKeyboard("Search games...", searchQuery_, false, 64, term)) {
                    runSearchQuery(term);
                }
                return;
            }
            int count = static_cast<int>(searchResults_.size());
            if (kDown & KEY_DUP && searchSel_ > 0) --searchSel_;
            if (kDown & KEY_DDOWN && searchSel_ + 1 < count) ++searchSel_;
            if (tap && ty >= 58.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 58.0f) / 28.0f) + searchScroll_;
                if (row >= 0 && row < count) {
                    if (row == searchSel_) openGameDetail(searchResults_[row]);
                    else searchSel_ = row;
                }
            }
            if ((kDown & KEY_A) && searchSel_ >= 0 && searchSel_ < count) {
                openGameDetail(searchResults_[searchSel_]);
            }
            break;
        }
        case MainTab::Local: {
            constexpr int kPageRows = 6;
            TouchRect rPrev  = {156, 2, 26, 22};
            TouchRect rNext  = {184, 2, 26, 22};
            TouchRect rClear = {214, 2, 100, 22};
            if ((tap && rClear.contains(tx, ty)) || (kDown & KEY_X)) {
                storage_.clearRomCache();
                refreshLocalLibrary(true);
                showToast("ROM cache cleared (saves & BIOS preserved)");
                return;
            }
            int count = static_cast<int>(localRoms_.size());
            if (kDown & KEY_DUP && localSel_ > 0) --localSel_;
            if (kDown & KEY_DDOWN && localSel_ + 1 < count) ++localSel_;
            if (((kDown & KEY_DLEFT) || (tap && rPrev.contains(tx, ty))) && count > 0) {
                localSel_ = std::max(0, localSel_ - kPageRows);
                localScroll_ = std::max(0, (localSel_ / kPageRows) * kPageRows);
                return;
            }
            if (((kDown & KEY_DRIGHT) || (tap && rNext.contains(tx, ty))) && count > 0) {
                localSel_ = std::min(count - 1, localSel_ + kPageRows);
                localScroll_ = std::min(std::max(0, count - kPageRows), (localSel_ / kPageRows) * kPageRows);
                return;
            }
            if (tap && ty >= 30.0f && ty < 198.0f) {
                int row = static_cast<int>((ty - 30.0f) / 28.0f) + localScroll_;
                if (row >= 0 && row < count) {
                    if (row == localSel_) openGameDetailById(localRoms_[row].romId);
                    else localSel_ = row;
                }
            }
            if ((kDown & KEY_A) && localSel_ >= 0 && localSel_ < count) {
                openGameDetailById(localRoms_[localSel_].romId);
            }
            break;
        }
        case MainTab::Settings: {
            const bool has3d    = Platform3DS::has3dScreen();
            const bool isNew3ds = telemetry_.isNew3ds;
            int nextIdx = 0;
            const int idxTheme      = nextIdx++;
            const int idxStereo3d   = has3d ? nextIdx++ : -1;
            const int idxAutoSync   = nextIdx++;
            const int idx3dsFormat  = nextIdx++;
            const int idxGbaCore    = isNew3ds ? nextIdx++ : -1;
            const int idxSnesCore   = isNew3ds ? nextIdx++ : -1;
            const int idxShowBrowse = nextIdx++;
            const int idxBios       = nextIdx++;
            const int idxRecalc     = nextIdx++;
            const int idxClearCov   = nextIdx++;
            const int idxLogout     = nextIdx++;
            const int settingRows   = nextIdx;

            constexpr int kVisibleSettingRows = 7;
            constexpr float startY = 28.0f;
            constexpr float rowStep = 25.0f;

            if (settingsSel_ >= settingRows) settingsSel_ = settingRows - 1;
            if (kDown & KEY_DUP) {
                settingsSel_ = (settingsSel_ + settingRows - 1) % settingRows;
            }
            if (kDown & KEY_DDOWN) {
                settingsSel_ = (settingsSel_ + 1) % settingRows;
            }
            if (settingsSel_ < settingsScroll_) settingsScroll_ = settingsSel_;
            if (settingsSel_ >= settingsScroll_ + kVisibleSettingRows) {
                settingsScroll_ = settingsSel_ - kVisibleSettingRows + 1;
            }
            int maxScroll = std::max(0, settingRows - kVisibleSettingRows);
            settingsScroll_ = std::clamp(settingsScroll_, 0, maxScroll);

            int act = -1;
            if (tap && ty >= startY && ty < startY + kVisibleSettingRows * rowStep) {
                int visRow = static_cast<int>((ty - startY) / rowStep);
                int row = settingsScroll_ + visRow;
                if (row >= 0 && row < settingRows) {
                    settingsSel_ = row;
                    act = row;
                }
            } else if (kDown & KEY_A) {
                act = settingsSel_;
            }

            if (act == idxTheme) {
                // Cycle all 6 RomMulus themes live!
                int next = (static_cast<int>(settings_.theme) + 1) % 6;
                settings_.theme = static_cast<RommTheme>(next);
                storage_.saveSettings(settings_);
                showToast(std::string("Theme: ") + themeDisplayName(settings_.theme));
            } else if (has3d && act == idxStereo3d) {
                settings_.video.enableStereo3dUi = !settings_.video.enableStereo3dUi;
                gfxSet3D(settings_.video.enableStereo3dUi);
                storage_.saveSettings(settings_);
            } else if (act == idxAutoSync) {
                settings_.autoSyncSaves = !settings_.autoSyncSaves;
                storage_.saveSettings(settings_);
            } else if (act == idx3dsFormat) {
                settings_.azaharCompat3dsSaves = !settings_.azaharCompat3dsSaves;
                storage_.saveSettings(settings_);
                showToast(settings_.azaharCompat3dsSaves
                    ? "3DS Saves: Azahar Stream Compat (.saves.zip)"
                    : "3DS Saves: Native 3DS Format (3ds-native)");
            } else if (isNew3ds && act == idxGbaCore) {
                settings_.preferGpspOnNew3ds = !settings_.preferGpspOnNew3ds;
                storage_.saveSettings(settings_);
                showToast(settings_.preferGpspOnNew3ds
                    ? "GBA Emulator: gpSP (Fast ARM JIT)"
                    : "GBA Emulator: mGBA (Higher Accuracy)");
            } else if (isNew3ds && act == idxSnesCore) {
                settings_.preferSnes9x2002OnNew3ds = !settings_.preferSnes9x2002OnNew3ds;
                storage_.saveSettings(settings_);
                showToast(settings_.preferSnes9x2002OnNew3ds
                    ? "SNES Emulator: Snes9x 2002 (Fast)"
                    : "SNES Emulator: Snes9x (Higher Accuracy)");
            } else if (act == idxShowBrowse) {
                settings_.showUnsupportedSystems = !settings_.showUnsupportedSystems;
                storage_.saveSettings(settings_);
                filterVisibleRoms(searchResults_);
                searchTotal_ = static_cast<int>(searchResults_.size());
                if (searchSel_ >= searchTotal_) searchSel_ = std::max(0, searchTotal_ - 1);
                loadInitialLibrary();
            } else if (act == idxBios) {
                refreshBiosStatus();
                modal_ = ActiveModal::BiosManager;
            } else if (act == idxRecalc) {
                int64_t measuredCovers = 0;
                runWithSpinner("SD Cache", "Recalculating SD cache...", 0.5f, "Scanning cached covers...", [&]() {
                    measuredCovers = storage_.totalCoverCacheBytes();
                });
                int64_t romBytes = 0;
                for (const auto& rec : localRoms_) {
                    if (!rec.isInstalled3ds && !rec.isInstalledNds) romBytes += rec.fileSizeBytes;
                }
                int64_t totalBytes = romBytes + measuredCovers;
                char szBuf[48];
                if (totalBytes >= 1024LL * 1024 * 1024) {
                    std::snprintf(szBuf, sizeof(szBuf), "SD Cache: %.2f GB", totalBytes / (1024.0 * 1024.0 * 1024.0));
                } else if (totalBytes >= 1024LL * 1024) {
                    std::snprintf(szBuf, sizeof(szBuf), "SD Cache: %.1f MB", totalBytes / (1024.0 * 1024.0));
                } else {
                    std::snprintf(szBuf, sizeof(szBuf), "SD Cache: %.0f KB", totalBytes / 1024.0);
                }
                showToast(szBuf, 200);
            } else if (act == idxClearCov) {
                texCache_.waitUntilIdle();
                texCache_.clearPending();
                texCache_.clearGpuCache();
                runWithSpinner("SD Cache", "Clearing cover art cache...", 0.5f, "Removing .p3d textures...", [&]() {
                    storage_.clearCoverCache();
                });
                texCache_.setPaused(false);
                showToast("Cover art cache cleared!", 180);
            } else if (act == idxLogout) {
                performLogout();
            }
            break;
        }
    }

    // Subtle 3D box parallax nudge with Circle Pad X on showcase views
    if (std::abs(cpad.dx) > 25) {
        boxRotY_ += static_cast<float>(cpad.dx) * 0.0005f;
    }

    if (kDown & KEY_START) running_ = false;
}

void RommApp3DS::handleGameDetailInput(
    u32 kDown,
    u32 /*kHeld*/,
    float tx,
    float ty,
    bool tap,
    bool touchHeld,
    const circlePosition& cpad,
    const circlePosition& cstick
) {
    if (kDown & KEY_B) {
        screen_ = returnScreen_;
        return;
    }

    // Interactive 360-degree 3D Game Box rotation via Circle Pad OR New 3DS C-Stick!
    if (std::abs(cpad.dx) > 20 || std::abs(cpad.dy) > 20) {
        boxAutoSpin_ = false;
        boxRotY_ += static_cast<float>(cpad.dx) * 0.00045f;
        boxRotX_ = std::clamp(boxRotX_ - static_cast<float>(cpad.dy) * 0.00035f, -0.8f, 0.8f);
    }
    if (std::abs(cstick.dx) > 15 || std::abs(cstick.dy) > 15) {
        boxAutoSpin_ = false;
        boxRotY_ += static_cast<float>(cstick.dx) * 0.0006f;
        boxRotX_ = std::clamp(boxRotX_ - static_cast<float>(cstick.dy) * 0.00045f, -0.8f, 0.8f);
    }

    // Y toggles auto-spin / screenshot gallery; X zooms 3D box
    if (kDown & KEY_Y) {
        if (!detail_.screenshotUrls.empty() && !showScreenshotMode_) {
            showScreenshotMode_ = true;
            texCache_.getOrQueue(detail_.screenshotUrls[screenshotIdx_]);
        } else {
            showScreenshotMode_ = false;
            boxAutoSpin_ = !boxAutoSpin_;
        }
    }
    if (kDown & KEY_X) {
        if (showScreenshotMode_ && !detail_.screenshotUrls.empty()) {
            screenshotIdx_ = (screenshotIdx_ + 1) % static_cast<int>(detail_.screenshotUrls.size());
            texCache_.getOrQueue(detail_.screenshotUrls[screenshotIdx_]);
        } else {
            boxZoom_ = (boxZoom_ > 1.08f) ? 1.0f : 1.18f;
        }
    }

    if (kDown & KEY_SELECT) {
        boxRotY_ = 0.35f;
        boxRotX_ = 0.08f;
        boxZoom_ = 1.0f;
        boxAutoSpin_ = true;
        showToast("Reset 3D Box View");
    }

    // Touch drag on top-half summary box also spins the 3D box smoothly
    if (touchHeld && ty >= 28.0f && ty <= 130.0f) {
        if (touchDraggingBox_) {
            float dx = tx - lastTouchX_;
            float dy = ty - lastTouchY_;
            if (std::fabs(dx) > 1.5f || std::fabs(dy) > 1.5f) {
                boxAutoSpin_ = false;
                boxRotY_ += dx * 0.02f;
                boxRotX_ = std::clamp(boxRotX_ + dy * 0.015f, -0.8f, 0.8f);
            }
        }
        touchDraggingBox_ = true;
        lastTouchX_ = tx;
        lastTouchY_ = ty;
    } else {
        touchDraggingBox_ = false;
    }

    // Action buttons on Bottom Screen (y = 142..230, 2x2 grid)
    const TouchRect rBack = {4, 2, 58, 22};
    const TouchRect rBtn0 = {10, 144, 146, 38}; // Primary (Play / Install / Launch)
    const TouchRect rBtn1 = {164, 144, 146, 38}; // Secondary (Save Sync / Choose Save)
    const TouchRect rBtn2 = {10, 190, 146, 34}; // Favorite toggle
    const TouchRect rBtn3 = {164, 190, 146, 34}; // Uninstall / Delete Cache / Inspect 3D

    if (kDown & KEY_DLEFT)  detailActionSel_ = (detailActionSel_ % 2 == 1) ? detailActionSel_ - 1 : detailActionSel_;
    if (kDown & KEY_DRIGHT) detailActionSel_ = (detailActionSel_ % 2 == 0) ? detailActionSel_ + 1 : detailActionSel_;
    if (kDown & KEY_DUP)    detailActionSel_ = (detailActionSel_ >= 2) ? detailActionSel_ - 2 : detailActionSel_;
    if (kDown & KEY_DDOWN)  detailActionSel_ = (detailActionSel_ < 2) ? detailActionSel_ + 2 : detailActionSel_;

    int chosen = -1;
    if (tap) {
        if (rBack.contains(tx, ty)) { screen_ = returnScreen_; return; }
        if (rBtn0.contains(tx, ty)) chosen = 0;
        else if (rBtn1.contains(tx, ty)) chosen = 1;
        else if (rBtn2.contains(tx, ty)) chosen = 2;
        else if (rBtn3.contains(tx, ty)) chosen = 3;
        if (chosen >= 0) detailActionSel_ = chosen;
    } else if (kDown & KEY_A) {
        chosen = detailActionSel_;
    }

    if (chosen < 0) return;

    SystemKind kind = CoreManifest::classifySystem(detail_.platformSlug);
    if (chosen == 0) {
        if (kind == SystemKind::Nintendo3DS) {
            if (detail3dsInstalled_) launchInstalled3dsGame();
            else install3dsGame();
        } else if (kind == SystemKind::NintendoDS) {
            if (detailNdsInstalled_) launchInstalledNdsGame();
            else installNdsGame();
        } else if (kind == SystemKind::NativeRetro) {
            launchRetroGame(kDefaultSaveSlot, false, 0);
        } else if (streamingConfig_.isPlatformStreamable(detail_.platformSlug)) {
            launchRemoteStream();
        } else {
            showToast("System not supported on 3DS (browse-only)");
        }
    } else if (chosen == 1) {
        if (kind == SystemKind::Nintendo3DS) {
            if (detail3dsInstalled_) sync3dsGameSave();
            else showToast("Install 3DS game first to sync saves");
        } else if (kind == SystemKind::NintendoDS) {
            if (detailNdsInstalled_) syncNdsGameSave();
            else showToast("Install DS game first to sync saves");
        } else if (kind == SystemKind::NativeRetro) {
            openSavePicker();
        } else {
            boxAutoSpin_ = !boxAutoSpin_;
        }
    } else if (chosen == 2) {
        ApiResult<bool> fav;
        bool targetFav = !detailIsFavorite_;
        runWithSpinner(detail_.title, targetFav ? "Adding to Favorites..." : "Removing from Favorites...", 0.6f, "", [&]() {
            fav = api_.toggleFavoriteCollection(detail_.id, targetFav);
            if (fav.success) {
                auto refreshedCols = api_.fetchCollections();
                if (refreshedCols.success) collections_ = std::move(refreshedCols.value);
            }
        });
        if (fav.success) {
            detailIsFavorite_ = targetFav;
            showToast(detailIsFavorite_ ? "Added to Favorites" : "Removed from Favorites");
        } else {
            showToast(fav.errorMessage);
        }
    } else if (chosen == 3) {
        if (kind == SystemKind::Nintendo3DS && detail3dsInstalled_) {
            uninstall3dsGame();
        } else if (kind == SystemKind::NintendoDS && detailNdsInstalled_) {
            StorageManager::removeFile(detailNdsPath_);
            storage_.removeCachedRom(detail_.id);
            detailNdsInstalled_ = false;
            detailNdsPath_.clear();
            refreshLocalLibrary();
            showToast("Removed DS ROM (save preserved)");
        } else if (kind == SystemKind::NativeRetro) {
            if (detailRetroCached_) {
                storage_.removeCachedRom(detail_.id);
                detailRetroCached_ = false;
                refreshLocalLibrary();
                showToast("Removed downloaded ROM (saves preserved)");
            } else {
                downloadRetroGame();
            }
        } else {
            boxRotY_ = 0.35f;
            boxRotX_ = 0.08f;
            boxAutoSpin_ = true;
            showToast("Reset 3D Box View");
        }
    }
}

void RommApp3DS::handleEmulatingInput(
    u32 kDown,
    u32 kHeld,
    float tx,
    float ty,
    bool tap,
    const circlePosition& /*cpad*/
) {
    // Pause shortcut: ZL, ZR, or L+R+START, or tapping Bottom Screen Pause!
    bool pauseChord = ((kHeld & KEY_L) && (kHeld & KEY_R) && (kDown & KEY_START)) ||
                      (kDown & KEY_ZL) || (kDown & KEY_ZR);

    if (!emuPaused_) {
        if (pauseChord) {
            emuPaused_ = true;
            emuPauseSel_ = 0;
            emu_.setAudioPaused(true);
            Platform3DS::setBottomBacklight(true);
            return;
        }
        if (tap) {
            // Wake dimmed screen on first tap (checking actual dim state without clobbering user setting!)
            if (Platform3DS::isBottomDimmed()) {
                Platform3DS::setBottomBacklight(true);
                return;
            }
            const TouchRect rPause = {16,  86, 288, 42};
            const TouchRect rQSave = {16, 138, 138, 36};
            const TouchRect rQLoad = {166,138, 138, 36};
            const TouchRect rFF    = {16, 184, 138, 36};
            const TouchRect rDim   = {166,184, 138, 36};

            if (rPause.contains(tx, ty)) {
                emuPaused_ = true;
                emuPauseSel_ = 0;
                emu_.setAudioPaused(true);
            } else if (rQSave.contains(tx, ty)) {
                if (emu_.saveStateToFile(storage_.statePath(emu_.config().romId, emuStateSlot_))) {
                    showToast("Saved State Slot " + std::to_string(emuStateSlot_));
                }
            } else if (rQLoad.contains(tx, ty)) {
                if (emu_.loadStateFromFile(storage_.statePath(emu_.config().romId, emuStateSlot_))) {
                    showToast("Loaded State Slot " + std::to_string(emuStateSlot_));
                } else {
                    showToast("Empty State Slot " + std::to_string(emuStateSlot_));
                }
            } else if (rFF.contains(tx, ty)) {
                emuFastForward_ = !emuFastForward_;
            } else if (rDim.contains(tx, ty)) {
                Platform3DS::setBottomBacklight(false);
            }
        }
        return;
    }

    auto resumeEmulation = [&]() {
        emuPaused_ = false;
        emu_.setAudioPaused(false);
        if (settings_.video.dimBottomScreen) {
            Platform3DS::setBottomBacklight(false);
        }
    };

    // Bottom-Screen In-Game Pause Menu (while game remains cleanly paused on Top Screen!)
    if (kDown & KEY_B || pauseChord) {
        resumeEmulation();
        return;
    }

    constexpr int kPauseItems = 8;
    if (kDown & KEY_DUP)   emuPauseSel_ = (emuPauseSel_ + kPauseItems - 1) % kPauseItems;
    if (kDown & KEY_DDOWN) emuPauseSel_ = (emuPauseSel_ + 1) % kPauseItems;
    if (emuPauseSel_ == 1 || emuPauseSel_ == 2) {
        if (kDown & KEY_DLEFT)  emuStateSlot_ = (emuStateSlot_ + 3) % 4;
        if (kDown & KEY_DRIGHT) emuStateSlot_ = (emuStateSlot_ + 1) % 4;
    }

    int chosen = -1;
    if (tap && ty >= 30.0f && ty < 230.0f) {
        int row = static_cast<int>((ty - 30.0f) / 25.0f);
        if (row >= 0 && row < kPauseItems) {
            emuPauseSel_ = row;
            chosen = row;
        }
    } else if (kDown & KEY_A) {
        chosen = emuPauseSel_;
    }

    switch (chosen) {
        case 0: resumeEmulation(); break;
        case 1:
            if (emu_.saveStateToFile(storage_.statePath(emu_.config().romId, emuStateSlot_))) {
                showToast("Saved State Slot " + std::to_string(emuStateSlot_));
            }
            break;
        case 2:
            if (emu_.loadStateFromFile(storage_.statePath(emu_.config().romId, emuStateSlot_))) {
                showToast("Loaded State Slot " + std::to_string(emuStateSlot_));
                resumeEmulation();
            } else {
                showToast("Slot " + std::to_string(emuStateSlot_) + " is empty");
            }
            break;
        case 3:
            syncActiveEmuSaveNow();
            break;
        case 4:
            videoOptSel_ = 0;
            modal_ = ActiveModal::VideoOptions;
            break;
        case 5:
            controlsRemapSel_ = 0;
            modal_ = ActiveModal::ControlsRemap;
            break;
        case 6:
            emu_.resetGame();
            resumeEmulation();
            showToast("Game Reset");
            break;
        case 7:
            finishEmulationAndExit(true);
            break;
        default: break;
    }

    // X inside pause menu offers quick "Exit Without Cloud Sync"
    if (kDown & KEY_X) {
        finishEmulationAndExit(false);
    }
}

void RommApp3DS::handleStreamingInput(
    u32 kDown,
    u32 kHeld,
    float tx,
    float ty,
    bool tap,
    bool touchHeld,
    const circlePosition& /*cpad*/,
    const circlePosition& /*cstick*/
) {
    // Pause shortcut: L+R+START or tapping Bottom Screen Pause (keeps ZL/ZR free for LT/RT triggers!)
    bool pauseChord = ((kHeld & KEY_L) && (kHeld & KEY_R) && (kDown & KEY_START));

    auto enterStreamPause = [&]() {
        streamPaused_ = true;
        streamPauseSel_ = 0;
        streamTouchL3_ = false;
        streamTouchR3_ = false;
        streamLockL3_ = false;
        streamLockR3_ = false;
        streamTouchZL_ = false;
        streamTouchZR_ = false;
        streamLockZL_ = false;
        streamLockZR_ = false;
        streamTouchRStick_ = false;
        streamTouchRStickX_ = 0;
        streamTouchRStickY_ = 0;
        streamBottomDirty_ = true;
        stream_.releaseAllInputs();
        Platform3DS::setBottomBacklight(true);
    };

    if (!streamPaused_) {
        if (pauseChord) {
            enterStreamPause();
            return;
        }
        if (Platform3DS::isBottomDimmed()) {
            if (streamTouchL3_ || streamTouchR3_ || streamTouchZL_ || streamTouchZR_ || streamTouchRStick_) {
                streamTouchL3_ = false;
                streamTouchR3_ = false;
                streamTouchZL_ = false;
                streamTouchZR_ = false;
                streamTouchRStick_ = false;
                streamTouchRStickX_ = 0;
                streamTouchRStickY_ = 0;
            }
            if (tap) {
                Platform3DS::setBottomBacklight(true);
                streamWaitForTouchRelease_ = true;
                streamBottomDirty_ = true;
            }
            return;
        }
        if (streamWaitForTouchRelease_) {
            if (!touchHeld) {
                streamWaitForTouchRelease_ = false;
            } else {
                return;
            }
        }
        if (tap) {
            if (stream_deck::kPause.contains(tx, ty)) {
                enterStreamPause();
                return;
            } else if (stream_deck::kDim.contains(tx, ty)) {
                streamTouchL3_ = false;
                streamTouchR3_ = false;
                streamTouchZL_ = false;
                streamTouchZR_ = false;
                streamTouchRStick_ = false;
                streamTouchRStickX_ = 0;
                streamTouchRStickY_ = 0;
                streamBottomDirty_ = true;
                Platform3DS::setBottomBacklight(false);
                return;
            }
        }

        if (!telemetry_.isNew3ds) {
            // Old 3DS / Old 2DS companion deck: ZL/ZR triggers + L3/R3 + stylus Right Stick + lock latches
            if (tap) {
                if (stream_deck::kO3dsLockZL.contains(tx, ty)) {
                    streamLockZL_ = !streamLockZL_;
                    streamBottomDirty_ = true;
                    return;
                } else if (stream_deck::kO3dsLockL3.contains(tx, ty)) {
                    streamLockL3_ = !streamLockL3_;
                    streamBottomDirty_ = true;
                    return;
                } else if (stream_deck::kO3dsLockR3.contains(tx, ty)) {
                    streamLockR3_ = !streamLockR3_;
                    streamBottomDirty_ = true;
                    return;
                } else if (stream_deck::kO3dsLockZR.contains(tx, ty)) {
                    streamLockZR_ = !streamLockZR_;
                    streamBottomDirty_ = true;
                    return;
                } else if ((streamLockZL_ || streamLockZR_ || streamLockL3_ || streamLockR3_) &&
                           stream_deck::kO3dsUnlock.contains(tx, ty)) {
                    streamLockZL_ = false;
                    streamLockZR_ = false;
                    streamLockL3_ = false;
                    streamLockR3_ = false;
                    streamBottomDirty_ = true;
                    return;
                }
            }

            bool nextZL = false, nextZR = false, nextL3 = false, nextR3 = false;
            bool nextRStick = false;
            s16 nextRX = 0, nextRY = 0;
            if (touchHeld) {
                if (stream_deck::kO3dsZL.contains(tx, ty)) {
                    nextZL = true;
                } else if (stream_deck::kO3dsZR.contains(tx, ty)) {
                    nextZR = true;
                } else if (stream_deck::kO3dsL3.contains(tx, ty)) {
                    nextL3 = true;
                } else if (stream_deck::kO3dsR3.contains(tx, ty)) {
                    nextR3 = true;
                } else if (stream_deck::kO3dsRStick.contains(tx, ty)) {
                    nextRStick = true;
                    const float cx = stream_deck::kO3dsRStick.x + stream_deck::kO3dsRStick.w * 0.5f;
                    const float cy = stream_deck::kO3dsRStick.y + stream_deck::kO3dsRStick.h * 0.5f;
                    const float radius = 52.0f;
                    float dx = (tx - cx) / radius;
                    float dy = (cy - ty) / radius; // +up matches C-Stick convention
                    float mag = std::sqrt(dx * dx + dy * dy);
                    if (mag > 1.0f) {
                        dx /= mag;
                        dy /= mag;
                    }
                    nextRX = static_cast<s16>(std::clamp(dx * 140.0f, -140.0f, 140.0f));
                    nextRY = static_cast<s16>(std::clamp(dy * 140.0f, -140.0f, 140.0f));
                }
            }
            bool stickMoved = (nextRStick != streamTouchRStick_) ||
                              (std::abs(nextRX - streamTouchRStickX_) >= 6) ||
                              (std::abs(nextRY - streamTouchRStickY_) >= 6);
            if (nextZL != streamTouchZL_ || nextZR != streamTouchZR_ ||
                nextL3 != streamTouchL3_ || nextR3 != streamTouchR3_ || stickMoved) {
                streamTouchZL_ = nextZL;
                streamTouchZR_ = nextZR;
                streamTouchL3_ = nextL3;
                streamTouchR3_ = nextR3;
                streamTouchRStick_ = nextRStick;
                streamTouchRStickX_ = nextRX;
                streamTouchRStickY_ = nextRY;
                streamBottomDirty_ = true;
            }
            return;
        }

        if (tap) {
            if (stream_deck::kLockL3.contains(tx, ty)) {
                streamLockL3_ = !streamLockL3_;
                streamBottomDirty_ = true;
                return;
            } else if (stream_deck::kLockR3.contains(tx, ty)) {
                streamLockR3_ = !streamLockR3_;
                streamBottomDirty_ = true;
                return;
            } else if ((streamLockL3_ || streamLockR3_) && stream_deck::kUnlock.contains(tx, ty)) {
                streamLockL3_ = false;
                streamLockR3_ = false;
                streamBottomDirty_ = true;
                return;
            }
        }

        bool nextL3 = false;
        bool nextR3 = false;
        if (touchHeld) {
            if (stream_deck::kL3.contains(tx, ty)) {
                nextL3 = true;
            } else if (stream_deck::kL3R3.contains(tx, ty)) {
                nextL3 = true;
                nextR3 = true;
            } else if (stream_deck::kR3.contains(tx, ty)) {
                nextR3 = true;
            }
        }
        if (nextL3 != streamTouchL3_ || nextR3 != streamTouchR3_) {
            streamTouchL3_ = nextL3;
            streamTouchR3_ = nextR3;
            streamBottomDirty_ = true;
        }
        return;
    }

    auto resumeStreamCleanly = [&]() {
        streamPaused_ = false;
        streamWaitForNeutralInput_ = true; // Never leak the A/B button press used to resume into the game!
        streamWaitForTouchRelease_ = true; // Never leak the touch used to tap Resume onto L3/R3 pads!
        streamBottomDirty_ = true;
    };

    if ((kDown & KEY_B) || pauseChord) {
        resumeStreamCleanly();
        return;
    }

    constexpr int kItems = 9;
    if (streamPauseSel_ >= kItems) streamPauseSel_ = 0;
    if (kDown & KEY_DUP)   streamPauseSel_ = (streamPauseSel_ + kItems - 1) % kItems;
    if (kDown & KEY_DDOWN) streamPauseSel_ = (streamPauseSel_ + 1) % kItems;

    const bool n3ds = telemetry_.isNew3ds;
    const int brCount = stream_presets::bitrateCount(n3ds);
    auto applyCurrentQuality = [&]() {
        stream_.updateQuality(
            stream_presets::resW(n3ds, streamResIdx_),
            stream_presets::resH(n3ds, streamResIdx_),
            stream_presets::bitrateKbps(n3ds, streamBitrateIdx_),
            streamTargetFps_
        );
    };

    // Allow D-Pad Left/Right AND L/R shoulder buttons to step settings backwards & forwards!
    int stepDir = 0;
    if ((kDown & KEY_DLEFT) || (kDown & KEY_L))  stepDir = -1;
    if ((kDown & KEY_DRIGHT) || (kDown & KEY_R)) stepDir = +1;

    int maxSlots = std::max(1, stream_.params().maxSlots);
    if (stepDir != 0) {
        if (streamPauseSel_ == 1 || streamPauseSel_ == 2) {
            streamStateSlot_ = ((streamStateSlot_ - 1 + stepDir + maxSlots) % maxSlots) + 1;
            return;
        } else if (streamPauseSel_ == 3) {
            streamBitrateIdx_ = (streamBitrateIdx_ + stepDir + brCount) % brCount;
            applyCurrentQuality();
            showToast(std::string("Bitrate: ") + stream_presets::bitrateLabel(n3ds, streamBitrateIdx_));
            return;
        } else if (streamPauseSel_ == 4) {
            streamResIdx_ = (streamResIdx_ + stepDir + 4) % 4;
            applyCurrentQuality();
            showToast("Res: " + std::to_string(stream_presets::resW(n3ds, streamResIdx_)) +
                      "x" + std::to_string(stream_presets::resH(n3ds, streamResIdx_)));
            return;
        } else if (streamPauseSel_ == 5) {
            if (!n3ds) {
                streamTargetFps_ = 30;
                showToast("Old 3DS/2DS is capped at 30 FPS");
                return;
            }
            streamTargetFps_ = (streamTargetFps_ == 60) ? 30 : 60;
            applyCurrentQuality();
            showToast(streamTargetFps_ == 30 ? "Target: 30 FPS (2x sharper/frame)" : "Target: 60 FPS");
            return;
        }
    }

    int chosen = -1;
    if (tap && ty >= 26.0f && ty < 26.0f + kItems * 23.0f) {
        int r = static_cast<int>((ty - 26.0f) / 23.0f);
        if (r >= 0 && r < kItems) { streamPauseSel_ = r; chosen = r; }
    } else if (kDown & KEY_A) {
        chosen = streamPauseSel_;
    }

    switch (chosen) {
        case 0: resumeStreamCleanly(); break;
        case 1:
            if (stream_.params().supportsLiveStates) {
                auto r = api_.streamSaveState(stream_.params().platform, streamStateSlot_, stream_.params().container, stream_.params().claimedAt);
                showToast(r.success ? ("Saved Stream State #" + std::to_string(streamStateSlot_)) : r.errorMessage);
            } else {
                showToast("Live states not supported by " + stream_.params().emulatorLabel);
            }
            break;
        case 2:
            if (stream_.params().supportsLiveStates) {
                auto r = api_.streamLoadState(stream_.params().platform, streamStateSlot_, stream_.params().container, stream_.params().claimedAt);
                showToast(r.success ? ("Loaded Stream State #" + std::to_string(streamStateSlot_)) : r.errorMessage);
                if (r.success) resumeStreamCleanly();
            } else {
                showToast("Live states not supported by " + stream_.params().emulatorLabel);
            }
            break;
        case 3:
            streamBitrateIdx_ = (streamBitrateIdx_ + 1) % brCount;
            applyCurrentQuality();
            showToast(std::string("Bitrate: ") + stream_presets::bitrateLabel(n3ds, streamBitrateIdx_));
            break;
        case 4:
            streamResIdx_ = (streamResIdx_ + 1) % 4;
            applyCurrentQuality();
            showToast("Res: " + std::to_string(stream_presets::resW(n3ds, streamResIdx_)) +
                      "x" + std::to_string(stream_presets::resH(n3ds, streamResIdx_)));
            break;
        case 5:
            if (!n3ds) {
                streamTargetFps_ = 30;
                showToast("Old 3DS/2DS is capped at 30 FPS");
                break;
            }
            streamTargetFps_ = (streamTargetFps_ == 60) ? 30 : 60;
            applyCurrentQuality();
            showToast(streamTargetFps_ == 30 ? "Target: 30 FPS (2x sharper/frame)" : "Target: 60 FPS");
            break;
        case 6:
            streamRemapSel_ = 0;
            streamRemapScroll_ = 0;
            modal_ = ActiveModal::StreamControlsRemap;
            break;
        case 7:
            finishStreamingAndExit(true);
            break;
        case 8:
            finishStreamingAndExit(false);
            break;
        default: break;
    }

    if (kDown & KEY_X) {
        finishStreamingAndExit(false);
    }
}

void RommApp3DS::handleModalInput(u32 kDown, float tx, float ty, bool tap) {
    if (kDown & KEY_B) {
        if (modal_ == ActiveModal::SaveConflict) {
            pendingConflictLaunch3ds_ = false;
            pendingConflictLaunchNds_ = false;
        }
        modal_ = ActiveModal::None;
        return;
    }

    switch (modal_) {
        case ActiveModal::SavePicker: {
            constexpr int kVisibleSaves = 7;
            int totalRows = 2 + static_cast<int>(detailServerSaves_.size());
            if (kDown & KEY_DUP && savePickerSel_ > 0) --savePickerSel_;
            if (kDown & KEY_DDOWN && savePickerSel_ + 1 < totalRows) ++savePickerSel_;
            if (savePickerSel_ < savePickerScroll_) savePickerScroll_ = savePickerSel_;
            if (savePickerSel_ >= savePickerScroll_ + kVisibleSaves) savePickerScroll_ = savePickerSel_ - kVisibleSaves + 1;
            int chosen = -1;
            if (tap && ty >= 34.0f && ty < 34.0f + kVisibleSaves * 28.0f) {
                int r = savePickerScroll_ + static_cast<int>((ty - 34.0f) / 28.0f);
                if (r >= 0 && r < totalRows) { savePickerSel_ = r; chosen = r; }
            } else if (kDown & KEY_A) {
                chosen = savePickerSel_;
            }
            if (chosen == 0) {
                modal_ = ActiveModal::None;
                launchRetroGame(kDefaultSaveSlot, false, 0);
            } else if (chosen == 1) {
                modal_ = ActiveModal::None;
                launchRetroGame(kDefaultSaveSlot, true, 0);
            } else if (chosen >= 2 && chosen < totalRows) {
                const auto& sv = detailServerSaves_[chosen - 2];
                modal_ = ActiveModal::None;
                launchRetroGame(
                    sv.slot.empty() ? kDefaultSaveSlot : sv.slot,
                    false,
                    sv.saveId,
                    sv.updatedAtIso,
                    sv.fileName
                );
            }
            break;
        }
        case ActiveModal::SaveConflict: {
            const TouchRect rLocal  = {12, 146, 144, 46};
            const TouchRect rServer = {164, 146, 144, 46};
            if ((tap && rLocal.contains(tx, ty)) || (kDown & KEY_A)) {
                handleConflictResolution(ConflictChoice::KeepLocal);
            } else if ((tap && rServer.contains(tx, ty)) || (kDown & KEY_X)) {
                handleConflictResolution(ConflictChoice::KeepServer);
            }
            break;
        }
        case ActiveModal::BiosManager: {
            if (kDown & KEY_Y) {
                autoDownloadAvailableBios();
                break;
            }
            int count = static_cast<int>(biosRows_.size());
            if (kDown & KEY_DUP && biosSel_ > 0) --biosSel_;
            if (kDown & KEY_DDOWN && biosSel_ + 1 < count) ++biosSel_;
            int chosen = -1;
            if (tap && ty >= 32.0f && ty < 224.0f) {
                int r = static_cast<int>((ty - 32.0f) / 22.0f);
                if (r >= 0 && r < count) { biosSel_ = r; chosen = r; }
            } else if (kDown & KEY_A) {
                chosen = biosSel_;
            }
            if (chosen >= 0 && chosen < count) {
                auto& row = biosRows_[chosen];
                if (row.firmwareId > 0) {
                    drawProgressOverlayFrame("BIOS Manager", "Downloading " + row.fileName + "...", 0.5f, "");
                    auto resp = api_.downloadFirmware(row.firmwareId, row.fileName, storage_.biosFilePath(row.fileName));
                    if (resp.ok()) {
                        row.installed = true;
                        showToast("Installed " + row.fileName);
                    } else {
                        showToast("Download failed: " + resp.errorMessage);
                    }
                } else {
                    showToast("Not found on RomM — copy to sdmc:/3ds/rommulus/bios/", 240);
                }
            }
            break;
        }
        case ActiveModal::VideoOptions: {
            constexpr int kRows = 5;
            if (kDown & KEY_DUP) videoOptSel_ = (videoOptSel_ + kRows - 1) % kRows;
            if (kDown & KEY_DDOWN) videoOptSel_ = (videoOptSel_ + 1) % kRows;
            int chosen = -1;
            if (tap && ty >= 34.0f && ty < 200.0f) {
                int r = static_cast<int>((ty - 34.0f) / 30.0f);
                if (r >= 0 && r < kRows) { videoOptSel_ = r; chosen = r; }
            } else if (kDown & KEY_A) {
                chosen = videoOptSel_;
            }
            if (chosen == 0) settings_.video.sharpFilter = !settings_.video.sharpFilter;
            else if (chosen == 1) settings_.video.integerScaling = !settings_.video.integerScaling;
            else if (chosen == 2) settings_.video.scanlinesEnabled = !settings_.video.scanlinesEnabled;
            else if (chosen == 3) settings_.video.stretchFull = !settings_.video.stretchFull;
            else if (chosen == 4) {
                settings_.video.dimBottomScreen = !settings_.video.dimBottomScreen;
            }
            if (chosen >= 0) storage_.saveSettings(settings_);
            break;
        }
        case ActiveModal::ControlsRemap: {
            // Row 0: Quick preset cycle | Rows 1..10: Per-button 3DS -> Console mapping
            constexpr int kRows = 11;
            constexpr int kVisible = 8;
            if (kDown & KEY_DUP)   controlsRemapSel_ = (controlsRemapSel_ + kRows - 1) % kRows;
            if (kDown & KEY_DDOWN) controlsRemapSel_ = (controlsRemapSel_ + 1) % kRows;
            if (controlsRemapSel_ < controlsRemapScroll_) controlsRemapScroll_ = controlsRemapSel_;
            if (controlsRemapSel_ >= controlsRemapScroll_ + kVisible) controlsRemapScroll_ = controlsRemapSel_ - kVisible + 1;

            std::string sys = CoreManifest::canonicalSystemSlug(emu_.config().platformSlug);
            auto it = settings_.controllerMappings.find(sys);
            ControllerMapping m = (it != settings_.controllerMappings.end())
                ? it->second
                : CoreManifest::defaultMappingForSystem(sys);

            if (kDown & KEY_Y) {
                m = CoreManifest::defaultMappingForSystem(sys);
                settings_.controllerMappings[sys] = m;
                emu_.setControllerMapping(m);
                storage_.saveSettings(settings_);
                showToast("Reset controls to default");
                break;
            }

            int dir = 0;
            if ((kDown & KEY_DLEFT) || (kDown & KEY_L)) dir = -1;
            else if ((kDown & KEY_DRIGHT) || (kDown & KEY_R) || (kDown & KEY_A)) dir = +1;
            if (tap && ty >= 34.0f && ty < 34.0f + kVisible * 23.0f) {
                int r = controlsRemapScroll_ + static_cast<int>((ty - 34.0f) / 23.0f);
                if (r >= 0 && r < kRows) {
                    if (r == controlsRemapSel_) dir = (tx < 160.0f) ? -1 : +1;
                    else controlsRemapSel_ = r;
                }
            }

            if (dir != 0) {
                if (controlsRemapSel_ == 0) {
                    static int presetIdx = 0;
                    presetIdx = (presetIdx + dir + 3) % 3;
                    m = CoreManifest::defaultMappingForSystem(sys);
                    if (presetIdx == 1) {
                        std::swap(m.mapA, m.mapB);
                        showToast("Preset: Swapped A / B");
                    } else if (presetIdx == 2) {
                        m.mapY = RETRO_DEVICE_ID_JOYPAD_B;
                        m.mapB = RETRO_DEVICE_ID_JOYPAD_A;
                        m.mapA = RETRO_DEVICE_ID_JOYPAD_A;
                        m.mapX = RETRO_DEVICE_ID_JOYPAD_B;
                        showToast("Preset: Thumb Roll (Y=B, B=A)");
                    } else {
                        showToast("Preset: Default Nintendo");
                    }
                } else {
                    static const int kRetroTargets[] = {
                        RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B,
                        RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y,
                        RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
                        RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
                        RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_START, -1
                    };
                    constexpr int kNumT = static_cast<int>(sizeof(kRetroTargets) / sizeof(kRetroTargets[0]));
                    int* fields[10] = {
                        &m.mapA, &m.mapB, &m.mapX, &m.mapY, &m.mapL,
                        &m.mapR, &m.mapZL, &m.mapZR, &m.mapSelect, &m.mapStart
                    };
                    int* field = fields[controlsRemapSel_ - 1];
                    int curIdx = 0;
                    for (int i = 0; i < kNumT; ++i) {
                        if (kRetroTargets[i] == *field) { curIdx = i; break; }
                    }
                    *field = kRetroTargets[(curIdx + dir + kNumT) % kNumT];
                }
                settings_.controllerMappings[sys] = m;
                emu_.setControllerMapping(m);
                storage_.saveSettings(settings_);
            }
            break;
        }
        case ActiveModal::StreamControlsRemap: {
            // Row 0: Preset cycle (Xbox / Nintendo / GameCube) | Rows 1..10: Per-button 3DS -> Gamepad remap
            constexpr int kRows = 11;
            constexpr int kVisible = 8;
            if (kDown & KEY_DUP)   streamRemapSel_ = (streamRemapSel_ + kRows - 1) % kRows;
            if (kDown & KEY_DDOWN) streamRemapSel_ = (streamRemapSel_ + 1) % kRows;
            if (streamRemapSel_ < streamRemapScroll_) streamRemapScroll_ = streamRemapSel_;
            if (streamRemapSel_ >= streamRemapScroll_ + kVisible) streamRemapScroll_ = streamRemapSel_ - kVisible + 1;

            std::string key = CoreManifest::canonicalSystemSlug(stream_.params().platform);
            if (key.empty()) key = stream_.params().platform;
            StreamButtonMapping sm = activeStreamMapping();

            if (kDown & KEY_Y) {
                sm = StreamButtonMapping::defaultForPlatform(key);
                settings_.streamMappings[key] = sm;
                storage_.saveSettings(settings_);
                showToast("Reset stream controls to default");
                break;
            }

            int dir = 0;
            if ((kDown & KEY_DLEFT) || (kDown & KEY_L)) dir = -1;
            else if ((kDown & KEY_DRIGHT) || (kDown & KEY_R) || (kDown & KEY_A)) dir = +1;
            if (tap && ty >= 34.0f && ty < 34.0f + kVisible * 23.0f) {
                int r = streamRemapScroll_ + static_cast<int>((ty - 34.0f) / 23.0f);
                if (r >= 0 && r < kRows) {
                    if (r == streamRemapSel_) dir = (tx < 160.0f) ? -1 : +1;
                    else streamRemapSel_ = r;
                }
            }

            if (dir != 0) {
                if (streamRemapSel_ == 0) {
                    static int sPreset = 0;
                    sPreset = (sPreset + dir + 3) % 3;
                    if (sPreset == 0) {
                        sm = StreamButtonMapping::presetXbox();
                        showToast("Preset: Standard (Xbox)");
                    } else if (sPreset == 1) {
                        sm = StreamButtonMapping::presetNintendoSwap();
                        showToast("Preset: Nintendo Swap (A=South)");
                    } else {
                        sm = StreamButtonMapping::presetGameCube();
                        showToast("Preset: GameCube Layout");
                    }
                } else {
                    static const int kW3cTargets[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -1};
                    constexpr int kNumW = static_cast<int>(sizeof(kW3cTargets) / sizeof(kW3cTargets[0]));
                    int* fields[10] = {
                        &sm.mapA, &sm.mapB, &sm.mapX, &sm.mapY, &sm.mapL,
                        &sm.mapR, &sm.mapZL, &sm.mapZR, &sm.mapSelect, &sm.mapStart
                    };
                    int* field = fields[streamRemapSel_ - 1];
                    int curIdx = 0;
                    for (int i = 0; i < kNumW; ++i) {
                        if (kW3cTargets[i] == *field) { curIdx = i; break; }
                    }
                    *field = kW3cTargets[(curIdx + dir + kNumW) % kNumW];
                }
                settings_.streamMappings[key] = sm;
                storage_.saveSettings(settings_);
            }
            break;
        }
        default:
            break;
    }
}

} // namespace romm3ds
