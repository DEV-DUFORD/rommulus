#include "romm3ds/archive_extract.hpp"
#include "romm3ds/core_manifest.hpp"
#include "romm3ds/crypto_utils.hpp"
#include "romm3ds/ncsd_to_cia.hpp"
#include "romm3ds/qr_code.hpp"
#include "romm3ds/rom_match.hpp"
#include "romm3ds/romm_api.hpp"
#include "romm3ds/romm_json.hpp"
#include "romm3ds/romm_theme.hpp"
#include "romm3ds/romm_url.hpp"
#include "romm3ds/save_sync.hpp"
#include "romm3ds/storage.hpp"
#include "romm3ds/streaming_protocol.hpp"
#include "romm3ds/webrtc_protocol.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
#include <unistd.h>
#include <vector>

using namespace romm3ds;

namespace {

int gPassed = 0;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << "FAIL at " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n"; \
        std::exit(1); \
    } \
    ++gPassed; \
} while (0)

class MockHttpClient : public IHttpClient {
public:
    std::map<std::string, HttpResponse> responses;
    std::vector<HttpRequest> recorded;
    std::string lastMultipartUrl;
    std::vector<MultipartPart> lastParts;

    void setBearerToken(const std::string& token) override { bearer_ = token; }
    void setSessionCookie(const std::string& cookie) override { cookie_ = cookie; }
    void setAllowInsecureTls(bool) override {}
    void setCaBundlePath(const std::string&) override {}
    std::string sessionCookie() const override { return cookie_; }

    HttpResponse execute(const HttpRequest& request) override {
        recorded.push_back(request);
        std::string key = request.method + " " + request.url;
        auto it = responses.find(key);
        if (it != responses.end()) return it->second;
        HttpResponse r;
        r.statusCode = 404;
        r.errorMessage = "Not mocked: " + key;
        return r;
    }

    HttpResponse uploadMultipart(
        const std::string& url,
        const std::map<std::string, std::string>&,
        const std::vector<MultipartPart>& parts,
        int
    ) override {
        lastMultipartUrl = url;
        lastParts = parts;
        auto it = responses.find("MULTIPART " + url);
        if (it != responses.end()) return it->second;
        HttpResponse r;
        r.statusCode = 200;
        r.body = R"({"id":77,"rom_id":101,"file_name":"game.sav","slot":"default","content_hash":"abc"})";
        return r;
    }

    HttpResponse downloadToFile(
        const std::string&, const std::string&, const TransferProgressFn&, int64_t, int64_t
    ) override {
        HttpResponse r;
        r.statusCode = 200;
        return r;
    }

    HttpResponse downloadStream(
        const std::string&, const StreamChunkFn&, const TransferProgressFn&, int64_t, int64_t
    ) override {
        HttpResponse r;
        r.statusCode = 200;
        return r;
    }

private:
    std::string bearer_;
    std::string cookie_;
};

void testUrlNormalization() {
    auto a = normalizeServerAddress("romm.example.com/");
    CHECK(a.valid);
    CHECK(a.origin == "https://romm.example.com");

    auto b = normalizeServerAddress("http://192.168.1.50:8080/romm/");
    CHECK(b.valid);
    CHECK(b.origin == "http://192.168.1.50:8080/romm");
    CHECK(b.port == 8080);

    auto c = normalizeServerAddress("https://example.com:443/");
    CHECK(c.valid);
    CHECK(c.origin == "https://example.com");

    auto bad = normalizeServerAddress("ftp://example.com");
    CHECK(!bad.valid);

    std::string rel = resolveRelativeUrl("https://romm.example.com", "/assets/cover/big.png?ts=2026-12-12 16:44:13");
    CHECK(rel == "https://romm.example.com/assets/cover/big.png?ts=2026-12-12%2016:44:13");

    std::string fileScheme = resolveRelativeUrl("https://romm.example.com", "file://dos/roms/cover.png");
    CHECK(fileScheme.empty());

    std::string romUrl = buildRomContentUrl("https://romm.example.com", 38722, "50 Classic Games 3D (USA).3ds");
    CHECK(romUrl == "https://romm.example.com/api/roms/38722/content/50%20Classic%20Games%203D%20%28USA%29.3ds");
}

void testCryptoVectors() {
    // RFC 1321 MD5 test vectors
    CHECK(Md5Hasher::hashHex("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(Md5Hasher::hashHex("abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(Md5Hasher::hashHex("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");

    // FIPS 180-4 SHA-256 test vectors
    CHECK(Sha256Hasher::hashHex(reinterpret_cast<const uint8_t*>(""), 0) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(Sha256Hasher::hashHex(reinterpret_cast<const uint8_t*>("abc"), 3) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    CHECK(base64Encode("testuser:testpass") == "dGVzdHVzZXI6dGVzdHBhc3M=");

    uint64_t tid = 0;
    CHECK(hexToUint64("000400000007D600", tid));
    CHECK(tid == 0x000400000007D600ULL);
    CHECK(uint64ToHex16(tid) == "000400000007D600");
}

void testCoreManifestAndThemes() {
    CHECK(CoreManifest::classifySystem("3ds") == SystemKind::Nintendo3DS);
    CHECK(CoreManifest::classifySystem("nds") == SystemKind::NintendoDS);
    CHECK(CoreManifest::classifySystem("gba") == SystemKind::NativeRetro);
    CHECK(CoreManifest::classifySystem("snes") == SystemKind::NativeRetro);
    CHECK(CoreManifest::classifySystem("ps2") == SystemKind::Unsupported);

    auto* gbCore = CoreManifest::coreForPlatformSlug("gbc");
    CHECK(gbCore != nullptr && gbCore->coreId == "gambatte");
    auto* mdCore = CoreManifest::coreForPlatformSlug("megadrive");
    CHECK(mdCore != nullptr && mdCore->coreId == "genesis_plus_gx");
    CHECK(CoreManifest::requiresBios("segacd"));
    CHECK(!CoreManifest::requiresBios("gba"));

    for (int i = 0; i < 6; ++i) {
        RommTheme t = static_cast<RommTheme>(i);
        CHECK(themeFromStorage(themeStorageKey(t)) == t);
        auto pal = paletteForTheme(t);
        CHECK(pal.textPrimary.a == 255);
    }
    auto dim3ds = boxDimensionsForPlatform("3ds");
    CHECK(dim3ds.width > dim3ds.depth);
}

void testJsonParsersAnd3dBoxArt() {
    std::string detailJson = R"({
        "id": 38968,
        "name": "Mario & Luigi: Dream Team",
        "fs_name": "Mario & Luigi - Dream Team (USA).3ds",
        "fs_extension": "3ds",
        "platform_id": 40,
        "platform_display_name": "Nintendo 3DS",
        "platform_slug": "3ds",
        "title_id": "0004000000104D00",
        "fs_size_bytes": 800000000,
        "path_cover_small": "/assets/romm/cover/small.png",
        "path_cover_large": "/assets/romm/cover/big.png",
        "ss_metadata": {
            "box2d_path": "/assets/romm/box2d.png",
            "box2d_back_path": "/assets/romm/box2d_back.png",
            "box2d_side_path": "/assets/romm/box2d_side.png",
            "box3d_path": "/assets/romm/box3d.png"
        },
        "metadatum": {
            "genres": ["RPG", "Adventure"],
            "companies": ["Nintendo", "AlphaDream"],
            "first_release_date": 1373587200,
            "average_rating": 82.0
        },
        "merged_screenshots": ["/assets/romm/shot1.png"]
    })";

    auto d = json_api::parseRomDetail(detailJson, "https://romm.example.com");
    CHECK(d.has_value());
    CHECK(d->id == 38968);
    CHECK(d->titleId == "0004000000104D00");
    CHECK(d->releaseYear() == "2013");
    CHECK(d->boxArt.box2dFront == "https://romm.example.com/assets/romm/box2d.png");
    CHECK(d->boxArt.box2dBack == "https://romm.example.com/assets/romm/box2d_back.png");
    CHECK(d->boxArt.box2dSide == "https://romm.example.com/assets/romm/box2d_side.png");
    CHECK(d->boxArt.box3dUrl == "https://romm.example.com/assets/romm/box3d.png");
    CHECK(d->boxArt.hasBackArt() && d->boxArt.hasSideArt() && d->boxArt.hasPreRendered3dBox());
    CHECK(d->screenshotUrls.size() == 1);

    // Verify bare ScreenScraper resource paths ("roms/22/...") get prefixed with /assets/romm/resources/
    std::string bareBoxJson = R"({
        "id": 38639,
        "name": "Dragon Ball Z 2-in-1",
        "platform_slug": "gba",
        "ss_metadata": {
            "box2d_path": "roms/22/38639/box2d/box2d.png",
            "box2d_back_path": "roms/22/38639/box2d_back/box2d_back.png",
            "box2d_side_path": "roms/22/38639/box2d_side/box2d_side.png"
        }
    })";
    auto bareD = json_api::parseRomDetail(bareBoxJson, "https://romm.example.com");
    CHECK(bareD.has_value());
    CHECK(bareD->boxArt.box2dFront == "https://romm.example.com/assets/romm/resources/roms/22/38639/box2d/box2d.png");
    CHECK(bareD->boxArt.box2dBack == "https://romm.example.com/assets/romm/resources/roms/22/38639/box2d_back/box2d_back.png");
    CHECK(bareD->boxArt.box2dSide == "https://romm.example.com/assets/romm/resources/roms/22/38639/box2d_side/box2d_side.png");
}

void testZipAndStorageAndSaveSync() {
    std::string tmpBase = "/tmp/romm3ds_test_storage_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(tmpBase);
    StorageManager storage(tmpBase);
    CHECK(storage.ensureDirectories());

    AppSettings s;
    s.serverOrigin = "https://romm.example.com";
    s.username = "testuser";
    s.theme = RommTheme::Crimson;
    s.video.scanlinesEnabled = true;
    CHECK(storage.saveSettings(s));

    auto loaded = storage.loadSettings();
    CHECK(loaded.serverOrigin == s.serverOrigin);
    CHECK(loaded.username == "testuser");
    CHECK(loaded.theme == RommTheme::Crimson);
    CHECK(loaded.video.scanlinesEnabled == true);

    // Test deterministic ZIP creation + reading (3DS multi-file ARCHIVE_USER_SAVEDATA format)
    std::vector<std::pair<std::string, std::vector<uint8_t>>> saveFiles = {
        {"slot1/main.sav", {'S', 'A', 'V', 'E', 1, 2, 3, 4}},
        {"system.dat", {'S', 'Y', 'S', 9, 8, 7}}
    };
    std::vector<uint8_t> zipBytes;
    std::string err;
    CHECK(createZipFromEntries(saveFiles, zipBytes, err));
    CHECK(!zipBytes.empty());
    // Local file header DOS date at offset 12..13 must be valid (0x0021 = 1980-01-01) for Python zipfile brokers
    CHECK(zipBytes.size() >= 14 && zipBytes[12] == 0x21 && zipBytes[13] == 0x00);

    std::vector<std::pair<std::string, std::vector<uint8_t>>> roundTrip;
    CHECK(readZipEntriesFromMemory(zipBytes.data(), zipBytes.size(), roundTrip, err));
    CHECK(roundTrip.size() == 2);
    CHECK(roundTrip[0].first == "slot1/main.sav");
    CHECK(roundTrip[0].second == saveFiles[0].second);
    CHECK(roundTrip[1].first == "system.dat");
    CHECK(roundTrip[1].second == saveFiles[1].second);

    // Test SaveSyncCoordinator negotiated upload via /api/sync/negotiate + /api/sync/sessions/{id}/complete
    MockHttpClient http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example.com");
    SaveSyncCoordinator sync(api, storage);

    std::string saveFile = storage.savePath(101, kDefaultSaveSlot);
    CHECK(StorageManager::writeFileAtomic(saveFile, zipBytes.data(), zipBytes.size()));

    HttpResponse negResp;
    negResp.statusCode = 200;
    negResp.body = R"({"session_id":55,"operations":[{"action":"upload","rom_id":101,"slot":"autosave"}]})";
    http.responses["POST https://romm.example.com/api/sync/negotiate"] = negResp;

    HttpResponse compResp;
    compResp.statusCode = 200;
    compResp.body = R"({"session":{"status":"completed"}})";
    http.responses["POST https://romm.example.com/api/sync/sessions/55/complete"] = compResp;

    auto out = sync.syncSaveFile("dev-1", 101, "Test Game", kDefaultSaveSlot, "3ds-native", saveFile, "save.zip");
    CHECK(out.status == SaveSyncOutcomeStatus::UploadedToServer);
    CHECK(!http.lastParts.empty());
    CHECK(http.lastParts[0].data == zipBytes);

    // Test fetchSavesForRom sorts oldest-first RomM array into newest-first order
    HttpResponse savesListResp;
    savesListResp.statusCode = 200;
    savesListResp.body = R"([
        {"id":723,"rom_id":38666,"file_name":"fe_old.srm","slot":"autosave","emulator":"mgba","updated_at":"2026-12-04T15:59:49+00:00","content_hash":"oldhash"},
        {"id":724,"rom_id":38666,"file_name":"fe_slot1.srm","slot":"slot-1","emulator":"mgba","updated_at":"2026-12-04T16:23:10+00:00","content_hash":"slot1hash"},
        {"id":733,"rom_id":38666,"file_name":"fe_newest.srm","slot":"autosave","emulator":"mgba","updated_at":"2026-12-04T17:18:56+00:00","content_hash":"newhash"}
    ])";
    http.responses["GET https://romm.example.com/api/saves?rom_id=38666"] = savesListResp;

    auto fetched = api.fetchSavesForRom(38666);
    CHECK(fetched.success && fetched.value.size() == 3);
    CHECK(fetched.value[0].saveId == 733);
    CHECK(fetched.value[1].saveId == 724);
    CHECK(fetched.value[2].saveId == 723);

    auto makeResp = [](int code, const std::string& body) {
        HttpResponse r;
        r.statusCode = code;
        r.body = body;
        return r;
    };

    // Test fallback when /api/sync/negotiate returns 404: MUST pull newest autosave (733), NOT oldest (723)!
    http.responses["POST https://romm.example.com/api/sync/negotiate"] = makeResp(404, "Not Found");
    http.responses["GET https://romm.example.com/api/saves/733/content?device_id=dev-1"] = makeResp(200, "NEWEST_SAVE_BYTES");
    http.responses["POST https://romm.example.com/api/saves/733/downloaded?device_id=dev-1"] = makeResp(200, "{}");

    std::string fePath = storage.savePath(38666, kDefaultSaveSlot);
    auto pulled = sync.syncSaveFile("dev-1", 38666, "Fire Emblem", kDefaultSaveSlot, "mgba", fePath, "fe.srm");
    CHECK(pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer);
    std::string feContent;
    CHECK(StorageManager::readFileText(fePath, feContent) && feContent == "NEWEST_SAVE_BYTES");
    auto feRep = storage.findSaveReplica(38666, kDefaultSaveSlot);
    CHECK(feRep.has_value() && feRep->serverSaveId == 733);
    CHECK(feRep->updatedAtIso == "2026-12-04T17:18:56+00:00");

    // Test archival unslotted saves (e.g. Azahar / web): when negotiate has no op for romId & no local save,
    // pull the newest cloud save automatically (1688, NOT 1674)!
    http.responses["POST https://romm.example.com/api/sync/negotiate"] = makeResp(200, R"({"session_id":56,"operations":[]})");
    http.responses["POST https://romm.example.com/api/sync/sessions/56/complete"] = compResp;
    http.responses["GET https://romm.example.com/api/saves?rom_id=38733"] = makeResp(200, R"([
        {"id":1674,"rom_id":38733,"file_name":"old.saves.zip","slot":null,"emulator":"azahar","updated_at":"2026-12-17T20:33:51+00:00"},
        {"id":1688,"rom_id":38733,"file_name":"new.saves.zip","slot":null,"emulator":"azahar","updated_at":"2026-12-17T21:40:47+00:00"}
    ])");
    http.responses["GET https://romm.example.com/api/saves/1688/content?device_id=dev-1"] = makeResp(200, "AZAHAR_NEWEST");
    http.responses["POST https://romm.example.com/api/saves/1688/downloaded?device_id=dev-1"] = makeResp(200, "{}");

    std::string d3Path = storage.savePath(38733, kDefaultSaveSlot) + ".zip";
    auto d3Pulled = sync.syncSaveFile("dev-1", 38733, "7th Dragon III", kDefaultSaveSlot, "3ds-native", d3Path, "save.zip");
    CHECK(d3Pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer);
    std::string d3Content;
    CHECK(StorageManager::readFileText(d3Path, d3Content) && d3Content == "AZAHAR_NEWEST");

    // Verify HTTP Date header clock sync aligns timestamps even if 3DS hardware RTC is wrong (e.g. 2011)
    StorageManager::syncClockFromHttpDate("Sat, 19 Dec 2026 19:50:00 GMT");
    std::string synced = StorageManager::currentIso8601Utc();
    CHECK(synced.rfind("2026-12-19T19:50:", 0) == 0);

    // Verify BIOS checks only apply to systems that actually require BIOS (e.g. Sega CD, NOT Genesis/SMS/GG!)
    CHECK(storage.missingBiosFiles("genesis").empty());
    CHECK(storage.missingBiosFiles("megadrive").empty());
    CHECK(storage.missingBiosFiles("sms").empty());
    CHECK(storage.missingBiosFiles("gamegear").empty());
    CHECK(!storage.missingBiosFiles("segacd").empty());
    CHECK(StorageManager::writeFileAtomic(storage.biosFilePath("bios_CD_U.bin"), "BIOS"));
    CHECK(storage.missingBiosFiles("segacd").empty());

    StorageManager::removeDirectoryRecursive(tmpBase);
}

void testNcsdToCiaSynthesis() {
    // Construct a synthetic decrypted .3ds NCSD header + Partition 0 CXI (0x1000 bytes)
    std::vector<uint8_t> ncsd(0x200, 0);
    std::memcpy(ncsd.data() + 0x100, "NCSD", 4);
    uint64_t titleId = 0x000400000007D600ULL;
    std::memcpy(ncsd.data() + 0x108, &titleId, 8);
    // Partition 0 at media unit 0x20 (0x4000), size 8 units (0x1000 bytes)
    uint32_t p0Off = 0x20, p0Sz = 0x08;
    std::memcpy(ncsd.data() + 0x120, &p0Off, 4);
    std::memcpy(ncsd.data() + 0x124, &p0Sz, 4);
    // Partition 7 (update) should be ignored by parser!
    uint32_t p7Off = 0x30, p7Sz = 0x10;
    std::memcpy(ncsd.data() + 0x120 + 7 * 8, &p7Off, 4);
    std::memcpy(ncsd.data() + 0x124 + 7 * 8, &p7Sz, 4);

    auto info = parseNcsdHeader(ncsd.data(), ncsd.size());
    CHECK(info.valid);
    CHECK(info.titleId == titleId);
    CHECK(info.gamePartitions.size() == 1);
    CHECK(info.gamePartitions[0].index == 0);
    CHECK(info.gamePartitions[0].byteOffset == 0x4000);
    CHECK(info.gamePartitions[0].byteSize == 0x1000);

    // Build synthetic decrypted NCCH partition 0 with ExHeader saveDataSize = 512KB
    std::vector<uint8_t> ncch(0x1000, 0xAB);
    std::memcpy(ncch.data() + 0x100, "NCCH", 4);
    std::memset(ncch.data() + 0x150, 0, 16);
    std::memcpy(ncch.data() + 0x150, "CTR-P-TEST", 10);
    uint32_t exHdrSz = 0x400;
    std::memcpy(ncch.data() + 0x180, &exHdrSz, 4);
    ncch[0x188 + 7] = 0x04; // NoCrypto (decrypted)
    uint32_t saveSize = 512 * 1024;
    std::memcpy(ncch.data() + 0x200 + 0x1C0, &saveSize, 4);

    std::string err;
    CHECK(inspectNcchHeader(ncch.data(), ncch.size(), info.gamePartitions[0], err));
    CHECK(info.gamePartitions[0].isDecrypted);
    CHECK(info.gamePartitions[0].saveDataSize == 512 * 1024);
    CHECK(info.gamePartitions[0].productCode == "CTR-P-TEST");

    // Verify patchNcchForSdCia sets SDApplication flag (0x02 at ExHeader+0x0D) and updates ExHeader SHA-256 at NCCH+0x160
    ncch[0x200 + 0x0D] = 0x01;
    CHECK(patchNcchForSdCia(ncch.data(), ncch.size()));
    CHECK((ncch[0x200 + 0x0D] & 0x02) != 0);
    auto expectedExHash = Sha256Hasher::hash(ncch.data() + 0x200, 0x400);
    CHECK(std::memcmp(ncch.data() + 0x160, expectedExHash.data(), 32) == 0);

    info.gamePartitions[0].sha256 = Sha256Hasher::hash(ncch.data(), ncch.size());
    info.gamePartitions[0].hasHash = true;

    CiaMetadataPackage pkg;
    CHECK(buildCiaMetadata(info, pkg, err));
    CHECK(looksLikeCiaHeader(pkg.ciaHeader.data(), pkg.ciaHeader.size()));
    CHECK(pkg.certChain.empty()); // certChainSize=0 uses console CTRNAND certs.db
    CHECK(pkg.ticket.size() == 0x350);
    // Ticket v1 content index entry: index_offset @ 0x2CC..0x2CF MUST be 0, bitmask @ 0x2D0..0x34F = 0xFF!
    CHECK(pkg.ticket[0x2CC] == 0x00 && pkg.ticket[0x2CD] == 0x00 &&
          pkg.ticket[0x2CE] == 0x00 && pkg.ticket[0x2CF] == 0x00);
    CHECK(pkg.ticket[0x2D0] == 0xFF && pkg.ticket[0x34F] == 0xFF);
    CHECK(pkg.tmd.size() == 0xB04 + 0x30);

    // Also verify optional custom 0xA00-byte cert chain pass-through
    std::vector<uint8_t> dummyCerts(0xA00, 0x42);
    CiaMetadataPackage pkgWithCert;
    CHECK(buildCiaMetadata(info, pkgWithCert, err, &dummyCerts));
    CHECK(pkgWithCert.certChain.size() == 0xA00);
    // Verify TMD saveDataSize at offset 0x19A matches 512KB
    uint32_t tmdSaveSz = 0;
    std::memcpy(&tmdSaveSz, pkg.tmd.data() + 0x19A, 4);
    CHECK(tmdSaveSz == 512 * 1024);

    std::vector<uint8_t> fullCia;
    bool ok = streamSynthesizedCia(
        info,
        pkg,
        [&](const uint8_t* data, size_t len) {
            fullCia.insert(fullCia.end(), data, data + len);
            return true;
        },
        [&](const NcsdPartitionInfo&, const CiaWriteFn& sink) {
            return sink(ncch.data(), ncch.size());
        },
        err
    );
    CHECK(ok);
    CHECK(fullCia.size() == pkg.totalCiaSize);
}

void testQrCodeEncoder() {
    QrMatrix qr;
    CHECK(encodeQrCode("https://romm.example.com/device?code=ABCD-1234", qr));
    CHECK(qr.size >= 29 && qr.size <= 57);
    // Verify top-left 7x7 finder pattern border is dark
    for (int i = 0; i < 7; ++i) {
        CHECK(qr.at(i, 0));
        CHECK(qr.at(0, i));
        CHECK(qr.at(i, 6));
        CHECK(qr.at(6, i));
    }
    // Center 3x3 of finder pattern is dark
    CHECK(qr.at(3, 3));
}

void testStreamingProtocolAndNalSplit() {
    std::string cfgJson = R"({
        "enabled": true,
        "containers": [
            {"platform":"ngc","host":"/streaming-4","label":"Dolphin","emulator":"dolphin","supports_live_states":true,"capabilities":{"max_slots":7,"has_autosave":true}},
            {"platform":"ps2","host":"/streaming-4","label":"PCSX2","emulator":"pcsx2","supports_live_states":true,"capabilities":{"max_slots":9}}
        ]
    })";
    StreamingConfig cfg;
    CHECK(streaming::parseStreamingConfig(cfgJson, cfg));
    CHECK(cfg.enabled);
    CHECK(cfg.isPlatformStreamable("ngc"));
    CHECK(cfg.isPlatformStreamable("ps2"));
    CHECK(!cfg.isPlatformStreamable("atari2600"));
    CHECK(cfg.containerForPlatform("ngc")->capabilities.maxSlots == 7);

    std::string room = streaming::resolveRoomUrl("https://romm.example.com", "/streaming-4/?token=abc");
    CHECK(room == "https://romm.example.com/streaming-4/?token=abc");
    CHECK(streaming::buildSessionContextUrl(room) == "https://romm.example.com/streaming-4/api/session/context?token=abc");
    CHECK(streaming::buildMediaWsUrl(room, "stream/") == "wss://romm.example.com/streaming-4/stream/api/websockets");
    auto wsParsed = streaming::parseWebSocketUrl("wss://romm.example.com/streaming-4/stream/api/websockets");
    CHECK(wsParsed.valid && wsParsed.useTls && wsParsed.port == 443 && wsParsed.host == "romm.example.com");
    CHECK(streaming::buildSubprotocolHeader("tok+1/2=").rfind("selkies, selkies.token.", 0) == 0);

    // Test 0x04 H.264 Selkies binary packet + Annex-B NAL unit splitting for 3DS mvdstd (3-byte 00 00 01 prefix)
    std::vector<uint8_t> pkt = {
        0x04, 0x01, 0x00, 0x2A, 0x00, 0x00, 0x01, 0x90, 0x00, 0xF0, 0x00, 0x00, // frame 42, 400x240
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1E,                         // 4-byte SPS
        0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,                         // 4-byte PPS
        0x00, 0x00, 0x01,       0x65, 0x88, 0x84                                // 3-byte IDR
    };
    SelkiesVideoPacket vp;
    CHECK(streaming::parseVideoPacket(pkt.data(), pkt.size(), vp));
    CHECK(vp.kind == SelkiesVideoKind::H264Frame);
    CHECK(vp.frameId == 42 && vp.width == 400 && vp.height == 240);
    auto nalus = streaming::splitAnnexBNalUnitsForMvd(vp.payload, vp.payloadSize);
    CHECK(nalus.size() == 3);
    CHECK(nalus[0][0] == 0x00 && nalus[0][1] == 0x00 && nalus[0][2] == 0x01 && nalus[0][3] == 0x67);
    CHECK(nalus[1][0] == 0x00 && nalus[1][1] == 0x00 && nalus[1][2] == 0x01 && nalus[1][3] == 0x68);
    CHECK(nalus[2][0] == 0x00 && nalus[2][1] == 0x00 && nalus[2][2] == 0x01 && nalus[2][3] == 0x65);

    // Test 0x01 Opus audio packet (non-redundant & redundant)
    std::vector<uint8_t> opusSimple = {0x01, 0x00, 0xAA, 0xBB, 0xCC};
    const uint8_t* opPtr = nullptr;
    size_t opLen = 0;
    CHECK(streaming::unpackOpusPacket(opusSimple.data(), opusSimple.size(), opPtr, opLen));
    CHECK(opLen == 3 && opPtr[0] == 0xAA);

    std::string settingsCmd = streaming::buildSettingsCommand(400, 240, 60, 2000, true);
    CHECK(settingsCmd.rfind("SETTINGS,{", 0) == 0);
    CHECK(settingsCmd.find("\"x264enc\"") != std::string::npos);
    CHECK(streaming::buildGamepadButtonCommand(0, 1, 1.0f) == "js,b,0,1,1.000");
}

void testWebRtcProtocolStack() {
    // 1. SDP Offer parsing + BUNDLE Answer generation
    const std::string offerSdp =
        "v=0\r\n"
        "o=- 12345 2 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE video0 audio1 data2\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 96 102\r\n"
        "c=IN IP4 0.0.0.0\r\n"
        "a=ice-ufrag:srvUfrag\r\n"
        "a=ice-pwd:srvSecretPassword123456\r\n"
        "a=fingerprint:sha-256 AA:BB:CC:DD\r\n"
        "a=setup:actpass\r\n"
        "a=mid:video0\r\n"
        "a=sendonly\r\n"
        "a=rtpmap:96 VP8/90000\r\n"
        "a=rtpmap:102 H264/90000\r\n"
        "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
        "a=ssrc:11223344 cname:selkies\r\n"
        "a=candidate:1 1 udp 2113937151 10.0.0.50 54321 typ host\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
        "a=mid:audio1\r\n"
        "a=rtpmap:111 opus/48000/2\r\n"
        "a=ssrc:55667788 cname:selkies\r\n"
        "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
        "a=mid:data2\r\n"
        "a=sctp-port:5000\r\n";

    webrtc::ParsedSdpOffer offer;
    CHECK(webrtc::parseSdpOffer(offerSdp, offer));
    CHECK(offer.valid);
    CHECK(offer.remoteUfrag == "srvUfrag");
    CHECK(offer.remotePwd == "srvSecretPassword123456");
    CHECK(offer.videoH264Pt == 102);
    CHECK(offer.audioOpusPt == 111);
    CHECK(offer.videoSsrc == 11223344u);
    CHECK(offer.sctpPort == 5000);
    CHECK(offer.candidates.size() == 1);
    CHECK(offer.candidates[0].ip == "10.0.0.50" && offer.candidates[0].port == 54321);

    std::string ans = webrtc::buildSdpAnswer(offer, "locU", "locPassword123456789012", "11:22:33:44", "10.0.0.12", 40123);
    CHECK(ans.find("a=group:BUNDLE video0 audio1 data2") != std::string::npos);
    CHECK(ans.find("a=setup:active") != std::string::npos);
    CHECK(ans.find("a=rtpmap:102 H264/90000") != std::string::npos);
    CHECK(ans.find("a=rtpmap:111 opus/48000/2") != std::string::npos);
    CHECK(ans.find("a=sctp-port:5000") != std::string::npos);

    CHECK(webrtc::buildSignalingWsUrl("https://romm.example.com/streaming-4/?token=x", "stream/") ==
          "wss://romm.example.com/streaming-4/stream/api/webrtc/signaling/");

    // 2. STUN Binding Request & Response round-trip
    std::array<uint8_t, 12> tx = {1,2,3,4,5,6,7,8,9,10,11,12};
    auto stunReq = webrtc::buildStunBindingRequest(tx, "srvUfrag", "locU", "srvSecretPassword123456", 0x123456789ABCDEF0ULL, true, true);
    auto parsedReq = webrtc::parseStunPacket(stunReq.data(), stunReq.size());
    CHECK(parsedReq.type == webrtc::StunPacketType::BindingRequest);
    CHECK(parsedReq.username == "srvUfrag:locU");

    auto stunResp = webrtc::buildStunBindingResponse(tx, 0x0A000032u, 54321, "locPassword123456789012");
    auto parsedResp = webrtc::parseStunPacket(stunResp.data(), stunResp.size());
    CHECK(parsedResp.type == webrtc::StunPacketType::BindingSuccessResponse);
    CHECK(parsedResp.hasXorMapped && parsedResp.mappedIpv4Be == 0x0A000032u && parsedResp.mappedPort == 54321);

    // 3. SRTP AES-128-CM + HMAC-SHA1-80 round-trip & tamper rejection (must NOT corrupt ROC!)
    const uint8_t mKey[16]  = {0xE1,0xF9,0x7A,0x0D,0x3E,0x01,0x8B,0xE0,0xD6,0x4F,0xA3,0x2C,0x06,0xDE,0x41,0x39};
    const uint8_t mSalt[14] = {0x0E,0xC6,0x75,0xAD,0x49,0x8A,0xFE,0xEB,0xB6,0x96,0x0B,0x3A,0xAB,0xE6};
    webrtc::SrtpContext srtpA, srtpB;
    CHECK(srtpA.init(mKey, mSalt) && srtpB.init(mKey, mSalt));
    std::vector<uint8_t> rtpPlain = {
        0x80, 0xE6, 0x00, 0x07, 0x00, 0x01, 0x5F, 0x90, 0x12, 0x34, 0x56, 0x78, // RTP hdr (PT=102, M=1, seq=7)
        0x65, 0x88, 0x84, 0x21, 0x43, 0x65, 0x87, 0x99                          // payload
    };
    std::vector<uint8_t> origPayload(rtpPlain.begin() + 12, rtpPlain.end());
    auto srtpPkt = srtpA.protectRtp(rtpPlain.data(), rtpPlain.size());
    CHECK(srtpPkt.size() == rtpPlain.size() + 10);
    CHECK(std::vector<uint8_t>(srtpPkt.begin() + 12, srtpPkt.begin() + 20) != origPayload);

    // Tampered tag or spoofed wraparound seq must fail authentication WITHOUT advancing ROC!
    {
        auto bad = srtpPkt;
        bad.back() ^= 0x01;
        webrtc::RtpHeaderInfo badInfo;
        CHECK(!srtpB.unprotectRtp(bad.data(), bad.size(), badInfo));
    }
    webrtc::RtpHeaderInfo info2;
    CHECK(srtpB.unprotectRtp(srtpPkt.data(), srtpPkt.size(), info2));
    CHECK(info2.payloadType == 102 && info2.marker && info2.seq == 7 && info2.payloadLen == 8);
    CHECK(std::vector<uint8_t>(srtpPkt.begin() + 12, srtpPkt.begin() + 20) == origPayload);
    // Spoofed packet with seq=0 (diff < -32768 from seq=40000) & bad tag must not advance ROC
    {
        std::vector<uint8_t> rtp40k = rtpPlain;
        rtp40k[2] = 0x9C; rtp40k[3] = 0x40; // seq=40000
        auto p40k = srtpA.protectRtp(rtp40k.data(), rtp40k.size());
        CHECK(srtpB.unprotectRtp(p40k.data(), p40k.size(), info2));
        std::vector<uint8_t> spoof = rtpPlain;
        spoof[2] = 0x00; spoof[3] = 0x01; // seq=1 -> diff=-39999 < -32768
        spoof.resize(spoof.size() + 10, 0xAA);
        CHECK(!srtpB.unprotectRtp(spoof.data(), spoof.size(), info2));
        // Subsequent valid packet seq=40001 must still decrypt cleanly with ROC=0!
        std::vector<uint8_t> rtp40k1 = rtpPlain;
        rtp40k1[2] = 0x9C; rtp40k1[3] = 0x41;
        auto p40k1 = srtpA.protectRtp(rtp40k1.data(), rtp40k1.size());
        CHECK(srtpB.unprotectRtp(p40k1.data(), p40k1.size(), info2));
        CHECK(std::vector<uint8_t>(p40k1.begin() + 12, p40k1.begin() + 20) == origPayload);
    }

    auto pli = webrtc::buildRtcpPli(0x1111u, 0x12345678u);
    auto srtcpPli = srtpA.protectRtcp(pli.data(), pli.size());
    CHECK(srtcpPli.size() == pli.size() + 4 + 10);

    // 4. RFC 6184 H.264 Depacketizer: STAP-A (SPS+PPS) + FU-A (IDR)
    webrtc::H264RtpDepacketizer dep;
    std::vector<std::vector<uint8_t>> nalus;
    std::vector<uint8_t> stapA = {24, 0, 3, 0x67, 0x42, 0x00, 0, 2, 0x68, 0xCE};
    dep.pushRtpPayload(stapA.data(), stapA.size(), 10, nalus);
    CHECK(nalus.size() == 2);
    CHECK(nalus[0][0] == 0 && nalus[0][1] == 0 && nalus[0][2] == 1 && nalus[0][3] == 0x67);
    CHECK(nalus[1][0] == 0 && nalus[1][1] == 0 && nalus[1][2] == 1 && nalus[1][3] == 0x68);

    nalus.clear();
    std::vector<uint8_t> fuStart = {0x7C, 0x85, 0xAA, 0xBB}; // FU-A start, IDR (type 5)
    std::vector<uint8_t> fuEnd   = {0x7C, 0x45, 0xCC, 0xDD}; // FU-A end
    dep.pushRtpPayload(fuStart.data(), fuStart.size(), 11, nalus);
    CHECK(nalus.empty());
    dep.pushRtpPayload(fuEnd.data(), fuEnd.size(), 12, nalus);
    CHECK(nalus.size() == 1 && nalus[0].size() == 8);
    CHECK(nalus[0][3] == 0x65 && nalus[0][4] == 0xAA && nalus[0][7] == 0xDD);

    // 4b. H.264 SPS dimension parser (standard 1280x720 Baseline SPS)
    const uint8_t sps720p[] = {
        0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x1F, 0xD9, 0x00, 0x50, 0x05, 0xBB, 0x01, 0x10
    };
    int sw = 0, sh = 0;
    CHECK(webrtc::parseH264SpsDimensions(sps720p, sizeof(sps720p), sw, sh));
    CHECK(sw == 1280 && sh == 720);

    // 5. SCTP + DCEP WebRTC DataChannel handshake & UTF-8 text exchange
    webrtc::SctpDataChannel clientDc, serverDc;
    clientDc.reset(5000, 5000);
    serverDc.reset(5000, 5000);
    std::vector<std::vector<uint8_t>> replies;
    std::vector<std::string> texts;

    auto initPkt = clientDc.buildInit();
    serverDc.onIncomingPacket(initPkt.data(), initPkt.size(), replies, texts);
    CHECK(replies.size() == 1); // INIT-ACK
    auto initAck = replies[0]; replies.clear();
    clientDc.onIncomingPacket(initAck.data(), initAck.size(), replies, texts);
    CHECK(replies.size() == 1); // COOKIE-ECHO
    auto cookieEcho = replies[0]; replies.clear();
    serverDc.onIncomingPacket(cookieEcho.data(), cookieEcho.size(), replies, texts);
    CHECK(serverDc.isAssociated() && replies.size() == 1); // COOKIE-ACK
    auto cookieAck = replies[0]; replies.clear();
    clientDc.onIncomingPacket(cookieAck.data(), cookieAck.size(), replies, texts);
    CHECK(clientDc.isAssociated());

    auto openPkt = serverDc.buildOpenChannel(0, "input");
    clientDc.onIncomingPacket(openPkt.data(), openPkt.size(), replies, texts);
    CHECK(clientDc.isChannelOpen());
    auto gpPkt = clientDc.buildSendText("js,b,0,1,1.000");
    replies.clear(); texts.clear();
    serverDc.onIncomingPacket(gpPkt.data(), gpPkt.size(), replies, texts);
    CHECK(texts.size() == 1 && texts[0] == "js,b,0,1,1.000");
}

void testUnslottedAzaharAndConflictTimestamps() {
    struct MockSyncHttp : IHttpClient {
        std::string lastNegotiateBody;
        std::string lastUploadUrl;
        std::string lastFavMethod;
        std::string lastFavUrl;
        std::string lastFavBody;
        bool returnConflict = false;

        void setBearerToken(const std::string&) override {}
        void setSessionCookie(const std::string&) override {}
        void setAllowInsecureTls(bool) override {}
        void setCaBundlePath(const std::string&) override {}
        std::string sessionCookie() const override { return {}; }

        HttpResponse execute(const HttpRequest& req) override {
            HttpResponse r;
            r.statusCode = 200;
            if (req.url.find("sync/negotiate") != std::string::npos) {
                lastNegotiateBody = req.body;
                if (returnConflict) {
                    r.body = R"({"session_id":7,"operations":[{"action":"conflict","rom_id":42,"save_id":99,"file_name":"Pokemon.saves.zip","slot":null,"emulator":"azahar","server_updated_at":"2026-12-20T18:00:00Z","server_content_hash":"deadbeef","reason":"diverged"}]})";
                } else {
                    r.body = R"({"session_id":8,"operations":[{"action":"upload","rom_id":42,"save_id":0,"file_name":"Pokemon.saves.zip","slot":null,"emulator":"azahar"}]})";
                }
            } else if (req.url.find("/api/collections/77/roms") != std::string::npos) {
                lastFavMethod = req.method;
                lastFavUrl = req.url;
                lastFavBody = req.body;
                r.body = R"({"id":77,"name":"Favorites","is_favorite":true,"rom_ids":[42]})";
            } else if (req.url.find("/api/collections") != std::string::npos) {
                r.body = R"([{"id":77,"name":"Favorites","is_favorite":true,"rom_ids":[]}])";
            } else {
                r.body = "{}";
            }
            return r;
        }
        HttpResponse uploadMultipart(const std::string& url, const std::map<std::string, std::string>&, const std::vector<MultipartPart>&, int) override {
            lastUploadUrl = url;
            HttpResponse r;
            r.statusCode = 200;
            r.body = R"({"id":101,"rom_id":42,"file_name":"Pokemon.saves.zip","emulator":"azahar","updated_at":"2026-12-20T18:05:00Z"})";
            return r;
        }
        HttpResponse downloadToFile(const std::string&, const std::string&, const TransferProgressFn&, int64_t, int64_t) override { return {}; }
        HttpResponse downloadStream(const std::string&, const StreamChunkFn&, const TransferProgressFn&, int64_t, int64_t) override { return {}; }
    };

    std::string tmpBase = "/tmp/romm3ds_unslotted_test_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(tmpBase);
    StorageManager storage(tmpBase);
    storage.ensureDirectories();
    std::string localZip = storage.savePath(42, kDefaultSaveSlot) + ".zip";
    CHECK(StorageManager::writeFileAtomic(localZip, "PK_DUMMY_SAVE"));

    MockSyncHttp mock;
    RommApiClient api(mock);
    api.setOrigin("https://romm.example.com");
    SaveSyncCoordinator sync(api, storage);

    // 1. Unslotted Azahar Compat upload must omit slot= from negotiate and POST /api/saves
    auto upRes = sync.syncSaveFile(
        "dev-1", 42, "Pokemon", kUnslottedSaveSlot, "azahar", localZip,
        "Pokemon.saves.zip", "2026-12-20T17:30:00Z"
    );
    CHECK(upRes.status == SaveSyncOutcomeStatus::UploadedToServer);
    CHECK(mock.lastNegotiateBody.find("\"slot\"") == std::string::npos);
    CHECK(mock.lastUploadUrl.find("slot=") == std::string::npos);
    CHECK(mock.lastUploadUrl.find("emulator=azahar") != std::string::npos);

    // 2. Conflict must preserve real localUpdatedAtOverride so UI identifies Cloud as newer
    mock.returnConflict = true;
    CHECK(StorageManager::writeFileAtomic(localZip, "PK_MODIFIED_SAVE"));
    auto cfRes = sync.syncSaveFile(
        "dev-1", 42, "Pokemon", kUnslottedSaveSlot, "azahar", localZip,
        "Pokemon.saves.zip", "2026-12-20T17:30:00Z"
    );
    CHECK(cfRes.status == SaveSyncOutcomeStatus::ConflictNeedsChoice);
    CHECK(cfRes.conflict.localUpdatedAt == "2026-12-20T17:30:00Z");
    CHECK(cfRes.conflict.serverUpdatedAt == "2026-12-20T18:00:00Z");
    CHECK(cfRes.conflict.slot == kUnslottedSaveSlot);

    // 2b. Untracked local save (e.g. fresh empty .sav on a second console with no prior replica)
    //     must NEVER silently overwrite an existing cloud save even if negotiate returns "upload"!
    {
        std::string dsSav = storage.savePath(24556, kDefaultSaveSlot);
        CHECK(StorageManager::writeFileAtomic(dsSav, "EMPTY_NEW_SAVE"));

        struct UntrackedGuardHttp : IHttpClient {
            int uploads = 0;
            std::string existingSavesJson;
            void setBearerToken(const std::string&) override {}
            void setSessionCookie(const std::string&) override {}
            void setAllowInsecureTls(bool) override {}
            void setCaBundlePath(const std::string&) override {}
            std::string sessionCookie() const override { return {}; }
            HttpResponse execute(const HttpRequest& req) override {
                HttpResponse r;
                r.statusCode = 200;
                if (req.url.find("sync/negotiate") != std::string::npos) {
                    r.body = R"({"session_id":91,"operations":[{"action":"upload","rom_id":24556,"save_id":0,"file_name":"NSMB.sav","slot":"autosave","emulator":"nds-bootstrap"}]})";
                } else if (req.url.find("/api/saves?rom_id=24556") != std::string::npos) {
                    r.body = existingSavesJson;
                } else {
                    r.body = "{}";
                }
                return r;
            }
            HttpResponse uploadMultipart(const std::string&, const std::map<std::string, std::string>&, const std::vector<MultipartPart>&, int) override {
                ++uploads;
                HttpResponse r;
                r.statusCode = 200;
                r.body = R"({"id":1850,"rom_id":24556,"file_name":"NSMB.sav","slot":"autosave","emulator":"nds-bootstrap","updated_at":"2026-12-23T09:00:00Z"})";
                return r;
            }
            HttpResponse downloadToFile(const std::string&, const std::string&, const TransferProgressFn&, int64_t, int64_t) override { return {}; }
            HttpResponse downloadStream(const std::string&, const StreamChunkFn&, const TransferProgressFn&, int64_t, int64_t) override { return {}; }
        };

        UntrackedGuardHttp guardHttp;
        guardHttp.existingSavesJson = R"([{"id":1842,"rom_id":24556,"file_name":"NSMB.sav","slot":"autosave","emulator":"nds-bootstrap","updated_at":"2026-12-23T02:57:33+00:00","content_hash":"d615745c637219e62841f7707a3e971f"}])";
        RommApiClient guardApi(guardHttp);
        guardApi.setOrigin("https://romm.example.com");
        SaveSyncCoordinator guardSync(guardApi, storage);

        auto res = guardSync.syncSaveFile("dev-n3ds", 24556, "New Super Mario Bros.", kDefaultSaveSlot, "nds-bootstrap", dsSav, "NSMB.sav");
        CHECK(res.status == SaveSyncOutcomeStatus::ConflictNeedsChoice);
        CHECK(res.conflict.serverSaveId == 1842);
        CHECK(guardHttp.uploads == 0);

        // Once the device HAS a matching local replica (normal synced play), subsequent edits auto-upload cleanly.
        SaveReplicaRecord known;
        known.romId = 24556;
        known.slot = kDefaultSaveSlot;
        known.emulator = "nds-bootstrap";
        known.localPath = dsSav;
        known.fileName = "NSMB.sav";
        known.contentMd5 = "d615745c637219e62841f7707a3e971f";
        known.serverSaveId = 1842;
        known.serverContentHash = "d615745c637219e62841f7707a3e971f";
        known.updatedAtIso = "2026-12-23T02:57:33+00:00";
        storage.upsertSaveReplica(known);

        auto res2 = guardSync.syncSaveFile("dev-n3ds", 24556, "New Super Mario Bros.", kDefaultSaveSlot, "nds-bootstrap", dsSav, "NSMB.sav");
        CHECK(res2.status == SaveSyncOutcomeStatus::UploadedToServer);
        CHECK(guardHttp.uploads == 1);
    }

    // 3. Favorites toggle uses POST / DELETE /api/collections/{id}/roms with {"rom_ids":[id]}
    auto favAdd = api.toggleFavoriteCollection(42, true);
    CHECK(favAdd.success);
    CHECK(mock.lastFavMethod == "POST");
    CHECK(mock.lastFavBody.find("42") != std::string::npos);
    auto favDel = api.toggleFavoriteCollection(42, false);
    CHECK(favDel.success);
    CHECK(mock.lastFavMethod == "DELETE");

    // 4. Local LaunchBox box2d_side_path must take priority over remote ScreenScraper box2d_side_url,
    //    and LaunchBox images[] ("Box - Spine") acts as fallback when no path/url is present!
    {
        std::string genJson = R"({
            "id": 23158, "name": "Sonic the Hedgehog", "platform_slug": "genesis",
            "ss_metadata": {
                "box2d_side_url": "https://neoclone.screenscraper.fr/remote-side.png"
            },
            "launchbox_metadata": {
                "box2d_path": "roms/24/23158/box2d/box2d.png",
                "box2d_side_path": "roms/24/23158/box2d_side/box2d_side.png"
            }
        })";
        auto gd = json_api::parseRomDetail(genJson, "https://romm.example.com");
        CHECK(gd.has_value());
        CHECK(gd->boxArt.box2dSide == "https://romm.example.com/assets/romm/resources/roms/24/23158/box2d_side/box2d_side.png");

        std::string lbImgsJson = R"({
            "id": 23154, "name": "Sonic 3D Blast", "platform_slug": "genesis",
            "launchbox_metadata": {
                "images": [
                    {"type": "Box - Spine", "region": "Europe", "url": "https://images.launchbox-app.com/eu-spine.png"},
                    {"type": "Box - Spine", "region": "North America", "url": "https://images.launchbox-app.com/na-spine.png"}
                ]
            }
        })";
        auto ld = json_api::parseRomDetail(lbImgsJson, "https://romm.example.com");
        CHECK(ld.has_value());
        CHECK(ld->boxArt.box2dSide == "https://images.launchbox-app.com/na-spine.png");
    }

    // 5. Verify crash-safe config.json.bak recovery + per-platform StreamButtonMapping persistence
    {
        AppSettings s;
        s.serverOrigin = "https://romm.example.com";
        s.username = "tester";
        s.bearerToken = "tok_persist_123";
        s.preferGpspOnNew3ds = false;
        s.preferSnes9x2002OnNew3ds = false;
        s.streamMappings["ngc"] = StreamButtonMapping::presetGameCube();
        StreamButtonMapping ps2Map = StreamButtonMapping::presetXbox();
        ps2Map.mapSelect = 10; // L3
        ps2Map.mapZR = 11;     // R3
        s.streamMappings["ps2"] = ps2Map;
        CHECK(storage.saveSettings(s));
        CHECK(storage.saveSettings(s));
        CHECK(StorageManager::writeFileAtomic(storage.configPath(), "{corrupt_partial_write"));
        auto recovered = storage.loadSettings();
        CHECK(recovered.serverOrigin == "https://romm.example.com");
        CHECK(recovered.bearerToken == "tok_persist_123");
        CHECK(recovered.preferGpspOnNew3ds == false);
        CHECK(recovered.preferSnes9x2002OnNew3ds == false);
        CHECK(recovered.streamMappings.count("ngc") == 1);
        CHECK(recovered.streamMappings["ngc"].mapA == 0);
        CHECK(recovered.streamMappings["ngc"].mapB == 2);
        CHECK(recovered.streamMappings["ngc"].mapZR == 5);
        CHECK(recovered.streamMappings.count("ps2") == 1);
        CHECK(recovered.streamMappings["ps2"].mapSelect == 10);
        CHECK(recovered.streamMappings["ps2"].mapZR == 11);
    }

    StorageManager::removeDirectoryRecursive(tmpBase);
}

void testRomVariantMatching() {
    // Exact real-world regression: Super Mario 64 DS (USA) (Rev 1).nds must NEVER match Demo/Kiosk or Rev 0!
    const std::string localRev1 = "Super Mario 64 DS (USA) (Rev 1)";
    float scDemo = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Demo) (Kiosk).zip", localRev1, "SM64DS");
    float scRev1 = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Rev 1).zip", localRev1, "SM64DS");
    float scRev0 = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA).zip", localRev1, "SM64DS");
    float scJpn  = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (Japan) (Rev 1).zip", localRev1, "SM64DS");
    CHECK(scDemo == 0.0f);
    CHECK(scRev1 >= 2.0f);
    CHECK(scRev0 == 0.0f);
    CHECK(scJpn  == 0.0f);

    // Cleanly renamed local ROM (no parenthetical tags) must still reject Demo/Kiosk and prefer base release over Rev 1
    const std::string localClean = "Super Mario 64 DS";
    float cDemo = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Demo) (Kiosk).zip", localClean);
    float cRev0 = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA).zip", localClean);
    float cRev1 = scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Rev 1).zip", localClean);
    CHECK(cDemo == 0.0f);
    CHECK(cRev0 > cRev1);
    CHECK(cRev1 >= 0.80f);

    // Local Demo/Kiosk ROM matches Demo/Kiosk and rejects retail
    const std::string localDemo = "Super Mario 64 DS (USA) (Demo) (Kiosk)";
    CHECK(scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Demo) (Kiosk).zip", localDemo) >= 2.0f);
    CHECK(scoreNdsRomMatch("Super Mario 64 DS", "Super Mario 64 DS (USA) (Rev 1).zip", localDemo) == 0.0f);

    // 3DS variant compatibility & CTR product-code region bonus
    CHECK(!are3dsVariantTagsCompatible("Pokemon Sun", "Pokemon Sun (USA) (Special Demo).cia", "Pokemon Sun", "Pokemon Sun"));
    CHECK(are3dsVariantTagsCompatible("Pokemon Sun", "Pokemon Sun (USA).cia", "Pokemon Sun", "Pokemon Sun"));
    CHECK(are3dsVariantTagsCompatible("Pokemon Sun Demo", "Pokemon Sun (USA) (Demo).cia", "Pokemon Sun Demo", "Pokemon Sun Special Demo"));
    CHECK(regionBonusFor3dsProductCode("Pokemon Sun (USA).cia", "CTR-P-BNDE") > 0.0f);
    CHECK(regionBonusFor3dsProductCode("Pokemon Sun (Europe).cia", "CTR-P-BNDE") < 0.0f);

    // CachedRomRecord::fsName round-trip persistence & SD cache size accounting (roms + covers, excluding 3DS/DS)
    std::string tmpBase = "/tmp/romm3ds_fsname_test_" + std::to_string(getpid());
    StorageManager::removeDirectoryRecursive(tmpBase);
    StorageManager storage(tmpBase);
    storage.ensureDirectories();
    CachedRomRecord rec;
    rec.romId = 25014;
    rec.title = "Super Mario 64 DS";
    rec.fsName = "Super Mario 64 DS (USA) (Rev 1).zip";
    rec.platformSlug = "nds";
    rec.localPath = "sdmc:/roms/nds/Super Mario 64 DS (USA) (Rev 1).nds";
    rec.fileSizeBytes = 64 * 1024 * 1024;
    rec.isInstalledNds = true;
    CHECK(storage.upsertCachedRom(rec));

    CachedRomRecord retro;
    retro.romId = 21713;
    retro.title = "Pokemon Emerald";
    retro.platformSlug = "gba";
    retro.fileSizeBytes = 4096;
    CHECK(storage.upsertCachedRom(retro));

    CHECK(StorageManager::writeFileAtomic(storage.coverCacheDir() + "/sample.p3d", std::string(1024, 'A')));
    CHECK(storage.totalRomCacheBytes() == 4096);
    CHECK(storage.totalCoverCacheBytes() == 1024);
    CHECK(storage.totalSdCacheBytes() == 5120);
    {
        StorageManager storage2(tmpBase);
        CHECK(!storage2.hasCachedCoverCacheBytes());
        storage2.loadSavedCoverCacheBytes();
        CHECK(storage2.hasCachedCoverCacheBytes());
        CHECK(storage2.cachedCoverCacheBytes() == 1024);
    }

    // Automatic cover-cache cap pruning & Clear Cover Cache
    CHECK(StorageManager::writeFileAtomic(storage.coverCacheDir() + "/sample2.p3d", std::string(2048, 'B')));
    storage.addCoverCacheBytes(2048);
    CHECK(storage.cachedCoverCacheBytes() == 3072);
    int64_t freed = storage.pruneCoverCacheIfNeeded(2500);
    CHECK(freed > 0);
    CHECK(storage.cachedCoverCacheBytes() <= 2000);
    CHECK(storage.clearCoverCache());
    CHECK(storage.cachedCoverCacheBytes() == 0);
    CHECK(storage.totalCoverCacheBytes() == 0);

    // Regression: sequel / edition titles must NEVER cross-match, and whole-word demo checks
    // must allow retail titles containing substrings like "Trials" or "Demon"!
    CHECK(scoreRomTitleSimilarity("Pokemon Black Version", "Pokemon Black Version 2") == 0.0f);
    CHECK(scoreRomTitleSimilarity("New Super Mario Bros.", "New Super Mario Bros. 2") == 0.0f);
    CHECK(scoreRomTitleSimilarity("Final Fantasy II", "Final Fantasy III") == 0.0f);
    CHECK(scoreRomTitleSimilarity("Shin Megami Tensei IV", "Shin Megami Tensei IV: Apocalypse") == 0.0f);
    CHECK(are3dsVariantTagsCompatible(
        "Phoenix Wright: Ace Attorney - Trials and Tribulations",
        "Phoenix Wright - Ace Attorney - Trials and Tribulations (USA).3ds",
        "Ace Attorney", "Phoenix Wright: Trials and Tribulations"));
    CHECK(are3dsVariantTagsCompatible(
        "Demon King Box", "Demon King Box (USA).3ds", "Demon King", "Demon King Box"));

    // Regression: ZIP reader must reject CRC-32 corruption
    {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> src = {{"save.dat", {'A','B','C','D','E'}}};
        std::vector<uint8_t> zbytes;
        std::string zerr;
        CHECK(createZipFromEntries(src, zbytes, zerr));
        // Flip one byte inside the stored payload to trigger CRC mismatch
        zbytes[30 + 8] ^= 0xFF;
        std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
        CHECK(!readZipEntriesFromMemory(zbytes.data(), zbytes.size(), out, zerr));
    }

    CHECK(storage.clearRomCache());
    auto loaded = storage.findCachedRom(25014);
    CHECK(loaded.has_value());
    CHECK(loaded->fsName == "Super Mario 64 DS (USA) (Rev 1).zip");
    CHECK(storage.totalRomCacheBytes() == 0);
    StorageManager::removeDirectoryRecursive(tmpBase);
}

void testRound2ReviewRegressions() {
    // 1. Oversized port must fail cleanly instead of throwing std::out_of_range
    {
        auto u = normalizeServerAddress("192.168.1.10:99999999999");
        CHECK(!u.valid);
        auto u6 = normalizeServerAddress("[::1]:99999999999");
        CHECK(!u6.valid);
    }

    // 2. Strict origin boundary in downloadBinary() (never match prefix-extended attacker host)
    {
        MockHttpClient http;
        RommApiClient api(http);
        api.setOrigin("https://romm.example.com");
        api.downloadBinary("https://romm.example.com.attacker.com/assets/cover.webp");
        api.downloadBinary("https://romm.example.com/assets/cover.webp");
        CHECK(http.recorded.size() == 2);
        CHECK(http.recorded[0].omitAuth == true);
        CHECK(http.recorded[1].omitAuth == false);
    }

    // 3. Paired DS/3DS game editions must NEVER false-match in scoreRomTitleSimilarity()
    CHECK(scoreRomTitleSimilarity(
        "Pokemon Mystery Dungeon - Explorers of Time",
        "Pokemon Mystery Dungeon - Explorers of Darkness") == 0.0f);
    CHECK(scoreRomTitleSimilarity(
        "Mega Man Star Force - Pegasus",
        "Mega Man Star Force - Leo") == 0.0f);
    CHECK(scoreRomTitleSimilarity(
        "Mega Man Star Force 2 - Zerker x Ninja",
        "Mega Man Star Force 2 - Zerker x Saurian") == 0.0f);
    CHECK(scoreRomTitleSimilarity(
        "Shin Megami Tensei - Devil Survivor",
        "Shin Megami Tensei - Devil Survivor Overclocked") == 0.0f);

    // 4. Sega CD core orders .cue before .bin so extracted BIN+CUE launches the .cue sheet
    {
        const CoreDescriptor* segacd = CoreManifest::coreForPlatformSlug("segacd");
        CHECK(segacd != nullptr);
        std::vector<std::string> files = {"/tmp/game/Track01.bin", "/tmp/game/Game.cue"};
        CHECK(pickPrimaryRomFile(files, segacd->supportedExtensions) == "/tmp/game/Game.cue");
    }

    // 5. ZIP reader normalizes Windows backslash directory separators
    {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> src = {{"SubDir\\save.dat", {'O','K'}}};
        std::vector<uint8_t> zbytes;
        std::string zerr;
        CHECK(createZipFromEntries(src, zbytes, zerr));
        std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
        CHECK(readZipEntriesFromMemory(zbytes.data(), zbytes.size(), out, zerr));
        CHECK(out.size() == 1 && out[0].first == "SubDir/save.dat");
    }

    // 6. SCTP DataChannel retransmits missing TSN on SACK gap instead of dropping it
    {
        webrtc::SctpDataChannel clientDc, serverDc;
        clientDc.reset(5000, 5000);
        serverDc.reset(5000, 5000);
        std::vector<std::vector<uint8_t>> replies;
        std::vector<std::string> texts;
        auto initPkt = clientDc.buildInit();
        serverDc.onIncomingPacket(initPkt.data(), initPkt.size(), replies, texts);
        CHECK(!replies.empty());
        auto initAck = replies[0];
        replies.clear();
        clientDc.onIncomingPacket(initAck.data(), initAck.size(), replies, texts);
        CHECK(!replies.empty());
        auto cookieEcho = replies[0];
        replies.clear();
        serverDc.onIncomingPacket(cookieEcho.data(), cookieEcho.size(), replies, texts);
        CHECK(!replies.empty());
        auto cookieAck = replies[0];
        replies.clear();
        clientDc.onIncomingPacket(cookieAck.data(), cookieAck.size(), replies, texts);
        auto openPkt = clientDc.buildOpenChannel(0, "input"); // TSN=1
        CHECK(!clientDc.isChannelOpen());
        serverDc.onIncomingPacket(openPkt.data(), openPkt.size(), replies, texts);
        // Deliver server's DATA_CHANNEL_ACK + SACK to client so channel opens cleanly
        for (const auto& rep : replies) {
            std::vector<std::vector<uint8_t>> dummyReplies;
            std::vector<std::string> dummyTexts;
            clientDc.onIncomingPacket(rep.data(), rep.size(), dummyReplies, dummyTexts);
        }
        CHECK(clientDc.isChannelOpen());
        replies.clear();
        auto p2 = clientDc.buildSendText("js,b,0,10,1.000"); // TSN=2 (lost!)
        auto p3 = clientDc.buildSendText("js,b,0,10,0.000"); // TSN=3 (arrived!)
        (void)p2; (void)p3;
        // Craft SACK from server: cumTsnAck=1, numGaps=1, gap [2..2] (TSN 3 acked, TSN 2 missing!)
        std::vector<uint8_t> sackPkt(12 + 20, 0);
        sackPkt[12] = 3; // SACK
        sackPkt[15] = 20;
        sackPkt[19] = 1; // cumTsnAck = 1
        sackPkt[25] = 1; // numGaps = 1
        sackPkt[29] = 2; // gap start = +2 (TSN 3)
        sackPkt[31] = 2; // gap end = +2 (TSN 3)
        clientDc.onIncomingPacket(sackPkt.data(), sackPkt.size(), replies, texts);
        CHECK(replies.size() == 1);
        CHECK(replies[0] == p2); // Retransmitted exact lost TSN=2 packet!
    }

    // 7. SaveSyncCoordinator: Download guard, Upload in-place overwrite & failed-first-upload guard,
    //    and failed postDownloadApply rollback (must NOT upsert replica or confirmSaveDownloaded!)
    {
        std::string tmpBase = "/tmp/romm3ds_test_r2_" + std::to_string(std::time(nullptr));
        StorageManager::removeDirectoryRecursive(tmpBase);
        StorageManager storage(tmpBase);
        storage.ensureDirectories();
        MockHttpClient http;
        RommApiClient api(http);
        api.setOrigin("https://romm.example.com");
        SaveSyncCoordinator coord(api, storage);

        std::string savPath = storage.savePath(501, "autosave");
        CHECK(StorageManager::writeFileAtomic(savPath, std::string("LOCAL_PROGRESS_V1")));

        // 7a. SyncAction::Download with untracked local save -> ConflictNeedsChoice (no overwrite!)
        http.responses["POST https://romm.example.com/api/sync/negotiate"] = {
            200,
            R"({"session_id":77,"operations":[{"rom_id":501,"save_id":900,"action":"download","slot":"autosave","file_name":"game.srm","server_updated_at":"2026-12-25T12:00:00Z","server_content_hash":"deadbeef"}]})",
            {}, "", "", false, false
        };
        http.responses["POST https://romm.example.com/api/sync/sessions/77/complete"] = {200, "{}", {}, "", "", false, false};
        auto outDl = coord.syncSaveFile("dev1", 501, "Game", "autosave", "mgba", savPath, "game.srm");
        CHECK(outDl.status == SaveSyncOutcomeStatus::ConflictNeedsChoice);
        std::string stillLocal;
        CHECK(StorageManager::readFileText(savPath, stillLocal) && stillLocal == "LOCAL_PROGRESS_V1");

        // 7b. SyncAction::Upload on in-place server overwrite (same save_id=900, different server_content_hash) -> ConflictNeedsChoice!
        SaveReplicaRecord rep;
        rep.romId = 501;
        rep.slot = "autosave";
        rep.emulator = "mgba";
        rep.localPath = savPath;
        rep.contentMd5 = "oldhash111";
        rep.serverSaveId = 900;
        rep.serverContentHash = "oldhash111";
        storage.upsertSaveReplica(rep);
        http.responses["POST https://romm.example.com/api/sync/negotiate"] = {
            200,
            R"({"session_id":78,"operations":[{"rom_id":501,"save_id":900,"action":"upload","slot":"autosave","file_name":"game.srm","server_updated_at":"2026-12-25T12:05:00Z","server_content_hash":"otherdevice999"}]})",
            {}, "", "", false, false
        };
        http.responses["POST https://romm.example.com/api/sync/sessions/78/complete"] = {200, "{}", {}, "", "", false, false};
        auto outUp = coord.syncSaveFile("dev1", 501, "Game", "autosave", "mgba", savPath, "game.srm");
        CHECK(outUp.status == SaveSyncOutcomeStatus::ConflictNeedsChoice);

        // 7c. Failed postDownloadApply in pullServerSave must NOT overwrite replica or call /downloaded!
        http.recorded.clear();
        http.responses["GET https://romm.example.com/api/saves/901/content?device_id=dev1"] = {
            200, "CLOUD_ZIP_BYTES", {}, "", "", false, false
        };
        auto failPull = coord.pullServerSave(
            "dev1", 501, "autosave", "3ds-native", 901, savPath, 0,
            "2026-12-25T12:10:00Z", "save.zip",
            [](const std::string&, std::string&, std::string& errOut) -> bool {
                errOut = "Simulated FSUSER import failure";
                return false;
            }
        );
        CHECK(failPull.status == SaveSyncOutcomeStatus::OfflineOrFailed);
        // Failed postDownloadApply must NOT overwrite localFilePath (staged to .download first!)
        std::string preservedLocal;
        CHECK(StorageManager::readFileText(savPath, preservedLocal) && preservedLocal == "LOCAL_PROGRESS_V1");
        auto afterFailRep = storage.findSaveReplica(501, "autosave");
        CHECK(afterFailRep.has_value() && afterFailRep->serverSaveId == 900); // Unchanged!
        bool calledConfirm = false;
        for (const auto& r : http.recorded) {
            if (r.url.find("/downloaded") != std::string::npos) calledConfirm = true;
        }
        CHECK(!calledConfirm);

        StorageManager::removeDirectoryRecursive(tmpBase);
    }
}

void testRound3ReviewRegressions() {
    // 1. STUN ERROR-CODE (0x0009) parsing for 487 Role Conflict vs other errors
    {
        std::vector<uint8_t> pkt(28, 0);
        pkt[0] = 0x01; pkt[1] = 0x11; // Binding Error Response
        pkt[2] = 0x00; pkt[3] = 0x08; // msgLen = 8
        pkt[4] = 0x21; pkt[5] = 0x12; pkt[6] = 0xA4; pkt[7] = 0x42; // magic cookie
        pkt[20] = 0x00; pkt[21] = 0x09; // ERROR-CODE
        pkt[22] = 0x00; pkt[23] = 0x04; // attrLen = 4
        pkt[26] = 0x04; pkt[27] = 87;   // class 4, num 87 => 487 Role Conflict
        auto st = webrtc::parseStunPacket(pkt.data(), pkt.size());
        CHECK(st.type == webrtc::StunPacketType::BindingErrorResponse);
        CHECK(st.errorCode == 487);
    }

    // 2. Normalized origin matching (:443 / uppercase) & omitAuth on device auth endpoints
    {
        MockHttpClient http;
        RommApiClient api(http);
        api.setOrigin("https://romm.example.com/");
        api.downloadBinary("https://ROMM.EXAMPLE.COM:443/assets/cover.webp");
        api.downloadBinary("https://romm.example.com.evil.com/assets/cover.webp");
        api.initiateDeviceAuth("3DS", "dev-uuid");
        api.pollDeviceAuth("code123");
        CHECK(http.recorded.size() == 4);
        CHECK(http.recorded[0].omitAuth == false);
        CHECK(http.recorded[1].omitAuth == true);
        CHECK(http.recorded[2].omitAuth == true);
        CHECK(http.recorded[3].omitAuth == true);
    }

    // 3. resolveRelativeUrl percent-encodes spaces in absolute URLs too
    {
        std::string u = resolveRelativeUrl("https://romm.example.com", "https://cdn.example.com/box art.png?ts=2026-12-25 12:00:00");
        CHECK(u == "https://cdn.example.com/box%20art.png?ts=2026-12-25%2012:00:00");
    }

    // 4. UTF-8 "Pokémon" & legitimate title variants match while paired editions stay 0.0f
    CHECK(scoreRomTitleSimilarity("Pok\xC3\xA9mon Sun", "Pokemon Sun") == 1.0f);
    CHECK(scoreRomTitleSimilarity("Pok\xC3\xA9mon Mystery Dungeon: Explorers of Time",
                                  "Pokemon Mystery Dungeon - Explorers of Time") == 1.0f);
    CHECK(scoreRomTitleSimilarity("Pokemon Black 2", "Pokemon - Black Version 2") >= 0.88f);
    CHECK(scoreRomTitleSimilarity("The Legend of Zelda: A Link Between Worlds",
                                  "Legend of Zelda: A Link Between Worlds") >= 0.88f);
    CHECK(scoreRomTitleSimilarity("Phoenix Wright: Ace Attorney - Trials and Tribulations",
                                  "Phoenix Wright: Trials and Tribulations") >= 0.88f);
    CHECK(scoreRomTitleSimilarity("Mega Man Star Force 3 - Black Ace",
                                  "Mega Man Star Force 3 - Red Joker") == 0.0f);

    // 5. parseNcsdHeader rejects oversized sizeShift & offset/size overflow
    {
        std::vector<uint8_t> bad(0x200, 0);
        std::memcpy(bad.data() + 0x100, "NCSD", 4);
        bad[0x188 + 6] = 25; // invalid sizeShift > 12
        auto parsed = parseNcsdHeader(bad.data(), bad.size());
        CHECK(!parsed.valid);
    }

    // 6. SaveSyncCoordinator forwards postDownloadApply on BOTH fallback download paths
    {
        std::string tmpBase = "/tmp/romm3ds_test_r3_" + std::to_string(std::time(nullptr));
        StorageManager::removeDirectoryRecursive(tmpBase);
        StorageManager storage(tmpBase);
        storage.ensureDirectories();
        MockHttpClient http;
        RommApiClient api(http);
        api.setOrigin("https://romm.example.com");
        SaveSyncCoordinator coord(api, storage);

        std::string savPath = storage.savePath(601, "autosave") + ".zip";
        http.responses["POST https://romm.example.com/api/sync/negotiate"] = {
            200, R"({"session_id":88,"operations":[]})", {}, "", "", false, false
        };
        http.responses["POST https://romm.example.com/api/sync/sessions/88/complete"] = {
            200, "{}", {}, "", "", false, false
        };
        http.responses["GET https://romm.example.com/api/saves?rom_id=601"] = {
            200, R"([{"id":950,"rom_id":601,"file_name":"game.saves.zip","emulator":"azahar","updated_at":"2026-12-25T15:00:00Z","content_hash":"abc"}])",
            {}, "", "", false, false
        };
        http.responses["GET https://romm.example.com/api/saves/950/content?device_id=dev1"] = {
            200, "ZIPDATA", {}, "", "", false, false
        };
        http.responses["POST https://romm.example.com/api/saves/950/downloaded"] = {
            200, "{}", {}, "", "", false, false
        };
        bool applyCalled = false;
        auto r = coord.syncSaveFile(
            "dev1", 601, "3DS Game", kUnslottedSaveSlot, "azahar", savPath, "game.saves.zip", "",
            [&](const std::string&, std::string& md5Out, std::string&) -> bool {
                applyCalled = true;
                md5Out = "canonical123";
                return true;
            }
        );
        CHECK(r.status == SaveSyncOutcomeStatus::DownloadedFromServer);
        CHECK(applyCalled);

        // 7. StorageManager survives null/wrong-typed JSON values without throwing type_error
        CHECK(StorageManager::writeFileAtomic(
            storage.configPath(),
            std::string(R"({"serverOrigin":"https://ok.local","video":{"integerScaling":null,"sharpFilter":"yes"},"controllerMappings":{"gba":{"A":null}}})")
        ));
        auto s = storage.loadSettings();
        CHECK(s.serverOrigin == "https://ok.local");
        CHECK(s.video.integerScaling == false);
        CHECK(StorageManager::writeFileAtomic(
            storage.cachedRomsIndexPath(),
            std::string(R"([{"romId":null,"title":123},{"romId":42,"title":"Valid","fileSizeBytes":null}])")
        ));
        auto roms = storage.loadCachedRoms();
        CHECK(roms.size() == 1 && roms[0].romId == 42 && roms[0].title == "Valid");

        StorageManager::removeDirectoryRecursive(tmpBase);
    }
}

void testRound4ReviewRegressions() {
    // 1. SctpDataChannel::buildOpenChannel() retries retransmit exact original packet (same TSN & SSN=0)
    {
        webrtc::SctpDataChannel clientDc, serverDc;
        clientDc.reset(5000, 5000);
        serverDc.reset(5000, 5000);
        std::vector<std::vector<uint8_t>> replies;
        std::vector<std::string> texts;
        auto initPkt = clientDc.buildInit();
        serverDc.onIncomingPacket(initPkt.data(), initPkt.size(), replies, texts);
        auto initAck = replies[0]; replies.clear();
        clientDc.onIncomingPacket(initAck.data(), initAck.size(), replies, texts);
        auto cookieEcho = replies[0]; replies.clear();
        serverDc.onIncomingPacket(cookieEcho.data(), cookieEcho.size(), replies, texts);
        auto cookieAck = replies[0]; replies.clear();
        clientDc.onIncomingPacket(cookieAck.data(), cookieAck.size(), replies, texts);

        auto firstOpen  = clientDc.buildOpenChannel(0, "input");
        auto retryOpen1 = clientDc.buildOpenChannel(0, "input");
        auto retryOpen2 = clientDc.buildOpenChannel(0, "input");
        CHECK(!firstOpen.empty());
        CHECK(retryOpen1 == firstOpen);
        CHECK(retryOpen2 == firstOpen);
    }

    // 2. parseH264SpsDimensions() rejects truncated SPS (no silent EOF zero reads!)
    {
        const uint8_t truncSps[] = {0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x1F, 0xD9, 0x00};
        int w = 0, h = 0;
        CHECK(!webrtc::parseH264SpsDimensions(truncSps, sizeof(truncSps), w, h));
    }

    // 3. 3DS demo matching handles parenthesized "(Demo)" in SMDH & unparenthesized "Demo" in RomM
    CHECK(!are3dsVariantTagsCompatible(
        "Fire Emblem Awakening", "Fire Emblem Awakening (USA).3ds",
        "Fire Emblem Awakening (Demo)", "Fire Emblem Awakening (Demo)"));
    CHECK(are3dsVariantTagsCompatible(
        "Fire Emblem Awakening", "Fire Emblem Awakening (USA) (Demo).3ds",
        "Fire Emblem Awakening (Demo)", "Fire Emblem Awakening (Demo)"));
    CHECK(!are3dsVariantTagsCompatible(
        "Bravely Default Demo", "Bravely_Default_Demo.cia",
        "Bravely Default", "Bravely Default"));
    CHECK(are3dsVariantTagsCompatible(
        "Bravely Default Demo", "Bravely_Default_Demo.cia",
        "Bravely Default Demo", "Bravely Default Demo"));
    CHECK(scoreRomTitleSimilarity("Bravely Default Demo", "Bravely Default") == 0.0f);

    // 4. pullServerSave() .download staging finalizes cleanly over existing localFilePath with no leftovers
    {
        std::string tmpBase = "/tmp/romm3ds_test_r4_" + std::to_string(std::time(nullptr));
        StorageManager::removeDirectoryRecursive(tmpBase);
        StorageManager storage(tmpBase);
        storage.ensureDirectories();
        MockHttpClient http;
        RommApiClient api(http);
        api.setOrigin("https://romm.example.com");
        SaveSyncCoordinator coord(api, storage);

        std::string savPath = storage.savePath(701, "autosave") + ".zip";
        CHECK(StorageManager::writeFileAtomic(savPath, std::string("OLD_SAVE")));
        http.responses["GET https://romm.example.com/api/saves/960/content?device_id=dev1"] = {
            200, "NEW_CLOUD_SAVE", {}, "", "", false, false
        };
        http.responses["POST https://romm.example.com/api/saves/960/downloaded"] = {
            200, "{}", {}, "", "", false, false
        };
        auto r = coord.pullServerSave(
            "dev1", 701, "autosave", "3ds-native", 960, savPath, 0,
            "2026-12-25T22:00:00Z", "save.zip",
            [](const std::string&, std::string& md5Out, std::string&) -> bool {
                md5Out = "canon701";
                return true;
            }
        );
        CHECK(r.status == SaveSyncOutcomeStatus::DownloadedFromServer);
        std::string content;
        CHECK(StorageManager::readFileText(savPath, content) && content == "NEW_CLOUD_SAVE");
        CHECK(!StorageManager::fileExists(savPath + ".download"));
        CHECK(!StorageManager::fileExists(savPath + ".old"));
        StorageManager::removeDirectoryRecursive(tmpBase);
    }
}

void testOld3dsSoftwareStreamingProtocol() {
    // 1. Default SETTINGS omits softwareBaseline keys; softwareBaseline=true emits use_cpu & single-slice threading
    std::string hwCmd = streaming::buildSettingsCommand(640, 368, 60, 1500, true);
    CHECK(hwCmd.find("\"use_cpu\"") == std::string::npos);
    CHECK(hwCmd.find("\"cpu_encode_threading\"") == std::string::npos);
    CHECK(hwCmd.find("\"audio_bitrate\"") == std::string::npos);

    std::string swCmd = streaming::buildSettingsCommand(400, 240, 30, 550, true, true, 32000);
    CHECK(swCmd.find("\"use_cpu\":true") != std::string::npos);
    CHECK(swCmd.find("\"cpu_encode_threading\":false") != std::string::npos);
    CHECK(swCmd.find("\"audio_bitrate\":32000") != std::string::npos);
    CHECK(swCmd.find("\"manual_width\":400") != std::string::npos);
    CHECK(swCmd.find("\"manual_height\":240") != std::string::npos);

    // 2. SDP NACK detection distinguishes Generic NACK from PLI-only, and mono audio fmtp overrides answer
    const std::string sdpWithNack =
        "v=0\r\n"
        "a=ice-ufrag:u1\r\n"
        "a=ice-pwd:p1\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 102\r\n"
        "a=mid:video0\r\n"
        "a=rtpmap:102 H264/90000\r\n"
        "a=fmtp:102 profile-level-id=42e01f;packetization-mode=1\r\n"
        "a=rtcp-fb:102 nack\r\n"
        "a=rtcp-fb:102 nack pli\r\n"
        "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
        "a=mid:audio0\r\n"
        "a=rtpmap:111 opus/48000/2\r\n"
        "a=fmtp:111 minptime=10;stereo=1\r\n";
    webrtc::ParsedSdpOffer offer;
    CHECK(webrtc::parseSdpOffer(sdpWithNack, offer));
    CHECK(offer.videoOffersNack);
    webrtc::configureMonoAudioFmtp(offer, 24000, 32000);
    std::string ans = webrtc::buildSdpAnswer(offer, "lu", "lp", "AA:BB", "10.0.0.5", 42000);
    CHECK(ans.find("a=fmtp:111 stereo=0;maxplaybackrate=24000;maxaveragebitrate=32000\r\n") != std::string::npos);

    const std::string sdpPliOnly =
        "v=0\r\n"
        "a=ice-ufrag:u1\r\n"
        "a=ice-pwd:p1\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 102\r\n"
        "a=mid:video0\r\n"
        "a=rtpmap:102 H264/90000\r\n"
        "a=rtcp-fb:102 nack pli\r\n";
    webrtc::ParsedSdpOffer offerPliOnly;
    CHECK(webrtc::parseSdpOffer(sdpPliOnly, offerPliOnly));
    CHECK(!offerPliOnly.videoOffersNack);

    // 3. RFC 4585 Generic NACK layout
    auto nack = webrtc::buildRtcpNack(0x11223344u, 0xAABBCCDDu, 0x1234u, 0x0005u);
    CHECK(nack.size() == 16);
    CHECK(nack[0] == 0x81u && nack[1] == 205u && nack[2] == 0u && nack[3] == 3u);
    CHECK(nack[4] == 0x11u && nack[7] == 0x44u);
    CHECK(nack[8] == 0xAAu && nack[11] == 0xDDu);
    CHECK(nack[12] == 0x12u && nack[13] == 0x34u && nack[14] == 0x00u && nack[15] == 0x05u);
}

} // namespace

int main() {
    testUrlNormalization();
    testCryptoVectors();
    testCoreManifestAndThemes();
    testJsonParsersAnd3dBoxArt();
    testZipAndStorageAndSaveSync();
    testNcsdToCiaSynthesis();
    testQrCodeEncoder();
    testStreamingProtocolAndNalSplit();
    testWebRtcProtocolStack();
    testUnslottedAzaharAndConflictTimestamps();
    testRomVariantMatching();
    testRound2ReviewRegressions();
    testRound3ReviewRegressions();
    testRound4ReviewRegressions();
    testOld3dsSoftwareStreamingProtocol();
    std::cout << "ALL ROMM3DS CORE TESTS PASSED (" << gPassed << " assertions)\n";
    return 0;
}
