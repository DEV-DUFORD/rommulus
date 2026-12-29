#include "platform_dsi.hpp"
#include "nds_chainloader.hpp"
#include "rommdsi/archive_extract.hpp"
#include "rommdsi/crypto_utils.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dswifi9.h>
#include <fat.h>
#include <filesystem.h>
#include <nds.h>
#include <netinet/in.h>
#include <sys/stat.h>

namespace rommdsi {

namespace {

bool gSdReady = false;
bool gNitroReady = false;
bool gWifiInitialized = false;
bool gWifiConnected = false;

std::string toLowerExt(const std::string& name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos) return {};
    std::string ext = name.substr(dot);
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return ext;
}

std::string stripExt(const std::string& pathOrName) {
    size_t slash = pathOrName.rfind('/');
    std::string base = (slash == std::string::npos) ? pathOrName : pathOrName.substr(slash + 1);
    size_t dot = base.rfind('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

uint32_t defaultNdsSaveSizeForRom(const std::string& romPath) {
    // Match TWiLightMenu++ createSaveFile(): 512 KB default for standard DS titles
    // (including Pokémon Gen 4/5, Mario, Zelda, etc.), with larger overrides for known exceptions.
    FILE* f = std::fopen(romPath.c_str(), "rb");
    if (f) {
        char tid[4] = {0, 0, 0, 0};
        if (std::fseek(f, 0x0C, SEEK_SET) == 0 && std::fread(tid, 1, 4, f) == 4) {
            std::fclose(f);
            if (std::memcmp(tid, "UOR", 3) == 0) return 32u * 1024u * 1024u; // WarioWare D.I.Y.
            if (std::memcmp(tid, "AXB", 3) == 0 || std::memcmp(tid, "UXB", 3) == 0)
                return 8u * 1024u * 1024u; // Band Brothers DX / Jam with the Band
            if (std::memcmp(tid, "VAA", 3) == 0 || std::memcmp(tid, "UZP", 3) == 0 ||
                std::memcmp(tid, "B3R", 3) == 0)
                return 1024u * 1024u; // Art Academy / Pokemon Typing DS / etc.
        } else {
            std::fclose(f);
        }
    }
    return 512u * 1024u;
}

bool ensureNdsBootstrapSaveFile(const std::string& romPath, const std::string& savePath) {
    if (savePath.empty()) return true;
    int64_t existing = StorageManager::fileSize(savePath);
    if (existing > 0) return true; // Keep existing cloud/local save untouched

    uint32_t targetSize = defaultNdsSaveSizeForRom(romPath);
    FILE* f = std::fopen(savePath.c_str(), "wb");
    if (!f) return false;

    static const uint8_t kZeroBlock[16384] = {0};
    uint32_t remaining = targetSize;
    bool ok = true;
    while (remaining > 0) {
        uint32_t chunk = std::min<uint32_t>(remaining, sizeof(kZeroBlock));
        if (std::fwrite(kZeroBlock, 1, chunk, f) != chunk) {
            ok = false;
            break;
        }
        remaining -= chunk;
    }
    if (ok && std::fflush(f) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    if (!ok) StorageManager::removeFile(savePath);
    return ok;
}

std::string readNdsHeaderTitle(const std::string& ndsPath) {
    FILE* f = std::fopen(ndsPath.c_str(), "rb");
    if (!f) return {};
    char hdr[16] = {};
    size_t n = std::fread(hdr, 1, 12, f);
    std::fclose(f);
    if (n < 12) return {};
    std::string title;
    for (int i = 0; i < 12 && hdr[i] != '\0'; ++i) {
        unsigned char c = static_cast<unsigned char>(hdr[i]);
        if (c >= 0x20 && c < 0x7F) title.push_back(static_cast<char>(c));
    }
    return title;
}

void scanPlatformDirRecursive(
    const std::string& dir,
    const std::string& platformSlug,
    const std::vector<std::string>& allowedExts,
    int depth,
    std::vector<LocalScannedRom>& out
) {
    if (depth > 2) return;
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        std::string name(ent->d_name);
        std::string low = name;
        for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (low == "saves" || low == "sav" || low == "states" || low == "bios") continue;

        std::string full = dir + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scanPlatformDirRecursive(full, platformSlug, allowedExts, depth + 1, out);
            continue;
        }
        std::string ext = toLowerExt(name);
        bool okExt = false;
        for (const auto& a : allowedExts) {
            if (ext == a) { okExt = true; break; }
        }
        if (!okExt) continue;

        LocalScannedRom rec;
        rec.platformSlug = platformSlug;
        rec.filePath = full;
        rec.fileName = name;
        rec.fileStem = stripExt(name);
        rec.fileSizeBytes = static_cast<int64_t>(st.st_size);
        if (platformSlug == "nds") {
            rec.headerTitle = readNdsHeaderTitle(full);
        }
        out.push_back(std::move(rec));
    }
    closedir(d);
}

} // namespace

bool PlatformDSi::initHardware(int argc, char* argv[], std::string& outSelfPath) {
    defaultExceptionHandler();
    disableSleep(); // Prevent ARM7 auto-sleep from interrupting active dswifi/SD writes; app manages KEY_LID cleanly
    gSdReady = fatInitDefault();
    gNitroReady = nitroFSInit(nullptr);

    if (argc > 0 && argv && argv[0] && argv[0][0] != '\0') {
        outSelfPath = argv[0];
        // Unlaunch / nds-hb-menu pass "sdmc:/..."; BlocksDS libfat mounts "sd:/"
        if (outSelfPath.rfind("sdmc:/", 0) == 0) {
            outSelfPath = "sd:/" + outSelfPath.substr(6);
        } else if (outSelfPath.rfind("sd:/sdmc:/", 0) == 0) {
            outSelfPath = "sd:/" + outSelfPath.substr(10);
        }
        if (outSelfPath.rfind("sd:/", 0) != 0 && outSelfPath.rfind("fat:/", 0) != 0) {
            const char* drv = fatGetDefaultDrive();
            std::string prefix = drv ? std::string(drv) : std::string("sd:/");
            if (!outSelfPath.empty() && outSelfPath.front() == '/') outSelfPath.erase(outSelfPath.begin());
            outSelfPath = prefix + outSelfPath;
        }
    } else {
        // Leave empty when relaunched via return bootstub (argc == 0) so RommAppDSi::init()
        // preserves any non-root settings_.selfNdsPath persisted in config.json.
        outSelfPath.clear();
    }
    return gSdReady;
}

void PlatformDSi::shutdownHardware() {
    disconnectWifi();
}

bool PlatformDSi::connectWifi(const std::function<bool(const std::string& status)>& onStatus) {
    if (isWifiConnected()) {
        return true;
    }
    // If Wifi_AssocStatus() is latched at ASSOCSTATUS_ASSOCIATED after a mid-session router drop
    // (IP dropped to 0 / INADDR_NONE), tear down cleanly before reconnecting!
    if (gWifiInitialized && Wifi_AssocStatus() == ASSOCSTATUS_ASSOCIATED) {
        disconnectWifi();
    }

    // Try up to 2 attempts: initialize dswifi + lwIP ONCE per process lifetime (BlocksDS's
    // wifi_lwip_deinit() unconditionally calls libndsCrash() if Wifi_Deinit() is invoked
    // while lwIP is active!), then toggle the radio cleanly via EnableWifi/AutoConnect.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0 && gWifiInitialized) {
            if (onStatus) onStatus("Resetting DSi Wi-Fi radio...");
            disconnectWifi();
            for (int f = 0; f < 15; ++f) swiWaitForVBlank();
        }

        if (onStatus) onStatus(attempt == 0 ? "Initializing DSi Wi-Fi..." : "Retrying DSi Wi-Fi...");
        if (!gWifiInitialized) {
            u32 flags = INIT_ONLY;
            if (isDSiMode()) flags |= WIFI_ATTEMPT_DSI_MODE;
            if (!Wifi_InitDefault(flags)) {
                gWifiConnected = false;
                continue;
            }
            gWifiInitialized = true;
        } else {
            Wifi_EnableWifi();
            // If stale AP entries remain from a previous session/sleep, enter scan mode and wait
            // until ARM7 finishes initializing & runs Wifi_AccessPointClearAll() before AutoConnect!
            if (Wifi_GetNumAP() > 0) {
                Wifi_InternetMode();
                Wifi_ScanMode();
                for (int f = 0; f < 90 && Wifi_GetNumAP() > 0; ++f) {
                    if (onStatus && (f % 15 == 0)) {
                        if (!onStatus("Initializing DSi Wi-Fi...")) {
                            disconnectWifi();
                            return false;
                        }
                    }
                    swiWaitForVBlank();
                }
            } else {
                for (int f = 0; f < 4; ++f) swiWaitForVBlank();
            }
        }
        Wifi_AutoConnect();

        for (int frame = 0; frame < 480; ++frame) {
            int status = Wifi_AssocStatus();
            if (status == ASSOCSTATUS_ASSOCIATED) {
                if (isWifiConnected()) return true;
            }
            if (status == ASSOCSTATUS_CANNOTCONNECT) {
                gWifiConnected = false;
                break;
            }
            if (onStatus && (frame % 15 == 0)) {
                const char* msg = "Connecting to Wi-Fi...";
                if (status == ASSOCSTATUS_SEARCHING) msg = "Searching for Access Point...";
                else if (status == ASSOCSTATUS_AUTHENTICATING) msg = "Authenticating (WPA2/WEP)...";
                else if (status == ASSOCSTATUS_ASSOCIATING) msg = "Associating with AP...";
                else if (status == ASSOCSTATUS_ACQUIRINGDHCP) msg = "Acquiring DHCP IP...";
                if (!onStatus(msg)) {
                    disconnectWifi();
                    return false;
                }
            }
            swiWaitForVBlank();
        }
        if (isWifiConnected()) return true;
    }
    // Power down the DSi Atheros radio cleanly so offline mode doesn't drain battery or keep IRQ_WIFI_SDIO active
    disconnectWifi();
    return false;
}

bool PlatformDSi::isWifiConnected() {
    if (!gWifiInitialized) return false;
    if (Wifi_AssocStatus() != ASSOCSTATUS_ASSOCIATED) {
        gWifiConnected = false;
        return false;
    }
    // Wifi_AssocStatus() stays latched at ASSOCSTATUS_ASSOCIATED on mid-session AP drops while
    // wifi_lwip_update() brings the netif down (IP -> 0 or INADDR_NONE). Verify a live IP!
    u32 ip = Wifi_GetIP();
    bool hasIp = (ip != 0u && ip != 0xFFFFFFFFu);
    if (!hasIp) {
        struct in6_addr ip6{};
        hasIp = Wifi_GetIPv6(&ip6);
    }
    gWifiConnected = hasIp;
    return gWifiConnected;
}

void PlatformDSi::disconnectWifi() {
    if (!gWifiInitialized) {
        gWifiConnected = false;
        return;
    }
    // IMPORTANT: Never call Wifi_Deinit() once lwIP is initialized! BlocksDS 2.1's
    // wifi_lwip_deinit() unconditionally calls libndsCrash("Wifi can't be disabled if lwIP is active").
    // Instead, disconnect AP + disable radio and WAIT for wifi_lwip_update() to tear down netif
    // (Wifi_GetIP() == INADDR_NONE / 0xFFFFFFFFu), then wait for ARM7 ath6k_deinit_hw() to
    // disable IRQ_WIFI_SDIO in DSi REG_IE2 so systemSleep() stays asleep with pulsing blue LED!
    Wifi_DisconnectAP();
    Wifi_DisableWifi();
    for (int f = 0; f < 90; ++f) {
        swiWaitForVBlank();
        u32 ip = Wifi_GetIP();
        if (ip == 0xFFFFFFFFu || ip == 0u) {
            break;
        }
    }
    // Give ARM7 Wifi_TWL_Update enough VBlanks to complete ath6k_deinit_hw() and turn off the Wi-Fi LED
    for (int f = 0; f < 45; ++f) {
        swiWaitForVBlank();
    }
    gWifiConnected = false;
}

DsiTelemetry PlatformDSi::readTelemetry() {
    DsiTelemetry t;
    t.isDsiMode = isDSiMode();
    t.sdReady = gSdReady;
    t.nitroFsReady = gNitroReady;
    t.wifiConnected = isWifiConnected();

    if (t.wifiConnected) {
        struct in_addr ip{};
        ip.s_addr = Wifi_GetIP();
        u32 v = ip.s_addr;
        char buf[32];
        std::snprintf(
            buf, sizeof(buf), "%u.%u.%u.%u",
            static_cast<unsigned>(v & 0xFF),
            static_cast<unsigned>((v >> 8) & 0xFF),
            static_cast<unsigned>((v >> 16) & 0xFF),
            static_cast<unsigned>((v >> 24) & 0xFF)
        );
        t.ipAddress = buf;
    }

    u32 rawBat = getBatteryLevel();
    t.charging = (rawBat & BIT(7)) != 0;
    u32 lvl = rawBat & 0x0F;
    if (isDSiMode()) {
        // DSi reports 1, 3, 7, 11, 15 (roughly 10%, 25%, 50%, 75%, 100%)
        if (lvl >= 15) t.batteryPercent = 100;
        else if (lvl >= 11) t.batteryPercent = 75;
        else if (lvl >= 7) t.batteryPercent = 50;
        else if (lvl >= 3) t.batteryPercent = 25;
        else t.batteryPercent = 10;
    } else {
        // BlocksDS maps DS battery to BATTERY_LEVEL_DS_HIGH (0xF) / BATTERY_LEVEL_DS_LOW (0x3)
        t.batteryPercent = (lvl >= BATTERY_LEVEL_DS_HIGH) ? 100 : 20;
    }

    std::time_t now = std::time(nullptr);
    struct tm* lt = std::localtime(&now);
    char clk[16];
    if (lt) {
        std::snprintf(clk, sizeof(clk), "%02d:%02d", lt->tm_hour % 100, lt->tm_min % 100);
    } else {
        std::snprintf(clk, sizeof(clk), "--:--");
    }
    t.clockText = clk;
    return t;
}

std::string PlatformDSi::caBundlePath() {
    if (gNitroReady && StorageManager::fileExists("nitro:/cacert.pem")) {
        return "nitro:/cacert.pem";
    }
    if (StorageManager::fileExists("sd:/_nds/rommulus/cacert.pem")) {
        return "sd:/_nds/rommulus/cacert.pem";
    }
    return {};
}

bool PlatformDSi::setIniKeys(
    const std::string& path,
    const std::string& sectionHeader,
    const std::vector<std::pair<std::string, std::string>>& kvs
) {
    std::string text;
    if (StorageManager::fileExists(path) && !StorageManager::readFileText(path, text)) {
        return false; // Never silently truncate an existing INI on transient SD read error!
    }
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        std::string ln = (eol == std::string::npos) ? text.substr(pos) : text.substr(pos, eol - pos);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        lines.push_back(std::move(ln));
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }

    auto trimWs = [](const std::string& s) -> std::string {
        size_t a = 0;
        while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
        size_t b = s.size();
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
        return s.substr(a, b - a);
    };

    int secStart = -1;
    int secEnd = static_cast<int>(lines.size());
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        std::string tr = trimWs(lines[i]);
        if (tr == sectionHeader) {
            secStart = i;
            for (int j = i + 1; j < static_cast<int>(lines.size()); ++j) {
                std::string tj = trimWs(lines[j]);
                if (!tj.empty() && tj.front() == '[' && tj.back() == ']') {
                    secEnd = j;
                    break;
                }
            }
            break;
        }
    }
    if (secStart < 0) {
        secStart = static_cast<int>(lines.size());
        lines.push_back(sectionHeader);
        secEnd = static_cast<int>(lines.size());
    }

    for (const auto& kv : kvs) {
        bool updated = false;
        for (int i = secStart + 1; i < secEnd; ) {
            size_t eq = lines[i].find('=');
            if (eq != std::string::npos && trimWs(lines[i].substr(0, eq)) == kv.first) {
                if (!updated) {
                    lines[i] = kv.first + " = " + kv.second;
                    updated = true;
                    ++i;
                } else {
                    // Remove any duplicate stale keys in the same section
                    lines.erase(lines.begin() + i);
                    --secEnd;
                }
            } else {
                ++i;
            }
        }
        if (!updated) {
            lines.insert(lines.begin() + secEnd, kv.first + " = " + kv.second);
            ++secEnd;
        }
    }

    std::string out;
    out.reserve(text.size() + 256);
    for (const auto& ln : lines) {
        out += ln;
        out.push_back('\n');
    }
    return StorageManager::writeFileAtomic(path, out);
}

bool PlatformDSi::installRomFromRomm(
    RommApiClient& api,
    StorageManager& storage,
    const AppSettings& settings,
    const RomDetail& detail,
    const InstallProgressFn& progress,
    std::string& outInstalledPath,
    std::string& errorOut
) {
    std::string fileName = detail.fsName;
    if (fileName.empty() && !detail.files.empty()) fileName = detail.files[0].fileName;
    if (fileName.empty()) {
        errorOut = "ROM has no downloadable filename";
        return false;
    }

    std::string romDir = EmulatorRegistry::romDirectoryForPlatform(detail.platformSlug, settings);
    StorageManager::mkdirRecursive(romDir);

    if (!isArchiveExtension(fileName)) {
        std::string destPath = romDir + "/" + StorageManager::sanitizeFileName(fileName);
        auto dl = api.downloadRomFile(detail.id, fileName, destPath, [&](int64_t d, int64_t t) -> bool {
            if (!progress) return true;
            int64_t denom = t > 0 ? t : detail.fileSizeBytes;
            float p = denom > 0 ? static_cast<float>(d) / static_cast<float>(denom) : 0.0f;
            return progress("Downloading ROM...", p,
                            formatBytesShort(d) + (denom > 0 ? " / " + formatBytesShort(denom) : "") + " (B: cancel)");
        });
        if (!dl.ok()) {
            errorOut = dl.cancelled ? "Cancelled" : (dl.errorMessage.empty() ? "Download failed" : dl.errorMessage);
            return false;
        }
        outInstalledPath = destPath;
        return true;
    }

    // Archive (.zip or .7z): download to tmp & extract matching ROM extension directly into romDir!
    storage.ensureDirectories();
    std::string tmpDir = storage.tmpDir() + "/rom_" + std::to_string(detail.id);
    StorageManager::removeDirectoryRecursive(tmpDir);
    StorageManager::mkdirRecursive(tmpDir);
    std::string arcPath = tmpDir + "/" + StorageManager::sanitizeFileName(fileName);

    auto dl = api.downloadRomFile(detail.id, fileName, arcPath, [&](int64_t d, int64_t t) -> bool {
        if (!progress) return true;
        int64_t denom = t > 0 ? t : detail.fileSizeBytes;
        float p = denom > 0 ? 0.65f * static_cast<float>(d) / static_cast<float>(denom) : 0.0f;
        return progress("Downloading archive...", p,
                        formatBytesShort(d) + (denom > 0 ? " / " + formatBytesShort(denom) : "") + " (B: cancel)");
    });
    if (!dl.ok()) {
        StorageManager::removeDirectoryRecursive(tmpDir);
        errorOut = dl.cancelled ? "Cancelled" : (dl.errorMessage.empty() ? "Archive download failed" : dl.errorMessage);
        return false;
    }

    if (progress) progress("Extracting ROM...", 0.65f, fileName);
    auto allowedExts = EmulatorRegistry::supportedExtensionsForPlatform(detail.platformSlug);
    int64_t estTotal = std::max<int64_t>(detail.fileSizeBytes * 2, 256 * 1024);
    auto extRes = extractArchive(arcPath, romDir, allowedExts, [&](int, int64_t written) -> bool {
        if (!progress) return true;
        float frac = 0.65f + 0.34f * std::min(1.0f, static_cast<float>(written) / static_cast<float>(estTotal));
        return progress("Extracting ROM...", frac, formatBytesShort(written) + " extracted (B: cancel)");
    });
    StorageManager::removeDirectoryRecursive(tmpDir);

    if (!extRes.success || extRes.primaryRomPath.empty()) {
        errorOut = extRes.errorMessage.empty() ? "Failed extracting ROM from archive" : extRes.errorMessage;
        return false;
    }

    outInstalledPath = extRes.primaryRomPath;
    return true;
}

std::vector<LocalScannedRom> PlatformDSi::scanLocalRoms(const AppSettings& settings) {
    std::vector<LocalScannedRom> out;
    static const char* kSlugs[] = {
        "nds", "gba", "gb", "gbc", "nes", "snes", "genesis", "sms", "gamegear",
        "tg16", "wonderswan", "ngp", "atari2600", "atari5200", "atari7800",
        "colecovision", "intellivision", "pokemini"
    };
    for (const char* slug : kSlugs) {
        std::string dir = EmulatorRegistry::romDirectoryForPlatform(slug, settings);
        auto exts = EmulatorRegistry::supportedExtensionsForPlatform(slug);
        scanPlatformDirRecursive(dir, slug, exts, 0, out);
    }
    return out;
}

bool PlatformDSi::launchPreparedRom(
    StorageManager& storage,
    const AppSettings& settings,
    const RomDetail& detail,
    const std::string& romPath,
    const std::string& saveSlot,
    std::string& errorOut
) {
    std::string sdRoot = (romPath.rfind("fat:/", 0) == 0) ? "fat:" : "sd:";
    auto plan = EmulatorRegistry::planLaunch(detail.platformSlug, romPath, settings, sdRoot);
    if (!plan.ok || !plan.descriptor) {
        errorOut = plan.errorMessage.empty() ? "Emulator not installed" : plan.errorMessage;
        return false;
    }

    for (const auto& dir : plan.mkdirDirs) {
        StorageManager::mkdirRecursive(dir);
    }

    // nds-bootstrap NEVER creates new .sav files (stat() returning <0 sets clusterSav=0, saveSize=0
    // so in-game saves silently vanish!). Pre-allocate a zero-filled .sav BEFORE hashing preLaunchMd5.
    if (plan.strategy == LaunchStrategy::NdsBootstrapRetail && !plan.savePath.empty()) {
        if (!ensureNdsBootstrapSaveFile(romPath, plan.savePath)) {
            errorOut = "Failed creating DS save file on SD";
            return false;
        }
    }

    // Always record PendingReturnSync for RomM library items so returning to RomMulus updates
    // Continue Playing (reportPlaySession) AND uploads any modified .sav/.srm back to RomM!
    if (detail.id > 0) {
        PendingReturnSync pend;
        pend.active = true;
        pend.romId = detail.id;
        pend.romTitle = detail.title;
        pend.platformSlug = detail.platformSlug;
        pend.emulatorTag = plan.descriptor->emulatorTag;
        pend.slot = saveSlot.empty() ? std::string(kDefaultSaveSlot) : saveSlot;
        pend.savePath = plan.savePath;
        if (!plan.savePath.empty()) {
            pend.uploadFileName = EmulatorRegistry::cloudSaveFileName(plan.savePath);
            int64_t sz = StorageManager::fileSize(plan.savePath);
            if (sz > 0) {
                // Stream-hash (16 KB buffer) so 8 MB / 32 MB DS saves never OOM DSi RAM!
                std::string md5 = Md5Hasher::hashFileHex(plan.savePath);
                if (!md5.empty()) {
                    pend.preLaunchMd5 = std::move(md5);
                    pend.preLaunchSizeBytes = sz;
                }
            }
        }
        pend.launchedAtIso = StorageManager::currentIso8601Utc();
        storage.savePendingReturnSync(pend);
    }

    ChainloadRequest creq;
    creq.returnNdsPath = settings.selfNdsPath;
    creq.clearMasterBright = true;

    if (plan.strategy == LaunchStrategy::NdsBootstrapRetail) {
        std::string iniPath = sdRoot + "/_nds/nds-bootstrap.ini";
        auto entries = EmulatorRegistry::buildNdsBootstrapIniEntries(romPath, plan.savePath, settings, false);
        if (!setIniKeys(iniPath, "[NDS-BOOTSTRAP]", entries)) {
            storage.clearPendingReturnSync();
            errorOut = "Failed writing " + iniPath;
            return false;
        }
        creq.ndsPath = plan.emulatorBinaryPath;
        creq.argv = {plan.emulatorBinaryPath};
        creq.dsiMode = true;
        creq.dsModeSwitch = false;
    } else if (plan.strategy == LaunchStrategy::NdsBootstrapHomebrew) {
        std::string emuBin = plan.emulatorBinaryPath;
        // If running under Memory Pit (SCFG locked, bit 31 == 0), switch GBARunner2 to its no-DSP build!
        if (plan.descriptor->id == "gbarunner2" && isDSiMode() && (REG_SCFG_EXT & BIT(31)) == 0) {
            std::string noDsp = sdRoot + "/_nds/rommulus/emulators/GBARunner2_arm7dldi_nodsp_dsi.nds";
            if (!StorageManager::fileExists(noDsp)) {
                noDsp = sdRoot + "/_nds/GBARunner2_arm7dldi_nodsp_dsi.nds";
            }
            if (StorageManager::fileExists(noDsp)) {
                emuBin = noDsp;
            }
        }
        std::string iniPath = sdRoot + "/_nds/nds-bootstrap.ini";
        // jEnesisDSPlus loads Genesis ROMs into DSi extended RAM (0x023FF000/0x02800000) -> needs DSI_MODE=1!
        // GBARunner2 runs in DS memory map -> DSI_MODE=0.
        bool hbDsiMode = (plan.descriptor->id == "jenesisds");
        auto entries = EmulatorRegistry::buildNdsBootstrapIniEntries(
            emuBin, "", settings, true, romPath, hbDsiMode
        );
        if (!setIniKeys(iniPath, "[NDS-BOOTSTRAP]", entries)) {
            storage.clearPendingReturnSync();
            errorOut = "Failed writing " + iniPath;
            return false;
        }
        creq.ndsPath = plan.bootstrapHbPath;
        creq.argv = {plan.bootstrapHbPath};
        creq.dsiMode = true;
        creq.dsModeSwitch = false;
    } else {
        // DirectArgvDsi, DirectArgvDsMode, SnemuldsShim -> pass romPath directly as argv[1]!
        creq.ndsPath = plan.emulatorBinaryPath;
        creq.argv = plan.argv;
        creq.dsiMode = (plan.strategy != LaunchStrategy::DirectArgvDsMode);
        creq.dsModeSwitch = (plan.strategy == LaunchStrategy::DirectArgvDsMode);
    }

    if (!chainloadNdsFile(creq, errorOut)) {
        storage.clearPendingReturnSync();
        return false;
    }
    return true;
}

bool PlatformDSi::downloadAndInstallEmulator(
    RommApiClient& api,
    StorageManager& storage,
    const EmulatorDescriptor& emu,
    const InstallProgressFn& progress,
    std::string& errorOut
) {
    if (emu.downloadUrl.empty()) {
        errorOut = emu.displayName + " must be copied manually (no direct release URL)";
        return false;
    }

    storage.ensureDirectories();
    std::string drivePrefix = (storage.baseDir().rfind("fat:/", 0) == 0) ? "fat:" : "sd:";
    std::string destDir = emu.installInRootNds ? (drivePrefix + "/_nds") : storage.emulatorsDir();
    StorageManager::mkdirRecursive(destDir);
    std::string finalPath = destDir + "/" + emu.installFileName;

    if (emu.archiveEntry.empty()) {
        auto resp = api.downloadExternalFile(emu.downloadUrl, finalPath, [&](int64_t d, int64_t t) -> bool {
            if (!progress) return true;
            float p = t > 0 ? static_cast<float>(d) / static_cast<float>(t) : 0.0f;
            return progress("Downloading " + emu.displayName + "...", p, formatBytesShort(d));
        });
        if (!resp.ok()) {
            errorOut = resp.errorMessage.empty() ? "Download failed" : resp.errorMessage;
            return false;
        }
    } else {
        // Download ZIP release and extract the requested .nds binary (and nds-bootstrap-hb if nds-bootstrap!)
        std::string tmpZip = storage.tmpDir() + "/" + emu.id + ".zip";
        auto resp = api.downloadExternalFile(emu.downloadUrl, tmpZip, [&](int64_t d, int64_t t) -> bool {
            if (!progress) return true;
            float p = t > 0 ? 0.65f * static_cast<float>(d) / static_cast<float>(t) : 0.0f;
            return progress("Downloading " + emu.displayName + "...", p, formatBytesShort(d));
        });
        if (!resp.ok()) {
            StorageManager::removeFile(tmpZip);
            errorOut = resp.errorMessage.empty() ? "Download failed" : resp.errorMessage;
            return false;
        }

        if (progress) progress("Extracting " + emu.displayName + "...", 0.75f, emu.archiveEntry);
        auto res = extractZipArchive(tmpZip, destDir, {}, nullptr, emu.archiveEntry);
        bool hbOk = true;
        if (res.success && emu.id == "nds-bootstrap") {
            auto hbRes = extractZipArchive(tmpZip, destDir, {}, nullptr, "nds-bootstrap-hb-release.nds");
            hbOk = hbRes.success;
        }
        StorageManager::removeFile(tmpZip);

        if (!res.success || !hbOk) {
            errorOut = !res.success
                ? (res.errorMessage.empty() ? "Failed extracting emulator ZIP" : res.errorMessage)
                : "Failed extracting nds-bootstrap-hb-release.nds";
            return false;
        }
    }

    // Install required companion binaries so in-app Emulator Manager produces a complete working setup
    static constexpr const char* kTwlmSha = "f40a056d1af930adbda52850f41ef9fd3f16a059";
    if (emu.id == "gbarunner2") {
        std::string noDspUrl = std::string("https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/") +
                               kTwlmSha + "/7zfile/DSi%20-%20SD%20card%20users/_nds/GBARunner2_arm7dldi_nodsp_dsi.nds";
        api.downloadExternalFile(noDspUrl, destDir + "/GBARunner2_arm7dldi_nodsp_dsi.nds", [&](int64_t d, int64_t t) {
            return progress ? progress("Downloading GBARunner2 No-DSP...", t > 0 ? float(d) / float(t) : 0.5f, formatBytesShort(d)) : true;
        });
    } else if (emu.id == "snemulds") {
        std::string iniUrl = std::string("https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/") +
                             kTwlmSha + "/7zfile/Virtual%20Console%20(DSi%20or%20Flashcard)/_nds/TWiLightMenu/emulators/snemulds-shim.ini";
        api.downloadExternalFile(iniUrl, destDir + "/snemulds-shim.ini", nullptr);

        std::string aioZip = storage.tmpDir() + "/snemulds_aio.zip";
        auto aioResp = api.downloadExternalFile(
            "https://sanrax.github.io/flashcart-guides/assets/SNEmulDS_0.6a_0.6d_Stable_DSP1_SDD1.zip",
            aioZip,
            [&](int64_t d, int64_t t) {
                return progress ? progress("Downloading SNEmulDS 0.6d...", t > 0 ? float(d) / float(t) : 0.5f, formatBytesShort(d)) : true;
            }
        );
        if (!aioResp.ok()) {
            StorageManager::removeFile(aioZip);
            errorOut = "Failed downloading SNEmulDS 0.6d companion binaries";
            return false;
        }
        bool gotAny = false;
        for (const char* entry : {"SNEmulDS.srl", "SNEmulDS.nds", "SNEmulDS_dsp.srl", "SNEmulDS_sdd1.srl", "SNEmulDS_dsp.nds", "SNEmulDS_sdd1.nds"}) {
            if (extractZipArchive(aioZip, destDir, {}, nullptr, entry).success) gotAny = true;
        }
        StorageManager::removeFile(aioZip);
        if (!gotAny) {
            errorOut = "Failed extracting SNEmulDS 0.6d companion binaries";
            return false;
        }
    }
    return true;
}

bool PlatformDSi::installBiosFromRomm(
    RommApiClient& api,
    const FirmwareInfo& fw,
    const std::string& destPath,
    const InstallProgressFn& progress,
    std::string& errorOut
) {
    size_t slash = destPath.rfind('/');
    if (slash != std::string::npos) {
        StorageManager::mkdirRecursive(destPath.substr(0, slash));
    }
    auto resp = api.downloadFirmware(fw.firmwareId, fw.fileName, destPath, [&](int64_t d, int64_t t) -> bool {
        if (!progress) return true;
        float p = t > 0 ? static_cast<float>(d) / static_cast<float>(t) : 0.0f;
        return progress("Downloading BIOS...", p, fw.fileName + " (" + formatBytesShort(d) + ")");
    });
    if (!resp.ok()) {
        errorOut = resp.errorMessage.empty() ? "BIOS download failed" : resp.errorMessage;
        return false;
    }
    return true;
}

std::string PlatformDSi::formatBytesShort(int64_t bytes) {
    char buf[32];
    if (bytes >= 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    }
    return buf;
}

} // namespace rommdsi
