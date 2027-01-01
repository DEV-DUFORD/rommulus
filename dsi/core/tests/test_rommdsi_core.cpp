#include "rommdsi/archive_extract.hpp"
#include "rommdsi/crypto_utils.hpp"
#include "rommdsi/emulator_registry.hpp"
#include "rommdsi/http_client.hpp"
#include "rommdsi/qr_code.hpp"
#include "rommdsi/rom_match.hpp"
#include "rommdsi/romm_api.hpp"
#include "rommdsi/romm_json.hpp"
#include "rommdsi/romm_theme.hpp"
#include "rommdsi/romm_url.hpp"
#include "rommdsi/save_sync.hpp"
#include "rommdsi/storage.hpp"
#include "rommdsi/stream.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>
#include <zlib.h>

using namespace rommdsi;

static int gFailures = 0;

#define EXPECT_TRUE(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        ++gFailures; \
    } \
} while (0)

#define EXPECT_EQ(a, b) do { \
    if (!((a) == (b))) { \
        std::fprintf(stderr, "FAIL %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); \
        ++gFailures; \
    } \
} while (0)

class MockHttpClient : public IHttpClient {
public:
    std::vector<HttpRequest> requests;
    std::vector<std::string> uploadedUrls;
    std::vector<std::vector<uint8_t>> uploadedPayloads;
    std::function<HttpResponse(const HttpRequest&)> handler;
    std::function<HttpResponse(const std::string&, const std::vector<MultipartPart>&)> uploadHandler;

    void setBearerToken(const std::string& t) override { bearer_ = t; }
    void setSessionCookie(const std::string& c) override { cookie_ = c; }
    void setAuthOrigin(const std::string& o) override { origin_ = o; }
    void setAllowInsecureTls(bool) override {}
    void setCaBundlePath(const std::string&) override {}
    std::string sessionCookie() const override { return cookie_; }

    HttpResponse execute(const HttpRequest& req) override {
        requests.push_back(req);
        if (handler) return handler(req);
        HttpResponse r;
        r.statusCode = 404;
        return r;
    }

    HttpResponse uploadMultipart(
        const std::string& url,
        const std::map<std::string, std::string>&,
        const std::vector<MultipartPart>& parts,
        int
    ) override {
        uploadedUrls.push_back(url);
        if (!parts.empty()) uploadedPayloads.push_back(parts[0].data);
        if (uploadHandler) return uploadHandler(url, parts);
        HttpResponse r;
        r.statusCode = 200;
        r.body = R"({"id":99,"rom_id":42,"file_name":"game.sav","slot":"autosave","emulator":"gameyob","content_hash":"abc","updated_at":"2026-12-24T20:00:00Z","file_size_bytes":8})";
        return r;
    }

    HttpResponse downloadToFile(const std::string&, const std::string&, const TransferProgressFn&, int64_t, int64_t, bool) override {
        HttpResponse r;
        r.statusCode = 200;
        return r;
    }

    HttpResponse downloadStream(const std::string&, const StreamChunkFn&, const TransferProgressFn&, int64_t, int64_t, bool) override {
        HttpResponse r;
        r.statusCode = 200;
        return r;
    }

    std::string bearer_;
    std::string cookie_;
    std::string origin_;
};

// Minimal valid ZIP builder (supports method 0=STORE and 8=DEFLATE) for testing streaming extractor
static std::vector<uint8_t> makeTestZip(const std::string& entryName, const std::vector<uint8_t>& content, bool deflate) {
    std::vector<uint8_t> payload = content;
    uint16_t method = 0;
    if (deflate) {
        method = 8;
        z_stream zs{};
        deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        payload.resize(deflateBound(&zs, static_cast<uLong>(content.size())));
        zs.next_in = const_cast<Bytef*>(content.data());
        zs.avail_in = static_cast<uInt>(content.size());
        zs.next_out = payload.data();
        zs.avail_out = static_cast<uInt>(payload.size());
        ::deflate(&zs, Z_FINISH);
        payload.resize(zs.total_out);
        deflateEnd(&zs);
    }

    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, content.data(), static_cast<uInt>(content.size()));

    std::vector<uint8_t> out;
    auto push16 = [&](uint16_t v) { out.push_back(v & 0xFF); out.push_back((v >> 8) & 0xFF); };
    auto push32 = [&](uint32_t v) {
        out.push_back(v & 0xFF); out.push_back((v >> 8) & 0xFF);
        out.push_back((v >> 16) & 0xFF); out.push_back((v >> 24) & 0xFF);
    };

    // Local File Header
    uint32_t localOff = 0;
    push32(0x04034B50u); push16(20); push16(0); push16(method); push16(0); push16(0);
    push32(static_cast<uint32_t>(crc));
    push32(static_cast<uint32_t>(payload.size()));
    push32(static_cast<uint32_t>(content.size()));
    push16(static_cast<uint16_t>(entryName.size())); push16(0);
    out.insert(out.end(), entryName.begin(), entryName.end());
    out.insert(out.end(), payload.begin(), payload.end());

    // Central Directory Header
    uint32_t cdOff = static_cast<uint32_t>(out.size());
    push32(0x02014B50u); push16(20); push16(20); push16(0); push16(method); push16(0); push16(0);
    push32(static_cast<uint32_t>(crc));
    push32(static_cast<uint32_t>(payload.size()));
    push32(static_cast<uint32_t>(content.size()));
    push16(static_cast<uint16_t>(entryName.size())); push16(0); push16(0);
    push16(0); push16(0); push32(0); push32(localOff);
    out.insert(out.end(), entryName.begin(), entryName.end());
    uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdOff;

    // End of Central Directory
    push32(0x06054B50u); push16(0); push16(0); push16(1); push16(1);
    push32(cdSize); push32(cdOff); push16(0);
    return out;
}

static void testUrlsAndCrypto() {
    auto n1 = normalizeServerAddress("romm.example.com/");
    EXPECT_TRUE(n1.valid);
    EXPECT_EQ(n1.origin, std::string("https://romm.example.com"));

    auto n2 = normalizeServerAddress("http://192.168.1.50:8080/romm/");
    EXPECT_TRUE(n2.valid);
    EXPECT_EQ(n2.origin, std::string("http://192.168.1.50:8080/romm"));

    auto n3 = normalizeServerAddress("http://192.168.1.50:notaport");
    EXPECT_TRUE(!n3.valid);

    // Redirect location resolution (default ports must NOT append :0; subpath origins must NOT double; //host preserved)
    EXPECT_EQ(
        resolveRedirectLocation("https://romm.example.com/api/roms/1/content/game.nds", "/assets/game.nds"),
        std::string("https://romm.example.com/assets/game.nds")
    );
    EXPECT_EQ(
        resolveRedirectLocation("http://192.168.1.50:8080/romm/api/login", "/romm/api/v2/login"),
        std::string("http://192.168.1.50:8080/romm/api/v2/login")
    );
    EXPECT_EQ(
        resolveRedirectLocation("https://romm.example.com/api/roms/1", "//cdn.example.com/game.nds"),
        std::string("https://cdn.example.com/game.nds")
    );
    EXPECT_EQ(
        resolveRedirectLocation("https://romm.example.com/api/roms/1/file.nds", "other.nds"),
        std::string("https://romm.example.com/api/roms/1/other.nds")
    );
    EXPECT_EQ(
        resolveRedirectLocation("https://romm.example.com/api/roms/1", "HTTPS://cdn.example.com/x.nds"),
        std::string("https://cdn.example.com/x.nds")
    );
    EXPECT_EQ(
        resolveRedirectLocation("https://romm.example.com/api/roms/1", "file:///etc/passwd"),
        std::string("")
    );

    EXPECT_EQ(Md5Hasher::hashHex("hello"), std::string("5d41402abc4b2a76b9719d911017c592"));
    EXPECT_EQ(base64Encode("alice:secret"), std::string("YWxpY2U6c2VjcmV0"));

    QrMatrix qr = generateQrCode("https://romm.example.com/pair?code=ABCD-1234");
    EXPECT_TRUE(qr.size >= 21);
    EXPECT_TRUE(qr.at(0, 0)); // Finder pattern top-left
}

static void testThemesAndRgb15() {
    auto pal = paletteForTheme(RommTheme::RomMulus);
    EXPECT_TRUE(!pal.isLight);
    // Pure white -> 0xFFFF in ABGR1555
    EXPECT_EQ(ColorRGBA(255, 255, 255).toRGB15(), static_cast<uint16_t>(0xFFFF));
    // Pure red -> bit 15 | 0x001F = 0x801F
    EXPECT_EQ(ColorRGBA(255, 0, 0).toRGB15(), static_cast<uint16_t>(0x801F));
    EXPECT_EQ(themeFromStorage(themeStorageKey(RommTheme::Olive)), RommTheme::Olive);
}

static void testEmulatorRegistryAndLaunchPlanning() {
    EXPECT_EQ(EmulatorRegistry::canonicalSystemSlug("nintendo-ds"), std::string("nds"));
    EXPECT_EQ(EmulatorRegistry::canonicalSystemSlug("game-boy-advance"), std::string("gba"));
    EXPECT_EQ(EmulatorRegistry::canonicalSystemSlug("sega-mega-drive"), std::string("genesis"));
    EXPECT_EQ(EmulatorRegistry::systemKindForSlug("nds"), SystemKind::NintendoDS);
    EXPECT_EQ(EmulatorRegistry::systemKindForSlug("gba"), SystemKind::ThirdPartyEmulator);
    EXPECT_EQ(EmulatorRegistry::systemKindForSlug("gb"), SystemKind::ThirdPartyEmulator);
    EXPECT_EQ(EmulatorRegistry::systemKindForSlug("snes"), SystemKind::ThirdPartyEmulator);
    EXPECT_EQ(EmulatorRegistry::systemKindForSlug("ps2"), SystemKind::Unsupported);

    // Create a mock SD filesystem in /tmp
    std::string sdRoot = "/tmp/rommdsi_test_sd_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(sdRoot);
    StorageManager::mkdirRecursive(sdRoot + "/_nds/rommulus/emulators");
    StorageManager::mkdirRecursive(sdRoot + "/roms/nds/saves");
    StorageManager::mkdirRecursive(sdRoot + "/roms/gba");
    StorageManager::mkdirRecursive(sdRoot + "/roms/gb");
    StorageManager::mkdirRecursive(sdRoot + "/roms/sms");
    StorageManager::mkdirRecursive(sdRoot + "/data/s8ds");

    // Place fake emulator binaries
    StorageManager::writeFileAtomic(sdRoot + "/_nds/nds-bootstrap-release.nds", "NDSB");
    StorageManager::writeFileAtomic(sdRoot + "/_nds/nds-bootstrap-hb-release.nds", "HB");
    StorageManager::writeFileAtomic(sdRoot + "/_nds/rommulus/emulators/gameyob.nds", "GB");
    StorageManager::writeFileAtomic(sdRoot + "/_nds/rommulus/emulators/GBARunner2_arm7dldi_dsi.nds", "GBA2");
    StorageManager::writeFileAtomic(sdRoot + "/_nds/rommulus/emulators/S8DS.nds", "SMS");

    AppSettings settings;
    settings.selfNdsPath = "sd:/RomMulus.nds";

    // 1. Nintendo DS first-class nds-bootstrap planning
    auto ndsPlan = EmulatorRegistry::planLaunch("nds", sdRoot + "/roms/nds/MarioKart.nds", settings, sdRoot);
    EXPECT_TRUE(ndsPlan.ok);
    EXPECT_EQ(ndsPlan.strategy, LaunchStrategy::NdsBootstrapRetail);
    EXPECT_EQ(ndsPlan.savePath, sdRoot + "/roms/nds/saves/MarioKart.sav");

    auto ini = EmulatorRegistry::buildNdsBootstrapIniEntries("sd:/roms/nds/MarioKart.nds", "sd:/roms/nds/saves/MarioKart.sav", settings);
    bool sawQuit = false, sawSav = false;
    for (const auto& kv : ini) {
        if (kv.first == "QUIT_PATH" && kv.second == "sd:/RomMulus.nds") sawQuit = true;
        if (kv.first == "SAV_PATH" && kv.second == "sd:/roms/nds/saves/MarioKart.sav") sawSav = true;
    }
    EXPECT_TRUE(sawQuit);
    EXPECT_TRUE(sawSav);

    // 2. Game Boy -> GameYob direct argv + adjacent .sav
    auto gbPlan = EmulatorRegistry::planLaunch("gb", sdRoot + "/roms/gb/Tetris.gb", settings, sdRoot);
    EXPECT_TRUE(gbPlan.ok);
    EXPECT_EQ(gbPlan.strategy, LaunchStrategy::DirectArgvDsi);
    EXPECT_EQ(gbPlan.argv.size(), static_cast<size_t>(2));
    EXPECT_EQ(gbPlan.argv[1], sdRoot + "/roms/gb/Tetris.gb");
    EXPECT_EQ(gbPlan.savePath, sdRoot + "/roms/gb/Tetris.sav");
    EXPECT_EQ(EmulatorRegistry::cloudSaveFileName(gbPlan.savePath), std::string("Tetris.srm"));
    EXPECT_EQ(
        EmulatorRegistry::cloudSaveFileName("sd:/roms/nds/saves/New Super Mario Bros. (USA).sav"),
        std::string("New Super Mario Bros. (USA).srm")
    );
    EXPECT_EQ(
        EmulatorRegistry::cloudSaveFileName("sd:/roms/snes/Super Mario World.srm"),
        std::string("Super Mario World.srm")
    );
    EXPECT_EQ(
        EmulatorRegistry::cloudSaveFileName("sd:/roms/pokemini/Mini.eep"),
        std::string("Mini.eep")
    );

    // 3. GBA -> falls back to GBARunner2 via nds-bootstrap-hb when GBARunner3 is absent
    auto gbaPlan2 = EmulatorRegistry::planLaunch("gba", sdRoot + "/roms/gba/MinishCap.gba", settings, sdRoot);
    EXPECT_TRUE(gbaPlan2.ok);
    EXPECT_EQ(gbaPlan2.descriptor->id, std::string("gbarunner2"));
    EXPECT_EQ(gbaPlan2.strategy, LaunchStrategy::NdsBootstrapHomebrew);
    EXPECT_EQ(gbaPlan2.savePath, sdRoot + "/roms/gba/MinishCap.sav");

    // 4. Add GBARunner3 -> now GBARunner3 wins with DirectArgvDsi!
    StorageManager::writeFileAtomic(sdRoot + "/_nds/rommulus/emulators/GBARunner3.nds", "GBA3");
    auto gbaPlan3 = EmulatorRegistry::planLaunch("gba", sdRoot + "/roms/gba/MinishCap.gba", settings, sdRoot);
    EXPECT_TRUE(gbaPlan3.ok);
    EXPECT_EQ(gbaPlan3.descriptor->id, std::string("gbarunner3"));
    EXPECT_EQ(gbaPlan3.strategy, LaunchStrategy::DirectArgvDsi);

    // 5. SMS -> S8DS with sd:/data/s8ds/<stem>.sav
    auto smsPlan = EmulatorRegistry::planLaunch("sms", sdRoot + "/roms/sms/Sonic.sms", settings, sdRoot);
    EXPECT_TRUE(smsPlan.ok);
    EXPECT_EQ(smsPlan.descriptor->id, std::string("s8ds"));
    EXPECT_EQ(smsPlan.savePath, sdRoot + "/data/s8ds/Sonic.sav");

    StorageManager::removeDirectoryRecursive(sdRoot);
}

static void testStreamingZipExtraction() {
    std::string dir = "/tmp/rommdsi_test_zip_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(dir);
    StorageManager::mkdirRecursive(dir);

    std::vector<uint8_t> romBytes(4096, 0xA5);
    romBytes[0] = 'N'; romBytes[1] = 'D'; romBytes[2] = 'S';

    // Test DEFLATE
    auto zipDeflate = makeTestZip("folder/CoolGame.nds", romBytes, true);
    std::string zipPath = dir + "/game.zip";
    StorageManager::writeFileAtomic(zipPath, zipDeflate.data(), zipDeflate.size());

    auto res = extractZipArchive(zipPath, dir + "/out", {".nds"});
    EXPECT_TRUE(res.success);
    EXPECT_EQ(res.primaryRomPath, dir + "/out/CoolGame.nds");
    std::vector<uint8_t> extracted;
    EXPECT_TRUE(StorageManager::readFileBytes(res.primaryRomPath, extracted));
    EXPECT_EQ(extracted.size(), romBytes.size());
    EXPECT_EQ(extracted[0], static_cast<uint8_t>('N'));

    // Test STORE
    auto zipStore = makeTestZip("gameyob.nds", romBytes, false);
    std::string zipStorePath = dir + "/store.zip";
    StorageManager::writeFileAtomic(zipStorePath, zipStore.data(), zipStore.size());
    auto res2 = extractZipArchive(zipStorePath, dir + "/out2", {}, nullptr, "gameyob.nds");
    EXPECT_TRUE(res2.success);
    EXPECT_EQ(res2.primaryRomPath, dir + "/out2/gameyob.nds");

    // Test CRC-32 corruption rejection (flip a payload byte inside STORE ZIP)
    auto badZip = zipStore;
    badZip[30 + 11 + 5] ^= 0xFF; // corrupt payload after local header + filename
    std::string badZipPath = dir + "/bad.zip";
    StorageManager::writeFileAtomic(badZipPath, badZip.data(), badZip.size());
    auto resBad = extractZipArchive(badZipPath, dir + "/out_bad", {}, nullptr, "gameyob.nds");
    EXPECT_TRUE(!resBad.success);

    StorageManager::removeDirectoryRecursive(dir);
}

static void testPendingReturnSaveSync() {
    std::string baseDir = "/tmp/rommdsi_test_sync_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(baseDir);
    StorageManager storage(baseDir);
    storage.ensureDirectories();

    MockHttpClient mockHttp;
    mockHttp.handler = [](const HttpRequest& req) -> HttpResponse {
        HttpResponse r;
        r.statusCode = 200;
        if (req.url.find("/api/sync/negotiate") != std::string::npos) {
            r.body = R"({"session_id":7,"operations":[{"action":"upload","rom_id":42,"save_id":0,"file_name":"Pokemon.sav","slot":"autosave","emulator":"gameyob"}]})";
        } else if (req.url.find("/api/play-sessions") != std::string::npos ||
                   req.url.find("/complete") != std::string::npos) {
            r.body = "{}";
        } else {
            r.body = "[]";
        }
        return r;
    };

    RommApiClient api(mockHttp);
    api.setOrigin("https://romm.example.com");
    SaveSyncCoordinator sync(api, storage);

    std::string savPath = baseDir + "/Pokemon.sav";
    std::vector<uint8_t> beforeBytes = {1, 2, 3, 4, 5, 6, 7, 8};
    StorageManager::writeFileAtomic(savPath, beforeBytes.data(), beforeBytes.size());

    PendingReturnSync pend;
    pend.active = true;
    pend.romId = 42;
    pend.romTitle = "Pokemon Crystal";
    pend.platformSlug = "gbc";
    pend.emulatorTag = "gameyob";
    pend.slot = "autosave";
    pend.savePath = savPath;
    pend.uploadFileName = "Pokemon.sav";
    pend.preLaunchMd5 = Md5Hasher::hashHex(beforeBytes.data(), beforeBytes.size());
    pend.preLaunchSizeBytes = static_cast<int64_t>(beforeBytes.size());
    pend.launchedAtIso = "2026-12-24T19:50:00Z";
    EXPECT_TRUE(storage.savePendingReturnSync(pend));

    // Case 1: Save unchanged -> no upload, marker cleared
    auto out1 = sync.processPendingReturnSync("dev-1");
    EXPECT_EQ(out1.status, SaveSyncOutcomeStatus::SyncedUpToDate);
    EXPECT_TRUE(mockHttp.uploadedUrls.empty());
    EXPECT_TRUE(!storage.loadPendingReturnSync().has_value());

    // Case 2: Save modified during gameplay -> uploads to RomM & clears marker!
    EXPECT_TRUE(storage.savePendingReturnSync(pend));
    std::vector<uint8_t> afterBytes = {9, 9, 9, 9, 5, 6, 7, 8};
    StorageManager::writeFileAtomic(savPath, afterBytes.data(), afterBytes.size());

    auto out2 = sync.processPendingReturnSync("dev-1");
    EXPECT_EQ(out2.status, SaveSyncOutcomeStatus::UploadedToServer);
    EXPECT_EQ(mockHttp.uploadedUrls.size(), static_cast<size_t>(1));
    EXPECT_EQ(mockHttp.uploadedPayloads[0], afterBytes);
    EXPECT_TRUE(!storage.loadPendingReturnSync().has_value());

    // Case 3: Return sync conflict (server save changed on another device while DSi was offline)
    // Must surface ConflictNeedsChoice instead of blindly overwriting cloud save!
    mockHttp.handler = [](const HttpRequest& req) -> HttpResponse {
        HttpResponse r;
        r.statusCode = 200;
        if (req.url.find("/api/sync/negotiate") != std::string::npos) {
            r.body = R"({"session_id":8,"operations":[{"action":"download","rom_id":42,"save_id":105,"file_name":"Pokemon_newer.sav","slot":"autosave","emulator":"gameyob"}]})";
        } else if (req.url.find("/api/saves?rom_id=") != std::string::npos) {
            r.body = R"([{"id":105,"rom_id":42,"file_name":"Pokemon_newer.sav","slot":"autosave","emulator":"gameyob","content_hash":"deadbeef","updated_at":"2026-12-25T10:00:00Z","file_size_bytes":8}])";
        } else {
            r.body = "{}";
        }
        return r;
    };
    EXPECT_TRUE(storage.savePendingReturnSync(pend));
    std::vector<uint8_t> conflictBytes = {7, 7, 7, 7, 5, 6, 7, 8};
    StorageManager::writeFileAtomic(savPath, conflictBytes.data(), conflictBytes.size());
    auto out3 = sync.processPendingReturnSync("dev-1");
    EXPECT_EQ(out3.status, SaveSyncOutcomeStatus::ConflictNeedsChoice);
    EXPECT_EQ(out3.conflict.serverSaveId, static_cast<int64_t>(105));
    EXPECT_EQ(out3.conflict.serverFileName, std::string("Pokemon_newer.sav"));

    // Case 4: Malformed wrong-type config.json (snake_case keys) must NOT abort under -DJSON_NOEXCEPTION
    std::string badCfg = R"({"server_origin":12345,"theme":"oops","auto_sync_saves":"yes"})";
    StorageManager::writeFileAtomic(
        baseDir + "/config.json",
        reinterpret_cast<const uint8_t*>(badCfg.data()),
        badCfg.size()
    );
    auto safeSettings = storage.loadSettings();
    EXPECT_TRUE(safeSettings.serverOrigin.empty());
    EXPECT_TRUE(safeSettings.autoSyncSaves);

    // Case 5: Non-UTF-8 Latin-1 FatFs filename serialization must NOT abort under -DJSON_NOEXCEPTION
    std::string dummyRomPath = baseDir + "/latin_test.nds";
    StorageManager::writeFileAtomic(dummyRomPath, conflictBytes.data(), conflictBytes.size());
    CachedRomRecord latinRec;
    latinRec.romId = 77;
    latinRec.title = std::string("Pok\xE9mon Platinum");
    latinRec.fsName = std::string("Pok\xE9mon.nds");
    latinRec.localPath = dummyRomPath;
    EXPECT_TRUE(storage.upsertCachedRom(latinRec));
    EXPECT_TRUE(storage.findCachedRom(77).has_value());

    // Case 6: HttpResponse::ok() must reject statusCode=200 when cancelled or errorMessage is set
    HttpResponse partial;
    partial.statusCode = 200;
    partial.errorMessage = "Connection reset by peer";
    EXPECT_TRUE(!partial.ok());
    HttpResponse cancelled;
    cancelled.statusCode = 200;
    cancelled.cancelled = true;
    EXPECT_TRUE(!cancelled.ok());

    // Case 7: 0-byte cloud save download must NOT overwrite an existing valid local .sav
    mockHttp.handler = [](const HttpRequest&) -> HttpResponse {
        HttpResponse r;
        r.statusCode = 200;
        r.body = "";
        return r;
    };
    auto pullEmpty = sync.pullServerSave("dev-1", 42, "autosave", "gameyob", 200, savPath);
    EXPECT_EQ(pullEmpty.status, SaveSyncOutcomeStatus::OfflineOrFailed);
    std::vector<uint8_t> intactBytes;
    EXPECT_TRUE(StorageManager::readFileBytes(savPath, intactBytes));
    EXPECT_EQ(intactBytes, conflictBytes);

    StorageManager::removeDirectoryRecursive(baseDir);
}

static void testStreamLifecycle() {
    MockHttpClient http;
    stream::Sessions sessions(http, "https://games.test");
    EXPECT_TRUE(!sessions.config().value.enabled);
    http.handler = [](const HttpRequest& req) {
        HttpResponse response;
        response.statusCode = 200;
        if (req.url == "https://games.test/api/streaming/config")
            response.body = R"({"enabled":true,"containers":[{"platform":"ps2"}]})";
        else if (req.method == "POST" && req.url == "https://games.test/api/streaming/sessions")
            response.body = R"({"platform":"ps2","claimed_at":"12:34","container":"slot/1"})";
        else if (req.url == "https://games.test/api/streaming/sessions/ps2/status?claimed_at=12%3A34")
            response.body = R"({"status":"running","host":"/room?token=test"})";
        else if (req.url == "https://games.test/room/api/session/context?token=test")
            response.body = R"({"userToken":"room","iframeSrc":"stream/#token=test"})";
        return response;
    };
    auto config = sessions.config();
    EXPECT_TRUE(config.success && config.value.isPlatformStreamable("ps2"));
    EXPECT_TRUE(!config.value.isPlatformStreamable("nds"));
    auto claim = sessions.claim(27);
    EXPECT_TRUE(claim.success);
    EXPECT_TRUE(http.requests.back().body.find("\"rom_id\":27") != std::string::npos);
    auto status = sessions.status(claim.value);
    EXPECT_TRUE(status.success);
    EXPECT_TRUE(sessions.context(resolveRelativeUrl("https://games.test", status.value.host)).success);
    size_t count = http.requests.size();
    EXPECT_TRUE(!sessions.context("https://other.test/room").success);
    EXPECT_TRUE(!sessions.context("http://games.test/room").success);
    EXPECT_EQ(count, http.requests.size());
    sessions.heartbeat(claim.value);
    EXPECT_EQ(http.requests.back().url,
        "https://games.test/api/streaming/sessions/ps2/heartbeat?container=slot%2F1&claimed_at=12%3A34");
    sessions.release(claim.value, true);
    EXPECT_EQ(http.requests.back().method, "DELETE");
    EXPECT_EQ(http.requests.back().url,
        "https://games.test/api/streaming/sessions/ps2?save=true&container=slot%2F1&claimed_at=12%3A34");
    sessions.release(claim.value, false);
    EXPECT_EQ(http.requests.back().method, "DELETE");
    EXPECT_EQ(http.requests.back().url,
        "https://games.test/api/streaming/sessions/ps2?save=false&container=slot%2F1&claimed_at=12%3A34");
}

static void testStreamMedia() {
    using namespace stream;
    using Result = VideoFrames::Result;
    VideoFrames video;
    rtc::RtpHeaderInfo packet{};
    auto feed = [&](uint16_t seq, bool marker, const std::vector<uint8_t>& payload) {
        packet.seq = seq;
        packet.marker = marker;
        packet.payloadLen = payload.size();
        return video.push(packet, payload.data());
    };
    // SPS and PPS from the benchmark's 192x144 Constrained Baseline clip.
    std::vector<uint8_t> sps{0x67,0x42,0xc0,0x0c,0xda,0x0c,0x13,0xb0,0x11,0,0,3,0,1,0,0,3,0,0x3c,0x8f,0x14,0x2a,0xa0};
    EXPECT_EQ(feed(65533, false, sps), Result::Pending);
    EXPECT_EQ(feed(65534, false, {0x68,0xce,0x3c,0x80}), Result::Pending);
    EXPECT_EQ(feed(65535, false, {0x7c,0x85,0x88}), Result::Pending);
    EXPECT_EQ(feed(0, true, {0x7c,0x45,0x84}), Result::Ready);
    std::vector<uint8_t> expected{0,0,0,1};
    expected.insert(expected.end(), sps.begin(), sps.end());
    expected.insert(expected.end(), {0,0,0,1,0x68,0xce,0x3c,0x80,0,0,0,1,0x65,0x88,0x84});
    EXPECT_EQ(video.frame, expected);
    EXPECT_EQ(feed(1, true, {0x41,1}), Result::Ready);
    EXPECT_EQ(feed(3, true, {0x41,3}), Result::NeedKeyframe);
    EXPECT_EQ(feed(4, true, {0x65,4}), Result::Ready);
    packet.ssrc = 12;
    EXPECT_EQ(feed(2, true, {0x65,2}), Result::NeedKeyframe);
    sps[5] = 0x10; // Different coded width
    EXPECT_EQ(feed(3, false, sps), Result::NeedKeyframe);
    EXPECT_TRUE(video.formatError.find("192x144") != std::string::npos);
    sps[5] = 0x0c;
    // A 192x144 x264 High SPS can arrive before Selkies applies the CPU setting.
    EXPECT_EQ(feed(4, false, {0x67,0x64,0,0x0c,0xac,0xb2,0x06,0x09,0xd8,0x08,0x80,0,0,3,0,
                              0x80,0,0,0x1e,0x47,0x8a,0x15,0x24}), Result::NeedKeyframe);
    EXPECT_TRUE(video.formatError.find("profile 100") != std::string::npos);
    EXPECT_EQ(feed(5, true, {0x65,5}), Result::NeedKeyframe);
    EXPECT_EQ(feed(6, false, sps), Result::Pending);
    EXPECT_TRUE(video.formatError.empty());
    EXPECT_EQ(feed(7, false, {0x68,0xce,0x3c,0x80}), Result::Pending);
    EXPECT_EQ(feed(8, true, {0x65,8}), Result::Ready);
}

static void testStreamAudioAndPad() {
    using namespace stream;
    rtc::ParsedSdpOffer offer;
    EXPECT_TRUE(rtc::parseSdpOffer("v=0\r\na=ice-ufrag:remote\r\na=ice-pwd:pass\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtpmap:111 opus/48000/2\r\n"
        "a=fmtp:111 stereo=1;maxaveragebitrate=128000\r\n", offer));
    configureAudio(offer);
    auto answer = rtc::buildSdpAnswer(offer, "local", "pass", "AB:CD", "127.0.0.1", 5000);
    EXPECT_TRUE(answer.find("opus/48000/2") != std::string::npos);
    EXPECT_TRUE(answer.find("stereo=1") == std::string::npos);
    EXPECT_TRUE(answer.find("stereo=0;maxplaybackrate=16000;maxaveragebitrate=32000") != std::string::npos);
    auto settings = streamSettings(PlaybackPacing().targetFps());
    EXPECT_TRUE(settings.find("\"use_cpu\":true") != std::string::npos);
    EXPECT_TRUE(settings.find("\"cpu_encode_threading\":false") != std::string::npos);
    EXPECT_TRUE(settings.find("\"audio_bitrate\":32000") != std::string::npos);
    EXPECT_TRUE(settings.find("\"video_bitrate\":300") != std::string::npos);
    PadRefresh pad;
    EXPECT_EQ(pad.buttons(1, 0), 1u);
    EXPECT_EQ(pad.buttons(1, 10), 0u);
    EXPECT_EQ(pad.buttons(1, 150), 1u);
    EXPECT_EQ(pad.buttons(0, 170), 1u);
    EXPECT_EQ(pad.buttons(0, 300), 1u);
    EXPECT_EQ(pad.buttons(0, 450), 0u);
    EXPECT_EQ(pad.buttons(2, 460), 2u);
    EXPECT_EQ(pad.buttons(0, 470), 2u);
    EXPECT_EQ(pad.buttons(2, 480), 2u);
    EXPECT_EQ(pad.buttons(2, 600), 2u);
}

static void testStreamingLeftStick() {
    using namespace stream;
    PadRefresh pad;
    auto upRight = LeftStick::fromDpad(false, true, true, false);
    EXPECT_EQ(pad.axes(upRight, 10), 3u);
    EXPECT_EQ(protocol::buildGamepadAxisCommand(0, 0, upRight.x / 10.f), "js,a,0,0,1.0000");
    EXPECT_EQ(protocol::buildGamepadAxisCommand(0, 1, upRight.y / 10.f), "js,a,0,1,-1.0000");
    EXPECT_EQ(pad.axes(upRight, 20), 0u);
    EXPECT_EQ(pad.axes(upRight, 160), 3u);
    auto downLeft = LeftStick::fromDpad(true, false, false, true);
    EXPECT_EQ(downLeft.x, -10);
    EXPECT_EQ(downLeft.y, 10);
    EXPECT_EQ(pad.axes(downLeft, 170), 3u);
    EXPECT_EQ(pad.axes(LeftStick::fromDpad(true, true, false, true), 180), 1u);
    EXPECT_EQ(pad.axes({}, 190), 2u);
    EXPECT_EQ(pad.axes({}, 340), 3u); // Retry neutral once on the unordered channel.
    EXPECT_EQ(pad.axes({}, 490), 0u);
}

static void testStreamPacing() {
    using namespace stream;
    PlaybackPacing pacing;
    for (unsigned i = 0; i < 10; ++i) EXPECT_TRUE(!pacing.shouldBridge(i * 10, 160));
    EXPECT_TRUE(pacing.shouldDisplay(100, 10, true)); // A short burst isn't stale.
    EXPECT_TRUE(pacing.shouldBridge(100, 160));
    EXPECT_TRUE(!pacing.shouldBridge(110, 160));
    EXPECT_TRUE(!pacing.shouldBridge(120, 160));
    EXPECT_TRUE(pacing.shouldBridge(130, 160));
    EXPECT_TRUE(!pacing.shouldBridge(140, 320)); // Never sacrifice a long packet.

    unsigned displayed = 0;
    for (unsigned i = 0; i < 30; ++i) {
        unsigned now = 200 + i * 40;
        displayed += pacing.shouldDisplay(now, 90, true);
        EXPECT_TRUE(!pacing.shouldBridge(now, 160));
        EXPECT_TRUE(pacing.shouldBridge(now + 10, 160));
    }
    EXPECT_EQ(displayed, 15u);
    EXPECT_TRUE(pacing.shouldDisplay(1400, 75, false)); // Always draw the newest frame.
    EXPECT_TRUE(pacing.shouldDisplay(1500, 1, false));
    for (unsigned i = 0; i < 10; ++i) EXPECT_TRUE(!pacing.shouldBridge(1700 + i * 10, 160));
}

static void testStreamRateAdaptation() {
    using namespace stream;
    PlaybackPacing pacing;
    unsigned now = 0;
    auto frames = [&](unsigned count, unsigned delay) {
        for (unsigned i = 0; i < count; ++i) {
            now += 1000 / pacing.targetFps();
            pacing.shouldDisplay(now, delay, delay >= 34);
        }
        return pacing.targetFps();
    };
    EXPECT_TRUE(streamSettings(pacing.targetFps()).find("\"framerate\":24") != std::string::npos);
    EXPECT_EQ(frames(96, 3), 27u);
    EXPECT_EQ(frames(96, 3), 30u);
    frames(1, 111);
    EXPECT_EQ(frames(7, 3), 30u); // Isolated keyframe stall.
    EXPECT_EQ(frames(8, 64), 24u);
    EXPECT_EQ(frames(48, 64), 24u);
    EXPECT_EQ(frames(48, 3), 24u);
    EXPECT_EQ(frames(8, 15), 24u); // Interrupt the low-delay recovery window.
    EXPECT_EQ(frames(80, 3), 24u);
    EXPECT_EQ(frames(24, 3), 27u);
    EXPECT_EQ(frames(96, 3), 30u);
    EXPECT_EQ(frames(8, 64), 24u);
    pacing = PlaybackPacing(false);
    EXPECT_EQ(frames(32, 64), 30u);
    pacing = PlaybackPacing(true);
    EXPECT_EQ(pacing.targetFps(), 24u);
}

static void testStreamQueuePressureDuringDecode() {
    using namespace stream;
    VideoQueue queue;
    PlaybackPacing pacing;
    rtc::RtpHeaderInfo h{};
    h.payloadLen = 1;
    uint8_t data = 0x41;
    queue.push(h, &data, 50);
    EXPECT_TRUE(!queue.firstFrameEnd());
    h.seq = 1;
    h.marker = true;
    queue.push(h, &data, 100);
    auto* end = queue.firstFrameEnd();
    EXPECT_TRUE(end && end->arrived == 100);
    if (!end) return;
    auto bridge = [&](uint64_t now) {
        pacing.observeQueue(now, now - end->arrived);
        return pacing.shouldBridge(now, 160);
    };
    EXPECT_TRUE(!bridge(101));
    EXPECT_TRUE(!bridge(111));
    EXPECT_TRUE(bridge(121)); // Help the worker before it can accept this frame.
    EXPECT_TRUE(!bridge(131));
    EXPECT_TRUE(bridge(141)); // A full frame behind: at most every other packet.
    EXPECT_TRUE(!bridge(151));
    EXPECT_TRUE(pacing.shouldDisplay(152, 52, false));
    EXPECT_TRUE(!pacing.shouldBridge(452, 160));
}

static void testStreamAudioGaps() {
    using namespace stream;
    int16_t ring[512]{}, pcm[160]{}, bridge[MaxGapSamples]{};
    ring[1] = 1000;
    ring[511] = 900;
    pcm[0] = -1000;
    auto fill = [&](uint32_t expected, uint32_t actual, unsigned written) {
        return bridgeAudioGap(expected, actual, ring, 512, written, pcm, 160, bridge);
    };
    EXPECT_EQ(fill(480, 480, 514), 0u);
    EXPECT_EQ(fill(480, 960, 514), 160u); // One lost 10 ms packet across the ring boundary.
    EXPECT_TRUE(bridge[0] > 950 && bridge[2] > 850 && bridge[159] < -950);
    EXPECT_EQ(fill(UINT32_MAX - 479, 480, 514), 320u);
    EXPECT_EQ(fill(480, 960, 0), 0u);
    EXPECT_EQ(fill(960, 480, 514), 0u);
    EXPECT_EQ(fill(0, 4800, 514), 0u);
}

static void testStreamVideoQueue() {
    using namespace stream;
    VideoQueue queue;
    rtc::RtpHeaderInfo header{};
    header.payloadLen = 1;
    auto send = [&](uint16_t seq, uint64_t ms, uint8_t payload) {
        header.seq = seq;
        queue.push(header, &payload, ms);
    };
    auto expect = [&](uint64_t ms, int seq, int payload) {
        auto* p = queue.pop(ms);
        EXPECT_TRUE(p && p->header.seq == seq && p->payload[0] == payload);
    };
    send(65534, 1, 10);
    expect(1, 65534, 10);
    send(0, 2, 12);
    send(0, 3, 42); // duplicate
    EXPECT_TRUE(!queue.pop(4));
    send(65535, 5, 11);
    expect(5, 65535, 11);
    expect(5, 0, 12);
    EXPECT_EQ(queue.gaps, 0u);
    send(2, 6, 14);
    EXPECT_TRUE(!queue.pop(13));
    expect(14, 2, 14);
    send(1, 19, 13); // too late
    EXPECT_TRUE(!queue.pop(19));
    EXPECT_EQ(queue.gaps, 1u);
    header.marker = true;
    send(4, 20, 16);
    EXPECT_TRUE(!queue.hasCompleteFrame()); // A marker beyond a gap is not ready.
    header.marker = false;
    send(3, 21, 15);
    EXPECT_TRUE(queue.hasCompleteFrame());
    expect(21, 3, 15);
    EXPECT_TRUE(queue.hasCompleteFrame());
    expect(21, 4, 16);
    EXPECT_TRUE(!queue.hasCompleteFrame());
    send(6, 22, 17);
    header.ssrc = 12;
    send(100, 23, 17);
    EXPECT_TRUE(!queue.hasCompleteFrame()); // Don't skip in favor of a partial frame.
    expect(23, 100, 17);
    EXPECT_TRUE(!queue.pop(50));
}

static void testStreamKeyframeCatchUp() {
    using namespace stream;
    VideoQueue queue;
    VideoFrames video;
    rtc::RtpHeaderInfo h{};
    auto send = [&](uint16_t seq, bool marker, const std::vector<uint8_t>& data) {
        h.seq = seq;
        h.marker = marker;
        h.payloadLen = data.size();
        queue.push(h, data.data(), 100);
    };
    // A STAP-A containing the benchmark's SPS and PPS, followed by a fragmented IDR.
    const std::vector<uint8_t> headers{0x78,0,23,0x67,0x42,0xc0,0x0c,0xda,0x0c,0x13,0xb0,0x11,0,0,3,
                                      0,1,0,0,3,0,0x3c,0x8f,0x14,0x2a,0xa0,0,4,0x68,0xce,0x3c,0x80};
    send(65532, true, {0x41,1});
    send(65533, true, {0x41,2});
    send(65534, false, headers);
    send(65535, false, {0x7c,0x85,0x88});
    EXPECT_EQ(queue.skipToKeyframe(), 0u);
    send(1, true, {0x41,3});
    EXPECT_EQ(queue.skipToKeyframe(), 0u); // No jump across a gap.
    send(0, true, {0x7c,0x45,0x84});
    EXPECT_EQ(queue.skipToKeyframe(), 2u);
    for (uint16_t seq : {65534, 65535, 0, 1}) {
        auto* packet = queue.pop(450);
        EXPECT_TRUE(packet && packet->header.seq == seq);
        if (!packet) return;
        auto result = video.push(packet->header, packet->payload.data());
        EXPECT_EQ(result, seq <= 1 ? VideoFrames::Result::Ready : VideoFrames::Result::Pending);
    }
    EXPECT_EQ(queue.gaps, 0u);
    send(2, true, {0x41,4});
    send(3, true, {0x65,5});
    EXPECT_EQ(queue.skipToKeyframe(), 0u); // No independent configuration.
    auto incompatible = headers;
    incompatible[4] = 100;
    send(4, false, incompatible);
    send(5, true, {0x65,6});
    EXPECT_EQ(queue.skipToKeyframe(), 0u);
    EXPECT_TRUE(queue.firstFrameEnd() && queue.firstFrameEnd()->header.seq == 2);
}

static void testStreamIceNomination() {
    using namespace stream;
    auto req = rtc::buildStunBindingRequest({}, "a", "b", "test", 1, true, false);
    EXPECT_EQ(verifyIceCheck(req.data(), req.size(), "test"), IceCheck::Valid);
    auto reply = rtc::buildStunBindingResponse({}, 0x7f000001, 5000, "test");
    EXPECT_EQ(verifyIceCheck(reply.data(), reply.size(), "test"), IceCheck::Valid);
    auto nomination = rtc::buildStunBindingRequest({}, "a", "b", "test", 1, true, true);
    EXPECT_EQ(verifyIceCheck(nomination.data(), nomination.size(), "test"), IceCheck::Nominated);
    EXPECT_EQ(verifyIceCheck(nomination.data(), nomination.size(), "different"), IceCheck::Invalid);
    EXPECT_EQ(verifyIceCheck(nomination.data(), nomination.size() - 1, "test"), IceCheck::Invalid);
}

static void testStreamRetransmission() {
    using namespace stream;
    const auto sdp = "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=rtcp-fb:* nack\r\n"
                     "m=video 9 UDP/TLS/RTP/SAVPF 102 103\r\na=rtcp-fb:103 nack pli\r\na=rtcp-fb:102 nack\r\n";
    EXPECT_TRUE(offersVideoNack(sdp, 102));
    EXPECT_TRUE(!offersVideoNack(sdp, 103));
    EXPECT_TRUE(offersVideoNack("m=video 9 UDP/TLS/RTP/SAVPF 102\na=rtcp-fb:* nack", 102));

    VideoQueue queue;
    rtc::RtpHeaderInfo h{};
    h.ssrc = 0xabcdef01;
    h.payloadLen = 1;
    uint8_t payload = 0x41;
    auto push = [&](uint16_t seq, uint64_t now) {
        h.seq = seq;
        queue.push(h, &payload, now);
    };
    push(65534, 1);
    EXPECT_TRUE(queue.pop(1));
    push(0, 2);
    push(2, 2);
    // Missing 65535 and 1. Bit 0 would request packet 0, already present.
    std::vector<uint8_t> expected{0x81,205,0,3, 0,0x44,0x53,0x49, 0xab,0xcd,0xef,1, 0xff,0xff,0,2};
    EXPECT_EQ(queue.requestMissing(0x445349, 20), expected);
    EXPECT_TRUE(!queue.pop(20));
    EXPECT_TRUE(queue.requestMissing(0x445349, 21).empty());
    push(1, 26);
    push(65535, 27);
    for (int seq : {65535, 0, 1, 2}) {
        auto* packet = queue.pop(27);
        EXPECT_TRUE(packet && packet->header.seq == seq);
    }
    EXPECT_EQ(queue.recovered, 1u);
    EXPECT_EQ(queue.gaps, 0u);
    push(4, 50);
    EXPECT_TRUE(!queue.requestMissing(0x445349, 50).empty());
    EXPECT_TRUE(!queue.pop(61));
    EXPECT_TRUE(queue.pop(62));
    EXPECT_EQ(queue.gaps, 1u);
    push(3, 81);
    EXPECT_TRUE(!queue.pop(81));
}

static void testStreamControlsLayoutAndChords() {
    using namespace stream;
    PadLayout layout;
    // Defaults: L/R -> LB/RB, SEL+L/R -> LT/RT, D-Pad -> Left Stick, SEL+D-Pad -> W3C D-Pad
    EXPECT_EQ(layout.bindings[PadLayout::kLB], keyBit(PadKey::L));
    EXPECT_EQ(layout.bindings[PadLayout::kRB], keyBit(PadKey::R));
    EXPECT_EQ(layout.bindings[PadLayout::kLT], keyChord(PadKey::L));
    EXPECT_EQ(layout.bindings[PadLayout::kRT], keyChord(PadKey::R));
    EXPECT_EQ(layout.bindings[PadLayout::kLeftStick], keyBit(PadKey::Dpad));
    EXPECT_EQ(layout.bindings[12], keyChord(PadKey::Up));

    PadMapper mapper;
    // Plain D-Pad right drives Left Stick, not W3C D-Pad Right.
    auto p1 = mapper.sample(layout, {keyBit(PadKey::Right)}, 10);
    EXPECT_EQ(p1.axes.lx, 10);
    EXPECT_EQ(p1.buttons & (1u << 15), 0u);

    // SELECT + R drives RT (bit 7), and releasing SELECT first must not trigger RB (bit 5).
    auto p2 = mapper.sample(layout, {static_cast<uint16_t>(keyBit(PadKey::Select) | keyBit(PadKey::R))}, 20);
    EXPECT_TRUE((p2.buttons & (1u << PadLayout::kRT)) != 0);
    EXPECT_TRUE((p2.buttons & (1u << PadLayout::kRB)) == 0);
    auto p3 = mapper.sample(layout, {keyBit(PadKey::R)}, 30);
    EXPECT_TRUE((p3.buttons & (1u << PadLayout::kRT)) == 0);
    EXPECT_TRUE((p3.buttons & (1u << PadLayout::kRB)) == 0);
    mapper.sample(layout, {0}, 40);

    // Tapping SELECT alone without a chord fires Back (bit 8) on release for 70 ms.
    auto s1 = mapper.sample(layout, {keyBit(PadKey::Select)}, 100);
    EXPECT_EQ(s1.buttons & (1u << 8), 0u);
    auto s2 = mapper.sample(layout, {0}, 120);
    EXPECT_TRUE((s2.buttons & (1u << 8)) != 0);
    auto s3 = mapper.sample(layout, {0}, 200);
    EXPECT_EQ(s3.buttons & (1u << 8), 0u);

    // pause() blocks held keys until released so menu confirmation never leaks into gameplay.
    mapper.pause({keyBit(PadKey::B)});
    EXPECT_EQ(mapper.sample(layout, {keyBit(PadKey::B)}, 210).buttons, 0u);
    mapper.sample(layout, {0}, 220);
    EXPECT_TRUE((mapper.sample(layout, {keyBit(PadKey::B)}, 230).buttons & 1u) != 0);

    // BindingCapture for stick captures SELECT + D-Pad and replaces all 4 SELECT + D-Pad button conflicts.
    BindingCapture cap;
    EXPECT_EQ(cap.update({keyBit(PadKey::A)}, true), BindingCapture::State::Release);
    EXPECT_EQ(cap.update({0}, true), BindingCapture::State::Listening);
    EXPECT_EQ(cap.update({keyBit(PadKey::Select)}, true), BindingCapture::State::Listening);
    EXPECT_EQ(cap.update({static_cast<uint16_t>(keyBit(PadKey::Select) | keyBit(PadKey::Up))}, true),
              BindingCapture::State::Listening);
    EXPECT_EQ(cap.update({0}, true), BindingCapture::State::Complete);
    EXPECT_EQ(cap.binding(), keyChord(PadKey::Dpad));
    EXPECT_EQ(layout.conflicts(PadLayout::kRightStick, cap.binding()), (0xFu << 12));
    EXPECT_TRUE(layout.assign(PadLayout::kRightStick, cap.binding(), true));
    for (int d = 12; d <= 15; ++d) EXPECT_EQ(layout.bindings[d], 0u);

    // Persistence round-trip
    const std::string path = "/tmp/test_dsi_controls_stream.json";
    StorageManager::removeFile(path);
    EXPECT_TRUE(layout.save(path));
    PadLayout loaded;
    EXPECT_TRUE(loaded.load(path));
    EXPECT_EQ(loaded.bindings[PadLayout::kRightStick], keyChord(PadKey::Dpad));
    EXPECT_EQ(loaded.bindings[12], 0u);
    StorageManager::removeFile(path);
}

static void testAdaptiveTouchShouldersAndDecks() {
    using namespace stream;

    // 1. Default layout -> LT & RT on touch
    PadLayout layout;
    auto shDefault = resolveTouchShoulders(layout);
    EXPECT_EQ(shDefault.leftButton, PadLayout::kLT);
    EXPECT_EQ(std::string(shDefault.leftLabel), "LT");
    EXPECT_EQ(shDefault.rightButton, PadLayout::kRT);
    EXPECT_EQ(std::string(shDefault.rightLabel), "RT");

    // 2. Remap L -> LT (unbinding LB) and R -> RT (unbinding RB) -> LB & RB on touch
    EXPECT_TRUE(layout.assign(PadLayout::kLT, keyBit(PadKey::L), true));
    EXPECT_TRUE(layout.assign(PadLayout::kRT, keyBit(PadKey::R), true));
    EXPECT_EQ(layout.bindings[PadLayout::kLB], 0u);
    EXPECT_EQ(layout.bindings[PadLayout::kRB], 0u);
    auto shBoth = resolveTouchShoulders(layout);
    EXPECT_EQ(shBoth.leftButton, PadLayout::kLB);
    EXPECT_EQ(std::string(shBoth.leftLabel), "LB");
    EXPECT_EQ(shBoth.rightButton, PadLayout::kRB);
    EXPECT_EQ(std::string(shBoth.rightLabel), "RB");

    // 3. Re-bind LB to SELECT + L -> LB is now mapped, so left touch pad returns to LT while right stays RB
    EXPECT_TRUE(layout.assign(PadLayout::kLB, keyChord(PadKey::L), false));
    auto shPartial = resolveTouchShoulders(layout);
    EXPECT_EQ(shPartial.leftButton, PadLayout::kLT);
    EXPECT_EQ(std::string(shPartial.leftLabel), "LT");
    EXPECT_EQ(shPartial.rightButton, PadLayout::kRB);
    EXPECT_EQ(std::string(shPartial.rightLabel), "RB");

    // 4. Aim deck: stylus pad drives Right Stick; upper/lower shoulder pads send adapted buttons
    TouchDeckState deck;
    deck.deck = TouchDeck::Aim;
    const auto gAim = computeDeckGeometry(TouchDeck::Aim, HudMode::Off);
    // Tapping menu pill opens Stream Menu
    EXPECT_EQ(deck.update(true, true, gAim.menuBtn.x + 4, gAim.menuBtn.y + 4, HudMode::Off, shBoth),
              TouchAction::OpenMenu);
    // Touching upper right shoulder pad on Aim deck triggers LB when shoulders are remapped
    EXPECT_EQ(deck.update(true, true, gAim.leftShoulderPad.x + 10, gAim.leftShoulderPad.y + 10, HudMode::Off, shBoth),
              TouchAction::None);
    MappedPad merged{};
    merged.axes.lx = 10; // Physical D-Pad Left Stick
    deck.applyTo(merged);
    EXPECT_TRUE((merged.buttons & (1u << PadLayout::kLB)) != 0);
    EXPECT_EQ(merged.axes.lx, 10);

    // Dragging Aim stick pad to right edge drives Right Stick (+10, 0) without clobbering Left Stick
    deck.update(true, false, gAim.stickPad.x + gAim.stickPad.w - 4, gAim.stickPad.y + gAim.stickPad.h / 2,
                HudMode::Off, shBoth);
    merged = {};
    merged.axes.lx = -10;
    deck.applyTo(merged);
    EXPECT_EQ(merged.axes.lx, -10);
    EXPECT_EQ(merged.axes.rx, 10);
    EXPECT_EQ(merged.axes.ry, 0);

    // 5. Standard deck defaults to Right Stick (since physical D-Pad defaults to Left Stick) + latch lock & UNLOCK
    TouchDeckState defaultDeck;
    EXPECT_TRUE(defaultDeck.standardRightStick);
    const auto gStd = computeDeckGeometry(TouchDeck::Standard, HudMode::Full);
    defaultDeck.update(true, false, gStd.stickPad.x + gStd.stickPad.w - 4, gStd.stickPad.y + gStd.stickPad.h / 2,
                       HudMode::Full, shBoth);
    EXPECT_TRUE(defaultDeck.stickTouched && defaultDeck.stickDrivesRight && defaultDeck.stickX == 10);
    deck.deck = TouchDeck::Standard;
    EXPECT_EQ(deck.update(true, true, gStd.leftShoulderLock.x + 4, gStd.leftShoulderLock.y + 4, HudMode::Full, shBoth),
              TouchAction::ToggleLockLeftShoulder);
    EXPECT_TRUE((deck.lockedButtons & (1u << PadLayout::kLB)) != 0);
    EXPECT_EQ(deck.update(true, true, gStd.unlockBtn.x + 4, gStd.unlockBtn.y + 4, HudMode::Full, shBoth),
              TouchAction::UnlockAll);
    EXPECT_EQ(deck.lockedButtons, 0u);

    PadRefresh refresh;
    EXPECT_EQ(refresh.axes4({10, 0, 0, -10}, 10), 1u | 8u);
    EXPECT_EQ(refresh.axes4({10, 0, 0, -10}, 20), 0u);
    EXPECT_EQ(refresh.axes4({10, 0, 0, -10}, 170), 15u);
    EXPECT_EQ(refresh.axes4({0, 0, 0, 0}, 180), 1u | 8u);
    EXPECT_EQ(refresh.axes4({0, 0, 0, 0}, 340), 15u);
    EXPECT_EQ(refresh.axes4({0, 0, 0, 0}, 500), 0u);

    // 6. Settings persistence for stream UI preferences
    const std::string dir = "/tmp/test_dsi_stream_prefs";
    StorageManager::removeDirectoryRecursive(dir);
    StorageManager store(dir);
    AppSettings s;
    EXPECT_TRUE(s.showStreamableGames);
    s.streamHudMode = 2;
    s.streamTouchDeck = 1;
    s.streamAudioEnabled = false;
    s.showStreamableGames = false;
    EXPECT_TRUE(store.saveSettings(s));
    AppSettings loaded = store.loadSettings();
    EXPECT_EQ(loaded.streamHudMode, 2);
    EXPECT_EQ(loaded.streamTouchDeck, 1);
    EXPECT_EQ(loaded.streamAudioEnabled, false);
    EXPECT_EQ(loaded.showStreamableGames, false);
    StorageManager::removeDirectoryRecursive(dir);
}

int main() {
    testStreamLifecycle();
    testStreamMedia();
    testStreamAudioAndPad();
    testStreamingLeftStick();
    testStreamControlsLayoutAndChords();
    testAdaptiveTouchShouldersAndDecks();
    testStreamPacing();
    testStreamRateAdaptation();
    testStreamQueuePressureDuringDecode();
    testStreamAudioGaps();
    testStreamVideoQueue();
    testStreamKeyframeCatchUp();
    testStreamRetransmission();
    testStreamIceNomination();
    testUrlsAndCrypto();
    testThemesAndRgb15();
    testEmulatorRegistryAndLaunchPlanning();
    testStreamingZipExtraction();
    testPendingReturnSaveSync();

    if (gFailures == 0) {
        std::printf("ALL rommdsi_core UNIT TESTS PASSED!\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) FAILED.\n", gFailures);
    return 1;
}
