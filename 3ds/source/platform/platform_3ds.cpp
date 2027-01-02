#include "platform_3ds.hpp"
#include "romm3ds/archive_extract.hpp"
#include "romm3ds/crypto_utils.hpp"
#include "romm3ds/ncsd_to_cia.hpp"
#include "romm3ds/rom_match.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <malloc.h>

namespace romm3ds {

namespace {

bool gAmInitialized = false;
bool gPtmuInitialized = false;
bool gAcInitialized = false;
bool gSslcInitialized = false;
bool gBottomDimmed = false;
bool gIsOld2ds = false;
bool gHas3dScreen = true;
bool gSocInitialized = false;
u32* gSocBuffer = nullptr;
bool gIsNew3ds = false;
bool gCore1Enabled = false;
Handle gAcReconnectEvent = 0;
u64 gLastAcReconnectMs = 0;

std::string toLowerExt(const std::string& name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::string stripExtension(const std::string& filename) {
    size_t slash = filename.rfind('/');
    std::string base = (slash == std::string::npos) ? filename : filename.substr(slash + 1);
    size_t dot = base.rfind('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string formatBytesShort(int64_t bytes) {
    char buf[32];
    if (bytes >= 1024LL * 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    }
    return std::string(buf);
}

// Convert UTF-16LE directory entry name from FSDIR_Read to UTF-8
std::string utf16ToUtf8(const u16* src, size_t maxUnits) {
    std::string out;
    for (size_t i = 0; i < maxUnits && src[i] != 0; ++i) {
        u16 ch = src[i];
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

bool walkSaveArchiveRecursive(
    FS_Archive archive,
    const std::string& dirPath,
    std::vector<std::pair<std::string, std::vector<uint8_t>>>& outEntries,
    std::string& errorOut
) {
    Handle dirHandle = 0;
    Result rc = FSUSER_OpenDirectory(&dirHandle, archive, fsMakePath(PATH_ASCII, dirPath.c_str()));
    if (R_FAILED(rc)) {
        errorOut = "FSUSER_OpenDirectory failed for " + dirPath;
        return false;
    }

    FS_DirectoryEntry entry{};
    u32 entriesRead = 0;
    while (R_SUCCEEDED(FSDIR_Read(dirHandle, &entriesRead, 1, &entry)) && entriesRead > 0) {
        std::string name = utf16ToUtf8(entry.name, 261);
        if (name.empty() || name == "." || name == "..") continue;

        std::string fullPath = (dirPath == "/") ? ("/" + name) : (dirPath + "/" + name);
        if (entry.attributes & FS_ATTRIBUTE_DIRECTORY) {
            if (!walkSaveArchiveRecursive(archive, fullPath, outEntries, errorOut)) {
                FSDIR_Close(dirHandle);
                return false;
            }
        } else {
            Handle fileHandle = 0;
            Result frc = FSUSER_OpenFile(&fileHandle, archive, fsMakePath(PATH_ASCII, fullPath.c_str()), FS_OPEN_READ, 0);
            if (R_FAILED(frc)) {
                FSDIR_Close(dirHandle);
                errorOut = "FSUSER_OpenFile failed for " + fullPath;
                return false;
            }
            u64 fileSize = 0;
            if (R_FAILED(FSFILE_GetSize(fileHandle, &fileSize))) {
                FSFILE_Close(fileHandle);
                FSDIR_Close(dirHandle);
                errorOut = "FSFILE_GetSize failed for " + fullPath;
                return false;
            }
            std::vector<uint8_t> data(static_cast<size_t>(fileSize));
            u32 bytesRead = 0;
            if (fileSize > 0) {
                Result rrc = FSFILE_Read(fileHandle, &bytesRead, 0, data.data(), static_cast<u32>(fileSize));
                if (R_FAILED(rrc) || static_cast<u64>(bytesRead) != fileSize) {
                    FSFILE_Close(fileHandle);
                    FSDIR_Close(dirHandle);
                    errorOut = "FSFILE_Read failed for " + fullPath;
                    return false;
                }
            }
            FSFILE_Close(fileHandle);

            // Store relative path without leading slash in ZIP
            std::string rel = (!fullPath.empty() && fullPath.front() == '/') ? fullPath.substr(1) : fullPath;
            outEntries.emplace_back(std::move(rel), std::move(data));
        }
    }

    FSDIR_Close(dirHandle);
    return true;
}

void clearSaveArchiveDirectory(FS_Archive archive, const std::string& dirPath) {
    Handle dirHandle = 0;
    if (R_FAILED(FSUSER_OpenDirectory(&dirHandle, archive, fsMakePath(PATH_ASCII, dirPath.c_str())))) {
        return;
    }
    std::vector<std::pair<std::string, bool>> children;
    FS_DirectoryEntry entry{};
    u32 entriesRead = 0;
    while (R_SUCCEEDED(FSDIR_Read(dirHandle, &entriesRead, 1, &entry)) && entriesRead > 0) {
        std::string name = utf16ToUtf8(entry.name, 261);
        if (name.empty() || name == "." || name == "..") continue;
        std::string fullPath = (dirPath == "/") ? ("/" + name) : (dirPath + "/" + name);
        children.emplace_back(fullPath, (entry.attributes & FS_ATTRIBUTE_DIRECTORY) != 0);
    }
    FSDIR_Close(dirHandle);

    for (const auto& child : children) {
        if (child.second) {
            clearSaveArchiveDirectory(archive, child.first);
            FSUSER_DeleteDirectory(archive, fsMakePath(PATH_ASCII, child.first.c_str()));
        } else {
            FSUSER_DeleteFile(archive, fsMakePath(PATH_ASCII, child.first.c_str()));
        }
    }
}

void ensureArchiveParentDirs(FS_Archive archive, const std::string& fullFilePath) {
    size_t pos = 1;
    while ((pos = fullFilePath.find('/', pos)) != std::string::npos) {
        std::string sub = fullFilePath.substr(0, pos);
        FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, sub.c_str()), 0);
        ++pos;
    }
}

bool installCiaFileViaAm(
    const std::string& ciaPath,
    const InstallProgressFn& progress,
    std::string& errorOut
) {
    if (!gAmInitialized) {
        errorOut = "AM service unavailable (run as CIA or under Luma3DS)";
        return false;
    }
    int64_t totalSize = StorageManager::fileSize(ciaPath);
    if (totalSize <= 0) {
        errorOut = "CIA file is empty or unreadable";
        return false;
    }

    FILE* f = std::fopen(ciaPath.c_str(), "rb");
    if (!f) {
        errorOut = "Cannot open CIA file: " + ciaPath;
        return false;
    }

    Handle ciaHandle = 0;
    Result rc = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
    if (R_FAILED(rc)) {
        std::fclose(f);
        char hex[32];
        std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(rc));
        errorOut = std::string("AM_StartCiaInstall failed (") + hex + ")";
        return false;
    }

    std::vector<uint8_t> buf(256 * 1024);
    uint64_t offset = 0;
    bool cancelled = false;
    bool ok = true;

    while (offset < static_cast<uint64_t>(totalSize)) {
        size_t n = std::fread(buf.data(), 1, buf.size(), f);
        if (n == 0) break;

        u32 written = 0;
        rc = FSFILE_Write(ciaHandle, &written, offset, buf.data(), static_cast<u32>(n), 0);
        if (R_FAILED(rc) || written != n) {
            ok = false;
            char hex[32];
            std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(rc));
            errorOut = std::string("CIA install write failed (") + hex + ")";
            break;
        }
        offset += written;

        if (progress) {
            float p = static_cast<float>(offset) / static_cast<float>(totalSize);
            if (!progress("Installing CIA...", p, formatBytesShort(static_cast<int64_t>(offset)) + " / " + formatBytesShort(totalSize))) {
                cancelled = true;
                ok = false;
                errorOut = "Installation cancelled";
                break;
            }
        }
    }
    std::fclose(f);

    if (!ok || cancelled) {
        AM_CancelCIAInstall(ciaHandle);
        return false;
    }

    rc = AM_FinishCiaInstall(ciaHandle);
    if (R_FAILED(rc)) {
        char hex[32];
        std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(rc));
        errorOut = std::string("AM_FinishCiaInstall failed (") + hex + ")";
        return false;
    }
    return true;
}

bool installLocalNcsdViaAm(
    const std::string& ncsdPath,
    const InstallProgressFn& progress,
    std::string& errorOut,
    uint64_t* outTitleId
) {
    if (!gAmInitialized) {
        errorOut = "AM service unavailable";
        return false;
    }
    FILE* f = std::fopen(ncsdPath.c_str(), "rb");
    if (!f) {
        errorOut = "Cannot open .3ds file";
        return false;
    }

    uint8_t ncsdHdr[0x200];
    if (std::fread(ncsdHdr, 1, sizeof(ncsdHdr), f) != sizeof(ncsdHdr)) {
        std::fclose(f);
        errorOut = "Failed to read .3ds NCSD header";
        return false;
    }

    auto info = parseNcsdHeader(ncsdHdr, sizeof(ncsdHdr));
    if (!info.valid) {
        std::fclose(f);
        errorOut = info.errorMessage;
        return false;
    }
    if (outTitleId) *outTitleId = info.titleId;

    // Pass 1: inspect NCCH headers & hash each active game partition
    std::vector<uint8_t> buf(256 * 1024);
    uint64_t totalContentBytes = 0;
    for (const auto& p : info.gamePartitions) totalContentBytes += p.byteSize;
    uint64_t hashedSoFar = 0;

    std::vector<uint8_t> patchedPart0Hdr;
    for (auto& part : info.gamePartitions) {
        if (fseeko(f, static_cast<off_t>(part.byteOffset), SEEK_SET) != 0) {
            std::fclose(f);
            errorOut = "Failed seeking to NCCH partition";
            return false;
        }
        uint8_t ncchPeek[0x800];
        size_t peekLen = std::min<size_t>(sizeof(ncchPeek), static_cast<size_t>(part.byteSize));
        if (std::fread(ncchPeek, 1, peekLen, f) != peekLen) {
            std::fclose(f);
            errorOut = "Failed reading NCCH header";
            return false;
        }
        if (!inspectNcchHeader(ncchPeek, peekLen, part, errorOut)) {
            std::fclose(f);
            return false;
        }
        if (!part.isDecrypted) {
            std::fclose(f);
            errorOut = "Encrypted .3ds image — please use decrypted .3ds or .cia";
            return false;
        }
        if (part.index == 0) {
            patchNcchForSdCia(ncchPeek, peekLen);
            patchedPart0Hdr.assign(ncchPeek, ncchPeek + peekLen);
            extractSmdhFromNcchFile(ncsdPath, part.byteOffset, part.smdhIcon);
            fseeko(f, static_cast<off_t>(part.byteOffset + peekLen), SEEK_SET);
        }

        Sha256Hasher hasher;
        hasher.update(ncchPeek, peekLen);
        uint64_t rem = part.byteSize - peekLen;
        hashedSoFar += peekLen;

        while (rem > 0) {
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, buf.size()));
            if (std::fread(buf.data(), 1, chunk, f) != chunk) {
                std::fclose(f);
                errorOut = "Unexpected EOF while hashing .3ds partition";
                return false;
            }
            hasher.update(buf.data(), chunk);
            rem -= chunk;
            hashedSoFar += chunk;
            if (progress && !progress("Verifying .3ds...", 0.5f * static_cast<float>(hashedSoFar) / static_cast<float>(totalContentBytes), formatBytesShort(static_cast<int64_t>(hashedSoFar)))) {
                std::fclose(f);
                errorOut = "Installation cancelled";
                return false;
            }
        }
        part.sha256 = hasher.finalize();
        part.hasHash = true;
    }

    // Optional user-dumped 0xA00-byte 3DS cert chain on SD (if absent, certChainSize=0 uses CTRNAND certs.db)
    auto loadOptionalCertChain = []() -> std::vector<uint8_t> {
        static const char* kCertPaths[] = {
            "sdmc:/3ds/rommulus/cert.bin",
            "sdmc:/gm9/support/cert.bin",
            "sdmc:/3ds/cert.bin"
        };
        for (const char* path : kCertPaths) {
            std::vector<uint8_t> data;
            if (StorageManager::readFileBytes(path, data) && data.size() == 0xA00) {
                return data;
            }
        }
        return {};
    };
    std::vector<uint8_t> optCerts = loadOptionalCertChain();

    CiaMetadataPackage pkg;
    if (!buildCiaMetadata(info, pkg, errorOut, optCerts.empty() ? nullptr : &optCerts)) {
        std::fclose(f);
        return false;
    }

    Handle ciaHandle = 0;
    Result rc = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
    if (R_FAILED(rc)) {
        std::fclose(f);
        errorOut = "AM_StartCiaInstall failed";
        return false;
    }

    uint64_t ciaOffset = 0;
    Result lastWriteRc = 0;
    bool streamOk = streamSynthesizedCia(
        info,
        pkg,
        [&](const uint8_t* data, size_t len) -> bool {
            u32 written = 0;
            Result wrc = FSFILE_Write(ciaHandle, &written, ciaOffset, data, static_cast<u32>(len), 0);
            if (R_FAILED(wrc) || written != len) {
                lastWriteRc = wrc;
                return false;
            }
            ciaOffset += written;
            if (progress) {
                float frac = 0.5f + 0.5f * static_cast<float>(ciaOffset) / static_cast<float>(pkg.totalCiaSize);
                if (!progress("Installing to 3DS...", frac, formatBytesShort(static_cast<int64_t>(ciaOffset)) + " / " + formatBytesShort(static_cast<int64_t>(pkg.totalCiaSize)))) {
                    return false;
                }
            }
            return true;
        },
        [&](const NcsdPartitionInfo& part, const CiaWriteFn& sink) -> bool {
            uint64_t startOff = part.byteOffset;
            uint64_t rem = part.byteSize;
            if (part.index == 0 && !patchedPart0Hdr.empty()) {
                if (!sink(patchedPart0Hdr.data(), patchedPart0Hdr.size())) return false;
                startOff += patchedPart0Hdr.size();
                rem -= patchedPart0Hdr.size();
            }
            if (fseeko(f, static_cast<off_t>(startOff), SEEK_SET) != 0) return false;
            while (rem > 0) {
                size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, buf.size()));
                if (std::fread(buf.data(), 1, chunk, f) != chunk) return false;
                if (!sink(buf.data(), chunk)) return false;
                rem -= chunk;
            }
            return true;
        },
        errorOut
    );
    std::fclose(f);

    if (!streamOk) {
        AM_CancelCIAInstall(ciaHandle);
        if (R_FAILED(lastWriteRc)) {
            char rcBuf[48];
            std::snprintf(rcBuf, sizeof(rcBuf), " (rc=0x%08lX @ 0x%llX)",
                          static_cast<unsigned long>(lastWriteRc),
                          static_cast<unsigned long long>(ciaOffset));
            errorOut += rcBuf;
        }
        return false;
    }

    rc = AM_FinishCiaInstall(ciaHandle);
    if (R_FAILED(rc)) {
        errorOut = "AM_FinishCiaInstall failed";
        return false;
    }
    return true;
}

} // namespace

bool Platform3DS::initServices() {
    // Enable 804MHz + L2 cache on New 3DS / New 2DS XL; on Old 3DS / 2DS request 30% of Core 1
    // (supported via MaxCpu: 0x9E in rommulus.rsf) for parallel WebRTC SRTP + Opus decoding.
    APT_CheckNew3DS(&gIsNew3ds);
    if (gIsNew3ds) {
        osSetSpeedupEnable(true);
    } else {
        gCore1Enabled = R_SUCCEEDED(APT_SetAppCpuTimeLimit(30));
    }

    romfsInit();

    // Initialize 3DS BSD socket service (standard 1 MB aligned buffer)
    constexpr u32 kSocBufSize = 0x100000;
    gSocBuffer = static_cast<u32*>(memalign(0x1000, kSocBufSize));
    if (gSocBuffer) {
        if (R_SUCCEEDED(socInit(gSocBuffer, kSocBufSize))) {
            gSocInitialized = true;
            curl_global_init(CURL_GLOBAL_DEFAULT);
        }
    }

    gPtmuInitialized = R_SUCCEEDED(ptmuInit());
    gAcInitialized = R_SUCCEEDED(acInit());
    gAmInitialized = R_SUCCEEDED(amInit());
    gSslcInitialized = R_SUCCEEDED(sslcInit(0));
    if (R_SUCCEEDED(cfguInit())) {
        u8 model = 0;
        if (R_SUCCEEDED(CFGU_GetSystemModel(&model))) {
            // Model 3 = Old Nintendo 2DS (single unified physical LCD panel; turning off bottom
            // backlight via gsp::Lcd kills BOTH screens, so we simulate dimming in software!)
            // Models 3 (Old 2DS) & 5 (New 2DS XL) have no stereoscopic 3D parallax barrier.
            gIsOld2ds = (model == CFG_MODEL_2DS);
            gHas3dScreen = (model != CFG_MODEL_2DS && model != CFG_MODEL_N2DSXL);
        }
        cfguExit();
    }
    // gspLcdInit() is deferred lazily to setBottomBacklight() so we don't touch LCD hardware at boot
    return true;
}

void Platform3DS::exitServices() {
    if (gBottomDimmed) {
        setBottomBacklight(true);
    }
    if (gSslcInitialized) { sslcExit(); gSslcInitialized = false; }
    if (gAmInitialized) { amExit(); gAmInitialized = false; }
    if (gAcReconnectEvent) {
        svcCloseHandle(gAcReconnectEvent);
        gAcReconnectEvent = 0;
    }
    if (gAcInitialized) { acExit(); gAcInitialized = false; }
    if (gPtmuInitialized) { ptmuExit(); gPtmuInitialized = false; }
    if (gSocInitialized) {
        socExit();
        gSocInitialized = false;
    }
    if (gSocBuffer) {
        free(gSocBuffer);
        gSocBuffer = nullptr;
    }
    romfsExit();
}

SystemTelemetry Platform3DS::getTelemetry() {
    SystemTelemetry t;
    t.isNew3ds = gIsNew3ds;
    t.amAvailable = gAmInitialized;

    if (gPtmuInitialized) {
        u8 lvl = 5;
        u8 chg = 0;
        if (R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl))) t.batteryLevel = lvl;
        if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chg))) t.charging = (chg != 0);
    }
    if (gAcInitialized) {
        u32 connStatus = 0;
        u32 apType = 0;
        bool hasConn = (R_SUCCEEDED(ACU_GetStatus(&connStatus)) && connStatus == 3);
        bool hasAp   = (R_SUCCEEDED(ACU_GetWifiStatus(&apType)) && apType != 0);
        t.wifiConnected = hasConn || hasAp;
        if (t.wifiConnected) {
            u8 bars = osGetWifiStrength();
            t.wifiStrength = (bars > 3) ? 3 : (bars == 0 ? 1 : bars);
        } else {
            t.wifiStrength = 0;
        }
    }
    return t;
}

void Platform3DS::ensureWifiConnectedAsync() {
    if (!gAcInitialized) return;
    u32 connStatus = 0;
    if (R_SUCCEEDED(ACU_GetStatus(&connStatus)) && connStatus != 1) {
        // 2 = already connecting, 3 = already connected
        return;
    }
    u64 nowMs = osGetTime();
    if (gLastAcReconnectMs != 0 && (nowMs - gLastAcReconnectMs) < 8000ULL) {
        return;
    }
    gLastAcReconnectMs = nowMs;

    if (!gAcReconnectEvent) {
        if (R_FAILED(svcCreateEvent(&gAcReconnectEvent, RESET_ONESHOT))) {
            gAcReconnectEvent = 0;
            return;
        }
    } else {
        svcClearEvent(gAcReconnectEvent);
    }

    acuConfig cfg{};
    if (R_SUCCEEDED(ACU_CreateDefaultConfig(&cfg))) {
        ACU_SetNetworkArea(&cfg, 2);
        ACU_SetAllowApType(&cfg, static_cast<u8>(AC_AP_TYPE_SLOT1 | AC_AP_TYPE_SLOT2 | AC_AP_TYPE_SLOT3));
        ACU_SetRequestEulaVersion(&cfg);
        ACU_ConnectAsync(&cfg, gAcReconnectEvent);
    }
}

bool Platform3DS::isBottomDimmed() {
    return gBottomDimmed;
}

bool Platform3DS::isOld2ds() {
    return gIsOld2ds;
}

bool Platform3DS::hasCore1Offload() {
    return gCore1Enabled;
}

bool Platform3DS::has3dScreen() {
    return gHas3dScreen;
}

bool Platform3DS::hasDspFirmware() {
    return StorageManager::fileExists("sdmc:/3ds/dspfirm.cdc");
}

void Platform3DS::setBottomBacklight(bool enabled) {
    // Never hold gsp::Lcd open across frames or HOME/sleep transitions: Horizon OS allows
    // only one exclusive gsp::Lcd session at a time, so keeping it open deadlocks HOME Menu!
    if (enabled && !gBottomDimmed) return;
    if (!enabled && gBottomDimmed) return;
    if (gIsOld2ds) {
        // Old 2DS has one shared backlight for both top & bottom screens — simulate bottom dim
        // by rendering a pitch-black bottom screen without powering off the shared LCD backlight!
        gBottomDimmed = !enabled;
        return;
    }
    if (R_SUCCEEDED(gspLcdInit())) {
        if (enabled) {
            GSPLCD_PowerOnBacklight(GSPLCD_SCREEN_BOTTOM);
            gBottomDimmed = false;
        } else {
            GSPLCD_PowerOffBacklight(GSPLCD_SCREEN_BOTTOM);
            gBottomDimmed = true;
        }
        gspLcdExit();
    }
}

bool Platform3DS::showKeyboard(
    const std::string& hint,
    const std::string& initialText,
    bool passwordMode,
    int maxLength,
    std::string& outText
) {
    SwkbdState swkbd;
    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, maxLength);
    swkbdSetHintText(&swkbd, hint.c_str());
    if (!initialText.empty()) {
        swkbdSetInitialText(&swkbd, initialText.c_str());
    }
    swkbdSetButton(&swkbd, SWKBD_BUTTON_LEFT, "Cancel", false);
    swkbdSetButton(&swkbd, SWKBD_BUTTON_RIGHT, "OK", true);
    if (passwordMode) {
        swkbdSetPasswordMode(&swkbd, SWKBD_PASSWORD_HIDE_DELAY);
    }
    swkbdSetFeatures(&swkbd, SWKBD_ALLOW_HOME | SWKBD_ALLOW_RESET);

    std::vector<char> buf(static_cast<size_t>(maxLength + 4), '\0');
    SwkbdButton btn = swkbdInputText(&swkbd, buf.data(), buf.size());
    if (btn == SWKBD_BUTTON_RIGHT) {
        outText = std::string(buf.data());
        return true;
    }
    return false;
}

namespace {

std::vector<Installed3dsTitleInfo> gInstalled3dsCache;
bool gInstalled3dsCacheReady = false;

std::string decodeUtf16LeField(const uint8_t* data, size_t maxChars) {
    std::string out;
    out.reserve(maxChars);
    for (size_t i = 0; i < maxChars; ++i) {
        uint16_t ch = static_cast<uint16_t>(data[i * 2]) | (static_cast<uint16_t>(data[i * 2 + 1]) << 8);
        if (ch == 0) break;
        if (ch == '\r' || ch == '\n') {
            out.push_back(' ');
        } else if (ch == 0x2122 || ch == 0x00AE || ch == 0x00A9) {
            // Strip trademark/registered/copyright symbols
        } else if (ch >= 32 && ch < 127) {
            out.push_back(static_cast<char>(ch));
        } else if (ch == 0x2019 || ch == 0x2018) {
            out.push_back('\'');
        } else if (ch == 0x2013 || ch == 0x2014) {
            out.push_back('-');
        } else if (ch == 0x00E9 || ch == 0x00C9) {
            out.push_back('e'); // Pokemon accent normalization
        }
    }
    return out;
}

bool readTitleSmdhNames(uint64_t titleId, FS_MediaType mediaType, std::string& shortOut, std::string& longOut) {
    // ExeFS "icon" binary path (same standard 20-byte path used by Checkpoint / FBI)
    static const u32 kIconPath[5] = {0x00000000, 0x00000000, 0x00000002, 0x6E6F6369, 0x00000000};
    u32 archData[4] = {
        static_cast<u32>(titleId & 0xFFFFFFFFULL),
        static_cast<u32>(titleId >> 32),
        static_cast<u32>(mediaType),
        0
    };
    FS_Path archPath = {PATH_BINARY, sizeof(archData), archData};
    FS_Path filePath = {PATH_BINARY, sizeof(kIconPath), kIconPath};

    Handle fh = 0;
    if (R_FAILED(FSUSER_OpenFileDirectly(&fh, ARCHIVE_SAVEDATA_AND_CONTENT, archPath, filePath, FS_OPEN_READ, 0))) {
        return false;
    }

    std::vector<uint8_t> smdh(0x408, 0);
    u32 bytesRead = 0;
    Result rc = FSFILE_Read(fh, &bytesRead, 0, smdh.data(), static_cast<u32>(smdh.size()));
    FSFILE_Close(fh);
    if (R_FAILED(rc) || bytesRead < 0x408 || std::memcmp(smdh.data(), "SMDH", 4) != 0) {
        return false;
    }

    // Slot 1 = English (offset 0x208), fallback to Slot 0 = Japanese (offset 0x008)
    shortOut = decodeUtf16LeField(smdh.data() + 0x208, 64);
    longOut  = decodeUtf16LeField(smdh.data() + 0x208 + 128, 128);
    if (shortOut.empty() && longOut.empty()) {
        shortOut = decodeUtf16LeField(smdh.data() + 0x008, 64);
        longOut  = decodeUtf16LeField(smdh.data() + 0x008 + 128, 128);
    }
    return !shortOut.empty() || !longOut.empty();
}

} // namespace

std::vector<uint64_t> Platform3DS::listInstalled3dsTitles() {
    std::vector<uint64_t> out;
    if (!gAmInitialized) return out;
    u32 count = 0;
    if (R_FAILED(AM_GetTitleCount(MEDIATYPE_SD, &count)) || count == 0) return out;
    out.resize(count);
    u32 read = 0;
    if (R_FAILED(AM_GetTitleList(&read, MEDIATYPE_SD, count, out.data()))) {
        out.clear();
        return out;
    }
    out.resize(read);
    return out;
}

const std::vector<Installed3dsTitleInfo>& Platform3DS::scanInstalled3dsTitles(bool forceRefresh) {
    if (!gAmInitialized) {
        gInstalled3dsCache.clear();
        return gInstalled3dsCache;
    }

    if (!gInstalled3dsCacheReady || forceRefresh) {
        gInstalled3dsCache.clear();
        auto sdTids = listInstalled3dsTitles();
        for (uint64_t tid : sdTids) {
            // Only real 3DS applications (00040000xxxxxxxx), skipping RomMulus itself (UniqueId 0x0F53D)
            if ((tid >> 32) != 0x00040000ULL) continue;
            if (tid == 0x0004000000F53D00ULL) continue;

            Installed3dsTitleInfo info;
            info.titleId = tid;
            info.mediaType = MEDIATYPE_SD;
            char prod[20] = {0};
            if (R_SUCCEEDED(AM_GetTitleProductCode(MEDIATYPE_SD, tid, prod))) {
                info.productCode = std::string(prod);
            }
            readTitleSmdhNames(tid, MEDIATYPE_SD, info.shortTitle, info.longTitle);
            gInstalled3dsCache.push_back(std::move(info));
        }
        gInstalled3dsCacheReady = true;
    }

    // Always refresh Game Card slot (takes <1ms) so hot-swapping cartridges works immediately!
    gInstalled3dsCache.erase(
        std::remove_if(gInstalled3dsCache.begin(), gInstalled3dsCache.end(), [](const Installed3dsTitleInfo& x) {
            return x.mediaType == MEDIATYPE_GAME_CARD;
        }),
        gInstalled3dsCache.end()
    );
    u32 cardCount = 0;
    if (R_SUCCEEDED(AM_GetTitleCount(MEDIATYPE_GAME_CARD, &cardCount)) && cardCount > 0) {
        std::vector<uint64_t> cardTids(cardCount);
        u32 read = 0;
        if (R_SUCCEEDED(AM_GetTitleList(&read, MEDIATYPE_GAME_CARD, cardCount, cardTids.data()))) {
            for (u32 i = 0; i < read; ++i) {
                uint64_t tid = cardTids[i];
                if ((tid >> 32) != 0x00040000ULL) continue;
                Installed3dsTitleInfo info;
                info.titleId = tid;
                info.mediaType = MEDIATYPE_GAME_CARD;
                char prod[20] = {0};
                if (R_SUCCEEDED(AM_GetTitleProductCode(MEDIATYPE_GAME_CARD, tid, prod))) {
                    info.productCode = std::string(prod);
                }
                readTitleSmdhNames(tid, MEDIATYPE_GAME_CARD, info.shortTitle, info.longTitle);
                gInstalled3dsCache.push_back(std::move(info));
            }
        }
    }

    return gInstalled3dsCache;
}

bool Platform3DS::findMatchingInstalled3dsTitle(
    const RomDetail& detail,
    const std::string& cachedTitleIdHex,
    Installed3dsTitleInfo& outMatch
) {
    const auto& installed = scanInstalled3dsTitles(false);
    if (installed.empty()) return false;

    // Tier 1: Exact Title ID match (from RomM metadata or local install record)
    uint64_t wantTid = 0;
    if (!detail.titleId.empty() && hexToUint64(detail.titleId, wantTid) && wantTid != 0) {
        for (const auto& t : installed) {
            if (t.titleId == wantTid) { outMatch = t; return true; }
        }
    }
    if (!cachedTitleIdHex.empty() && hexToUint64(cachedTitleIdHex, wantTid) && wantTid != 0) {
        for (const auto& t : installed) {
            if (t.titleId == wantTid) { outMatch = t; return true; }
        }
    }

    // Tier 2: Product code match (e.g. "CTR-P-AJRE" in ROM filename)
    if (!detail.fsName.empty()) {
        std::string upperFs = detail.fsName;
        for (char& c : upperFs) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        for (const auto& t : installed) {
            if (t.productCode.size() >= 10 && upperFs.find(t.productCode) != std::string::npos) {
                outMatch = t;
                return true;
            }
        }
    }

    // Tier 3: Normalized SMDH short/long title fuzzy match against RomM title & filename stem
    //         (rejects Demo/Kiosk/Beta/Proto mismatches & rewards CTR product-code region fit!)
    std::string fsStem = detail.fsName;
    size_t dot = fsStem.rfind('.');
    if (dot != std::string::npos) fsStem.resize(dot);

    float bestScore = 0.0f;
    const Installed3dsTitleInfo* bestPtr = nullptr;
    for (const auto& t : installed) {
        if (!are3dsVariantTagsCompatible(detail.title, detail.fsName, t.shortTitle, t.longTitle)) {
            continue;
        }
        float s1 = scoreRomTitleSimilarity(detail.title, t.longTitle);
        float s2 = scoreRomTitleSimilarity(detail.title, t.shortTitle);
        float s3 = scoreRomTitleSimilarity(fsStem, t.longTitle);
        float s4 = scoreRomTitleSimilarity(fsStem, t.shortTitle);
        float sc = std::max(std::max(s1, s2), std::max(s3, s4));
        if (sc >= 0.75f) {
            sc += regionBonusFor3dsProductCode(detail.fsName, t.productCode);
            if (sc > bestScore) {
                bestScore = sc;
                bestPtr = &t;
            }
        }
    }
    if (bestPtr && bestScore >= 0.75f) {
        outMatch = *bestPtr;
        return true;
    }
    return false;
}

bool Platform3DS::findMatchingInstalled3dsTitle(
    const LibraryRom& rom,
    Installed3dsTitleInfo& outMatch
) {
    RomDetail synthetic;
    synthetic.id = rom.id;
    synthetic.title = rom.title;
    synthetic.fsName = rom.fsName;
    synthetic.titleId = rom.titleId;
    return findMatchingInstalled3dsTitle(synthetic, "", outMatch);
}

float Platform3DS::scoreMatchingInstalled3dsTitle(
    const LibraryRom& rom,
    const Installed3dsTitleInfo& installed
) {
    // Tier 1: Exact Title ID match
    uint64_t wantTid = 0;
    if (!rom.titleId.empty() && hexToUint64(rom.titleId, wantTid) && wantTid == installed.titleId) {
        return 3.00f;
    }
    // Tier 2: Exact Product Code match in filename
    if (!rom.fsName.empty() && installed.productCode.size() >= 10) {
        std::string upperFs = rom.fsName;
        for (char& c : upperFs) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (upperFs.find(installed.productCode) != std::string::npos) {
            return 2.50f;
        }
    }
    // Tier 3: Variant-safe SMDH fuzzy match + CTR product-code region bonus
    if (!are3dsVariantTagsCompatible(rom.title, rom.fsName, installed.shortTitle, installed.longTitle)) {
        return 0.0f;
    }
    std::string fsStem = rom.fsName;
    size_t dot = fsStem.rfind('.');
    if (dot != std::string::npos) fsStem.resize(dot);
    float s1 = scoreRomTitleSimilarity(rom.title, installed.longTitle);
    float s2 = scoreRomTitleSimilarity(rom.title, installed.shortTitle);
    float s3 = scoreRomTitleSimilarity(fsStem, installed.longTitle);
    float s4 = scoreRomTitleSimilarity(fsStem, installed.shortTitle);
    float sc = std::max(std::max(s1, s2), std::max(s3, s4));
    if (sc < 0.75f) return 0.0f;
    sc += regionBonusFor3dsProductCode(rom.fsName, installed.productCode);
    // Prefer base retail revision slightly over Rev N when title/region tie
    RomFileTags tags = extractRomFileTags(fsStem);
    if (tags.revision.empty()) sc += 0.02f;
    return sc >= 0.75f ? sc : 0.0f;
}

void Platform3DS::readNdsRomHeader(InstalledNdsRomInfo& info) {
    if (!info.headerTitle.empty() || info.fullPath.empty()) return;
    FILE* f = std::fopen(info.fullPath.c_str(), "rb");
    if (!f) return;
    char hdr[16] = {0};
    if (std::fread(hdr, 1, 16, f) == 16) {
        info.headerTitle.assign(hdr, strnlen(hdr, 12));
        info.gameCode.assign(hdr + 12, strnlen(hdr + 12, 4));
    }
    std::fclose(f);
}

const std::vector<InstalledNdsRomInfo>& Platform3DS::scanInstalledNdsRoms(
    const std::string& ndsRomsDir,
    bool forceRefresh,
    bool readHeaders
) {
    static std::vector<InstalledNdsRomInfo> gNdsCache;
    static std::string gLastDir;
    static bool gScanned = false;
    static bool gHasHeaders = false;
    if (gScanned && !forceRefresh && gLastDir == ndsRomsDir && (!readHeaders || gHasHeaders)) {
        return gNdsCache;
    }
    gNdsCache.clear();
    gLastDir = ndsRomsDir;
    gScanned = true;
    gHasHeaders = readHeaders;

    auto scanDir = [&](const std::string& dir, auto& self, int depth) -> void {
        if (depth > 2) return;
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string name(ent->d_name);
            std::string full = dir + "/" + name;
            std::string lowExt = toLowerExt(name);
            if (lowExt == ".nds" || lowExt == ".dsi") {
                InstalledNdsRomInfo info;
                info.fullPath = full;
                size_t dot = name.rfind('.');
                info.fileStem = (dot != std::string::npos) ? name.substr(0, dot) : name;
                if (readHeaders) {
                    readNdsRomHeader(info);
                }
                gNdsCache.push_back(std::move(info));
            } else {
                // Recurse into subdirectories (e.g. sdmc:/roms/nds/Pokemon/) skipping saves/
                if (name != "saves" && name != "SAVES") {
                    self(full, self, depth + 1);
                }
            }
        }
        closedir(d);
    };

    if (!ndsRomsDir.empty()) {
        scanDir(ndsRomsDir, scanDir, 0);
    }
    return gNdsCache;
}

bool Platform3DS::findMatchingInstalledNdsRom(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& ndsRomsDir,
    std::string& outFullPath
) {
    const auto& list = scanInstalledNdsRoms(ndsRomsDir, false);
    if (list.empty()) return false;

    float bestScore = 0.0f;
    const InstalledNdsRomInfo* bestPtr = nullptr;
    for (const auto& r : list) {
        float sc = scoreNdsRomMatch(romTitle, romFsName, r.fileStem, r.headerTitle);
        if (sc > bestScore) {
            bestScore = sc;
            bestPtr = &r;
        }
    }
    if (bestPtr && bestScore >= 0.80f) {
        outFullPath = bestPtr->fullPath;
        return true;
    }
    return false;
}

bool Platform3DS::is3dsTitleInstalled(uint64_t titleId) {
    if (titleId == 0 || !gAmInitialized) return false;
    // Fast path: if SMDH cache isn't already populated, use 3ms AM_GetTitleList instead of opening every SMDH!
    if (!gInstalled3dsCacheReady) {
        auto sdTids = listInstalled3dsTitles();
        return std::find(sdTids.begin(), sdTids.end(), titleId) != sdTids.end();
    }
    const auto& list = scanInstalled3dsTitles(false);
    for (const auto& t : list) {
        if (t.titleId == titleId) return true;
    }
    return false;
}

bool Platform3DS::uninstall3dsTitle(uint64_t titleId, std::string& errorOut) {
    if (!gAmInitialized) {
        errorOut = "AM service unavailable";
        return false;
    }
    Result rc = AM_DeleteTitle(MEDIATYPE_SD, titleId);
    if (R_FAILED(rc)) {
        char hex[32];
        std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(rc));
        errorOut = std::string("AM_DeleteAppTitle failed (") + hex + ")";
        return false;
    }
    gInstalled3dsCacheReady = false;
    return true;
}

bool Platform3DS::launch3dsTitle(uint64_t titleId, FS_MediaType mediaType) {
    u8 param[0x300] = {0};
    u8 hmac[0x20] = {0};
    if (R_FAILED(APT_PrepareToDoApplicationJump(0, titleId, mediaType))) {
        return false;
    }
    return R_SUCCEEDED(APT_DoApplicationJump(param, sizeof(param), hmac));
}

namespace {

// Double-buffered async sink so Wi-Fi receive runs concurrently with SD/AM writes & SHA-256.
// On New 3DS, runs on dedicated 804 MHz Core 2 with 16 x 128 KB (2 MB) ring buffer;
// on Old 3DS/2DS, runs at higher priority (prio - 1) with 6 x 128 KB (768 KB) ring buffer.
class AsyncChunkWriter {
public:
    using ConsumeFn = std::function<bool(const uint8_t*, size_t)>;

    explicit AsyncChunkWriter(ConsumeFn fn) : consume_(std::move(fn)) {
        LightLock_Init(&lock_);
        CondVar_Init(&canProduce_);
        CondVar_Init(&canConsume_);
        bool isNew3ds = false;
        APT_CheckNew3DS(&isNew3ds);
        slotCount_ = isNew3ds ? 16 : 6;
        slots_.resize(slotCount_);
        for (size_t i = 0; i < slotCount_; ++i) {
            slots_[i].reserve(kSlotCap);
        }
        stage_.reserve(kSlotCap);
        s32 prio = 0x30;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        s32 workerPrio = (prio > 0x18) ? (prio - 1) : prio;
        s32 coreId = isNew3ds ? 2 : -2;
        thread_ = threadCreate(&AsyncChunkWriter::threadEntry, this, 32 * 1024, workerPrio, coreId, false);
        if (!thread_ && coreId == 2) {
            thread_ = threadCreate(&AsyncChunkWriter::threadEntry, this, 32 * 1024, workerPrio, -2, false);
        }
    }

    ~AsyncChunkWriter() {
        abort();
    }

    bool push(const uint8_t* data, size_t len) {
        if (!thread_) {
            if (failed_) return false;
            if (!consume_(data, len)) {
                failed_ = true;
                return false;
            }
            return true;
        }
        size_t pos = 0;
        while (pos < len) {
            size_t take = std::min(len - pos, kSlotCap - stage_.size());
            stage_.insert(stage_.end(), data + pos, data + pos + take);
            pos += take;
            if (stage_.size() >= kSlotCap) {
                if (!enqueueStage()) return false;
            }
        }
        return true;
    }

    bool finish() {
        if (!thread_) return !failed_;
        bool ok = true;
        if (!stage_.empty()) {
            ok = enqueueStage();
        }
        LightLock_Lock(&lock_);
        finished_ = true;
        CondVar_Broadcast(&canConsume_);
        LightLock_Unlock(&lock_);
        threadJoin(thread_, U64_MAX);
        threadFree(thread_);
        thread_ = nullptr;
        return ok && !failed_;
    }

    void abort() {
        if (!thread_) return;
        LightLock_Lock(&lock_);
        aborted_ = true;
        CondVar_Broadcast(&canConsume_);
        CondVar_Broadcast(&canProduce_);
        LightLock_Unlock(&lock_);
        threadJoin(thread_, U64_MAX);
        threadFree(thread_);
        thread_ = nullptr;
    }

private:
    static constexpr size_t kSlotCap = 128 * 1024;

    bool enqueueStage() {
        LightLock_Lock(&lock_);
        while (count_ == slotCount_ && !failed_ && !aborted_) {
            CondVar_Wait(&canProduce_, &lock_);
        }
        if (failed_ || aborted_) {
            LightLock_Unlock(&lock_);
            return false;
        }
        slots_[head_].swap(stage_);
        stage_.clear();
        stage_.reserve(kSlotCap);
        head_ = (head_ + 1) % slotCount_;
        ++count_;
        CondVar_Signal(&canConsume_);
        LightLock_Unlock(&lock_);
        return true;
    }

    static void threadEntry(void* arg) {
        static_cast<AsyncChunkWriter*>(arg)->run();
    }

    void run() {
        std::vector<uint8_t> work;
        work.reserve(kSlotCap);
        for (;;) {
            LightLock_Lock(&lock_);
            while (count_ == 0 && !finished_ && !aborted_) {
                CondVar_Wait(&canConsume_, &lock_);
            }
            if (aborted_ || (count_ == 0 && finished_)) {
                LightLock_Unlock(&lock_);
                return;
            }
            work.swap(slots_[tail_]);
            slots_[tail_].clear();
            tail_ = (tail_ + 1) % slotCount_;
            --count_;
            CondVar_Signal(&canProduce_);
            LightLock_Unlock(&lock_);

            if (!consume_(work.data(), work.size())) {
                LightLock_Lock(&lock_);
                failed_ = true;
                CondVar_Broadcast(&canProduce_);
                LightLock_Unlock(&lock_);
                return;
            }
            work.clear();
        }
    }

    ConsumeFn consume_;
    LightLock lock_{};
    CondVar canProduce_{};
    CondVar canConsume_{};
    size_t slotCount_ = 6;
    std::vector<std::vector<uint8_t>> slots_;
    std::vector<uint8_t> stage_;
    size_t head_ = 0;
    size_t tail_ = 0;
    size_t count_ = 0;
    bool finished_ = false;
    bool aborted_ = false;
    bool failed_ = false;
    Thread thread_ = nullptr;
};

std::string formatSpeedTag(int64_t bytesDone, u64 elapsedMs, const std::string& tag) {
    if (elapsedMs < 500 || bytesDone <= 0) return {};
    double bps = (static_cast<double>(bytesDone) * 1000.0) / static_cast<double>(elapsedMs);
    char sb[64];
    std::string suffix = tag.empty() ? "" : (" " + tag);
    if (bps >= 1024.0 * 1024.0) {
        std::snprintf(sb, sizeof(sb), " (%.2f MB/s%s)", bps / (1024.0 * 1024.0), suffix.c_str());
    } else {
        std::snprintf(sb, sizeof(sb), " (%.0f KB/s%s)", bps / 1024.0, suffix.c_str());
    }
    return sb;
}

} // namespace

bool Platform3DS::install3dsGameFromRomm(
    RommApiClient& api,
    StorageManager& storage,
    const RomDetail& detail,
    const InstallProgressFn& progress,
    std::string& errorOut,
    uint64_t* outInstalledTitleId
) {
    if (!gAmInitialized) {
        errorOut = "AM title service unavailable — install RomMulus.cia or run on Luma3DS";
        return false;
    }

    std::string fileName = detail.fsName;
    if (fileName.empty() && !detail.files.empty()) fileName = detail.files[0].fileName;
    if (fileName.empty()) {
        errorOut = "ROM has no downloadable filename";
        return false;
    }
    std::string ext = toLowerExt(fileName);

    // Case 1: Direct .cia on RomM — stream into AM_StartCiaInstall via double-buffered async writer
    if (ext == ".cia") {
        Handle ciaHandle = 0;
        Result rc = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
        if (R_FAILED(rc)) {
            errorOut = "AM_StartCiaInstall failed";
            return false;
        }
        uint64_t offset = 0;
        bool writeFailed = false;
        std::string writeErr;

        AsyncChunkWriter writer([&](const uint8_t* buf, size_t len) -> bool {
            u32 written = 0;
            Result wrc = FSFILE_Write(ciaHandle, &written, offset, buf, static_cast<u32>(len), 0);
            if (R_FAILED(wrc) || written != len) {
                writeFailed = true;
                writeErr = "FSFILE_Write failed during CIA stream";
                return false;
            }
            offset += written;
            return true;
        });

        u64 dlStartMs = osGetTime();
        auto resp = api.streamRomFile(
            detail.id,
            fileName,
            [&](const uint8_t* data, size_t len) -> bool {
                return writer.push(data, len);
            },
            [&](int64_t dl, int64_t tot) -> bool {
                if (!progress) return true;
                int64_t denom = tot > 0 ? tot : detail.fileSizeBytes;
                float p = denom > 0 ? static_cast<float>(dl) / static_cast<float>(denom) : 0.0f;
                return progress(
                    "Streaming CIA to 3DS...",
                    p,
                    formatBytesShort(dl) + (denom > 0 ? " / " + formatBytesShort(denom) : "") +
                        formatSpeedTag(dl, osGetTime() - dlStartMs, api.lastTransferTag())
                );
            }
        );

        bool writerOk = resp.ok() ? writer.finish() : (writer.abort(), false);
        if (!resp.ok() || !writerOk || writeFailed) {
            AM_CancelCIAInstall(ciaHandle);
            errorOut = writeFailed ? writeErr : (resp.errorMessage.empty() ? "CIA download failed" : resp.errorMessage);
            return false;
        }
        rc = AM_FinishCiaInstall(ciaHandle);
        if (R_FAILED(rc)) {
            errorOut = "AM_FinishCiaInstall failed";
            return false;
        }
        if (outInstalledTitleId && !detail.titleId.empty()) {
            hexToUint64(detail.titleId, *outInstalledTitleId);
        }
        return true;
    }

    // Case 2: Direct .3ds (NCSD/CCI) on RomM — use HTTP Range to fetch ONLY active game partitions
    // (skipping Update Partition 7 & trailing padding!), hash SHA-256 on the fly, synthesize CIA, install!
    if (ext == ".3ds") {
        if (progress && !progress("Inspecting .3ds header...", 0.01f, fileName)) {
            errorOut = "Cancelled";
            return false;
        }

        // Fetch first 0x200 bytes via Range (strictly capped so a non-Range 200 OK response can never OOM!)
        std::vector<uint8_t> ncsdHdr;
        ncsdHdr.reserve(0x200);
        bool hdrOverflow = false;
        auto hdrResp = api.streamRomFile(
            detail.id,
            fileName,
            [&](const uint8_t* data, size_t len) {
                if (ncsdHdr.size() >= 0x200) {
                    hdrOverflow = true;
                    return false;
                }
                size_t take = std::min(len, static_cast<size_t>(0x200) - ncsdHdr.size());
                ncsdHdr.insert(ncsdHdr.end(), data, data + take);
                if (take < len) {
                    hdrOverflow = true;
                    return false;
                }
                return true;
            },
            nullptr,
            0, 0x1FF
        );
        if (hdrOverflow || (hdrResp.statusCode != 0 && hdrResp.statusCode != 206 && hdrResp.ok())) {
            errorOut = "Server/proxy ignored HTTP Range request (need 206 Partial Content for .3ds)";
            return false;
        }
        if (!hdrResp.ok() || ncsdHdr.size() < 0x200) {
            errorOut = "Failed to fetch .3ds NCSD header from RomM";
            return false;
        }

        auto ncsd = parseNcsdHeader(ncsdHdr.data(), ncsdHdr.size());
        if (!ncsd.valid) {
            errorOut = ncsd.errorMessage;
            return false;
        }
        if (outInstalledTitleId) *outInstalledTitleId = ncsd.titleId;

        storage.ensureDirectories();
        std::string partDir = storage.tmpDir() + "/cia_" + std::to_string(detail.id);
        StorageManager::removeDirectoryRecursive(partDir);
        StorageManager::mkdirRecursive(partDir);

        uint64_t totalPartsBytes = 0;
        for (const auto& p : ncsd.gamePartitions) totalPartsBytes += p.byteSize;
        uint64_t downloadedTotal = 0;
        u64 partsStartMs = osGetTime();

        std::vector<std::string> partFiles;
        for (auto& part : ncsd.gamePartitions) {
            std::string partFile = partDir + "/part" + std::to_string(part.index) + ".ncch";
            partFiles.push_back(partFile);
            FILE* out = std::fopen(partFile.c_str(), "wb");
            if (!out) {
                StorageManager::removeDirectoryRecursive(partDir);
                errorOut = "Failed to create staging partition file on SD";
                return false;
            }
            std::vector<char> partStdioBuf(256 * 1024);
            std::setvbuf(out, partStdioBuf.data(), _IOFBF, partStdioBuf.size());

            Sha256Hasher hasher;
            std::vector<uint8_t> headerPeek;
            headerPeek.reserve(0x800);
            bool headerFlushed = false;
            bool ncchChecked = false;
            std::string earlyNcchErr;
            uint64_t partReceived = 0;
            bool partOverflow = false;
            bool ioError = false;

            auto flushHeaderPeek = [&]() -> bool {
                if (headerFlushed || headerPeek.empty()) return true;
                // Validate NCCH & reject encrypted .3ds immediately after first 0x800 bytes
                // instead of downloading a multi-GB partition first!
                if (!ncchChecked) {
                    std::string chkErr;
                    if (!inspectNcchHeader(headerPeek.data(), headerPeek.size(), part, chkErr)) {
                        earlyNcchErr = chkErr;
                        return false;
                    }
                    if (!part.isDecrypted) {
                        earlyNcchErr = "Encrypted .3ds ROM — decrypted .3ds or .cia required";
                        return false;
                    }
                    ncchChecked = true;
                }
                if (part.index == 0) {
                    patchNcchForSdCia(headerPeek.data(), headerPeek.size());
                }
                hasher.update(headerPeek.data(), headerPeek.size());
                if (std::fwrite(headerPeek.data(), 1, headerPeek.size(), out) != headerPeek.size()) {
                    ioError = true;
                    return false;
                }
                headerFlushed = true;
                return true;
            };

            AsyncChunkWriter partWriter([&](const uint8_t* buf, size_t len) -> bool {
                size_t off = 0;
                if (!headerFlushed) {
                    size_t need = 0x800 - headerPeek.size();
                    size_t take = std::min(len, need);
                    headerPeek.insert(headerPeek.end(), buf, buf + take);
                    off += take;
                    if (headerPeek.size() >= 0x800) {
                        if (!flushHeaderPeek()) return false;
                    }
                }
                if (off < len) {
                    size_t remLen = len - off;
                    hasher.update(buf + off, remLen);
                    if (std::fwrite(buf + off, 1, remLen, out) != remLen) {
                        ioError = true;
                        return false;
                    }
                }
                return true;
            });

            auto pResp = api.streamRomFile(
                detail.id,
                fileName,
                [&](const uint8_t* data, size_t len) -> bool {
                    if (partReceived + len > part.byteSize) {
                        partOverflow = true;
                        return false;
                    }
                    partReceived += len;
                    return partWriter.push(data, len);
                },
                [&](int64_t dl, int64_t) -> bool {
                    if (!progress) return true;
                    uint64_t doneBytes = downloadedTotal + static_cast<uint64_t>(dl);
                    float frac = 0.65f * static_cast<float>(doneBytes) / static_cast<float>(totalPartsBytes);
                    return progress(
                        "Downloading game partition " + std::to_string(part.index) + "...",
                        frac,
                        formatBytesShort(static_cast<int64_t>(doneBytes)) + " / " + formatBytesShort(static_cast<int64_t>(totalPartsBytes)) +
                            formatSpeedTag(static_cast<int64_t>(doneBytes), osGetTime() - partsStartMs, api.lastTransferTag())
                    );
                },
                static_cast<int64_t>(part.byteOffset),
                static_cast<int64_t>(part.byteOffset + part.byteSize - 1)
            );
            bool partWriterOk = pResp.ok() ? partWriter.finish() : (partWriter.abort(), false);
            if (pResp.ok() && partWriterOk && !ioError && !headerFlushed) {
                if (!flushHeaderPeek()) partWriterOk = false;
            }
            std::fclose(out);

            if (!earlyNcchErr.empty()) {
                StorageManager::removeDirectoryRecursive(partDir);
                errorOut = earlyNcchErr;
                return false;
            }
            if (partOverflow || (pResp.statusCode != 0 && pResp.statusCode != 206 && pResp.ok())) {
                StorageManager::removeDirectoryRecursive(partDir);
                errorOut = "Server/proxy ignored HTTP Range request during .3ds partition download";
                return false;
            }
            if (!pResp.ok() || !partWriterOk || ioError || partReceived != part.byteSize) {
                StorageManager::removeDirectoryRecursive(partDir);
                errorOut = ioError ? "SD card full or write error"
                         : (pResp.cancelled ? "Download cancelled" : "Failed downloading .3ds partition " + std::to_string(part.index));
                return false;
            }

            if (!ncchChecked) {
                if (!inspectNcchHeader(headerPeek.data(), headerPeek.size(), part, errorOut)) {
                    StorageManager::removeDirectoryRecursive(partDir);
                    return false;
                }
                if (!part.isDecrypted) {
                    StorageManager::removeDirectoryRecursive(partDir);
                    errorOut = "Encrypted .3ds ROM — decrypted .3ds or .cia required";
                    return false;
                }
            }
            if (part.index == 0) {
                extractSmdhFromNcchFile(partFile, 0, part.smdhIcon);
            }

            part.sha256 = hasher.finalize();
            part.hasHash = true;
            downloadedTotal += partReceived;
        }

        std::vector<uint8_t> optCerts;
        for (const char* path : {"sdmc:/3ds/rommulus/cert.bin", "sdmc:/gm9/support/cert.bin", "sdmc:/3ds/cert.bin"}) {
            if (StorageManager::readFileBytes(path, optCerts) && optCerts.size() == 0xA00) break;
            optCerts.clear();
        }

        CiaMetadataPackage pkg;
        if (!buildCiaMetadata(ncsd, pkg, errorOut, optCerts.empty() ? nullptr : &optCerts)) {
            StorageManager::removeDirectoryRecursive(partDir);
            return false;
        }

        Handle ciaHandle = 0;
        Result rc = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
        if (R_FAILED(rc)) {
            StorageManager::removeDirectoryRecursive(partDir);
            errorOut = "AM_StartCiaInstall failed";
            return false;
        }

        uint64_t ciaOffset = 0;
        Result lastWriteRc = 0;
        std::vector<uint8_t> ioBuf(256 * 1024);
        bool ok = streamSynthesizedCia(
            ncsd,
            pkg,
            [&](const uint8_t* data, size_t len) -> bool {
                u32 written = 0;
                Result wrc = FSFILE_Write(ciaHandle, &written, ciaOffset, data, static_cast<u32>(len), 0);
                if (R_FAILED(wrc) || written != len) {
                    lastWriteRc = wrc;
                    return false;
                }
                ciaOffset += written;
                if (progress) {
                    float frac = 0.65f + 0.35f * static_cast<float>(ciaOffset) / static_cast<float>(pkg.totalCiaSize);
                    if (!progress("Installing to 3DS HOME...", frac, formatBytesShort(static_cast<int64_t>(ciaOffset)) + " / " + formatBytesShort(static_cast<int64_t>(pkg.totalCiaSize)))) {
                        return false;
                    }
                }
                return true;
            },
            [&](const NcsdPartitionInfo& part, const CiaWriteFn& sink) -> bool {
                std::string pPath = partDir + "/part" + std::to_string(part.index) + ".ncch";
                FILE* pf = std::fopen(pPath.c_str(), "rb");
                if (!pf) return false;
                uint64_t rem = part.byteSize;
                while (rem > 0) {
                    size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, ioBuf.size()));
                    if (std::fread(ioBuf.data(), 1, chunk, pf) != chunk) {
                        std::fclose(pf);
                        return false;
                    }
                    if (!sink(ioBuf.data(), chunk)) {
                        std::fclose(pf);
                        return false;
                    }
                    rem -= chunk;
                }
                std::fclose(pf);
                return true;
            },
            errorOut
        );

        StorageManager::removeDirectoryRecursive(partDir);

        if (!ok) {
            AM_CancelCIAInstall(ciaHandle);
            if (R_FAILED(lastWriteRc)) {
                char rcBuf[48];
                std::snprintf(rcBuf, sizeof(rcBuf), " (rc=0x%08lX @ 0x%llX)",
                              static_cast<unsigned long>(lastWriteRc),
                              static_cast<unsigned long long>(ciaOffset));
                errorOut += rcBuf;
            }
            return false;
        }
        rc = AM_FinishCiaInstall(ciaHandle);
        if (R_FAILED(rc)) {
            errorOut = "AM_FinishCiaInstall failed";
            return false;
        }
        return true;
    }

    // Case 3: Archive (.zip / .7z) containing .cia or .3ds
    if (isArchiveExtension(fileName)) {
        storage.ensureDirectories();
        std::string workDir = storage.tmpDir() + "/arc_" + std::to_string(detail.id);
        StorageManager::removeDirectoryRecursive(workDir);
        StorageManager::mkdirRecursive(workDir);
        std::string arcPath = workDir + "/" + StorageManager::sanitizeFileName(fileName);

        u64 arcStartMs = osGetTime();
        auto dl = api.downloadRomFile(detail.id, fileName, arcPath, [&](int64_t d, int64_t t) {
            if (!progress) return true;
            float frac = t > 0 ? 0.4f * static_cast<float>(d) / static_cast<float>(t) : 0.0f;
            return progress(
                "Downloading archive...",
                frac,
                formatBytesShort(d) + (t > 0 ? " / " + formatBytesShort(t) : "") +
                    formatSpeedTag(d, osGetTime() - arcStartMs, api.lastTransferTag())
            );
        });
        if (!dl.ok()) {
            StorageManager::removeDirectoryRecursive(workDir);
            errorOut = dl.errorMessage.empty() ? "Archive download failed" : dl.errorMessage;
            return false;
        }

        if (progress) progress("Extracting archive...", 0.45f, fileName);
        auto extRes = extractArchive(arcPath, workDir + "/out", {".cia", ".3ds"});
        StorageManager::removeFile(arcPath);
        if (!extRes.success || extRes.primaryRomPath.empty()) {
            StorageManager::removeDirectoryRecursive(workDir);
            errorOut = extRes.errorMessage.empty() ? "No .cia or .3ds found in archive" : extRes.errorMessage;
            return false;
        }

        bool ok = false;
        if (toLowerExt(extRes.primaryRomPath) == ".cia") {
            ok = installCiaFileViaAm(extRes.primaryRomPath, progress, errorOut);
        } else if (toLowerExt(extRes.primaryRomPath) == ".3ds") {
            ok = installLocalNcsdViaAm(extRes.primaryRomPath, progress, errorOut, outInstalledTitleId);
        } else {
            errorOut = "Unsupported extracted 3DS file: " + extRes.primaryRomPath;
        }
        StorageManager::removeDirectoryRecursive(workDir);
        return ok;
    }

    errorOut = "Unsupported 3DS ROM format: " + ext;
    return false;
}

bool Platform3DS::export3dsTitleSaveToZip(
    uint64_t titleId,
    std::vector<uint8_t>& outZipBytes,
    std::string& errorOut,
    FS_MediaType mediaType,
    bool azaharCompatFormat,
    int64_t romId,
    const std::string& romTitle
) {
    u32 pathData[3] = {
        static_cast<u32>(mediaType),
        static_cast<u32>(titleId & 0xFFFFFFFFULL),
        static_cast<u32>(titleId >> 32)
    };
    FS_Path binPath = {PATH_BINARY, sizeof(pathData), pathData};

    FS_Archive archive = 0;
    Result rc = FSUSER_OpenArchive(&archive, ARCHIVE_USER_SAVEDATA, binPath);
    if (R_FAILED(rc)) {
        errorOut = "No 3DS save archive yet (launch game once first)";
        return false;
    }

    // Read the title's real FS save archive format info (when available) so Azahar/3DS fresh-install
    // restores can format an uninitialized save container with the exact parameters this title expects.
    u32 fmtTotalSize = 0x00040000;
    u32 fmtDirs = 16;
    u32 fmtFiles = 32;
    bool fmtDup = true;
    FSUSER_GetFormatInfo(&fmtTotalSize, &fmtDirs, &fmtFiles, &fmtDup, ARCHIVE_USER_SAVEDATA, binPath);

    std::vector<std::pair<std::string, std::vector<uint8_t>>> rawEntries;
    bool walked = walkSaveArchiveRecursive(archive, "/", rawEntries, errorOut);
    FSUSER_CloseArchive(archive);
    if (!walked) return false;

    if (rawEntries.empty()) {
        errorOut = "3DS save archive is empty";
        return false;
    }

    if (!azaharCompatFormat) {
        return createZipFromEntries(rawEntries, outZipBytes, errorOut);
    }

    // Opt-in Azahar/Citra `.saves.zip` virtual SD layout + `.broker-manifest.json`
    // so saves synced from a real 3DS can be picked up directly by RomM Azahar streaming containers.
    char tidPrefix[160];
    std::snprintf(
        tidPrefix, sizeof(tidPrefix),
        "sdmc/Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/title/%08lx/%08lx/data/00000001",
        static_cast<unsigned long>(titleId >> 32),
        static_cast<unsigned long>(titleId & 0xFFFFFFFFULL)
    );
    std::string dataDir(tidPrefix);

    std::vector<std::pair<std::string, std::vector<uint8_t>>> azaharEntries;
    azaharEntries.reserve(rawEntries.size() + 2);
    nlohmann::json filesJson = nlohmann::json::array();

    for (auto& kv : rawEntries) {
        std::string rel = kv.first;
        while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
        if (rel.empty()) continue;
        std::string fullZipPath = dataDir + "/" + rel;
        filesJson.push_back({{"path", fullZipPath}, {"kind", "save"}});
        azaharEntries.emplace_back(std::move(fullZipPath), std::move(kv.second));
    }

    // 16-byte ArchiveFormatInfo (`00000001.metadata`: total_size, num_dirs, num_files, duplicate_data)
    std::string metaPath = dataDir + ".metadata";
    std::vector<uint8_t> metaBytes(16, 0);
    auto writeLe32 = [&](size_t off, u32 v) {
        metaBytes[off + 0] = static_cast<uint8_t>(v & 0xFF);
        metaBytes[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        metaBytes[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        metaBytes[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    writeLe32(0, fmtTotalSize);
    writeLe32(4, fmtDirs);
    writeLe32(8, fmtFiles);
    metaBytes[12] = fmtDup ? 1 : 0;
    azaharEntries.emplace_back(metaPath, std::move(metaBytes));
    filesJson.push_back({{"path", metaPath}, {"kind", "save"}});

    // Use deterministic created_at (0) so exporting an unmodified 3DS save produces an identical ZIP MD5
    nlohmann::json manifest = {
        {"version", 1},
        {"created_at", 0.0},
        {"session", {
            {"emulator", "azahar"},
            {"core", nullptr},
            {"platform", "3ds"},
            {"rom_id", romId},
            {"rom", romTitle},
            {"state_slot", nullptr}
        }},
        {"files", std::move(filesJson)}
    };
    std::string manifestStr = manifest.dump();
    azaharEntries.emplace_back(
        ".broker-manifest.json",
        std::vector<uint8_t>(manifestStr.begin(), manifestStr.end())
    );

    return createZipFromEntries(azaharEntries, outZipBytes, errorOut);
}

bool Platform3DS::import3dsTitleSaveFromZip(
    uint64_t titleId,
    const uint8_t* zipData,
    size_t zipLen,
    std::string& errorOut,
    FS_MediaType mediaType
) {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
    if (!readZipEntriesFromMemory(zipData, zipLen, entries, errorOut)) {
        return false;
    }
    if (entries.empty()) {
        errorOut = "Cloud save archive contained no files";
        return false;
    }

    // Capture Azahar/3DS `00000001.metadata` (ArchiveFormatInfo: total_size, num_dirs, num_files, dup)
    // if present in the ZIP so we can format an uninitialized save archive on freshly installed titles.
    bool hasFormatMeta = false;
    u32 metaDirs = 16;
    u32 metaFiles = 32;
    bool metaDup = true;
    auto readLe32 = [](const uint8_t* p) -> u32 {
        return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
               (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
    };
    for (const auto& kv : entries) {
        if (kv.first.size() >= 17 &&
            kv.first.compare(kv.first.size() - 17, 17, "00000001.metadata") == 0 &&
            kv.second.size() >= 13) {
            u32 d = readLe32(kv.second.data() + 4);
            u32 f = readLe32(kv.second.data() + 8);
            if (d > 0 && d < 4096 && f > 0 && f < 4096) {
                metaDirs = d;
                metaFiles = f;
                metaDup = (kv.second[12] != 0);
                hasFormatMeta = true;
                break;
            }
        }
    }

    // If this ZIP is an Azahar/Citra `.saves.zip` archive (contains `.../data/00000001/<file>`),
    // extract only the game's actual user save files and strip the emulator directory prefix!
    const std::string kAzaharMarker = "/data/00000001/";
    bool hasAzaharPrefix = false;
    for (const auto& kv : entries) {
        if (kv.first.find(kAzaharMarker) != std::string::npos) {
            hasAzaharPrefix = true;
            break;
        }
    }
    if (hasAzaharPrefix) {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> filtered;
        for (auto& kv : entries) {
            size_t pos = kv.first.find(kAzaharMarker);
            if (pos != std::string::npos) {
                std::string rel = kv.first.substr(pos + kAzaharMarker.size());
                if (!rel.empty() && rel.back() != '/') {
                    filtered.emplace_back(std::move(rel), std::move(kv.second));
                }
            }
        }
        if (!filtered.empty()) {
            entries = std::move(filtered);
        }
    } else {
        // Filter out non-save broker/emulator metadata if present
        entries.erase(
            std::remove_if(entries.begin(), entries.end(), [](const auto& kv) {
                return kv.first == ".broker-manifest.json" ||
                       (kv.first.size() >= 17 && kv.first.compare(kv.first.size() - 17, 17, "00000001.metadata") == 0);
            }),
            entries.end()
        );
    }
    if (entries.empty()) {
        errorOut = "Cloud save archive contained no compatible 3DS save files";
        return false;
    }

    u32 pathData[3] = {
        static_cast<u32>(mediaType),
        static_cast<u32>(titleId & 0xFFFFFFFFULL),
        static_cast<u32>(titleId >> 32)
    };
    FS_Path binPath = {PATH_BINARY, sizeof(pathData), pathData};

    FS_Archive archive = 0;
    Result rc = FSUSER_OpenArchive(&archive, ARCHIVE_USER_SAVEDATA, binPath);
    if (R_FAILED(rc)) {
        // Freshly installed 3DS titles have an unformatted 00000001.sav container until first boot.
        // Format it via FSUSER_FormatSaveData (3dbrew: block_size=0x200 or 0x1000) so cloud saves
        // restore seamlessly on the very first launch!
        auto calcSaveBuckets = [](u32 count) -> u32 {
            if (count < 3) return 3;
            if (count < 19) return count | 1;
            u32 n = count;
            while (n % 2 == 0 || n % 3 == 0 || n % 5 == 0 || n % 7 == 0 ||
                   n % 11 == 0 || n % 13 == 0 || n % 17 == 0) {
                ++n;
            }
            return n;
        };

        // Count unique subdirectories needed by the incoming save files
        std::vector<std::string> uniqDirs;
        for (const auto& kv : entries) {
            std::string p = kv.first;
            size_t slash = p.find('/');
            while (slash != std::string::npos) {
                std::string d = p.substr(0, slash);
                if (!d.empty() && std::find(uniqDirs.begin(), uniqDirs.end(), d) == uniqDirs.end()) {
                    uniqDirs.push_back(d);
                }
                slash = p.find('/', slash + 1);
            }
        }
        u32 neededDirs = static_cast<u32>(uniqDirs.size()) + 1;
        u32 neededFiles = static_cast<u32>(entries.size()) + 1;
        u32 dirs = hasFormatMeta ? std::max(metaDirs, neededDirs) : std::max<u32>(16, neededDirs + 4);
        u32 files = hasFormatMeta ? std::max(metaFiles, neededFiles) : std::max<u32>(32, neededFiles + 8);
        bool dup = hasFormatMeta ? metaDup : true;

        Result fmtRc = FSUSER_FormatSaveData(
            ARCHIVE_USER_SAVEDATA, binPath, 0x200, dirs, files,
            calcSaveBuckets(dirs), calcSaveBuckets(files), dup
        );
        if (R_FAILED(fmtRc)) {
            fmtRc = FSUSER_FormatSaveData(
                ARCHIVE_USER_SAVEDATA, binPath, 0x1000, dirs, files,
                calcSaveBuckets(dirs), calcSaveBuckets(files), dup
            );
        }
        if (R_SUCCEEDED(fmtRc)) {
            rc = FSUSER_OpenArchive(&archive, ARCHIVE_USER_SAVEDATA, binPath);
        }
        if (R_FAILED(rc)) {
            errorOut = "Cannot open 3DS save archive (launch game once to initialize save)";
            return false;
        }
    }

    clearSaveArchiveDirectory(archive, "/");

    for (const auto& kv : entries) {
        std::string fullPath = (!kv.first.empty() && kv.first.front() == '/') ? kv.first : ("/" + kv.first);
        ensureArchiveParentDirs(archive, fullPath);

        Handle fileHandle = 0;
        rc = FSUSER_OpenFile(
            &fileHandle,
            archive,
            fsMakePath(PATH_ASCII, fullPath.c_str()),
            FS_OPEN_WRITE | FS_OPEN_CREATE,
            0
        );
        if (R_FAILED(rc)) {
            FSUSER_CloseArchive(archive);
            errorOut = "Failed creating save entry: " + fullPath;
            return false;
        }
        u32 written = 0;
        if (!kv.second.empty()) {
            rc = FSFILE_Write(fileHandle, &written, 0, kv.second.data(), static_cast<u32>(kv.second.size()), FS_WRITE_FLUSH);
        }
        FSFILE_Close(fileHandle);
        if (R_FAILED(rc)) {
            FSUSER_CloseArchive(archive);
            errorOut = "Failed writing save entry: " + fullPath;
            return false;
        }
    }

    // Commit save data journal so Horizon OS validates the updated save!
    rc = FSUSER_ControlArchive(archive, ARCHIVE_ACTION_COMMIT_SAVE_DATA, nullptr, 0, nullptr, 0);
    FSUSER_CloseArchive(archive);
    if (R_FAILED(rc)) {
        errorOut = "Failed committing 3DS save archive";
        return false;
    }

    // Delete anti-save-restore secure value (Pokemon, Animal Crossing, Smash) so restored save loads cleanly.
    // libctru FS:ControlSecureSave(SECURESAVE_ACTION_DELETE) expects an 8-byte u64:
    //   ((u64)SECUREVALUE_SLOT_SD << 32) | ((TitleUniqueId << 8) | TitleVariation)
    u64 secureIn = (static_cast<u64>(SECUREVALUE_SLOT_SD) << 32) | (titleId & 0x0FFFFFFFULL);
    u8 outVal = 0;
    FSUSER_ControlSecureSave(SECURESAVE_ACTION_DELETE, &secureIn, sizeof(secureIn), &outVal, sizeof(outVal));
    return true;
}

SaveSyncOutcome Platform3DS::sync3dsTitleSave(
    SaveSyncCoordinator& sync,
    StorageManager& storage,
    const std::string& deviceId,
    const RomDetail& detail,
    uint64_t titleId,
    const std::string& slot,
    FS_MediaType mediaType,
    bool azaharCompatFormat
) {
    SaveSyncOutcome outcome;
    std::string stageZipPath = storage.savePath(detail.id, slot) + ".zip";

    // Export current 3DS NAND/SD/Card save archive (honest 3ds-native by default, or opt-in Azahar .saves.zip).
    // If the 3DS title has no save yet (fresh install), clear any stale staging ZIP so SaveSync negotiates
    // with hasLocal=false and pulls the server's cloud save cleanly!
    std::vector<uint8_t> exportedZip;
    std::string exportErr;
    if (export3dsTitleSaveToZip(titleId, exportedZip, exportErr, mediaType, azaharCompatFormat, detail.id, detail.title) && !exportedZip.empty()) {
        StorageManager::writeFileAtomic(stageZipPath, exportedZip.data(), exportedZip.size());
    } else {
        StorageManager::removeFile(stageZipPath);
    }

    // Look up the real FAT32 mtime of this SD title's 00000001.sav so the conflict modal and
    // negotiate payload reflect when the game actually saved instead of when we exported the ZIP!
    std::string realSaveMtimeIso;
    if (mediaType == MEDIATYPE_SD) {
        char tidSuffix[64];
        std::snprintf(
            tidSuffix, sizeof(tidSuffix), "/title/%08lx/%08lx/data/00000001.sav",
            static_cast<unsigned long>(titleId >> 32),
            static_cast<unsigned long>(titleId & 0xFFFFFFFFULL)
        );
        if (DIR* root = opendir("sdmc:/Nintendo 3DS")) {
            while (struct dirent* id0 = readdir(root)) {
                if (id0->d_name[0] == '.' || std::strlen(id0->d_name) != 32) continue;
                std::string p0 = std::string("sdmc:/Nintendo 3DS/") + id0->d_name;
                if (DIR* sub = opendir(p0.c_str())) {
                    while (struct dirent* id1 = readdir(sub)) {
                        if (id1->d_name[0] == '.' || std::strlen(id1->d_name) != 32) continue;
                        std::string savPath = p0 + "/" + id1->d_name + tidSuffix;
                        std::string mt = StorageManager::fileMtimeIso8601Utc(savPath);
                        if (!mt.empty()) {
                            realSaveMtimeIso = std::move(mt);
                            break;
                        }
                    }
                    closedir(sub);
                }
                if (!realSaveMtimeIso.empty()) break;
            }
            closedir(root);
        }
    }

    // Never let syncSaveFile() fall back to stageZipPath's freshly-exported mtime ("now")
    // when realSaveMtimeIso is unavailable (e.g. physical MEDIATYPE_GAME_CARD).
    if (realSaveMtimeIso.empty()) {
        realSaveMtimeIso = "1970-01-01T00:00:00Z";
    }

    std::string emuTag = azaharCompatFormat ? "azahar" : "3ds-native";
    std::string effectiveSlot = azaharCompatFormat ? std::string(kUnslottedSaveSlot) : slot;
    std::string azaharBase = detail.fsName.empty() ? detail.title : detail.fsName;
    size_t dotPos = azaharBase.find_last_of('.');
    if (dotPos != std::string::npos && dotPos > 0) azaharBase = azaharBase.substr(0, dotPos);
    std::string uploadName = azaharCompatFormat
        ? (StorageManager::sanitizeFileName(azaharBase) + ".saves.zip")
        : (uint64ToHex16(titleId) + "_save.zip");

    // Defer SaveReplicaRecord commit + confirmSaveDownloaded until import3dsTitleSaveFromZip succeeds,
    // and store the canonical re-exported local ZIP MD5 so subsequent syncs don't see spurious hash drift!
    PostDownloadApplyFn applyImport = [&](const std::string& zipPath, std::string& canonicalLocalMd5Out, std::string& errOut) -> bool {
        std::vector<uint8_t> zipBytes;
        if (!StorageManager::readFileBytes(zipPath, zipBytes) || zipBytes.empty()) {
            errOut = "Downloaded cloud save archive is empty";
            StorageManager::removeFile(zipPath);
            return false;
        }
        std::string impErr;
        if (!import3dsTitleSaveFromZip(titleId, zipBytes.data(), zipBytes.size(), impErr, mediaType)) {
            StorageManager::removeFile(zipPath);
            errOut = "Downloaded cloud save, but import failed: " + impErr;
            return false;
        }
        std::vector<uint8_t> reExport;
        std::string reErr;
        if (export3dsTitleSaveToZip(titleId, reExport, reErr, mediaType, azaharCompatFormat, detail.id, detail.title) && !reExport.empty()) {
            canonicalLocalMd5Out = Md5Hasher::hashHex(reExport.data(), reExport.size());
        }
        return true;
    };

    outcome = sync.syncSaveFile(
        deviceId, detail.id, detail.title, effectiveSlot, emuTag,
        stageZipPath, uploadName, realSaveMtimeIso, applyImport
    );
    if (outcome.status == SaveSyncOutcomeStatus::DownloadedFromServer) {
        outcome.message = "Cloud save restored to 3DS title!";
    }
    return outcome;
}

bool Platform3DS::isTwilightMenuInstalled() {
    static bool sChecked = false;
    static bool sInstalled = false;
    if (sChecked) return sInstalled;
    if (!gAmInitialized) return false;
    sChecked = true;
    u32 count = 0;
    if (R_FAILED(AM_GetTitleCount(MEDIATYPE_NAND, &count)) || count == 0) return false;
    std::vector<uint64_t> titles(count);
    u32 read = 0;
    if (R_FAILED(AM_GetTitleList(&read, MEDIATYPE_NAND, count, titles.data()))) return false;
    titles.resize(read);
    sInstalled = (std::find(titles.begin(), titles.end(), kTwilightMenuTitleId) != titles.end());
    return sInstalled;
}

bool Platform3DS::installNdsGameFromRomm(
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
        errorOut = "DS ROM has no filename";
        return false;
    }

    StorageManager::mkdirRecursive(settings.ndsRomsDir);
    StorageManager::mkdirRecursive(settings.ndsSavesDir);

    std::string ext = toLowerExt(fileName);
    if (ext == ".nds" || ext == ".dsi") {
        std::string destPath = settings.ndsRomsDir + "/" + StorageManager::sanitizeFileName(fileName);
        auto dl = api.downloadRomFile(detail.id, fileName, destPath, [&](int64_t d, int64_t t) {
            if (!progress) return true;
            int64_t denom = t > 0 ? t : detail.fileSizeBytes;
            float p = denom > 0 ? static_cast<float>(d) / static_cast<float>(denom) : 0.0f;
            return progress("Installing DS ROM...", p, formatBytesShort(d) + (denom > 0 ? " / " + formatBytesShort(denom) : ""));
        });
        if (!dl.ok()) {
            errorOut = dl.errorMessage.empty() ? "DS ROM download failed" : dl.errorMessage;
            return false;
        }
        outInstalledPath = destPath;
        return true;
    }

    if (isArchiveExtension(fileName)) {
        storage.ensureDirectories();
        std::string tmpDir = storage.tmpDir() + "/nds_" + std::to_string(detail.id);
        StorageManager::removeDirectoryRecursive(tmpDir);
        StorageManager::mkdirRecursive(tmpDir);
        std::string arcPath = tmpDir + "/" + StorageManager::sanitizeFileName(fileName);

        auto dl = api.downloadRomFile(detail.id, fileName, arcPath, [&](int64_t d, int64_t t) {
            if (!progress) return true;
            int64_t denom = t > 0 ? t : detail.fileSizeBytes;
            float p = denom > 0 ? 0.65f * static_cast<float>(d) / static_cast<float>(denom) : 0.0f;
            return progress("Downloading DS ROM...", p, formatBytesShort(d));
        });
        if (!dl.ok()) {
            StorageManager::removeDirectoryRecursive(tmpDir);
            errorOut = dl.errorMessage.empty() ? "DS ROM download failed" : dl.errorMessage;
            return false;
        }

        if (progress) progress("Extracting .nds to TWiLight...", 0.65f, fileName);
        int64_t estTotal = std::max<int64_t>(detail.fileSizeBytes * 2, 1024 * 1024);
        auto extRes = extractArchive(arcPath, tmpDir + "/out", {".nds", ".dsi"}, [&](int /*files*/, int64_t written) -> bool {
            if (!progress) return true;
            float frac = 0.65f + 0.30f * std::min(1.0f, static_cast<float>(written) / static_cast<float>(estTotal));
            return progress("Extracting .nds to TWiLight...", frac, formatBytesShort(written) + " extracted (B: cancel)");
        });
        StorageManager::removeFile(arcPath);
        if (!extRes.success || extRes.primaryRomPath.empty()) {
            StorageManager::removeDirectoryRecursive(tmpDir);
            errorOut = extRes.errorMessage.empty() ? "No .nds file found inside archive" : extRes.errorMessage;
            return false;
        }

        size_t slash = extRes.primaryRomPath.rfind('/');
        std::string ndsBase = (slash == std::string::npos) ? extRes.primaryRomPath : extRes.primaryRomPath.substr(slash + 1);
        std::string finalPath = settings.ndsRomsDir + "/" + StorageManager::sanitizeFileName(ndsBase);

        std::remove(finalPath.c_str());
        if (std::rename(extRes.primaryRomPath.c_str(), finalPath.c_str()) != 0) {
            // Stream-copy fallback with 256 KB buffer (never loads a 128-512 MB NDS ROM into 3DS RAM!)
            FILE* src = std::fopen(extRes.primaryRomPath.c_str(), "rb");
            FILE* dst = src ? std::fopen(finalPath.c_str(), "wb") : nullptr;
            bool copied = false;
            if (src && dst) {
                std::vector<uint8_t> copyBuf(262144);
                copied = true;
                size_t n = 0;
                while ((n = std::fread(copyBuf.data(), 1, copyBuf.size(), src)) > 0) {
                    if (std::fwrite(copyBuf.data(), 1, n, dst) != n) {
                        copied = false;
                        break;
                    }
                }
            }
            if (src) std::fclose(src);
            if (dst) std::fclose(dst);
            if (!copied) {
                std::remove(finalPath.c_str());
                StorageManager::removeDirectoryRecursive(tmpDir);
                errorOut = "Failed moving .nds into " + settings.ndsRomsDir;
                return false;
            }
        }
        StorageManager::removeDirectoryRecursive(tmpDir);
        outInstalledPath = finalPath;
        return true;
    }

    errorOut = "Unsupported DS file format: " + ext;
    return false;
}

std::string Platform3DS::ndsSavePathForRom(const AppSettings& settings, const std::string& ndsRomPath) {
    std::string stem = stripExtension(ndsRomPath);
    size_t slash = ndsRomPath.rfind('/');
    std::string romDir = (slash == std::string::npos) ? settings.ndsRomsDir : ndsRomPath.substr(0, slash);
    std::string romDirSaves = romDir + "/saves";

    auto findCaseInsensitiveSav = [&](const std::string& dir) -> std::string {
        std::string exact = dir + "/" + stem + ".sav";
        if (StorageManager::fileExists(exact)) return exact;
        std::string wantLow = stem + ".sav";
        for (char& c : wantLow) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        DIR* d = opendir(dir.c_str());
        if (!d) return {};
        std::string found;
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string name(ent->d_name);
            std::string low = name;
            for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (low == wantLow) {
                found = dir + "/" + name;
                break;
            }
        }
        closedir(d);
        return found;
    };

    // 1. TWiLight Menu++ standard per-folder saves/ directory (<romFolder>/saves/<stem>.sav)
    if (std::string p = findCaseInsensitiveSav(romDirSaves); !p.empty()) return p;
    // 2. Adjacent to the .nds ROM (<romFolder>/<stem>.sav)
    if (std::string p = findCaseInsensitiveSav(romDir); !p.empty()) return p;
    // 3. Global configured ndsSavesDir (sdmc:/roms/nds/saves/<stem>.sav)
    if (romDirSaves != settings.ndsSavesDir) {
        if (std::string p = findCaseInsensitiveSav(settings.ndsSavesDir); !p.empty()) return p;
    }

    // Default creation path matches launchNdsViaTwilightMenu (<romFolder>/saves/<stem>.sav)
    StorageManager::mkdirRecursive(romDirSaves);
    return romDirSaves + "/" + stem + ".sav";
}

bool Platform3DS::launchNdsViaTwilightMenu(const std::string& ndsRomPath, std::string& errorOut, const std::string& resolvedSavPath) {
    // Convert sdmc:/roms/nds/foo.nds -> sd:/roms/nds/foo.nds (nds-bootstrap / TWiLight Menu++ convention)
    auto toTwlSdPath = [](const std::string& p) {
        if (p.rfind("sdmc:/", 0) == 0) return "sd:/" + p.substr(6);
        return p;
    };

    std::string twlRomPath = toTwlSdPath(ndsRomPath);
    size_t lastSlash = twlRomPath.rfind('/');
    std::string twlRomFolder = (lastSlash == std::string::npos) ? "sd:/roms/nds" : twlRomPath.substr(0, lastSlash);
    std::string stem = stripExtension(ndsRomPath);
    std::string twlSavPath = resolvedSavPath.empty()
        ? (twlRomFolder + "/saves/" + stem + ".sav")
        : toTwlSdPath(resolvedSavPath);

    // Parse line-by-line within [SECTION] only and match exact key names at column 0
    // (never corrupting unrelated suffix-matching keys like DONOR_SDK2_NDS_PATH, GBA_SAV_PATH, or GBA_ROM_PATH!)
    auto setIniKeys = [](const std::string& path, const std::string& sectionHeader,
                         const std::vector<std::pair<std::string, std::string>>& kvs) {
        std::string text;
        StorageManager::readFileText(path, text);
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
            for (int i = secStart + 1; i < secEnd; ++i) {
                size_t eq = lines[i].find('=');
                if (eq == std::string::npos) continue;
                if (trimWs(lines[i].substr(0, eq)) == kv.first) {
                    lines[i] = kv.first + " = " + kv.second;
                    updated = true;
                    break;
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
        StorageManager::writeFileAtomic(path, out);
    };

    if (!isTwilightMenuInstalled()) {
        errorOut = "Install TWiLight Menu++ (via Universal-Updater) for direct nds-bootstrap DS launch";
        return false;
    }

    // Pre-allocate a zero-filled .sav for retail .nds ROMs if missing or 0 bytes (skip .dsi DSiWare!):
    // nds-bootstrap NEVER creates new .sav files when direct-booted via softResetParams.bin.
    std::string lowRom = ndsRomPath;
    for (char& c : lowRom) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const bool isDsiWare = (lowRom.size() >= 4 && lowRom.compare(lowRom.size() - 4, 4, ".dsi") == 0);

    std::string sdmcSavPath = resolvedSavPath;
    if (sdmcSavPath.empty()) {
        size_t s = ndsRomPath.rfind('/');
        std::string romDir = (s == std::string::npos) ? "sdmc:/roms/nds" : ndsRomPath.substr(0, s);
        sdmcSavPath = romDir + "/saves/" + stem + ".sav";
    }
    bool createdFreshSav = false;
    if (!isDsiWare && StorageManager::fileSize(sdmcSavPath) <= 0) {
        // Detect known >512 KB NDS save chips from the 4-byte ROM header game code at 0x0C
        uint32_t targetSavBytes = 512u * 1024u;
        if (FILE* rf = std::fopen(ndsRomPath.c_str(), "rb")) {
            char hdr[16] = {0};
            if (std::fread(hdr, 1, sizeof(hdr), rf) == sizeof(hdr)) {
                std::string g3(hdr + 12, 3);
                if (g3 == "UOR") {
                    targetSavBytes = 32u * 1024u * 1024u; // WarioWare: D.I.Y. (32 MB NAND save)
                } else if (g3 == "UXB" || g3 == "AXB") {
                    targetSavBytes = 8u * 1024u * 1024u;  // Jam with the Band / Band Brothers DX (8 MB)
                } else if (g3 == "VAA" || g3 == "BAQ" || g3 == "IMW" || g3 == "YFT") {
                    targetSavBytes = 1024u * 1024u;       // Art Academy / Walk with Me! / Face Training (1 MB)
                }
            }
            std::fclose(rf);
        }

        size_t savSlash = sdmcSavPath.rfind('/');
        if (savSlash != std::string::npos) {
            StorageManager::mkdirRecursive(sdmcSavPath.substr(0, savSlash));
        }
        if (FILE* sf = std::fopen(sdmcSavPath.c_str(), "wb")) {
            static const uint8_t kZeroBlock[16384] = {0};
            uint32_t rem = targetSavBytes;
            bool ok = true;
            while (rem > 0) {
                uint32_t chunk = std::min<uint32_t>(rem, sizeof(kZeroBlock));
                if (std::fwrite(kZeroBlock, 1, chunk, sf) != chunk) {
                    ok = false;
                    break;
                }
                rem -= chunk;
            }
            if (ok && std::fflush(sf) != 0) ok = false;
            if (std::fclose(sf) != 0) ok = false;
            if (ok) {
                createdFreshSav = true;
            } else {
                StorageManager::removeFile(sdmcSavPath);
            }
        }
        if (!createdFreshSav) {
            errorOut = "Failed to allocate DS save file (SD card full or read-only)";
            return false;
        }
    }

    // 1. Configure nds-bootstrap.ini directly with the game & synced .sav path
    //    CONSOLE_MODEL: 0=DSi, 1=DSi Dev, 2=Old 3DS/2DS, 3=New 3DS/2DS XL
    StorageManager::mkdirRecursive("sdmc:/_nds");
    setIniKeys("sdmc:/_nds/nds-bootstrap.ini", "[NDS-BOOTSTRAP]", {
        {"NDS_PATH", twlRomPath},
        {"SAV_PATH", isDsiWare ? "" : twlSavPath},
        {"BOOST_CPU", gIsNew3ds ? "1" : "0"},
        {"BOOST_VRAM", "1"},
        {"CONSOLE_MODEL", gIsNew3ds ? "3" : "2"}
    });

    // 2. Configure TWiLight Menu++ for ONE-SHOT direct-boot using nds-bootstrap's softResetParams.bin
    //    (keeps AUTORUNGAME = 0 so launching TWiLight Menu++ from the 3DS HOME Menu always opens its
    //    normal menu, while nds-bootstrap automatically clears softResetParams.bin back to 0xFFFFFFFF!)
    StorageManager::mkdirRecursive("sdmc:/_nds/TWiLightMenu");
    setIniKeys("sdmc:/_nds/TWiLightMenu/settings.ini", "[SRLOADER]", {
        {"ROM_FOLDER", twlRomFolder},
        {"ROM_PATH", twlRomPath},
        {"PREVIOUS_USED_DEVICE", "0"},
        {"LAUNCH_TYPE", "1"},
        {"AUTORUNGAME", "0"}
    });

    StorageManager::mkdirRecursive("sdmc:/_nds/nds-bootstrap");
    uint8_t oneShotParams[16] = {0}; // first u32 = 0x00000000 (!= 0xFFFFFFFF) triggers one-shot lastRunROM()
    StorageManager::writeFileAtomic("sdmc:/_nds/nds-bootstrap/softResetParams.bin", oneShotParams, sizeof(oneShotParams));

    if (!launch3dsTitle(kTwilightMenuTitleId, MEDIATYPE_NAND)) {
        if (createdFreshSav) StorageManager::removeFile(sdmcSavPath);
        errorOut = "Failed jumping to nds-bootstrap / TWiLight Menu++";
        return false;
    }
    return true;
}

SaveSyncOutcome Platform3DS::syncNdsGameSave(
    SaveSyncCoordinator& sync,
    const AppSettings& settings,
    const std::string& deviceId,
    const RomDetail& detail,
    const std::string& ndsRomPath,
    const std::string& slot
) {
    StorageManager::mkdirRecursive(settings.ndsSavesDir);
    std::string savPath = ndsSavePathForRom(settings, ndsRomPath);
    // Treat an untouched all-zero pre-allocated .sav placeholder as empty so we never upload
    // blank zeros to RomM or trigger fake conflicts against a real cloud save!
    int64_t expectedSize = StorageManager::fileSize(savPath);
    if (expectedSize > 0) {
        if (FILE* f = std::fopen(savPath.c_str(), "rb")) {
            uint8_t buf[16384];
            bool allZero = true;
            int64_t totalRead = 0;
            size_t nr = 0;
            while ((nr = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                totalRead += static_cast<int64_t>(nr);
                for (size_t i = 0; i < nr; ++i) {
                    if (buf[i] != 0) { allZero = false; break; }
                }
                if (!allZero) break;
            }
            bool readOk = (std::ferror(f) == 0 && totalRead == expectedSize);
            std::fclose(f);
            if (allZero && readOk) {
                StorageManager::removeFile(savPath);
            }
        }
    }
    std::string uploadName = stripExtension(ndsRomPath) + ".sav";
    return sync.syncSaveFile(deviceId, detail.id, detail.title, slot, "nds-bootstrap", savPath, uploadName);
}

} // namespace romm3ds
