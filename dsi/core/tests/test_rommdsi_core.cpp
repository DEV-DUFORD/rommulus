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

int main() {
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
