#include "rommpsp/archive_extract.hpp"
#include "rommpsp/controls.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/psp_formats.hpp"
#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/qr_code.hpp"
#include "rommpsp/rom_match.hpp"
#include "rommpsp/romm_json.hpp"
#include "rommpsp/romm_theme.hpp"
#include "rommpsp/romm_url.hpp"
#include "rommpsp/save_sync.hpp"
#include "rommpsp/storage.hpp"
#include "rommpsp/streaming_protocol.hpp"
#include "rommpsp/webrtc_protocol.hpp"
#include "../../source/platform/platform_psp.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <zlib.h>
#include <stb/stb_image.h>
#include <libretro/libretro.h>
#include <nlohmann/json.hpp>

using namespace rommpsp;

namespace {

int gFailures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";    \
            ++gFailures;                                                                    \
        }                                                                                   \
    } while (0)

void wrLe16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void wrLe32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

std::vector<uint8_t> buildSyntheticParamSfo(
    const std::string& discId,
    const std::string& title,
    const std::string& category
) {
    struct Kv { std::string k; std::string v; };
    std::vector<Kv> kvs = {{"CATEGORY", category}, {"DISC_ID", discId}, {"TITLE", title}};

    std::vector<uint8_t> keyTable;
    std::vector<uint16_t> keyOffs;
    for (const auto& kv : kvs) {
        keyOffs.push_back(static_cast<uint16_t>(keyTable.size()));
        keyTable.insert(keyTable.end(), kv.k.begin(), kv.k.end());
        keyTable.push_back(0);
    }
    while ((keyTable.size() % 4) != 0) keyTable.push_back(0);

    std::vector<uint8_t> dataTable;
    std::vector<uint32_t> dataOffs;
    std::vector<uint32_t> dataLens;
    for (const auto& kv : kvs) {
        dataOffs.push_back(static_cast<uint32_t>(dataTable.size()));
        dataTable.insert(dataTable.end(), kv.v.begin(), kv.v.end());
        dataTable.push_back(0);
        dataLens.push_back(static_cast<uint32_t>(kv.v.size() + 1));
        while ((dataTable.size() % 4) != 0) dataTable.push_back(0);
    }

    uint32_t keyTableOff = 20u + static_cast<uint32_t>(kvs.size()) * 16u;
    uint32_t dataTableOff = keyTableOff + static_cast<uint32_t>(keyTable.size());

    std::vector<uint8_t> out;
    out.push_back(0x00); out.push_back('P'); out.push_back('S'); out.push_back('F');
    wrLe32(out, 0x00000101u);
    wrLe32(out, keyTableOff);
    wrLe32(out, dataTableOff);
    wrLe32(out, static_cast<uint32_t>(kvs.size()));

    for (size_t i = 0; i < kvs.size(); ++i) {
        wrLe16(out, keyOffs[i]);
        wrLe16(out, 0x0204); // UTF-8
        wrLe32(out, dataLens[i]);
        wrLe32(out, dataLens[i]);
        wrLe32(out, dataOffs[i]);
    }
    out.insert(out.end(), keyTable.begin(), keyTable.end());
    out.insert(out.end(), dataTable.begin(), dataTable.end());
    return out;
}

void testParamSfoAndPbp(const std::string& tmpDir) {
    auto sfo = buildSyntheticParamSfo("ULUS-10505", "Kingdom Hearts: Birth by Sleep", "UG");
    auto parsed = parseParamSfo(sfo.data(), sfo.size());
    CHECK(parsed.valid);
    CHECK(parsed.discId == "ULUS10505");
    CHECK(parsed.title == "Kingdom Hearts: Birth by Sleep");
    CHECK(parsed.category == "UG");

    // Wrap into synthetic PBP
    std::vector<uint8_t> pbp;
    pbp.push_back(0x00); pbp.push_back('P'); pbp.push_back('B'); pbp.push_back('P');
    wrLe32(pbp, 0x00010000u);
    uint32_t sfoOff = 40;
    uint32_t endOff = sfoOff + static_cast<uint32_t>(sfo.size());
    wrLe32(pbp, sfoOff);
    for (int i = 0; i < 7; ++i) wrLe32(pbp, endOff);
    pbp.insert(pbp.end(), sfo.begin(), sfo.end());

    std::string pbpPath = tmpDir + "/test_eboot.pbp";
    CHECK(StorageManager::writeFileAtomic(pbpPath, pbp.data(), pbp.size()));
    auto pbpInfo = readPbpMetadata(pbpPath);
    CHECK(pbpInfo.valid);
    CHECK(pbpInfo.discId == "ULUS10505");
    CHECK(pbpInfo.title == "Kingdom Hearts: Birth by Sleep");
}

std::vector<uint8_t> buildSyntheticPspIso() {
    auto sfo = buildSyntheticParamSfo("NPJH-50261", "Birth by Sleep Final Mix", "UG");

    // Build minimal 20-sector ISO9660 image:
    // LBA 16 = PVD (root at LBA 17), LBA 17 = root dir ("PSP_GAME" at LBA 18),
    // LBA 18 = PSP_GAME dir ("PARAM.SFO" at LBA 19), LBA 19 = PARAM.SFO bytes.
    std::vector<uint8_t> iso(20 * 2048, 0);
    // PVD at LBA 16
    uint8_t* pvd = iso.data() + 16 * 2048;
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[156 + 0] = 34;
    pvd[156 + 2] = 17; // root LBA = 17
    pvd[156 + 10] = 0; pvd[156 + 11] = 8; // root size = 2048

    // Root dir at LBA 17 -> PSP_GAME at LBA 18
    uint8_t* root = iso.data() + 17 * 2048;
    const char* dname = "PSP_GAME";
    root[0] = static_cast<uint8_t>(33 + std::strlen(dname) + 1);
    root[2] = 18;
    root[10] = 0; root[11] = 8;
    root[32] = static_cast<uint8_t>(std::strlen(dname));
    std::memcpy(root + 33, dname, std::strlen(dname));

    // PSP_GAME dir at LBA 18 -> PARAM.SFO;1 at LBA 19
    uint8_t* pg = iso.data() + 18 * 2048;
    const char* fname = "PARAM.SFO;1";
    pg[0] = static_cast<uint8_t>(33 + std::strlen(fname));
    pg[2] = 19;
    uint32_t sfoSz = static_cast<uint32_t>(sfo.size());
    pg[10] = static_cast<uint8_t>(sfoSz & 0xFF);
    pg[11] = static_cast<uint8_t>((sfoSz >> 8) & 0xFF);
    pg[32] = static_cast<uint8_t>(std::strlen(fname));
    std::memcpy(pg + 33, fname, std::strlen(fname));

    std::memcpy(iso.data() + 19 * 2048, sfo.data(), sfo.size());
    return iso;
}

void testIsoAndCsoReader(const std::string& tmpDir) {
    auto iso = buildSyntheticPspIso();
    std::string isoPath = tmpDir + "/sample.iso";
    CHECK(StorageManager::writeFileAtomic(isoPath, iso.data(), iso.size()));
    auto isoMeta = readPspIsoMetadata(isoPath);
    CHECK(isoMeta.valid);
    CHECK(isoMeta.discId == "NPJH50261");
    CHECK(isoMeta.title == "Birth by Sleep Final Mix");

    // Compress the same 20 sectors into a CISO (.cso) and verify CSO decompression!
    std::vector<uint8_t> cso;
    cso.push_back('C'); cso.push_back('I'); cso.push_back('S'); cso.push_back('O');
    wrLe32(cso, 24);
    wrLe32(cso, static_cast<uint32_t>(iso.size()));
    wrLe32(cso, 0);
    wrLe32(cso, 2048);
    cso.push_back(1); // version
    cso.push_back(0); // align
    cso.push_back(0); cso.push_back(0);

    const uint32_t numBlocks = 20;
    size_t idxTableStart = cso.size();
    cso.resize(idxTableStart + (numBlocks + 1) * 4, 0);

    for (uint32_t b = 0; b < numBlocks; ++b) {
        uint32_t off = static_cast<uint32_t>(cso.size());
        cso[idxTableStart + b * 4 + 0] = static_cast<uint8_t>(off & 0xFF);
        cso[idxTableStart + b * 4 + 1] = static_cast<uint8_t>((off >> 8) & 0xFF);
        cso[idxTableStart + b * 4 + 2] = static_cast<uint8_t>((off >> 16) & 0xFF);
        cso[idxTableStart + b * 4 + 3] = static_cast<uint8_t>((off >> 24) & 0xFF);

        uint8_t defl[4096];
        z_stream zs{};
        CHECK(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK);
        zs.next_in = iso.data() + b * 2048;
        zs.avail_in = 2048;
        zs.next_out = defl;
        zs.avail_out = sizeof(defl);
        CHECK(deflate(&zs, Z_FINISH) == Z_STREAM_END);
        cso.insert(cso.end(), defl, defl + zs.total_out);
        deflateEnd(&zs);
    }
    uint32_t endOff = static_cast<uint32_t>(cso.size());
    cso[idxTableStart + numBlocks * 4 + 0] = static_cast<uint8_t>(endOff & 0xFF);
    cso[idxTableStart + numBlocks * 4 + 1] = static_cast<uint8_t>((endOff >> 8) & 0xFF);
    cso[idxTableStart + numBlocks * 4 + 2] = static_cast<uint8_t>((endOff >> 16) & 0xFF);
    cso[idxTableStart + numBlocks * 4 + 3] = static_cast<uint8_t>((endOff >> 24) & 0xFF);

    std::string csoPath = tmpDir + "/sample.cso";
    CHECK(StorageManager::writeFileAtomic(csoPath, cso.data(), cso.size()));
    auto csoMeta = readPspIsoMetadata(csoPath);
    CHECK(csoMeta.valid);
    CHECK(csoMeta.discId == "NPJH50261");
    CHECK(csoMeta.title == "Birth by Sleep Final Mix");
}

void testPspSavedataZipRoundtrip(const std::string& tmpDir) {
    std::string sdSrc = tmpDir + "/savedata_src";
    std::string sdDst = tmpDir + "/savedata_dst";
    StorageManager::mkdirRecursive(sdSrc + "/ULUS105050000");
    StorageManager::mkdirRecursive(sdDst);

    std::string payload = "PSP_SAVE_PAYLOAD_0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ_REPEAT_REPEAT_REPEAT";
    CHECK(StorageManager::writeFileAtomic(sdSrc + "/ULUS105050000/DATA.BIN", payload));
    CHECK(StorageManager::writeFileAtomic(sdSrc + "/ULUS105050000/PARAM.SFO", "SFO_DATA"));

    std::string d1, m1;
    int64_t b1 = 0;
    CHECK(computePspSavedataDigest(sdSrc, "ULUS-10505", d1, b1, m1));
    CHECK(!d1.empty());
    CHECK(b1 == static_cast<int64_t>(payload.size() + 8));

    std::vector<uint8_t> zipBytes;
    std::string err;
    CHECK(packPspSavedataToZip(sdSrc, "ULUS10505", zipBytes, err));
    CHECK(zipBytes.size() > 22);

    const std::string archive = tmpDir + "/native.zip";
    CHECK(StorageManager::writeFileAtomic(archive, zipBytes.data(), zipBytes.size()));
    std::vector<std::string> files;
    CHECK(extractPspSaveZip(archive, 0, sdDst, "ULUS-10505", files, err) == PspSaveZipResult::Extracted);

    std::string d2, m2;
    int64_t b2 = 0;
    CHECK(computePspSavedataDigest(sdDst, "ULUS10505", d2, b2, m2));
    CHECK(d1 == d2);
    CHECK(b1 == b2);

    // Verify RetroArch 296,960-byte N64 .srm <-> DaedalusX64 (.sav/.mpk/.sra/.fla) bridge!
    std::vector<uint8_t> n64Srm(kN64RetroArchSrmSize, 0xFF);
    for (size_t i = 0; i < 512; ++i) n64Srm[i] = static_cast<uint8_t>((i * 7 + 3) & 0xFF);
    n64Srm[0x20800] = 0x42; // SRAM byte
    std::string daedSav = tmpDir + "/n64_test/SM64.sav";
    CHECK(n64UnpackSrmToDaedalus(n64Srm.data(), n64Srm.size(), daedSav));
    CHECK(StorageManager::fileSize(daedSav) == 4096);
    CHECK(StorageManager::fileSize(tmpDir + "/n64_test/SM64.sra") == 32768);
    std::vector<uint8_t> repacked;
    CHECK(n64PackDaedalusToSrm(daedSav, repacked));
    CHECK(repacked.size() == kN64RetroArchSrmSize);
    CHECK(repacked[0] == n64Srm[0] && repacked[511] == n64Srm[511] && repacked[0x20800] == 0x42);
}

void testPadCaptureAndProfiles(const std::string& tmpDir) {
    using State = BindingCapture::State;
    BindingCapture capture;
    CHECK(capture.update({bit(PadKey::Cross)}, false) == State::Release);
    CHECK(capture.update({}, false) == State::Listening);
    capture.update({bit(PadKey::Circle)}, false);
    CHECK(capture.update({}, false) == State::Complete);
    CHECK(capture.binding() == bit(PadKey::Circle));

    capture = {};
    capture.update({}, true);
    capture.update({bit(PadKey::Select)}, true);
    CHECK(capture.update({}, true) == State::Listening);
    capture.update({bit(PadKey::Select), 100, 0}, true);
    CHECK(capture.update({0, 50, 0}, true) == State::Listening);
    CHECK(capture.update({}, true) == State::Complete);
    CHECK(capture.binding() == chord(PadKey::Nub));

    capture = {};
    capture.update({}, false);
    const uint16_t pauseKeys = bit(PadKey::L) | bit(PadKey::R) | bit(PadKey::Start);
    CHECK(capture.update({pauseKeys}, false) == State::Invalid);
    CHECK(capture.update({}, false) == State::Listening);
    capture.update({bit(PadKey::Select)}, false);
    capture.update({chord(PadKey::Triangle)}, false);
    capture.update({bit(PadKey::Triangle)}, false);
    CHECK(capture.update({}, false) == State::Complete);

    const auto path = tmpDir + "/controls_stream.json";
    PadLayout stream(true, true);
    CHECK(stream.load(path));
    CHECK(stream.bindings[0] == bit(PadKey::Circle));
    CHECK(stream.conflict(6, capture.binding()) == 11);
    CHECK(!stream.assign(6, capture.binding(), false));
    CHECK(stream.bindings[6] == chord(PadKey::L));
    CHECK(stream.assign(6, capture.binding(), true));
    CHECK(stream.bindings[11] == 0);
    CHECK(stream.assign(7, 0, false));
    CHECK(!stream.assign(16, bit(PadKey::R), true));
    CHECK(!stream.assign(3, bit(PadKey::Nub), true));
    CHECK(stream.save(path));
    PadLayout reopened(true);
    CHECK(reopened.load(path));
    CHECK(reopened.bindings == stream.bindings);
    CHECK(PadLayout(true).save(path));
    CHECK(reopened.load(path));
    CHECK(reopened.bindings == PadLayout(true).bindings);

    PadLayout local;
    CHECK(local.assign(1, bit(PadKey::Cross), true));
    CHECK(local.save(tmpDir + "/controls_quicknes.json"));
    PadLayout other;
    CHECK(other.load(tmpDir + "/controls_gambatte.json"));
    CHECK(other.bindings[0] == bit(PadKey::Cross));
    CHECK(other.load(tmpDir + "/controls_quicknes.json"));
    CHECK(other.bindings == local.bindings);
    CHECK(StorageManager::writeFileAtomic(path, "[1,1,4,8,16,32,0,0,128,64,0,0,256,512,1024,2048]"));
    CHECK(!other.load(path));
    CHECK(other.bindings == local.bindings);
}

void testPadMapping() {
    PadMapper mapper;
    PadLayout stream(true);
    const auto select = bit(PadKey::Select);
    CHECK(!mapper.sample(stream, {select}, 10).buttons[8]);
    auto out = mapper.sample(stream, {chord(PadKey::R)}, 20);
    CHECK(out.buttons[7] && !out.buttons[5] && !out.buttons[8]);
    out = mapper.sample(stream, {bit(PadKey::R)}, 30);
    CHECK(!out.buttons[7] && !out.buttons[5] && !out.buttons[8]);
    mapper.sample(stream, {}, 40);
    CHECK(mapper.sample(stream, {bit(PadKey::R)}, 50).buttons[5]);
    out = mapper.sample(stream, {chord(PadKey::Square)}, 60);
    CHECK(out.buttons[10] && !out.buttons[2]);
    mapper.sample(stream, {select}, 70);
    CHECK(!mapper.sample(stream, {}, 80).buttons[8]);
    mapper.sample(stream, {select}, 90);
    CHECK(mapper.sample(stream, {}, 100).buttons[8]);
    CHECK(!mapper.sample(stream, {}, 200).buttons[8]);

    out = mapper.sample(stream, {0, 127, -128}, 210);
    CHECK(out.axes[0] == 1 && out.axes[1] == -1 && !out.axes[2]);
    out = mapper.sample(stream, {select, 127, -128}, 220);
    CHECK(!out.axes[0] && !out.axes[1] && out.axes[2] == 1 && out.axes[3] == -1);
    out = mapper.sample(stream, {0, 127, 0}, 230);
    CHECK(!out.axes[0] && !out.axes[2] && !out.buttons[8]);
    mapper.sample(stream, {}, 240);
    CHECK(mapper.sample(stream, {0, 127, 0}, 250).axes[0] == 1);
    mapper.pause({bit(PadKey::Cross)});
    CHECK(!mapper.sample(stream, {bit(PadKey::Cross)}, 260).buttons[0]);
    mapper.sample(stream, {}, 270);
    PadLayout local;
    out = mapper.sample(local, {bit(PadKey::Cross), -80, 0}, 280);
    CHECK(out.retroButtons() == ((1u << RETRO_DEVICE_ID_JOYPAD_B) | (1u << RETRO_DEVICE_ID_JOYPAD_LEFT)));
    CHECK(mapper.sample(local, {select}, 290).buttons[8]);
    mapper.pause({});
    CHECK(local.assign(6, chord(PadKey::L), false));
    out = mapper.sample(local, {chord(PadKey::L)}, 300);
    CHECK(out.retroButtons() == (1u << RETRO_DEVICE_ID_JOYPAD_L2));
}

void testVideoPreferences(const std::string& tmpDir) {
    auto path = tmpDir + "/local_video.json";
    LocalVideoSettings settings{2, 3, true, true};
    CHECK(settings.save(path));
    LocalVideoSettings loaded;
    CHECK(loaded.load(path));
    CHECK(loaded.scaleMode == 2 && loaded.frameSkipMode == 3 && loaded.smooth && loaded.showFps);
    CHECK(StorageManager::writeFileAtomic(path, R"({"scale":8,"frame_skip":0,"smooth":false,"fps":false})"));
    CHECK(!loaded.load(path));
    CHECK(loaded.scaleMode == 2 && loaded.smooth);
}

void testEmulatorRegistryAndStorage(const std::string& tmpDir) {
    CHECK(EmulatorRegistry::canonicalSystemSlug("playstation-portable") == "psp");
    CHECK(EmulatorRegistry::canonicalSystemSlug("ps1") == "psx");
    CHECK(EmulatorRegistry::canonicalSystemSlug("mega-drive") == "genesis");
    CHECK(EmulatorRegistry::systemKindForSlug("psp") == SystemKind::NativePsp);
    CHECK(EmulatorRegistry::systemKindForSlug("psx") == SystemKind::NativePsxPops);
    CHECK(EmulatorRegistry::systemKindForSlug("gba") == SystemKind::ThirdPartyEmulator);
    CHECK(EmulatorRegistry::systemKindForSlug("ps2") == SystemKind::Unsupported);

    AppSettings s;
    s.storageRoot = tmpDir;
    s.pspIsoDir = tmpDir + "/ISO";
    s.psxGamesDir = tmpDir + "/PSP/GAME";
    s.romsRootDir = tmpDir + "/ROMS";

    auto pspPlan = EmulatorRegistry::planLaunch("psp", tmpDir + "/ISO/BBS.iso", s, "ULUS10505");
    CHECK(pspPlan.ok);
    CHECK(pspPlan.strategy == LaunchStrategy::NativePspIso);
    CHECK(pspPlan.isDirectorySave);
    CHECK(pspPlan.discId == "ULUS10505");

    auto pops = EmulatorRegistry::planLaunch("psx", tmpDir + "/PSP/GAME/Test/EBOOT.PBP", s, "SLUS00594");
    CHECK(pops.ok && pops.savePath == tmpDir + "/PSP/SAVEDATA/SLUS00594/SCEVMC0.VMP");
    for (const auto& dir : pops.mkdirDirs) CHECK(dir != tmpDir + "/PSP/SAVEDATA/SLUS00594");

    // Stage fake TempGBA4PSP EBOOT to verify HomebrewArgv planning
    std::string gbaEmu = tmpDir + "/PSP/GAME/RomMulus/emulators/TempGBA4PSP/EBOOT.PBP";
    CHECK(StorageManager::writeFileAtomic(gbaEmu, "PBP"));
    auto gbaPlan = EmulatorRegistry::planLaunch("gba", tmpDir + "/ROMS/gba/MinishCap.gba", s);
    CHECK(gbaPlan.ok);
    CHECK(gbaPlan.strategy == LaunchStrategy::HomebrewArgv);
    CHECK(gbaPlan.argv.size() == 2);
    CHECK(gbaPlan.argv[0] == gbaEmu);
    CHECK(gbaPlan.argv[1] == tmpDir + "/ROMS/gba/MinishCap.gba");

    // Settings + PendingReturnSync roundtrip
    StorageManager sm(tmpDir + "/app_data");
    s.serverOrigin = "https://romm.example.net";
    s.preferStandaloneGba = false;
    s.theme = RommTheme::Crimson;
    s.streamShowHud = true;
    s.streamStretchFull = true;
    s.streamWidth = 320;
    s.streamHeight = 240;
    s.streamJpegQuality = 74;
    CHECK(sm.saveSettings(s));
    auto loaded = sm.loadSettings();
    CHECK(loaded.serverOrigin == "https://romm.example.net");
    CHECK(loaded.allowInsecureTls == true);
    CHECK(loaded.preferStandaloneGba == false);
    CHECK(loaded.theme == RommTheme::Crimson);
    CHECK(loaded.streamShowHud && loaded.streamStretchFull && loaded.streamJpegQuality == 74);
    CHECK(loaded.streamWidth == 320 && loaded.streamHeight == 240);

    CHECK(StorageManager::writeFileAtomic(sm.configPath(), R"({"stream_bitrate_kbps":2000,"stream_target_fps":60})"));
    auto legacy = sm.loadSettings();
    CHECK(legacy.streamJpegQuality == 84);
    CHECK(!legacy.streamShowHud);
    CHECK(sm.saveSettings(legacy));
    std::string migrated;
    CHECK(StorageManager::readFileText(sm.configPath(), migrated));
    CHECK(migrated.find("stream_bitrate_kbps") == std::string::npos);
    CHECK(migrated.find("stream_target_fps") == std::string::npos);
    CHECK(sm.loadSettings().streamJpegQuality == 84);

    PendingReturnSync prs;
    prs.active = true;
    prs.romId = 42;
    prs.romTitle = "BBS";
    prs.platformSlug = "psp";
    prs.emulatorTag = "ppsspp";
    prs.slot = "autosave";
    prs.savePath = tmpDir + "/PSP/SAVEDATA";
    prs.discId = "ULUS10505";
    prs.isDirectorySave = true;
    prs.uploadFileName = "ULUS10505.zip";
    prs.preLaunchMd5 = "abc123";
    CHECK(sm.savePendingReturnSync(prs));
    auto loadedPrs = sm.loadPendingReturnSync();
    CHECK(loadedPrs.has_value());
    CHECK(loadedPrs->isDirectorySave);
    CHECK(loadedPrs->discId == "ULUS10505");
}

void testUrlMatchAndQr() {
    auto norm = normalizeServerAddress("romm.dufserver.net/");
    CHECK(norm.valid);
    CHECK(norm.origin == "https://romm.dufserver.net");
    CHECK(scoreRomFileMatch("Kingdom Hearts: Birth by Sleep", "Kingdom Hearts - Birth by Sleep (USA).zip",
                            "Kingdom Hearts - Birth by Sleep (USA).cso", "Kingdom Hearts: Birth by Sleep") > 0.85f);
    CHECK(titleWithDemoTag("Game", "Game (USA) (Demo).iso") == "[Demo] Game");
    CHECK(titleWithDemoTag("Game (Demo)", "Game (Demo).zip") == "Game (Demo)");
    CHECK(titleWithDemoTag("Game", "Game (USA).iso") == "Game");
    QrMatrix qr = generateQrCode("https://romm.dufserver.net/device");
    CHECK(qr.size >= 21);
}

void testN64DaedalusU8Twiddle(const std::string& tmpDir) {
    // Super Mario 64 RetroArch .srm has "DA" (0x44, 0x41, 0x00, 0x85) at EEPROM offset 0x34.
    // DaedalusX64 Save.cpp loads/saves MEM_SAVE using i ^ 3 (U8_TWIDDLE), so on-disk .sav MUST store 0x85, 0x00, 0x41, 0x44!
    std::vector<uint8_t> srm(kN64RetroArchSrmSize, 0xFF);
    srm[0x34] = 0x44;
    srm[0x35] = 0x41;
    srm[0x36] = 0x00;
    srm[0x37] = 0x85;

    std::string savPath = tmpDir + "/Super Mario 64 (USA).sav";
    CHECK(n64UnpackSrmToDaedalus(srm.data(), srm.size(), savPath));

    std::vector<uint8_t> diskSav;
    CHECK(StorageManager::readFileBytes(savPath, diskSav));
    CHECK(diskSav.size() == 4096u);
    CHECK(diskSav[0x34] == 0x85);
    CHECK(diskSav[0x35] == 0x00);
    CHECK(diskSav[0x36] == 0x41);
    CHECK(diskSav[0x37] == 0x44);

    std::vector<uint8_t> repacked;
    CHECK(n64PackDaedalusToSrm(savPath, repacked));
    CHECK(repacked.size() == kN64RetroArchSrmSize);
    CHECK(repacked[0x34] == 0x44);
    CHECK(repacked[0x35] == 0x41);
    CHECK(repacked[0x36] == 0x00);
    CHECK(repacked[0x37] == 0x85);
}

struct PopsHttp : IHttpClient {
    std::map<std::string, std::string> assets;
    std::vector<std::string> artworkRequests;
    std::string body;
    std::string negotiation;
    std::string uploaded;
    void setBearerToken(const std::string&) override {}
    void setSessionCookie(const std::string&) override {}
    void setAuthOrigin(const std::string&) override {}
    void setAllowInsecureTls(bool) override {}
    void setCaBundlePath(const std::string&) override {}
    std::string sessionCookie() const override { return {}; }
    HttpResponse execute(const HttpRequest& req) override {
        HttpResponse res;
        res.statusCode = 200;
        if (req.url.find("/sync/negotiate") != std::string::npos) {
            negotiation = req.body;
            res.body = negotiation.find("\"saves\":[]") != std::string::npos
                ? R"({"operations":[{"action":"download","rom_id":42,"save_id":7,"slot":"autosave"}]})"
                : R"({"operations":[{"action":"noop","rom_id":42,"save_id":7,"slot":"autosave"}]})";
        } else if (req.url.find("/saves/7/content") != std::string::npos) {
            res.body = body;
        } else if (req.method == "GET") {
            artworkRequests.push_back(req.url);
            auto found = assets.find(req.url);
            if (found == assets.end()) res.statusCode = 404;
            else res.body = found->second;
        } else {
            CHECK(req.method == "POST");
            res.body = "{}";
        }
        return res;
    }
    HttpResponse uploadMultipart(const std::string& url, const std::map<std::string, std::string>&,
                                 const std::vector<MultipartPart>& parts, int) override {
        CHECK(parts.size() == 1 && parts[0].fileName == "game.srm");
        if (parts.size() != 1) return {};
        uploaded.assign(parts[0].data.begin(), parts[0].data.end());
        CHECK(url.find("content_hash=" + Md5Hasher::hashHex(uploaded)) != std::string::npos);
        HttpResponse res;
        res.statusCode = 200;
        res.body = R"({"id":7,"rom_id":42,"file_name":"game.srm"})";
        return res;
    }
    HttpResponse downloadToFile(const std::string&, const std::string&, const TransferProgressFn&,
                                int64_t, int64_t, bool) override { CHECK(false); return {}; }
    HttpResponse downloadStream(const std::string&, const StreamChunkFn&, const TransferProgressFn&,
                                int64_t, int64_t, bool) override { CHECK(false); return {}; }
};

void testPspChdInstall(const std::string& tmpDir) {
    struct RomHttp : PopsHttp {
        std::vector<uint8_t> payload;
        int downloads = 0;
        HttpResponse downloadToFile(const std::string&, const std::string& path, const TransferProgressFn&,
                                    int64_t, int64_t, bool) override {
            ++downloads;
            CHECK(StorageManager::writeFileAtomic(path, payload.data(), payload.size()));
            HttpResponse response;
            response.statusCode = 200;
            return response;
        }
    } http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    StorageManager storage(tmpDir + "/chd-data");
    AppSettings settings;
    settings.pspIsoDir = tmpDir + "/chd-iso";
    settings.psxGamesDir = tmpDir + "/chd-psx";
    settings.romsRootDir = tmpDir + "/chd-roms";
    RomDetail detail;
    detail.id = 42;
    detail.platformSlug = "playstation-portable";
    detail.fsName = "Game.CHD";
    std::string path, id, err;
    auto install = [&](const InstallProgressFn& progress = {}) {
        return PlatformPSP::installRomFromRomm(api, storage, settings, detail, progress, path, id, err);
    };

    // Uncompressed v5 map: six hunks, with padding after the last logical sector.
    auto iso = buildSyntheticPspIso();
    iso.resize(21 * 2048, 0x5a);
    constexpr uint32_t hunk = 8192;
    auto& chd = http.payload;
    chd.resize(7 * hunk);
    std::memcpy(chd.data(), "MComprHD", 8);
    auto be32 = [&](size_t offset, uint32_t value) {
        for (int i = 0; i < 4; ++i) chd[offset + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
    };
    be32(8, 124);
    be32(12, 5);
    be32(36, iso.size());
    be32(44, 124);
    be32(56, hunk);
    be32(60, 2048);
    for (int i = 0; i < 6; ++i) be32(124 + i * 4, i + 1);
    std::memcpy(chd.data() + hunk, iso.data(), iso.size());

    const std::string source = settings.pspIsoDir + "/Game.CHD";
    const std::string target = settings.pspIsoDir + "/Game.iso";
    CHECK(!install([](const std::string& stage, float, const std::string&) {
        return stage != "Converting CHD to ISO";
    }));
    CHECK(err == "Cancelled" && path.empty() && id.empty());
    CHECK(!StorageManager::fileExists(target) && !StorageManager::fileExists(target + ".part"));
    auto pending = PlatformPSP::scanLocalRoms(settings);
    CHECK(pending.size() == 1 && pending.front().filePath == source);
    CHECK(!EmulatorRegistry::planLaunch("psp", source, settings, "").ok);
    CHECK(install());
    CHECK(http.downloads == 1 && path == target && id == "NPJH50261");
    CHECK(StorageManager::fileExists(source));
    auto installed = PlatformPSP::scanLocalRoms(settings);
    CHECK(installed.size() == 1 && installed.front().filePath == target && installed.front().discId == id);
    CHECK(!install());
    std::vector<uint8_t> actual;
    CHECK(StorageManager::readFileBytes(target, actual) && actual == iso);

    detail.fsName = "Fresh.chd";
    CHECK(install());
    CHECK(path == settings.pspIsoDir + "/Fresh.iso" && id == "NPJH50261");
    CHECK(!StorageManager::fileExists(settings.pspIsoDir + "/Fresh.chd"));
    detail.fsName = "Unsupported.bin";
    CHECK(!install() && http.downloads == 2);

    const std::string archiveRoot = tmpDir + "/archive";
    CHECK(StorageManager::writeFileAtomic(archiveRoot + "/NPJH50261/Archived.chd", chd.data(), chd.size()));
    detail.fsName = "Truncated.chd";
    chd.pop_back();
    CHECK(!install() && !err.empty() && path.empty());
    CHECK(!StorageManager::fileExists(settings.pspIsoDir + "/Truncated.iso"));
    chd.push_back(0);
    detail.fsName = "Broken.chd";
    chd[hunk + 16 * 2048] = 0;
    CHECK(!install() && !err.empty() && path.empty() && id.empty());
    CHECK(!StorageManager::fileExists(settings.pspIsoDir + "/Broken.iso"));

    detail.fsName = "Bundle.zip";
    CHECK(packPspSavedataToZip(archiveRoot, "NPJH50261", http.payload, err));
    CHECK(install());
    CHECK(path == settings.pspIsoDir + "/Archived.iso" && id == "NPJH50261");
    CHECK(StorageManager::readFileBytes(path, actual) && actual == iso);
}

void testPspCloudRestore(const std::string& tmpDir) {
    struct SaveHttp : PopsHttp {
        std::vector<uint8_t> newer, older;
        int requests = 0;
        HttpResponse downloadToFile(const std::string& url, const std::string& path, const TransferProgressFn&,
                                    int64_t start, int64_t, bool) override {
            ++requests;
            bool first = url.find("/saves/2/content") != std::string::npos;
            const auto& zip = first ? newer : older;
            if (first && requests == 1) CHECK(start == static_cast<int64_t>(zip.size()) - 65557);
            size_t pos = start > 0 ? static_cast<size_t>(start) : 0;
            HttpResponse response;
            if (pos >= zip.size()) return response;
            CHECK(StorageManager::writeFileAtomic(path, zip.data() + pos, zip.size() - pos));
            response.statusCode = pos ? 206 : 200;
            return response;
        }
    } http;
    StorageManager storage(tmpDir + "/psp-restore-test");
    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    SaveSyncCoordinator sync(api, storage);
    const std::string src = tmpDir + "/cloud";
    const std::string psp = src + "/BROKER/saves/PPSSPP/PSP";
    const std::string dst = tmpDir + "/native-saves";
    std::string noise(160000, ' ');
    uint32_t seed = 1;
    for (auto& c : noise) {
        seed = seed * 1664525u + 1013904223u;
        c = static_cast<char>(seed >> 24);
    }
    CHECK(StorageManager::writeFileAtomic(psp + "/NAND/flash0/unused.bin", noise));
    CHECK(StorageManager::writeFileAtomic(psp + "/SAVEDATA/UCUS00002/DATA.BIN", "demo"));
    std::string err;
    CHECK(packPspSavedataToZip(src, "BROKER", http.newer, err));
    CHECK(http.newer.size() > 131072);
    CHECK(StorageManager::writeFileAtomic(psp + "/SAVEDATA/UCUS00001_GameData0/DATA.BIN", "progress"));
    auto sfo = buildSyntheticParamSfo("UCUS00001", "Game", "MS");
    CHECK(StorageManager::writeFileAtomic(psp + "/SAVEDATA/UCUS00001_GameData0/PARAM.SFO", sfo.data(), sfo.size()));
    CHECK(packPspSavedataToZip(src, "BROKER", http.older, err));
    http.assets["https://romm.example/api/saves?rom_id=42"] =
        R"([{"id":1,"rom_id":42,"updated_at":"2026-12-02"},{"id":2,"rom_id":42,"updated_at":"2026-12-03","file_size_bytes":)"
        + std::to_string(http.newer.size()) + "}]";
    auto run = [&] { return sync.syncPspSavedataFolder("device", 42, "Game", "autosave", "ppsspp",
                                                      dst, "UCUS00001", "UCUS00001.zip"); };
    CHECK(run().status == SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(http.requests == 2);
    std::string data;
    const std::string file = dst + "/UCUS00001_GameData0/DATA.BIN";
    CHECK(StorageManager::readFileText(file, data) && data == "progress");
    CHECK(!StorageManager::fileExists(dst + "/UCUS00002/DATA.BIN"));
    CHECK(!StorageManager::fileExists(dst + "/BROKER/saves/PPSSPP/PSP/NAND/flash0/unused.bin"));
    auto rec = storage.findSaveReplica(42, "autosave");
    CHECK(rec && rec->serverSaveId == 1 && rec->fileSizeBytes == static_cast<int64_t>(8 + sfo.size()));
    CHECK(run().status == SaveSyncOutcomeStatus::SyncedUpToDate);
    CHECK(sync.pullServerPspSavedata("device", 42, "autosave", "ppsspp", 2, dst, "UCUS00001").status ==
          SaveSyncOutcomeStatus::IncompatibleSave);
    const auto extra = dst + "/UCUS00001_GameData0/EXTRA.BIN";
    CHECK(StorageManager::writeFileAtomic(extra, "keep"));
    CHECK(StorageManager::writeFileAtomic(file, noise));
    CHECK(sync.pullServerPspSavedata("device", 42, "autosave", "ppsspp", 1, dst, "UCUS00001").status ==
          SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(StorageManager::readFileText(extra, data) && data == "keep");
    CHECK(StorageManager::readFileText(file, data) && data == "progress");
    const auto blocked = tmpDir + "/blocked-save";
    CHECK(StorageManager::writeFileAtomic(blocked + "/UCUS00001_GameData0/DATA.BIN", "previous"));
    CHECK(StorageManager::mkdirRecursive(blocked + "/UCUS00001_GameData0/PARAM.SFO"));
    CHECK(sync.pullServerPspSavedata("device", 43, "autosave", "ppsspp", 1, blocked, "UCUS00001").status ==
          SaveSyncOutcomeStatus::OfflineOrFailed);
    CHECK(StorageManager::readFileText(blocked + "/UCUS00001_GameData0/DATA.BIN", data) && data == "previous");
    CHECK(!storage.findSaveReplica(43, "autosave"));
    http.older.resize(12);
    CHECK(sync.pullServerPspSavedata("device", 42, "autosave", "ppsspp", 1, dst, "UCUS00001").status ==
          SaveSyncOutcomeStatus::OfflineOrFailed);
    CHECK(StorageManager::readFileText(file, data) && data == "progress");
}

void testPopsSaveSync(const std::string& tmpDir) {
    PopsHttp http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example.net");
    StorageManager storage(tmpDir + "/pops_sync");
    SaveSyncCoordinator sync(api, storage);
    const std::string path = tmpDir + "/PSP/SAVEDATA/SLUS00594/SCEVMC0.VMP";
    auto pull = [&]() {
        return sync.pullServerSave("device", 42, "autosave", "pcsx-rearmed", 7, path);
    };

    std::string raw(0x20000, '\0');
    raw.replace(0, 2, "MC");
    for (int slot = 1; slot <= 15; ++slot) raw[slot * 128] = static_cast<char>(0xa0);
    const std::string blank = raw;
    raw[128] = 0x51;
    raw[0x2020] = 0x42;
    const std::string dir = tmpDir + "/PSP/SAVEDATA/SLUS00594";
    http.body = raw;
    auto setup = sync.syncSaveFile("device", 42, "Test", "autosave", "pcsx-rearmed", path, "game.srm");
    CHECK(setup.status == SaveSyncOutcomeStatus::NeedsPopsSetup && setup.deferredPopsSaveId == 7);
    CHECK(StorageManager::fileSize(dir) < 0 && !storage.findSaveReplica(42, "autosave"));
    CHECK(pull().status == SaveSyncOutcomeStatus::NeedsPopsSetup);
    PendingReturnSync deferred;
    deferred.active = true;
    deferred.romId = 42;
    deferred.emulatorTag = "pcsx-rearmed";
    deferred.savePath = path;
    deferred.slot = "autosave";
    deferred.deferredPopsSaveId = setup.deferredPopsSaveId;
    CHECK(storage.savePendingReturnSync(deferred));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::OfflineOrFailed);
    CHECK(storage.loadPendingReturnSync().has_value());

    std::string emptyCard(128, '\0');
    emptyCard.replace(1, 3, "PMV");
    emptyCard[4] = static_cast<char>(128);
    emptyCard += blank;
    CHECK(StorageManager::writeFileAtomic(path, emptyCard));
    CHECK(!popsSaveInitialized(path));
    CHECK(pull().status == SaveSyncOutcomeStatus::IncompatibleSave);
    CHECK(StorageManager::writeFileAtomic(dir + "/SCEVMC1.VMP", emptyCard));
    CHECK(StorageManager::writeFileAtomic(dir + "/PARAM.SFO", "POPS"));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(!storage.loadPendingReturnSync() && http.uploaded.empty());
    std::string restored;
    CHECK(StorageManager::readFileText(path, restored) && restored.size() == 0x20080 && restored.substr(128) == raw);
    CHECK(storage.savePendingReturnSync(deferred));
    http.body = blank;
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::IncompatibleSave);
    CHECK(!storage.loadPendingReturnSync() && http.uploaded.empty());
    std::string unchanged;
    CHECK(StorageManager::readFileText(path, unchanged) && unchanged == restored);
    CHECK(StorageManager::readFileText(dir + "/SCEVMC1.VMP", unchanged) && unchanged == emptyCard);

    http.body = raw.substr(0, raw.size() - 1);
    CHECK(pull().status == SaveSyncOutcomeStatus::IncompatibleSave);
    CHECK(StorageManager::readFileText(path, unchanged) && unchanged == restored);

    http.body = raw;
    CHECK(pull().status == SaveSyncOutcomeStatus::DownloadedFromServer);
    std::string vmp;
    CHECK(StorageManager::readFileText(path, vmp));
    CHECK(vmp.size() == 0x20080 && vmp.substr(0x80) == raw);
    if (vmp.size() != 0x20080) return;
    CHECK(vmp.substr(0x20, 20) != std::string(20, '\0'));
    CHECK(sync.syncSaveFile("device", 42, "Test", "autosave", "pcsx-rearmed", path, "game.srm").status ==
          SaveSyncOutcomeStatus::SyncedUpToDate);
    CHECK(http.negotiation.find(Md5Hasher::hashHex(raw)) != std::string::npos);
    CHECK(http.negotiation.find("\"file_size_bytes\":131072") != std::string::npos);
    http.body = vmp;
    CHECK(pull().status == SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(sync.syncSaveFile("device", 42, "Test", "autosave", "pcsx-rearmed", path, "game.srm").status ==
          SaveSyncOutcomeStatus::SyncedUpToDate);
    CHECK(http.negotiation.find(Md5Hasher::hashHex(vmp)) != std::string::npos);
    http.body[4] = 0;
    CHECK(pull().status == SaveSyncOutcomeStatus::IncompatibleSave);
    http.body = std::string(0x20000, '\0');
    CHECK(pull().status == SaveSyncOutcomeStatus::IncompatibleSave);
    std::string saved;
    CHECK(StorageManager::readFileText(path, saved) && saved == vmp);
    auto replica = storage.findSaveReplica(42, "autosave");
    CHECK(replica && replica->fileSizeBytes == 0x20000 && replica->contentMd5 == Md5Hasher::hashHex(raw));

    PendingReturnSync pending;
    pending.active = true;
    pending.romId = 42;
    pending.emulatorTag = "pcsx-rearmed";
    pending.savePath = path;
    pending.slot = "autosave";
    pending.uploadFileName = "game.vmp";
    pending.preLaunchMd5 = Md5Hasher::hashHex(vmp);
    pending.preLaunchSizeBytes = vmp.size();
    CHECK(storage.savePendingReturnSync(pending));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::SyncedUpToDate);
    pending.preLaunchMd5 = Md5Hasher::hashHex(raw);
    pending.preLaunchSizeBytes = raw.size();
    CHECK(storage.savePendingReturnSync(pending));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::SyncedUpToDate);
    CHECK(http.uploaded.empty());
    http.body = blank;
    CHECK(pull().status == SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(storage.savePendingReturnSync(pending));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::SyncedUpToDate);
    CHECK(!storage.loadPendingReturnSync() && http.uploaded.empty());
    http.body = raw;
    CHECK(sync.syncSaveFile("device", 42, "Test", "autosave", "pcsx-rearmed", path, "game.srm").status ==
          SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(http.negotiation.find("\"saves\":[]") != std::string::npos);
    CHECK(StorageManager::readFileText(path, saved) && saved.size() == 0x20080 && saved.substr(128) == raw);
    CHECK(http.uploaded.empty());
    raw[0x2020] = 0x43;
    http.body = raw;
    CHECK(pull().status == SaveSyncOutcomeStatus::DownloadedFromServer);
    CHECK(storage.savePendingReturnSync(pending));
    CHECK(sync.processPendingReturnSync("device").status == SaveSyncOutcomeStatus::UploadedToServer);
    CHECK(http.uploaded == raw);

    CHECK(StorageManager::writeFileAtomic(path, raw));
    CHECK(sync.pushSaveFile("device", 42, "autosave", "pcsx-rearmed", path, "game.vmp").status ==
          SaveSyncOutcomeStatus::IncompatibleSave);
    CHECK(sync.pullServerSave("device", 43, "autosave", "pcsx-rearmed", 7, tmpDir + "/game.srm").status ==
          SaveSyncOutcomeStatus::DownloadedFromServer);
}

void testPsxPopstationConverter(const std::string& tmpDir) {
    CHECK(parsePsxDiscIdFromSystemCnf("BOOT = cdrom:\\SLUS_005.94;1\r\nTCB = 4\r\n") == "SLUS00594");
    CHECK(parsePsxDiscIdFromSystemCnf("BOOT=cdrom:\\SCES-012.34;1") == "SCES01234");

    // Build a synthetic 36-sector 2048-byte PS1 ISO9660 image with SYSTEM.CNF -> SLUS00594
    std::vector<uint8_t> iso(36u * 2048u, 0);
    // Sector 16: PVD
    uint8_t* pvd = iso.data() + 16u * 2048u;
    pvd[0] = 0x01;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 0x01;
    // Root dir record at pvd + 156: LBA = 20, size = 2048
    pvd[156 + 0] = 34;
    pvd[156 + 2] = 20;
    pvd[156 + 10] = 0x00; pvd[156 + 11] = 0x08;
    // Sector 20: Root dir entry for SYSTEM.CNF;1 at LBA = 21, size = 32
    uint8_t* dir = iso.data() + 20u * 2048u;
    const char* fname = "SYSTEM.CNF;1";
    dir[0] = static_cast<uint8_t>(33 + std::strlen(fname) + 1);
    dir[2] = 21;
    dir[10] = 32;
    dir[32] = static_cast<uint8_t>(std::strlen(fname));
    std::memcpy(dir + 33, fname, std::strlen(fname));
    // Sector 21: SYSTEM.CNF text
    const char* cnf = "BOOT = cdrom:\\SLUS_005.94;1\r\n";
    std::memcpy(iso.data() + 21u * 2048u, cnf, std::strlen(cnf));

    std::string isoPath = tmpDir + "/TestPSX.iso";
    std::string dataPspPath = tmpDir + "/pops_data.psp";
    std::string ebootPath = tmpDir + "/PSX_OUT/EBOOT.PBP";
    CHECK(StorageManager::writeFileAtomic(isoPath, iso.data(), iso.size()));
    CHECK(StorageManager::writeFileAtomic(dataPspPath, "FAKE_PRX_STUB_DATA"));

    auto res = convertPsxDiscToPopsEboot(isoPath, ebootPath, "Metal Gear Solid", dataPspPath);
    CHECK(res.ok);
    CHECK(res.discId == "SLUS00594");
    CHECK(StorageManager::fileExists(ebootPath));

    auto meta = readPbpMetadata(ebootPath);
    CHECK(meta.valid);
    CHECK(meta.category == "ME");
    CHECK(meta.discId == "SLUS00594");
    CHECK(meta.title == "Metal Gear Solid");

    // Verify PSISOIMG0000 magic at DATA.PSAR offset
    std::vector<uint8_t> ebootBytes;
    CHECK(StorageManager::readFileBytes(ebootPath, ebootBytes));
    CHECK(ebootBytes.size() > 0x110000u);
    uint32_t psarOff = static_cast<uint32_t>(ebootBytes[36]) |
                       (static_cast<uint32_t>(ebootBytes[37]) << 8) |
                       (static_cast<uint32_t>(ebootBytes[38]) << 16) |
                       (static_cast<uint32_t>(ebootBytes[39]) << 24);
    CHECK((psarOff & 0xFFFFu) == 0u);
    CHECK(std::memcmp(ebootBytes.data() + psarOff, "PSISOIMG0000", 12) == 0);
    CHECK(std::memcmp(ebootBytes.data() + psarOff + 0x400, "_SLUS_00594", 11) == 0);
    CHECK(ebootBytes[psarOff + 0x12AC] == 0x03u);

    // Verify 80x80 default ICON0.PNG and 480x272 STARTDAT grayscale PNG
    uint32_t icon0Off = static_cast<uint32_t>(ebootBytes[12]) | (static_cast<uint32_t>(ebootBytes[13]) << 8) |
                        (static_cast<uint32_t>(ebootBytes[14]) << 16) | (static_cast<uint32_t>(ebootBytes[15]) << 24);
    CHECK(ebootBytes[icon0Off + 0] == 0x89u && ebootBytes[icon0Off + 1] == 'P');
    CHECK(ebootBytes[icon0Off + 19] == 80u && ebootBytes[icon0Off + 23] == 80u);

    uint32_t p1Off = static_cast<uint32_t>(ebootBytes[psarOff + 12]) |
                     (static_cast<uint32_t>(ebootBytes[psarOff + 13]) << 8) |
                     (static_cast<uint32_t>(ebootBytes[psarOff + 14]) << 16) |
                     (static_cast<uint32_t>(ebootBytes[psarOff + 15]) << 24);
    CHECK(psarOff + p1Off + 0x50 + 26 < ebootBytes.size());
    CHECK(std::memcmp(ebootBytes.data() + psarOff + p1Off, "STARTDAT", 8) == 0);
    const uint8_t* logoPng = ebootBytes.data() + psarOff + p1Off + 0x50;
    CHECK(logoPng[0] == 0x89u && logoPng[1] == 'P' && logoPng[18] == 0x01u && logoPng[19] == 0xE0u);
    CHECK(logoPng[22] == 0x01u && logoPng[23] == 0x10u && logoPng[25] == 0x00u);

    auto offset = [&](size_t index) {
        const uint8_t* p = ebootBytes.data() + 8 + index * 4;
        return p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24);
    };
    auto decodeSection = [&](int index, int w, int h) {
        int start = offset(index), end = offset(index + 1);
        CHECK(start > 0 && end > start && static_cast<size_t>(end) <= ebootBytes.size());
        if (start <= 0 || end <= start || static_cast<size_t>(end) > ebootBytes.size()) return std::vector<uint8_t>{};
        int width = 0, height = 0;
        auto* pixels = stbi_load_from_memory(ebootBytes.data() + start, end - start, &width, &height, nullptr, 4);
        CHECK(pixels && width == w && height == h);
        std::vector<uint8_t> result;
        if (pixels) result.assign(pixels, pixels + width * height * 4);
        stbi_image_free(pixels);
        return result;
    };
    const auto defaultIcon = decodeSection(1, 80, 80);
    const auto defaultBackground = decodeSection(4, 480, 272);
    CHECK(!defaultIcon.empty() && defaultIcon[0] != defaultIcon[(40 * 80 + 40) * 4]);

    PopsHttp http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example.net");
    auto detail = json_api::parseRomDetail(R"({"id":42,"path_cover_small":"/cover.webp",
        "ss_metadata":{"box2d_path":"roms/1/42/box2d/front.jpg"},
        "merged_screenshots":["roms/1/42/screenshots/0.png","/unused.jpg"]})", api.origin());
    CHECK(detail && detail->screenshotUrls.size() == 2);
    if (!detail || detail->screenshotUrls.size() != 2) return;
    const std::string resources = api.origin() + "/assets/romm/resources/roms/1/42/";
    const std::string box = resources + "box2d/front.jpg", screenshot = resources + "screenshots/0.png";
    // A solid 12x12 WebP and a 16x32 JPEG with a light center stripe. Extensions deliberately disagree.
    static const char webp[] = "\x52\x49\x46\x46\x1e\0\0\0WEBPVP8L\x11\0\0\0"
                               "\x2f\x0b\xc0\x02\x00\x07\xd0\x9b\x72\x37\xa1\xff\x81\x88\xe8\x7f\0\0";
    static const char jpeg[] =
        "\xff\xd8\xff\xe0\x00\x10\x4a\x46\x49\x46\x00\x01\x01\x00\x00\x01"
        "\x00\x01\x00\x00\xff\xdb\x00\x43\x00\x02\x01\x01\x01\x01\x01\x02"
        "\x01\x01\x01\x01\x02\x02\x02\x02\x04\x03\x02\x02\x02\x02\x05\x04"
        "\x04\x03\x04\x06\x05\x06\x06\x06\x05\x06\x06\x06\x07\x09\x08\x06"
        "\x07\x09\x07\x06\x06\x08\x0b\x08\x09\x0a\x0a\x0a\x0a\x0a\x06\x08"
        "\x0b\x0c\x0b\x0a\x0c\x09\x0a\x0a\x0a\xff\xc0\x00\x0b\x08\x00\x20"
        "\x00\x10\x01\x01\x11\x00\xff\xc4\x00\x16\x00\x01\x01\x01\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x09\x0a\xff\xc4"
        "\x00\x18\x10\x00\x02\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x00\x00\x1a\x69\xa7\xe5\xff\xda\x00\x08\x01\x01\x00\x00"
        "\x3f\x00\xcf\xf8\x2d\x22\x83\x48\x5d\x4d\xac\x14\x1a\x42\xea\x6d"
        "\x60\xdf\x31\xe9\x6c\xe4\x86\xf9\x8f\x4b\x67\x24\x8b\x60\xff\xd9";
    http.assets[box].assign(webp, sizeof(webp) - 1);
    http.assets[screenshot].assign(jpeg, sizeof(jpeg) - 1);
    http.assets[api.origin() + "/cover.webp"].assign(ebootBytes.begin() + offset(1), ebootBytes.begin() + offset(2));
    auto art = fetchPopsArtwork(api, *detail);
    CHECK(http.artworkRequests == std::vector<std::string>({box, screenshot}));
    CHECK(art.iconRgba.size() == 80 * 80 * 4 && art.iconRgba[0] == 220);
    // Option A PIC1: left XMB safe zone is dimmed by the readability scrim while the uncropped
    // right-framed screenshot keeps the bright center stripe intact.
    const size_t leftXmbPx = (480 * 136 + 20) * 4;
    const size_t framedCenterPx = (480 * 136 + 350) * 4;
    CHECK(art.backgroundRgba.size() == 480 * 272 * 4 &&
          art.backgroundRgba[leftXmbPx] < 90 &&
          art.backgroundRgba[framedCenterPx] > 195 &&
          art.backgroundRgba[framedCenterPx + 3] == 255);
    CHECK(convertPsxDiscToPopsEboot(isoPath, ebootPath, "Test", dataPspPath, art).ok);
    CHECK(StorageManager::readFileBytes(ebootPath, ebootBytes));
    CHECK(decodeSection(1, 80, 80) == art.iconRgba);
    CHECK(decodeSection(4, 480, 272) == art.backgroundRgba);
    CHECK(std::memcmp(ebootBytes.data() + offset(6), "FAKE_PRX_STUB_DATA", 18) == 0);
    CHECK((offset(7) & 0xffff) == 0 && std::memcmp(ebootBytes.data() + offset(7), "PSISOIMG0000", 12) == 0);

    http.assets[box] = "broken artwork";
    http.assets.erase(screenshot);
    auto fallback = fetchPopsArtwork(api, *detail);
    CHECK(fallback.iconRgba == defaultIcon && fallback.backgroundRgba.empty());
    CHECK(convertPsxDiscToPopsEboot(isoPath, ebootPath, "Test", dataPspPath, fallback).ok);
    CHECK(StorageManager::readFileBytes(ebootPath, ebootBytes));
    CHECK(decodeSection(4, 480, 272) == defaultBackground);

    const std::string sibling = resources + "box2d/box2d.webp";
    const std::string small = resources + "cover/small.png";
    http.assets[sibling].assign(webp, sizeof(webp) - 1);
    http.assets[small] = http.assets[api.origin() + "/cover.webp"];
    RomDetail coverOnly;
    coverOnly.boxArt.coverSmall = small;
    http.artworkRequests.clear();
    CHECK(fetchPopsArtwork(api, coverOnly).iconRgba == art.iconRgba);
    CHECK(http.artworkRequests == std::vector<std::string>({sibling}));
    http.assets.erase(sibling);
    CHECK(fetchPopsArtwork(api, coverOnly).iconRgba == defaultIcon);
}

void testMultiDiscPops(const std::string& tmpDir) {
    // 1. Disc tag parsing & sibling grouping matching real RomM server responses (FF9 Rev 1 + FF7 w/ bonus discs)
    auto t1 = parsePsxDiscTag("Final Fantasy IX (USA) (Disc 1) (Rev 1).chd");
    auto t2 = parsePsxDiscTag("Final Fantasy IX (USA) (Disc 2) (Rev 1)");
    auto t2Old = parsePsxDiscTag("Final Fantasy IX (USA) (Disc 2)");
    auto tBonus = parsePsxDiscTag("Final Fantasy VII (USA) (Interactive Sampler CD)");
    CHECK(t1.hasDisc && t1.discNumber == 1);
    CHECK(t2.hasDisc && t2.discNumber == 2 && t1.baseKey == t2.baseKey);
    CHECK(t2Old.hasDisc && t2Old.baseKey != t1.baseKey);
    CHECK(!tBonus.hasDisc);

    // Parse sibling_roms JSON just like RomM returns for Final Fantasy IX (Rev 1)
    const std::string ff9Json = R"json({
        "id": 29652,
        "name": "Final Fantasy IX",
        "fs_name": "Final Fantasy IX (USA) (Disc 1) (Rev 1).chd",
        "platform_slug": "psx",
        "sibling_roms": [
            {"id": 29653, "name": "Final Fantasy IX", "fs_name_no_ext": "Final Fantasy IX (USA) (Disc 1)"},
            {"id": 29654, "name": "Final Fantasy IX", "fs_name_no_ext": "Final Fantasy IX (USA) (Disc 2) (Rev 1)"},
            {"id": 29655, "name": "Final Fantasy IX", "fs_name_no_ext": "Final Fantasy IX (USA) (Disc 2)"},
            {"id": 29656, "name": "Final Fantasy IX", "fs_name_no_ext": "Final Fantasy IX (USA) (Disc 3) (Rev 1)"},
            {"id": 29658, "name": "Final Fantasy IX", "fs_name_no_ext": "Final Fantasy IX (USA) (Disc 4) (Rev 1)"}
        ]
    })json";
    auto ff9Det = json_api::parseRomDetail(ff9Json, "https://romm.example");
    CHECK(ff9Det.has_value());
    if (ff9Det) {
        auto discs = collectPsxSiblingDiscs(*ff9Det);
        CHECK(discs.size() == 4);
        if (discs.size() == 4) {
            CHECK(discs[0].discNumber == 1 && discs[0].romId == 29652);
            CHECK(discs[1].discNumber == 2 && discs[1].romId == 29654);
            CHECK(discs[2].discNumber == 3 && discs[2].romId == 29656);
            CHECK(discs[3].discNumber == 4 && discs[3].romId == 29658);
        }
    }

    // Opening Disc 2 of FF7 with bonus discs still collects Disc 1, 2, 3 in order and excludes bonus CDs
    RomDetail ff7;
    ff7.id = 29664;
    ff7.title = "Final Fantasy VII";
    ff7.fsName = "Final Fantasy VII (USA) (Disc 2).chd";
    ff7.siblingRoms = {
        {29663, "Final Fantasy VII", "Final Fantasy VII (USA) (Disc 1)"},
        {29665, "Final Fantasy VII", "Final Fantasy VII (USA) (Disc 3)"},
        {29666, "Final Fantasy VII", "Final Fantasy VII (USA) (Interactive Sampler CD)"},
        {29667, "Final Fantasy VII", "Final Fantasy VII (USA) (Square Soft on PlayStation Previews)"}
    };
    auto ff7Discs = collectPsxSiblingDiscs(ff7);
    CHECK(ff7Discs.size() == 3);
    if (ff7Discs.size() == 3) {
        CHECK(ff7Discs[0].romId == 29663 && ff7Discs[1].romId == 29664 && ff7Discs[2].romId == 29665);
    }

    // Multi-file RomM folder with .m3u + 3 .chd files
    RomDetail multiFile;
    multiFile.id = 99;
    multiFile.hasMultipleFiles = true;
    multiFile.files = {
        {1, "Game (Disc 3).chd", 100, true, "", "", ""},
        {2, "Game.m3u", 50, true, "", "", ""},
        {3, "Game (Disc 1).chd", 100, true, "", "", ""},
        {4, "Game (Disc 2).chd", 100, true, "", "", ""}
    };
    auto mfDiscs = collectPsxMultiFileDiscs(multiFile);
    CHECK(mfDiscs.size() == 3);
    if (mfDiscs.size() == 3) {
        CHECK(mfDiscs[0].fileName == "Game (Disc 1).chd");
        CHECK(mfDiscs[1].fileName == "Game (Disc 2).chd");
        CHECK(mfDiscs[2].fileName == "Game (Disc 3).chd");
    }

    // 2. End-to-end 3-disc PSTITLEIMG000000 EBOOT.PBP generation & structural verification
    auto writeSyntheticPsxIso = [](const std::string& path, const std::string& bootCode) {
        // Minimal 36-sector 2048-byte ISO with PVD at LBA 16, root dir at LBA 20, SYSTEM.CNF at LBA 21
        std::vector<uint8_t> iso(36u * 2048u, 0);
        uint8_t* pvd = iso.data() + 16u * 2048u;
        pvd[0] = 1;
        std::memcpy(pvd + 1, "CD001", 5);
        pvd[6] = 1;
        uint8_t* rootRec = pvd + 156;
        rootRec[0] = 34;
        rootRec[2] = 20; // root dir LBA = 20
        rootRec[10] = 0; rootRec[11] = 8; // size = 2048

        uint8_t* dir = iso.data() + 20u * 2048u;
        const std::string fn = "SYSTEM.CNF;1";
        dir[0] = static_cast<uint8_t>(33 + fn.size() + (fn.size() % 2 == 0 ? 1 : 0));
        dir[2] = 21; // SYSTEM.CNF LBA = 21
        const std::string cnf = "BOOT = cdrom:\\" + bootCode + ";1\r\nTCB = 4\r\n";
        dir[10] = static_cast<uint8_t>(cnf.size());
        dir[32] = static_cast<uint8_t>(fn.size());
        std::memcpy(dir + 33, fn.data(), fn.size());
        std::memcpy(iso.data() + 21u * 2048u, cnf.data(), cnf.size());
        CHECK(StorageManager::writeFileAtomic(path, iso.data(), iso.size()));
    };

    const std::string mdDir = tmpDir + "/psx_multidisc";
    StorageManager::mkdirRecursive(mdDir);
    const std::string d1 = mdDir + "/disc1.iso";
    const std::string d2 = mdDir + "/disc2.iso";
    const std::string d3 = mdDir + "/disc3.iso";
    writeSyntheticPsxIso(d1, "SCUS_941.63");
    writeSyntheticPsxIso(d2, "SCUS_941.64");
    writeSyntheticPsxIso(d3, "SCUS_941.65");

    const std::string dataPspPath = mdDir + "/pops_data.psp";
    CHECK(StorageManager::writeFileAtomic(dataPspPath, "FAKE_PRX_STUB_DATA"));

    const std::string ebootPath = mdDir + "/EBOOT.PBP";
    auto conv = convertPsxDiscsToPopsEboot({d1, d2, d3}, ebootPath, "Final Fantasy VII", dataPspPath);
    CHECK(conv.ok && conv.discCount == 3 && conv.discId == "SCUS94163");

    std::vector<uint8_t> pbp;
    CHECK(StorageManager::readFileBytes(ebootPath, pbp) && pbp.size() > 0x100000u);
    if (!conv.ok || pbp.size() <= 0x100000u) return;
    auto u32le = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(pbp[off]) |
               (static_cast<uint32_t>(pbp[off + 1]) << 8) |
               (static_cast<uint32_t>(pbp[off + 2]) << 16) |
               (static_cast<uint32_t>(pbp[off + 3]) << 24);
    };
    const uint32_t psarOff = u32le(36);
    CHECK((psarOff & 0xFFFFu) == 0);
    CHECK(std::memcmp(pbp.data() + psarOff, "PSTITLEIMG000000", 16) == 0);
    CHECK(std::memcmp(pbp.data() + psarOff + 0x264, "_SCUS_94163", 11) == 0);

    // Verify 3 disc offsets (all 32 KB aligned) + 2 unused zero slots, each starting with PSISOIMG0000
    const char* expectedIds[3] = {"_SCUS_94163", "_SCUS_94164", "_SCUS_94165"};
    for (int i = 0; i < 3; ++i) {
        uint32_t dOff = u32le(psarOff + 0x200 + i * 4);
        CHECK(dOff >= 0x8000u && (dOff & 0x7FFFu) == 0);
        CHECK(psarOff + dOff + 0x410 < pbp.size());
        CHECK(std::memcmp(pbp.data() + psarOff + dOff, "PSISOIMG0000", 12) == 0);
        CHECK(std::memcmp(pbp.data() + psarOff + dOff + 0x400, expectedIds[i], 11) == 0);
    }
    CHECK(u32le(psarOff + 0x200 + 3 * 4) == 0);
    CHECK(u32le(psarOff + 0x200 + 4 * 4) == 0);

    // Verify STARTDAT at endOffset and PARAM.SFO DISC_ID matches Disc 1
    const uint32_t endOff = u32le(psarOff + 0x10);
    CHECK(psarOff + endOff + 8 <= pbp.size());
    CHECK(std::memcmp(pbp.data() + psarOff + endOff, "STARTDAT", 8) == 0);

    // XMB folder names under ms0:/PSP/GAME/ must stay <= 31 printable ASCII chars to avoid "Corrupted Data".
    CHECK(StorageManager::makePspGameFolderName("Final Fantasy VIII (USA)") == "Final Fantasy VIII (USA)");
    const std::string ac3Long =
        "Ace Combat 3 - Electrosphere (Japan, Asia) (Rev 1) [T-En by Load Word Team v1.1]";
    const std::string ac3Folder = StorageManager::makePspGameFolderName(ac3Long);
    CHECK(ac3Folder.size() <= 31 && ac3Folder.size() >= 10);
    CHECK(ac3Folder == StorageManager::makePspGameFolderName(ac3Long));
    const std::string ac3Rev2 = StorageManager::makePspGameFolderName(
        "Ace Combat 3 - Electrosphere (Japan, Asia) (Rev 2) [T-En by Load Word Team v1.1]");
    CHECK(ac3Rev2.size() <= 31 && ac3Rev2 != ac3Folder);

    auto dirExists = [](const std::string& p) {
        struct stat st{};
        return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };

    // Cancelling multi-disc conversion on Disc 1 or Disc 2 must never leave an empty PSP/GAME/<folder> behind.
    const std::string cancelDir1 = mdDir + "/CancelledDisc1";
    auto cancel1 = convertPsxMultiDiscToPopsEboot(
        2,
        [&](size_t, std::string&, bool& outCancelled, std::string& errOut) {
            outCancelled = true;
            errOut = "Cancelled";
            return false;
        },
        nullptr,
        cancelDir1 + "/EBOOT.PBP",
        "Metal Gear Solid",
        dataPspPath
    );
    CHECK(!cancel1.ok && cancel1.cancelled);
    CHECK(!dirExists(cancelDir1));

    const std::string cancelDir2 = mdDir + "/CancelledDisc2";
    auto cancel2 = convertPsxMultiDiscToPopsEboot(
        2,
        [&](size_t idx, std::string& outPath, bool& outCancelled, std::string& errOut) {
            if (idx == 0) {
                outPath = d1;
                return true;
            }
            outCancelled = true;
            errOut = "Cancelled";
            return false;
        },
        nullptr,
        cancelDir2 + "/EBOOT.PBP",
        "Metal Gear Solid",
        dataPspPath
    );
    CHECK(!cancel2.ok && cancel2.cancelled);
    CHECK(!dirExists(cancelDir2));

    // Cancelling single-disc conversion must also remove its empty parent folder.
    const std::string cancelSingleDir = mdDir + "/CancelledSingle";
    auto cancelSingle = convertPsxDiscToPopsEboot(
        d1,
        cancelSingleDir + "/EBOOT.PBP",
        "Cancelled Single",
        dataPspPath,
        PopsArtwork{},
        [](uint64_t, uint64_t, const std::string&) { return false; }
    );
    CHECK(!cancelSingle.ok && cancelSingle.cancelled);
    CHECK(!dirExists(cancelSingleDir));

    ParamSfoInfo info = parseParamSfo(pbp.data() + u32le(8), u32le(12) - u32le(8));
    CHECK(info.valid && info.discId == "SCUS94163" && info.title == "Final Fantasy VII");
}

void testLaunchHandoff(const std::string& tmpDir) {
    AppSettings settings;
    settings.storageRoot = tmpDir + "/handoff";
    settings.autoSyncSaves = false;
    StorageManager storage(settings.storageRoot + "/data");
    RomDetail detail;
    detail.id = 42;
    std::string error;
    int launches = 0;
    auto launch = [&](const std::string& slug, const std::string& path) {
        detail.platformSlug = slug;
        // The host launcher stops at the hardware boundary, after the callback.
        PlatformPSP::launchPreparedRom(storage, settings, detail, settings.storageRoot + path,
                                       "SLUS00594", "autosave", error, 0, [&]() { ++launches; });
    };
    launch("psx", "/PSP/GAME/Test/EBOOT.PBP");
    CHECK(launches == 0);
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/PSP/GAME/Test/EBOOT.PBP", "PBP"));
    launch("psx", "/PSP/GAME/Test/EBOOT.PBP");
    CHECK(launches == 1);
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/ISO/Test.iso", "ISO"));
    launch("psp", "/ISO/Test.iso");
    CHECK(launches == 2);
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/ROMS/atari2600/Test.a26", "ROM"));
    launch("atari2600", "/ROMS/atari2600/Test.a26");
    CHECK(launches == 2);
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/PSP/GAME/RomMulus/cores/stella.pbp", "PBP"));
    launch("atari2600", "/ROMS/atari2600/Test.a26");
    CHECK(launches == 3);
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/PSP/GAME/PicoDrive/EBOOT.PBP", "PBP"));
    CHECK(StorageManager::writeFileAtomic(settings.storageRoot + "/ROMS/genesis/Test.md", "ROM"));
    launch("genesis", "/ROMS/genesis/Test.md");
    CHECK(launches == 4 && !storage.loadPendingReturnSync());
}

void testLaunchHistory() {
    struct HistoryHttp : PopsHttp {
        std::vector<HttpRequest> requests;
        int status = 200;
        HttpResponse execute(const HttpRequest& req) override {
            requests.push_back(req);
            HttpResponse response;
            response.statusCode = status;
            response.body = req.method == "POST" ? R"({"results":[{"status":"created"}]})"
                : R"({"items":[{"id":42,"platform_slug":"psx","rom_user":{"last_played":"2026-12-31T00:00:00Z"}}]})";
            return response;
        }
    } http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    CHECK(api.reportGameLaunch("device", 42, "slot-2", 1798675200));
    CHECK(http.requests.size() == 1);
    if (http.requests.empty()) return;
    const auto& launch = http.requests.front();
    CHECK(launch.method == "POST" && launch.url == "https://romm.example/api/play-sessions");
    CHECK(launch.timeoutSeconds > 0 && launch.timeoutSeconds <= 3);
    CHECK(nlohmann::json::parse(launch.body, nullptr, false) == nlohmann::json::parse(R"({
        "device_id":"device","sessions":[{"rom_id":42,"save_slot":"slot-2","duration_ms":1000,
        "start_time":"2026-12-30T23:59:59Z","end_time":"2026-12-31T00:00:00Z"}]})"));

    auto page = api.fetchContinuePlaying();
    CHECK(http.requests.back().url.find("last_played=true") != std::string::npos);
    CHECK(page.success && page.value.roms.size() == 1 && page.value.roms.front().id == 42);

    http.status = 503;
    CHECK(!api.reportGameLaunch("", 42, "autosave", 1798675200));
    CHECK(http.requests.size() == 3 && http.requests.back().body.find("device_id") == std::string::npos);
}

void testCancelledSignIn() {
    struct LoginHttp : PopsHttp {
        bool triedMint = false;
        HttpResponse execute(const HttpRequest& req) override {
            HttpResponse response;
            if (req.url == "https://romm.example/api/devices") {
                response.cancelled = true;
                response.errorMessage = "Interrupted";
            } else {
                if (req.url == "https://romm.example/api/client-tokens") triedMint = true;
                response.statusCode = 200;
                response.body = "{}";
            }
            return response;
        }
    } http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    auto login = api.loginWithCredentials("player", "", "PSP", "test-device");
    CHECK(!login.success && login.cancelled && !http.triedMint);
}

void testStreamRecovery() {
    struct StreamHttp : PopsHttp {
        std::vector<HttpRequest> requests;
        int status = 409;
        HttpResponse execute(const HttpRequest& req) override {
            requests.push_back(req);
            HttpResponse response;
            response.statusCode = status;
            response.body = body;
            return response;
        }
    } http;
    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    StreamingClaimConflict conflict;
    http.body = R"({"detail":{"draining":false,"rom_name":"Previous game","claimed_at":"2026-12-30T12:00:00+00:00"}})";
    CHECK(api.claimStreamSession(42, 0, 0, false, &conflict).httpStatus == 409);
    http.status = 200;
    http.body = R"({"status":"ended","platform":"ps2"})";
    CHECK(!api.findOwnedStream("ps2", conflict).success);
    CHECK(http.requests.back().method == "GET");
    CHECK(http.requests.back().url == "https://romm.example/api/streaming/sessions/ps2/status?claimed_at=2026-12-30T12%3A00%3A00%2B00%3A00");
    http.body = R"({"status":"active","platform":"ps3"})";
    CHECK(!api.findOwnedStream("ps2", conflict).success);
    http.body = R"({"status":"active","platform":"ps2","host":"/game"})";
    auto owned = api.findOwnedStream("ps2", conflict);
    CHECK(owned.success && owned.value.romName == "Previous game");
    CHECK(owned.value.claimedAt == "2026-12-30T12:00:00+00:00");
    CHECK(http.requests.size() == 4);
    http.body = R"({"status":"released","platform":"ps2"})";
    CHECK(api.releaseStreamSession(owned.value.platform, true, owned.value.container, owned.value.claimedAt));
    CHECK(http.requests.back().method == "DELETE");
    CHECK(http.requests.back().url == "https://romm.example/api/streaming/sessions/ps2?save=true&claimed_at=2026-12-30T12%3A00%3A00%2B00%3A00");

    http.status = 409;
    http.body = R"({"detail":{"draining":true,"claimed_at":"old"}})";
    CHECK(!api.claimStreamSession(42, 0, 0, false, &conflict).success);
    CHECK(conflict.draining && conflict.claimedAt.empty());
    CHECK(!api.findOwnedStream("ps2", conflict).success);
    http.body = R"({"detail":{"message":"Busy","rom_name":"Previous game"}})";
    CHECK(!api.claimStreamSession(42, 0, 0, false, &conflict).success);
    CHECK(!conflict.draining && !api.findOwnedStream("ps2", conflict).success);
    CHECK(http.requests.size() == 7);
}

void testStreamingAndWebRtcProtocol() {
    StreamingConfig cfg;
    const char* cfgJson = R"({"enabled":true,"containers":[{"platform":"ps2","host":"/streaming-ps2","label":"PCSX2","emulator":"pcsx2","supports_live_states":true,"capabilities":{"max_slots":4}}]})";
    CHECK(streaming::parseStreamingConfig(cfgJson, cfg));
    CHECK(cfg.enabled);
    CHECK(cfg.isPlatformStreamable("ps2"));
    CHECK(!cfg.isPlatformStreamable("atari2600"));
    StreamingExitStatus exit;
    CHECK(streaming::parseExitStatus(R"({"status":"ok","platform":"ps3","saved":true,"released":true})", exit));
    CHECK(exit.saved && exit.released);
    CHECK(streaming::parseExitStatus(R"({"status":"ok","saved":false,"released":true})", exit));
    CHECK(!exit.saved && exit.released);
    CHECK(streaming::parseExitStatus(R"({"status":"ok","saved":true,"released":false})", exit));
    CHECK(exit.saved && !exit.released);
    CHECK(!streaming::parseExitStatus(R"({"status":"ok"})", exit));
    CHECK(!exit.saved && !exit.released);
    CHECK(streaming::resolveRoomUrl("https://romm.dufserver.net", "/streaming-ps2") == "https://romm.dufserver.net/streaming-ps2");

    std::string cmd = streaming::buildSettingsCommand(480, 272, true, "jpeg", 74);
    CHECK(cmd.find("\"framerate\":30,") != std::string::npos);
    CHECK(cmd.find("480") != std::string::npos);
    CHECK(cmd.find("272") != std::string::npos);
    CHECK(cmd.find("\"encoder\":\"jpeg\"") != std::string::npos);
    CHECK(cmd.find("\"jpeg_quality\":74") != std::string::npos);
    CHECK(cmd.find("video_bitrate") == std::string::npos);
    CHECK(cmd.find("\"video_streaming_mode\":\"websockets\"") != std::string::npos);

    std::string avc = streaming::buildSettingsCommand(480, 272, true, "h264enc");
    CHECK(avc.find("\"framerate\":30,") != std::string::npos);
    CHECK(avc.find("\"video_bitrate\":500,") != std::string::npos);
    auto updated = streaming::buildSettingsCommand(320, 240, true, "h264enc", 84);
    CHECK(updated.find("\"framerate\":30,") != std::string::npos);
    CHECK(updated.find("\"video_bitrate\":500,") != std::string::npos);
    CHECK(avc.find("\"encoder\":\"h264enc\"") != std::string::npos);
    CHECK(avc.find("\"use_cpu\":true") != std::string::npos);
    CHECK(avc.find("\"cpu_encode_threading\":false") != std::string::npos);
    CHECK(avc.find("jpeg") == std::string::npos);

    CHECK(streaming::buildStreamApiStatusUrl("https://romm.dufserver.net/streaming-gc/?token=abc", "stream/") ==
          "https://romm.dufserver.net/streaming-gc/stream/api/status");
    CHECK(streaming::buildStreamApiSwitchUrl("https://romm.dufserver.net/streaming-gc", "/stream") ==
          "https://romm.dufserver.net/streaming-gc/stream/api/switch");
    CHECK(streaming::buildStreamModeSwitchBody("websockets") == "{\"mode\":\"websockets\"}");
    CHECK(streaming::buildStreamModeSwitchBody("webrtc") == "{\"mode\":\"webrtc\"}");

    StreamApiStatus apiSt;
    CHECK(streaming::parseStreamApiStatus(
        R"({"current_mode":"webrtc","available_modes":["websockets","webrtc"],"enable_dual_mode":true})", apiSt));
    CHECK(apiSt.currentMode == "webrtc");
    CHECK(apiSt.enableDualMode);
    CHECK(apiSt.supportsMode("websockets"));
    CHECK(apiSt.supportsMode("webrtc"));
    CHECK(!apiSt.supportsMode("webtransport"));

    webrtc::IceCandidate cand;
    CHECK(webrtc::parseIceCandidateLine("candidate:1 1 udp 2122260223 192.168.1.50 51234 typ host", cand));
    CHECK(cand.ip == "192.168.1.50");
    CHECK(cand.port == 51234);

    // Verify H.264 High Profile (0x64) Level 4.1 -> Main Profile (0x4D) Level 3.0 SPS rewrite preserves exact 480x272 dimensions!
    std::vector<uint8_t> highSps = {0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x29};
    {
        uint8_t cur = 0;
        int bc = 0;
        auto pb = [&](uint32_t bit) {
            cur = static_cast<uint8_t>((cur << 1) | (bit & 1u));
            if (++bc == 8) { highSps.push_back(cur); cur = 0; bc = 0; }
        };
        auto pue = [&](uint32_t v) {
            uint32_t x = v + 1u;
            int n = 0;
            for (uint32_t t = x; t > 1u; t >>= 1) ++n;
            for (int i = 0; i < n; ++i) pb(0);
            for (int i = n; i >= 0; --i) pb((x >> i) & 1u);
        };
        pue(0); // seq_parameter_set_id
        pue(1); // chroma_format_idc = 1 (4:2:0)
        pue(0); // bit_depth_luma_minus8
        pue(0); // bit_depth_chroma_minus8
        pb(0);  // qpprime_y_zero_transform_bypass_flag
        pb(0);  // seq_scaling_matrix_present_flag
        pue(0); // log2_max_frame_num_minus4
        pue(0); // pic_order_cnt_type
        pue(0); // log2_max_pic_order_cnt_lsb_minus4
        pue(1); // max_num_ref_frames
        pb(0);  // gaps_in_frame_num_value_allowed_flag
        pue(29); // pic_width_in_mbs_minus1 (30 * 16 = 480)
        pue(16); // pic_height_in_map_units_minus1 (17 * 16 = 272)
        pb(1);  // frame_mbs_only_flag
        pb(1);  // direct_8x8_inference_flag
        pb(0);  // frame_cropping_flag
        pb(0);  // vui_parameters_present_flag
        pb(1);  // rbsp_stop_one_bit
        while (bc != 0) pb(0);
    }
    int w0 = 0, h0 = 0;
    CHECK(webrtc::parseH264SpsDimensions(highSps.data(), highSps.size(), w0, h0));
    CHECK(w0 == 480 && h0 == 272);
    std::vector<uint8_t> mainSps;
    CHECK(webrtc::rewriteH264SpsForPsp(highSps.data(), highSps.size(), mainSps));
    if (mainSps.size() >= 8) {
        CHECK(mainSps[5] == 0x4D); // Main Profile
        CHECK(mainSps[7] == 30);   // Level 3.0
        int w1 = 0, h1 = 0;
        CHECK(webrtc::parseH264SpsDimensions(mainSps.data(), mainSps.size(), w1, h1));
        CHECK(w1 == 480 && h1 == 272);
    } else {
        CHECK(false);
    }

    // Pixelflux reserves eight references for invalidation. Keep the Baseline
    // profile and frame_num width while reducing the advertised reference count.
    const uint8_t realSelkiesSps[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xc0, 0x1e,
        0x89, 0x62, 0x41, 0xe0, 0x8e, 0x9a, 0x80, 0x80,
        0x80, 0xa0, 0x00, 0x00, 0x03, 0x00, 0x20, 0x00,
        0x00, 0x0f, 0x11, 0xe2, 0xc5, 0xc4, 0xc0
    };
    int sw0 = 0, sh0 = 0;
    uint32_t refs = 0;
    CHECK(webrtc::parseH264SpsDimensions(realSelkiesSps, sizeof(realSelkiesSps), sw0, sh0, &refs));
    CHECK(sw0 == 480 && sh0 == 272 && refs == 8);
    std::vector<uint8_t> clampedSps;
    CHECK(webrtc::rewriteH264SpsForPsp(realSelkiesSps, sizeof(realSelkiesSps), clampedSps));
    CHECK(clampedSps.size() >= 10 && clampedSps[5] == 0x42 && clampedSps[6] == 0xc0 &&
          clampedSps[7] == 30 && clampedSps[8] == 0x89);
    int sw1 = 0, sh1 = 0;
    CHECK(webrtc::parseH264SpsDimensions(clampedSps.data(), clampedSps.size(), sw1, sh1, &refs));
    CHECK(sw1 == 480 && sh1 == 272 && refs == 1);

    bool cabac = false, transform8x8 = false;
    uint8_t pps[] = {0, 0, 1, 0x68, 0xce, 0x3c, 0x80};
    CHECK(webrtc::parseH264Pps(pps, sizeof(pps), cabac, transform8x8));
    CHECK(!cabac && !transform8x8);
    pps[4] |= 0x20;
    CHECK(webrtc::parseH264Pps(pps, sizeof(pps), cabac, transform8x8));
    CHECK(cabac && !transform8x8);
    CHECK(!webrtc::parseH264Pps(pps, sizeof(pps) - 1, cabac, transform8x8));
}

void testStreamPadSampling() {
    streaming::PadSampleStats stats;
    uint32_t stamp = 0xffff0000u;
    stats.observe(stamp);
    for (int i = 0; i < 125; ++i) {
        stats.observe(stamp);
        stamp += 8000;
        stats.observe(stamp);
    }
    CHECK(stats.hz == 125 && stats.maxGapMs == 8);

    // A decode stall spans four samples. Only the newest was read.
    stamp += 32000;
    stats.observe(stamp);
    for (int i = 0; i < 121; ++i) {
        stamp += 8000;
        stats.observe(stamp);
    }
    CHECK(stats.hz == 122 && stats.maxGapMs == 32);

    // Firmware gaps are quantized to 8 ms. A 40 ms gap need not mean
    // the decoder blocked for 40 ms, or that every sample was that late.
    stats.finishStage("WebRTC pump", 26700);
    stats.finishStage("AVC decode", 6100);
    stats.finishStage("GU sync and flip", 5300);
    stamp += 40000;
    stats.observe(stamp);
    for (int i = 0; i < 120; ++i) {
        stamp += 8000;
        stats.observe(stamp);
    }
    CHECK(stats.hz == 121 && stats.maxGapMs == 40);
    CHECK(std::strcmp(stats.stage, "WebRTC pump") == 0 && stats.stageMs == 27);

    for (int i = 0; i < 125; ++i) {
        stats.finishStage("AVC decode", 6100);
        stamp += 8000;
        stats.observe(stamp);
    }
    CHECK(stats.maxGapMs == 8);
    CHECK(std::strcmp(stats.stage, "AVC decode") == 0 && stats.stageMs == 6);
}

void testGamepadDelivery() {
    using Packet = std::vector<uint8_t>;
    webrtc::SctpDataChannel client, server;
    client.reset();
    server.reset();
    auto deliver = [](webrtc::SctpDataChannel& to, const Packet& pkt, uint64_t nowMs = 0) {
        std::vector<Packet> replies;
        std::vector<std::string> texts;
        to.onIncomingPacket(pkt.data(), pkt.size(), replies, texts, nowMs);
        return replies;
    };
    auto pkt = client.buildInit();
    for (int i = 0; i < 4; ++i) {
        auto replies = deliver(i % 2 ? client : server, pkt);
        if (i < 3) {
            CHECK(replies.size() == 1);
            if (replies.empty()) return;
            pkt = std::move(replies.front());
        }
    }
    // Selkies opens a separate pointer channel. Neither opening order may
    // cause controller packets to go to that channel.
    for (bool pointerFirst : {false, true}) {
        auto peer = server;
        auto pad = client;
        if (pointerFirst) {
            deliver(pad, peer.buildOpenChannel(3, "pointer"));
            CHECK(!pad.isChannelOpen());
        }
        deliver(pad, peer.buildOpenChannel(1, "input"));
        if (!pointerFirst) deliver(pad, peer.buildOpenChannel(3, "pointer"));
        auto command = pad.buildSendText(streaming::buildGamepadConnectCommand(0, "PSP"), 10);
        CHECK(command.size() > 21 && command[20] == 0 && command[21] == 1);
    }
    auto opened = deliver(server, client.buildOpenChannel(0, "input"));
    for (const auto& reply : opened) deliver(client, reply);
    CHECK(client.isChannelOpen());

    auto down = client.buildSendText(streaming::buildGamepadButtonCommand(0, 0, 1), 100);
    auto up = client.buildSendText(streaming::buildGamepadButtonCommand(0, 0, 0), 130);
    CHECK(down.size() > 24 && up.size() > 24);
    if (down.size() <= 24 || up.size() <= 24) return;
    // Ordered DATA makes the peer wait for a missing press before delivering its release.
    CHECK((down[13] & 4) == 0 && (up[13] & 4) == 0);
    CHECK((down[13] & 8) != 0 && (up[13] & 8) != 0);
    CHECK(down[23] == 1 && up[23] == 2);

    // Server received the press but not the final release. No further input follows.
    CHECK(client.inputWaitMs(145) == 45);
    for (const auto& ack : deliver(server, down)) deliver(client, ack, 150);
    CHECK(client.lastInputAckMs() == 50 && client.inputWaitMs(150) == 20);
    CHECK(client.takeDueInputRetry(189).empty());
    CHECK(client.takeDueInputRetry(190) == up);
    CHECK(client.takeDueInputRetry(191).empty());
    for (const auto& ack : deliver(server, up)) deliver(client, ack, 205);
    CHECK(client.lastInputAckMs() == 75 && client.inputWaitMs(205) == 0);
    CHECK(client.takeDueInputRetry(1000).empty());

    // Reverse loss: TSN 4 (press) missing, TSN 5 (release) buffered at the server.
    auto press = client.buildSendText(streaming::buildGamepadButtonCommand(0, 0, 1), 1100);
    client.buildSendText(streaming::buildGamepadButtonCommand(0, 0, 0), 1130);
    Packet sack(32, 0);
    sack[12] = 3;
    sack[15] = 20;
    sack[19] = 3; // cumulative TSN
    sack[25] = 1; // one gap block
    sack[29] = sack[31] = 2;
    CHECK(deliver(client, sack) == std::vector<Packet>({press}));
    CHECK(client.takeDueInputRetry(1200) == press);
    CHECK(client.takeDueInputRetry(1200).empty());
    auto motion = client.buildSendText(streaming::buildGamepadAxisCommand(0, 1, 0.5f), 1220);
    CHECK(motion.size() > 13 && (motion[13] & 0x0c) == 0);
    client.reset();
    CHECK(client.takeDueInputRetry(2000).empty());
    CHECK(client.lastInputAckMs() == 0 && client.inputWaitMs(2000) == 0);
}

void testAvcPresentation() {
    streaming::AvcFrameQueue frames;
    int slots[streaming::AvcFrameQueue::kSlots]{};
    auto decode = [&](int picture) {
        slots[frames.writeSlot()] = picture;
        frames.publish(picture * 33u);
    };
    auto present = [&]() {
        int slot = frames.take();
        return slot < 0 ? -1 : slots[slot];
    };

    // Two pictures in a UDP burst, then no input on the next refresh.
    for (int i = 0; i < 60; i += 2) {
        decode(i);
        decode(i + 1);
        CHECK(present() == i + 1);
        CHECK(present() == -1);
    }
    for (int i = 60; i < 65; ++i) decode(i);
    CHECK(present() == 64);
    decode(65);
    decode(66);
    CHECK(present() == 66);
    CHECK(!frames.pending());

    CHECK(!frames.needsResync(199));
    CHECK(frames.needsResync(200));
    CHECK(!frames.needsResync(1000));
    CHECK(!frames.needsResync(150));
    CHECK(!frames.needsResync(220));
    CHECK(!frames.needsResync(33));
    CHECK(frames.needsResync(300));

    frames.publish(3000);
    CHECK(!frames.takeStallProbe(4499));
    CHECK(frames.takeStallProbe(4500));
    CHECK(!frames.takeStallProbe(9499));
    CHECK(frames.takeStallProbe(9500));
    frames.publish(9550);
    CHECK(!frames.takeStallProbe(11049));
    CHECK(frames.takeStallProbe(11050));
    frames = {};
    CHECK(!frames.takeStallProbe(20000));
}

void testH264ReceiveBudget() {
    webrtc::H264RtpReceiver receiver;
    std::vector<uint8_t> pictures;
    unsigned losses = 0;
    auto emit = [&](const std::vector<std::vector<uint8_t>>& nalus, bool loss) {
        if (loss) ++losses;
        else pictures.push_back(nalus.back().back());
    };
    auto enqueue = [&](uint16_t seq, uint8_t value, uint64_t ms, bool marker = true) {
        const uint8_t data[] = {0x41, value};
        webrtc::RtpHeaderInfo info{};
        info.seq = seq;
        info.timestamp = 0xffffe000u + value * 3000u;
        info.marker = marker;
        info.payloadLen = sizeof(data);
        receiver.enqueue(info, data, ms);
    };
    // A one-second burst across RTP clock and sequence wrap. Read ahead
    // without decoding, then catch up in pairs while preserving references.
    for (int i = 0; i <= 30; ++i) enqueue(static_cast<uint16_t>(65530 + i), i, 10);
    CHECK(pictures.empty() && receiver.queuedMs() == 1000);
    receiver.drainForDisplay(11, emit);
    CHECK(pictures == std::vector<uint8_t>({0, 1}) && receiver.queuedMs() == 933);
    for (int i = 0; i < 15; ++i) receiver.drainForDisplay(12 + i, emit);
    CHECK(pictures.size() == 31 && pictures.back() == 30 && !receiver.ready());
    CHECK(!losses && receiver.queuedMs() == 0);
    enqueue(25, 31, 30);
    enqueue(26, 61, 31);
    CHECK(receiver.queuedMs() == 0); // No frames during an idle second.
    receiver.reset();
    pictures.clear();

    // A large IDR can fill the read budget without reaching a marker.
    for (int i = 0; i < 32; ++i) enqueue(i, 1, 40, false);
    CHECK(receiver.needsDrain() && receiver.queuedMs() == 0);
    receiver.drainForDisplay(40, emit);
    CHECK(!receiver.ready() && pictures.empty());
    enqueue(33, 2, 41);
    CHECK(!receiver.ready());
    enqueue(32, 1, 42);
    CHECK(receiver.queuedMs() == 33);
    receiver.drainForDisplay(42, emit);
    CHECK(!losses && pictures == std::vector<uint8_t>({1, 2}));
    receiver.reset();
    pictures.clear();

    auto packet = [&](uint16_t seq, uint8_t value, uint64_t ms, bool marker = true) {
        enqueue(seq, value, ms, marker);
        return receiver.drain(ms, emit);
    };
    // A gap closes across sequence wrap. Return to the display after each
    // picture rather than decoding all three inside the first pump.
    CHECK(packet(65533, 1, 100));
    CHECK(!packet(65534, 2, 101, false));
    CHECK(!packet(0, 3, 102));
    CHECK(!packet(1, 4, 103));
    CHECK(packet(65535, 2, 104));
    CHECK(pictures == std::vector<uint8_t>({1, 2}));
    CHECK(receiver.drain(105, emit));
    CHECK(pictures == std::vector<uint8_t>({1, 2, 3}));
    CHECK(receiver.drain(106, emit));
    CHECK(!receiver.drain(107, emit));
    CHECK(pictures == std::vector<uint8_t>({1, 2, 3, 4}));
    CHECK(losses == 0);

    CHECK(!packet(3, 6, 108));
    CHECK(!packet(3, 6, 120));
    CHECK(!receiver.drain(125, emit, true));
    CHECK(receiver.drain(126, emit, true));
    CHECK(losses == 1 && pictures.size() == 4);
    CHECK(packet(4, 7, 127));
    CHECK(pictures.back() == 7);

    // A repair after the normal 18ms reorder timeout should still complete
    // the frame, without discarding the two subsequent pictures.
    receiver.reset();
    pictures.clear();
    losses = 0;
    CHECK(packet(65534, 1, 200));
    CHECK(!packet(0, 3, 201));
    CHECK(!packet(2, 5, 202));
    uint16_t pid = 0, mask = 0;
    CHECK(!receiver.takeNack(203, pid, mask));
    CHECK(receiver.takeNack(204, pid, mask));
    CHECK(pid == 65535 && mask == 2);
    CHECK(!receiver.takeNack(210, pid, mask));
    CHECK(!receiver.drain(225, emit, true));
    CHECK(packet(65535, 2, 226));
    CHECK(receiver.drain(227, emit));
    CHECK(packet(1, 4, 228));
    CHECK(receiver.drain(229, emit));
    CHECK(pictures == std::vector<uint8_t>({1, 2, 3, 4, 5}) && losses == 0);
    CHECK(!packet(4, 7, 240));
    CHECK(receiver.takeNack(243, pid, mask));
    CHECK(!receiver.drain(289, emit, true));
    CHECK(receiver.drain(290, emit, true));
    CHECK(losses == 1);

    // A second gap appears while the first retransmission is still in flight.
    receiver.reset();
    pictures.clear();
    losses = 0;
    CHECK(packet(10, 1, 300));
    CHECK(!packet(12, 3, 301));
    CHECK(receiver.takeNack(304, pid, mask) && pid == 11 && mask == 0);
    CHECK(!packet(14, 5, 310));
    CHECK(!receiver.takeNack(311, pid, mask));
    CHECK(receiver.takeNack(313, pid, mask) && pid == 13 && mask == 0);
    CHECK(packet(11, 2, 318));
    CHECK(receiver.drain(319, emit));
    CHECK(!receiver.takeNack(330, pid, mask));
    CHECK(!receiver.drain(330, emit, true));
    CHECK(packet(13, 4, 335));
    CHECK(receiver.drain(336, emit));
    CHECK(pictures == std::vector<uint8_t>({1, 2, 3, 4, 5}) && losses == 0);
}

void testVideoTiming() {
    const std::string sdp = "a=ice-ufrag:test\r\na=ice-pwd:example\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 97\r\na=rtpmap:97 H264/90000\r\n";
    const std::string uri = "http://www.webrtc.org/experiments/rtp-hdrext/video-timing";
    webrtc::ParsedSdpOffer offer;
    CHECK(webrtc::parseSdpOffer(sdp + "a=extmap:4/recvonly " + uri + "\r\n", offer));
    CHECK(!offer.videoTimingId);
    CHECK(webrtc::parseSdpOffer(sdp + "a=extmap:8/sendonly " + uri + "\r\n", offer));
    CHECK(offer.videoTimingId == 8);
    auto answer = webrtc::buildSdpAnswer(offer, "local", "pwd", "00", "127.0.0.1", 9000);
    CHECK(answer.find("a=extmap:8/recvonly " + uri + "\r\n") != std::string::npos);

    // One CSRC, a different extension, padding, then capture-to-packetization = 300 ms.
    uint8_t header[] = {
        0x91, 0xe1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2,
        0xbe, 0xde, 0, 5, 0x10, 1, 0, 0x8c, 1, 0, 2, 0, 6, 1, 44, 1, 55, 0, 0, 0, 0, 0, 0, 0
    };
    CHECK(webrtc::videoPacketizationMs(header, sizeof(header), offer.videoTimingId) == 300);
    CHECK(webrtc::videoPacketizationMs(header, sizeof(header), 6) == -1);
    CHECK(webrtc::videoPacketizationMs(header, sizeof(header) - 1, 8) == -1);
    header[24] = 0xff;
    CHECK(webrtc::videoPacketizationMs(header, sizeof(header), 8) == -1);
}

void testRtcpNack() {
    const std::string sdp = "a=ice-ufrag:test\r\na=ice-pwd:example\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 97 98\r\na=rtpmap:97 H264/90000\r\n"
        "a=rtpmap:98 VP8/90000\r\na=rtcp-fb:98 nack\r\na=rtcp-fb:97 nack pli\r\n";
    webrtc::ParsedSdpOffer offer;
    CHECK(webrtc::parseSdpOffer(sdp, offer) && !offer.videoNack);
    CHECK(webrtc::parseSdpOffer(sdp + "a=rtcp-fb:97 nack\r\n", offer) && offer.videoNack);
    CHECK(webrtc::parseSdpOffer(sdp + "a=rtcp-fb:* nack\r\n", offer) && offer.videoNack);
    CHECK(webrtc::buildRtcpNack(0x01020304, 0x11223344, 65535, 2) ==
          std::vector<uint8_t>({0x81, 205, 0, 3, 1, 2, 3, 4, 0x11, 0x22, 0x33, 0x44, 0xff, 0xff, 0, 2}));
}

void testH264AccessUnits() {
    webrtc::H264RtpDepacketizer dep;
    using Nalus = std::vector<std::vector<uint8_t>>;
    std::vector<Nalus> pictures;
    int losses = 0;
    auto packet = [&](uint16_t seq, uint32_t timestamp, bool marker, std::vector<uint8_t> payload) {
        dep.pushPacket(payload.data(), payload.size(), seq, timestamp, marker,
            [&](const Nalus& nalus, bool loss) {
                if (loss) ++losses;
                else pictures.push_back(nalus);
            });
    };

    // One STAP-A + fragmented IDR straddles sequence wrap. The next marker
    // completes a separate picture even when both are drained in one pump.
    packet(65534, 100, false, {0x78, 0, 2, 0x67, 1, 0, 2, 0x68, 2});
    packet(65535, 100, false, {0x7c, 0x85, 3});
    CHECK(pictures.empty());
    packet(0, 100, true, {0x7c, 0x45, 4});
    packet(1, 200, true, {0x41, 5});
    CHECK(losses == 0);
    CHECK(pictures == std::vector<Nalus>({{{0,0,1,0x67,1}, {0,0,1,0x68,2}, {0,0,1,0x65,3,4}},
                                          {{0,0,1,0x41,5}}}));

    packet(2, 300, false, {0x7c, 0x85, 6});
    packet(4, 300, true, {0x7c, 0x45, 7});
    CHECK(losses == 1 && pictures.size() == 2);
    packet(5, 400, false, {0x41, 8});
    packet(6, 500, true, {0x65, 9});
    CHECK(losses == 2 && pictures.size() == 3);
    CHECK(pictures.back() == Nalus({{0,0,1,0x65,9}}));
    packet(7, 600, true, {0x78, 0, 2, 0x65, 10, 0, 6, 0x41});
    CHECK(losses == 3 && pictures.size() == 3);
    packet(8, 700, false, {0x7c, 0x85, 11});
    packet(9, 0, false, {}); // RTP padding, not a lost video fragment.
    packet(10, 700, true, {0x7c, 0x45, 12});
    CHECK(losses == 3 && pictures.size() == 4);
    CHECK(pictures.back() == Nalus({{0,0,1,0x65,11,12}}));
}

std::vector<uint8_t> buildStoreZip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::vector<uint8_t> out;
    auto push16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto push32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    struct CdRec { std::string name; uint32_t size; uint32_t offset; };
    std::vector<CdRec> cds;
    for (const auto& kv : files) {
        uint32_t off = static_cast<uint32_t>(out.size());
        uint32_t sz = static_cast<uint32_t>(kv.second.size());
        push32(0x04034B50u);
        push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(sz); push32(sz);
        push16(static_cast<uint16_t>(kv.first.size())); push16(0);
        out.insert(out.end(), kv.first.begin(), kv.first.end());
        out.insert(out.end(), kv.second.begin(), kv.second.end());
        cds.push_back({kv.first, sz, off});
    }
    uint32_t cdStart = static_cast<uint32_t>(out.size());
    for (const auto& rec : cds) {
        push32(0x02014B50u);
        push16(20); push16(20); push16(0); push16(0); push16(0); push16(0);
        push32(0); push32(rec.size); push32(rec.size);
        push16(static_cast<uint16_t>(rec.name.size())); push16(0); push16(0);
        push16(0); push16(0); push32(0); push32(rec.offset);
        out.insert(out.end(), rec.name.begin(), rec.name.end());
    }
    uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdStart;
    push32(0x06054B50u);
    push16(0); push16(0);
    push16(static_cast<uint16_t>(cds.size()));
    push16(static_cast<uint16_t>(cds.size()));
    push32(cdSize); push32(cdStart); push16(0);
    return out;
}

void testEmulatorDownloadAndExtract(const std::string& tmpDir) {
    struct EmuHttp : PopsHttp {
        std::map<std::string, std::vector<uint8_t>> payloads;
        std::vector<std::string> requestedUrls;
        HttpResponse downloadToFile(const std::string& url, const std::string& path,
                                    const TransferProgressFn& progress,
                                    int64_t, int64_t, bool omitAuth) override {
            CHECK(omitAuth);
            requestedUrls.push_back(url);
            auto it = payloads.find(url);
            HttpResponse res;
            if (it == payloads.end()) {
                res.statusCode = 0;
                res.errorMessage = "Timeout was reached";
                return res;
            }
            if (progress) {
                CHECK(progress(0, static_cast<int64_t>(it->second.size())));
                CHECK(progress(static_cast<int64_t>(it->second.size()), static_cast<int64_t>(it->second.size())));
            }
            CHECK(StorageManager::writeFileAtomic(path, it->second.data(), it->second.size()));
            res.statusCode = 200;
            return res;
        }
    } http;

    const EmulatorDescriptor* tempgba = nullptr;
    const EmulatorDescriptor* daedalus = nullptr;
    for (const auto& e : EmulatorRegistry::allEmulators()) {
        if (e.id == "tempgba4psp") tempgba = &e;
        if (e.id == "daedalusx64") daedalus = &e;
    }
    CHECK(tempgba != nullptr && daedalus != nullptr);
    if (!tempgba || !daedalus) return;

    http.payloads[tempgba->downloadUrl] = buildStoreZip({
        {"documents/readme.txt", "doc"},
        {"TempGBA/EBOOT.PBP", "NEW_TEMPGBA_PBP"},
        {"TempGBA/ku_bridge.prx", "KUBRIDGE"},
        {"TempGBA/game_config.txt", "CFG"},
        {"TempGBA/dir.ini", "rom_directory = bad\n"},
        {"TempGBA/gba_bios.bin", "ZIP_BIOS_SHOULD_SKIP"}
    });
    http.payloads[daedalus->downloadUrl] = buildStoreZip({
        {"DaedalusX64/EBOOT.PBP", "DAEDALUS_PBP"},
        {"DaedalusX64/mediaengine.prx", "ME_PRX"},
        {"DaedalusX64/ControllerConfigs/dpad.ini", "DPAD"},
        {"DaedalusX64/Resources/logo.png", "LOGO"},
        {"DaedalusX64/Resources/Preview/Mario64.png", "SKIP_PREVIEW"}
    });

    RommApiClient api(http);
    api.setOrigin("https://romm.example");
    const std::string root = tmpDir + "/emu-root";
    StorageManager storage(root + "/PSP/GAME/RomMulus");
    AppSettings settings;
    settings.storageRoot = root;

    // Pre-seed user BIOS to confirm reinstall never clobbers it.
    const std::string gbaDir = root + "/PSP/GAME/RomMulus/emulators/TempGBA4PSP";
    CHECK(StorageManager::mkdirRecursive(gbaDir));
    CHECK(StorageManager::writeFileAtomic(gbaDir + "/gba_bios.bin", "USER_BIOS"));

    std::string err;
    CHECK(PlatformPSP::downloadAndInstallEmulator(api, storage, settings, *tempgba, nullptr, err));
    std::string text;
    CHECK(StorageManager::readFileText(gbaDir + "/EBOOT.PBP", text) && text == "NEW_TEMPGBA_PBP");
    CHECK(StorageManager::readFileText(gbaDir + "/ku_bridge.prx", text) && text == "KUBRIDGE");
    CHECK(StorageManager::readFileText(gbaDir + "/game_config.txt", text) && text == "CFG");
    CHECK(StorageManager::readFileText(gbaDir + "/gba_bios.bin", text) && text == "USER_BIOS");
    CHECK(StorageManager::readFileText(gbaDir + "/dir.ini", text) &&
          text.find("rom_directory = " + root + "/ROMS/gba\r\n") != std::string::npos);

    const std::string n64Dir = root + "/PSP/GAME/RomMulus/emulators/DaedalusX64";
    CHECK(PlatformPSP::downloadAndInstallEmulator(api, storage, settings, *daedalus, nullptr, err));
    CHECK(StorageManager::readFileText(n64Dir + "/EBOOT.PBP", text) && text == "DAEDALUS_PBP");
    CHECK(StorageManager::readFileText(n64Dir + "/mediaengine.prx", text) && text == "ME_PRX");
    CHECK(StorageManager::readFileText(n64Dir + "/ControllerConfigs/dpad.ini", text) && text == "DPAD");
    CHECK(StorageManager::readFileText(n64Dir + "/Resources/logo.png", text) && text == "LOGO");
    CHECK(!StorageManager::fileExists(n64Dir + "/Resources/Preview/Mario64.png"));

    // Verify extractZipSubtree rejects path traversal attempts.
    const std::string badZip = tmpDir + "/traversal.zip";
    auto badBytes = buildStoreZip({{"TempGBA/../escape.bin", "NOPE"}});
    CHECK(StorageManager::writeFileAtomic(badZip, badBytes.data(), badBytes.size()));
    auto badRes = extractZipSubtree(badZip, "TempGBA", gbaDir, {}, "EBOOT.PBP");
    CHECK(!badRes.success);
    CHECK(!StorageManager::fileExists(root + "/PSP/GAME/RomMulus/emulators/escape.bin"));
}

} // namespace

int main() {
    std::string tmpDir = "/tmp/test_rommpsp_core_run";
    StorageManager::removeDirectoryRecursive(tmpDir);
    StorageManager::mkdirRecursive(tmpDir);

    testParamSfoAndPbp(tmpDir);
    testIsoAndCsoReader(tmpDir);
    testPspChdInstall(tmpDir);
    testPspSavedataZipRoundtrip(tmpDir);
    testEmulatorRegistryAndStorage(tmpDir);
    testEmulatorDownloadAndExtract(tmpDir);
    testPadCaptureAndProfiles(tmpDir);
    testPadMapping();
    testVideoPreferences(tmpDir);
    testUrlMatchAndQr();
    testN64DaedalusU8Twiddle(tmpDir);
    testPspCloudRestore(tmpDir);
    testPopsSaveSync(tmpDir);
    testPsxPopstationConverter(tmpDir);
    testMultiDiscPops(tmpDir);
    testLaunchHandoff(tmpDir);
    testLaunchHistory();
    testCancelledSignIn();
    testStreamRecovery();
    testStreamingAndWebRtcProtocol();
    testStreamPadSampling();
    testGamepadDelivery();
    testH264AccessUnits();
    testH264ReceiveBudget();
    testRtcpNack();
    testVideoTiming();
    testAvcPresentation();

    StorageManager::removeDirectoryRecursive(tmpDir);

    if (gFailures == 0) {
        std::cout << "ALL rommpsp_core TESTS PASSED!\n";
        return 0;
    }
    std::cerr << gFailures << " TEST(S) FAILED!\n";
    return 1;
}
