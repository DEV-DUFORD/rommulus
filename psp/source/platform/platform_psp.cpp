#include "platform_psp.hpp"
#include "psp_launcher.hpp"
#include "rommpsp/archive_extract.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/psp_formats.hpp"
#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/romm_url.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <new>
#include <sys/stat.h>

#ifndef INLINE
#define INLINE inline
#endif
extern "C" {
#include <libchdr/chd.h>
}

#ifdef __PSP__
#include <malloc.h>
#include <pspctrl.h>
#include <pspiofilemgr_devctl.h>
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_apctl.h>
#include <pspnet_inet.h>
#include <pspnet_resolver.h>
#include <psppower.h>
#include <psprtc.h>
#include <psputility.h>
#include <psputility_netmodules.h>
#include <psputility_netparam.h>
#include <pspwlan.h>
#endif

namespace rommpsp {

namespace {

std::atomic<bool> gRunning{true};
bool gNetModulesLoaded = false;
bool gNetInitialized = false;
std::string gNetInitError;
bool gWifiConnected = false;
int gLastWifiProfile = 0;
bool gIsSlim64Mb = false;
std::string gIpAddress;

#ifdef __PSP__
int exitCallback(int /*arg1*/, int /*arg2*/, void* /*common*/) {
    gRunning.store(false);
    return 0;
}

int callbackThread(SceSize /*args*/, void* /*argp*/) {
    int cbid = sceKernelCreateCallback("RomMulusExitCB", exitCallback, nullptr);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}
#endif

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string getExtLower(const std::string& path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    return toLowerAscii(path.substr(dot));
}

std::string fileBaseName(const std::string& path) {
    size_t slash = path.rfind('/');
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

std::string fileStemName(const std::string& path) {
    std::string base = fileBaseName(path);
    size_t dot = base.rfind('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string parentDir(const std::string& path) {
    size_t slash = path.rfind('/');
    return (slash == std::string::npos) ? "" : path.substr(0, slash);
}

} // namespace

bool PlatformPSP::initHardware(int argc, char* argv[], std::string& outSelfPath, std::string& outStorageRoot) {
    gRunning.store(true);

    outSelfPath = "ms0:/PSP/GAME/RomMulus/EBOOT.PBP";
    outStorageRoot = "ms0:";
    if (argc > 0 && argv && argv[0] && argv[0][0] != '\0') {
        outSelfPath = argv[0];
        if (outSelfPath.size() >= 4 && outSelfPath[3] == ':') {
            outStorageRoot = outSelfPath.substr(0, 4);
        }
    }

#ifdef __PSP__
    // Full 333 MHz Allegrex CPU + 166 MHz bus for fast TLS, extraction, and 60 FPS GU
    scePowerSetClockFrequency(333, 333, 166);

    // Register HOME -> Quit Game callback thread
    int thid = sceKernelCreateThread("RomMulusCBThread", callbackThread, 0x11, 0xFA0, 0, nullptr);
    if (thid >= 0) sceKernelStartThread(thid, 0, nullptr);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    // Detect 32 MB (PSP-1000) vs 64 MB (PSP-2000/3000/Go)
    gIsSlim64Mb = (sceKernelTotalFreeMemSize() > 26u * 1024u * 1024u);

    gNetInitError.clear();
    auto netOk = [](const char* step, int rc) {
        if (rc >= 0) return true;
        char message[72];
        std::snprintf(message, sizeof(message), "%s failed (0x%08x)", step, static_cast<unsigned>(rc));
        gNetInitError = message;
        return false;
    };
    constexpr int alreadyLoaded = static_cast<int>(0x80110802);
    int rcCommon = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    int rcInet = sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    gNetModulesLoaded = (rcCommon == alreadyLoaded || netOk("Net COMMON", rcCommon)) &&
                        (rcInet == alreadyLoaded || netOk("Net INET", rcInet));

    // The PSP-1000 can fail network startup with a 256 KiB pool, even on cold boot.
    gNetInitialized = gNetModulesLoaded &&
                      netOk("sceNetInit", sceNetInit(128 * 1024, 0x20, 0x1000, 0x20, 0x1000)) &&
                      netOk("sceNetInetInit", sceNetInetInit()) &&
                      netOk("sceNetResolverInit", sceNetResolverInit()) &&
                      netOk("sceNetApctlInit", sceNetApctlInit(0x8000, 48));
#endif
    return true;
}

void PlatformPSP::shutdownHardware() {
    disconnectWifi();
#ifdef __PSP__
    if (gNetInitialized) {
        sceNetApctlTerm();
        sceNetResolverTerm();
        sceNetInetTerm();
        sceNetTerm();
        gNetInitialized = false;
    }
    if (gNetModulesLoaded) {
        sceUtilityUnloadNetModule(PSP_NET_MODULE_INET);
        sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
        gNetModulesLoaded = false;
    }
#endif
}

bool PlatformPSP::isRunning() {
    return gRunning.load();
}

void PlatformPSP::keepAwake() {
#ifdef __PSP__
    scePowerTick(PSP_POWER_TICK_ALL);
#endif
}

bool PlatformPSP::connectWifi(const std::function<bool(const std::string& status)>& onStatus) {
#ifdef __PSP__
    if (!gNetInitialized) {
        if (onStatus) onStatus(gNetInitError.empty() ? "Network modules failed to initialize" : gNetInitError);
        return false;
    }

    // Already connected?
    int state = 0;
    if (sceNetApctlGetState(&state) == 0 && state == PSP_NET_APCTL_STATE_GOT_IP) {
        union SceNetApctlInfo info;
        if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0) {
            gIpAddress = info.ip;
        }
        gWifiConnected = true;
        return true;
    }

    if (sceWlanGetSwitchState() == 0) {
        if (onStatus) onStatus("WLAN switch is OFF — flip switch UP");
        gWifiConnected = false;
        return false;
    }

    gWifiConnected = false;
    gIpAddress.clear();
    if (state != PSP_NET_APCTL_STATE_DISCONNECTED) sceNetApctlDisconnect();

    // Try the last working profile first. Bound the whole operation, not
    // just each of the possible 20 attempts.
    const SceInt64 deadline = sceKernelGetSystemTimeWide() + 45000000;
    auto wait = [&](int ms) {
        for (int elapsed = 0; elapsed < ms; elapsed += 50) {
            keepAwake();
            SceCtrlData pad{};
            sceCtrlPeekBufferPositive(&pad, 1);
            if (!gRunning.load() || (pad.Buttons & PSP_CTRL_CIRCLE) ||
                sceKernelGetSystemTimeWide() >= deadline || !sceWlanGetSwitchState()) {
                sceNetApctlDisconnect();
                if (onStatus) onStatus((pad.Buttons & PSP_CTRL_CIRCLE) ? "Cancelled" : "Wi-Fi connection failed");
                return false;
            }
            sceKernelDelayThread(50000);
        }
        return true;
    };
    for (int index = 0; index <= 10; ++index) {
        if (index == gLastWifiProfile) continue;
        const int profile = index == 0 ? gLastWifiProfile : index;
        if (sceUtilityCheckNetParam(profile) != 0) continue;

        netData nameData{};
        std::string profName = "Profile " + std::to_string(profile);
        if (sceUtilityGetNetParam(profile, PSP_NETPARAM_NAME, &nameData) == 0 && nameData.asString[0] != '\0') {
            profName = nameData.asString;
        }

        for (int attempt = 1; attempt <= 2; ++attempt) {
            std::string label = (attempt == 1)
                ? ("Connecting Wi-Fi: " + profName + "...")
                : ("Retrying Wi-Fi: " + profName + "...");
            if (onStatus && !onStatus(label)) {
                return false;
            }

            if (sceNetApctlConnect(profile) < 0) {
                if (!wait(400)) return false;
                continue;
            }

            int lastState = -1;
            for (int tick = 0; tick < 360; ++tick) {
                if (sceNetApctlGetState(&state) < 0) break;
                if (state != lastState) {
                    lastState = state;
                    std::string stText = "Wi-Fi (" + profName + "): ";
                    if (state == PSP_NET_APCTL_STATE_JOINING) stText += "Joining...";
                    else if (state == PSP_NET_APCTL_STATE_GETTING_IP) stText += "DHCP...";
                    else if (state == PSP_NET_APCTL_STATE_GOT_IP) stText += "Connected!";
                    else stText += "Scanning...";
                    if (onStatus && !onStatus(stText)) {
                        sceNetApctlDisconnect();
                        return false;
                    }
                }
                if (state == PSP_NET_APCTL_STATE_GOT_IP) {
                    union SceNetApctlInfo info;
                    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0) {
                        gIpAddress = info.ip;
                    }
                    // Give PSP gateway ARP & DNS resolver 250ms to settle before first TLS socket
                    if (!wait(250)) return false;
                    if (!isWifiConnected()) break;
                    gLastWifiProfile = profile;
                    gWifiConnected = true;
                    return true;
                }
                if (tick > 45 && state == PSP_NET_APCTL_STATE_DISCONNECTED) {
                    break;
                }
                if (!wait(50)) return false;
            }
            sceNetApctlDisconnect();
            if (!wait(500)) return false;
        }
    }

    if (onStatus) onStatus("No working Wi-Fi profile found (configure in XMB Network Settings)");
    gWifiConnected = false;
    return false;
#else
    (void)onStatus;
    gWifiConnected = true;
    gIpAddress = "127.0.0.1";
    return true;
#endif
}

bool PlatformPSP::isWifiConnected() {
#ifdef __PSP__
    if (!gNetInitialized) return false;
    int state = 0;
    if (sceNetApctlGetState(&state) == 0 && state == PSP_NET_APCTL_STATE_GOT_IP) {
        gWifiConnected = true;
        return true;
    }
    gWifiConnected = false;
    return false;
#else
    return gWifiConnected;
#endif
}

void PlatformPSP::disconnectWifi() {
#ifdef __PSP__
    if (gNetInitialized && gWifiConnected) {
        sceNetApctlDisconnect();
    }
#endif
    gWifiConnected = false;
    gIpAddress.clear();
}

PspTelemetry PlatformPSP::readTelemetry() {
    PspTelemetry t;
    t.isSlim64Mb = gIsSlim64Mb;
#ifdef __PSP__
    t.wlanSwitchOn = (sceWlanGetSwitchState() != 0);
    int state = 0;
    if (gNetInitialized && sceNetApctlGetState(&state) == 0 && state == PSP_NET_APCTL_STATE_GOT_IP) {
        t.wifiConnected = true;
        if (gIpAddress.empty()) {
            union SceNetApctlInfo info;
            if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0) gIpAddress = info.ip;
        }
        t.ipAddress = gIpAddress;
    } else {
        t.wifiConnected = false;
    }

    int pct = scePowerGetBatteryLifePercent();
    t.batteryPercent = (pct >= 0 && pct <= 100) ? pct : 100;
    t.charging = (scePowerIsBatteryCharging() != 0) || (scePowerIsPowerOnline() != 0);
    // Report real available RAM: free bytes inside newlib's C++ heap + unclaimed Partition 2 memory
    struct mallinfo mi = mallinfo();
    uint32_t heapFree = (mi.fordblks > 0) ? static_cast<uint32_t>(mi.fordblks) : 0u;
    t.freeRamBytes = heapFree + static_cast<uint32_t>(sceKernelTotalFreeMemSize());

    ScePspDateTime pt{};
    if (sceRtcGetCurrentClockLocalTime(&pt) >= 0) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02u:%02u", pt.hour % 24, pt.minute % 60);
        t.clockText = buf;
    }
#else
    t.wlanSwitchOn = true;
    t.wifiConnected = gWifiConnected;
    t.ipAddress = gIpAddress;
    t.clockText = "12:00";
#endif
    return t;
}

std::string PlatformPSP::caBundlePath(const std::string& selfEbootPath) {
    std::string dir = parentDir(selfEbootPath);
    if (!dir.empty()) {
        std::string p = dir + "/cacert.pem";
        if (StorageManager::fileExists(p)) return p;
    }
    if (StorageManager::fileExists("ms0:/PSP/GAME/RomMulus/cacert.pem")) {
        return "ms0:/PSP/GAME/RomMulus/cacert.pem";
    }
    if (StorageManager::fileExists("ef0:/PSP/GAME/RomMulus/cacert.pem")) {
        return "ef0:/PSP/GAME/RomMulus/cacert.pem";
    }
    return "";
}

void PlatformPSP::ensureRetroArchConfig(const std::string& storageRoot) {
    std::string root = storageRoot.empty() ? "ms0:" : storageRoot;
    std::string raDir = root + "/PSP/RETROARCH";
    std::string cfgPath = raDir + "/retroarch.cfg";
    StorageManager::mkdirRecursive(raDir);
    StorageManager::mkdirRecursive(raDir + "/SAVEFILES");
    StorageManager::mkdirRecursive(raDir + "/SAVESTATES");
    StorageManager::mkdirRecursive(raDir + "/SYSTEM");
    StorageManager::mkdirRecursive(raDir + "/LOGS");

    const std::string defaultCfg =
        "savefiles_in_content_dir = \"true\"\n"
        "savestates_in_content_dir = \"true\"\n"
        "sort_savefiles_enable = \"false\"\n"
        "sort_savestates_enable = \"false\"\n"
        "rewind_enable = \"false\"\n"
        "run_ahead_enabled = \"false\"\n"
        "core_info_cache_enable = \"false\"\n"
        "config_save_on_exit = \"false\"\n"
        "video_vsync = \"true\"\n"
        "video_smooth = \"true\"\n"
        "audio_sync = \"true\"\n"
        "menu_driver = \"rgui\"\n"
        "rgui_aspect_ratio_lock = \"1\"\n"
        "input_menu_toggle_gamepad_combo = \"2\"\n"
        "autosave_interval = \"10\"\n"
        "savestate_auto_save = \"false\"\n"
        "log_verbosity = \"true\"\n"
        "log_to_file = \"true\"\n"
        "log_to_file_timestamp = \"false\"\n"
        "frontend_log_level = \"0\"\n"
        "libretro_log_level = \"0\"\n";

    std::string existing;
    if (StorageManager::readFileText(cfgPath, existing) &&
        existing.find("core_info_cache_enable") != std::string::npos) {
        return;
    }
    StorageManager::writeFileAtomic(cfgPath, defaultCfg);
}

void PlatformPSP::ensureTempGbaConfig(const std::string& storageRoot) {
    std::string root = storageRoot.empty() ? "ms0:" : storageRoot;
    std::string dir = root + "/PSP/GAME/RomMulus/emulators/TempGBA4PSP";
    if (!StorageManager::fileExists(dir + "/EBOOT.PBP")) return;

    StorageManager::mkdirRecursive(root + "/ROMS/gba");
    StorageManager::mkdirRecursive(root + "/PICTURE");
    StorageManager::mkdirRecursive(dir + "/state");
    StorageManager::mkdirRecursive(dir + "/cfg");
    StorageManager::mkdirRecursive(dir + "/cheat");
    StorageManager::mkdirRecursive(dir + "/save");

    // TempGBA4PSP's parse_config_line() requires Windows CRLF (\r\n) endings!
    std::string ini =
        "# RomMulus PSP directory config for TempGBA4PSP-mod\r\n"
        "rom_directory = " + root + "/ROMS/gba\r\n"
        "save_directory = " + root + "/ROMS/gba\r\n"
        "save_state_directory = state\r\n"
        "game_config_directory = cfg\r\n"
        "snapshot_directory = " + root + "/PICTURE\r\n"
        "cheat_directory = cheat\r\n";
    StorageManager::writeFileAtomic(dir + "/dir.ini", ini);
}

void PlatformPSP::armReturnToRomMulus(const StorageManager& storage, const AppSettings& settings) {
    std::string root = settings.storageRoot.empty() ? "ms0:" : settings.storageRoot;
    std::string prxPath = root + "/PSP/GAME/RomMulus/rommulus_return.prx";
    if (!StorageManager::fileExists(prxPath)) return;

    // 1. Write one-shot return flag containing our exact EBOOT path
    std::string flagPath = storage.baseDir() + "/return_flag.bin";
    StorageManager::writeFileAtomic(flagPath, settings.selfEbootPath);

    // 2. Auto-register rommulus_return.prx in ARK-4 PLUGINS.TXT if ARK_01234 exists
    std::string arkDir = root + "/PSP/SAVEDATA/ARK_01234";
    std::string arkPlugins = arkDir + "/PLUGINS.TXT";
    if (StorageManager::fileExists(arkPlugins) || StorageManager::fileExists(arkDir + "/SETTINGS.TXT")) {
        std::string txt;
        StorageManager::readFileText(arkPlugins, txt);
        if (txt.find("rommulus_return.prx") == std::string::npos) {
            if (!txt.empty() && txt.back() != '\n') txt.push_back('\n');
            txt += "game, " + prxPath + ", on\n";
            txt += "pops, " + prxPath + ", on\n";
            StorageManager::writeFileAtomic(arkPlugins, txt);
        }
    }

    // 3. Also support PRO / ME seplugins if user has game.txt
    for (const char* name : {"game.txt", "pops.txt"}) {
        std::string seFile = root + "/seplugins/" + name;
        if (StorageManager::fileExists(seFile)) {
            std::string txt;
            StorageManager::readFileText(seFile, txt);
            if (txt.find("rommulus_return.prx") == std::string::npos) {
                if (!txt.empty() && txt.back() != '\n') txt.push_back('\n');
                txt += prxPath + " 1\n";
                StorageManager::writeFileAtomic(seFile, txt);
            }
        }
    }
}

void PlatformPSP::clearReturnToRomMulus(const StorageManager& storage) {
    StorageManager::removeFile(storage.baseDir() + "/return_flag.bin");
}

bool PlatformPSP::isPspChd(const std::string& platformSlug, const std::string& path) {
    return getExtLower(path) == ".chd" && EmulatorRegistry::canonicalSystemSlug(platformSlug) == "psp";
}

static std::string pspIsoPath(const std::string& chdPath) {
    return chdPath.substr(0, chdPath.rfind('.')) + ".iso";
}

static uint32_t chdBigEndian32(const uint8_t* bytes) {
    return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
           (uint32_t(bytes[2]) << 8) | bytes[3];
}

// libchdr does not check short reads of v5 maps or uncompressed hunks.
static bool hasPspChdMap(const std::string& path, const chd_header& hdr, int64_t size) {
    if (size < hdr.length || size > INT32_MAX || hdr.mapoffset < hdr.length ||
        hdr.mapoffset >= uint64_t(size)) return false;
    const uint64_t available = size - hdr.mapoffset;
    if (!hdr.compression[0]) return available >= hdr.totalhunks * 4;
    if (available < 16) return false;
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    uint8_t length[4];
    bool ok = std::fseek(file, static_cast<long>(hdr.mapoffset), SEEK_SET) == 0 &&
              std::fread(length, 1, sizeof(length), file) == sizeof(length);
    std::fclose(file);
    return ok && chdBigEndian32(length) > 0 && chdBigEndian32(length) <= available - 16;
}

bool PlatformPSP::convertPspChd(const std::string& path, const InstallProgressFn& progress,
                                std::string& outInstalledPath, std::string& outDiscId, std::string& errorOut) {
    outInstalledPath.clear();
    outDiscId.clear();
    errorOut.clear();
    const std::string iso = pspIsoPath(path);
    if (StorageManager::fileExists(iso)) {
        errorOut = "ISO already exists; check Local games";
        return false;
    }
    chd_header hdr{};
    chd_error err = chd_read_header(path.c_str(), &hdr);
    if (err != CHDERR_NONE) {
        errorOut = std::string("PSP CHD: ") + chd_error_string(err);
        return false;
    }
    // PSP uses 2048-byte UMD sectors, not PS1 raw CD frames. PSP stdio offsets are signed 32-bit.
    if (hdr.version != 5 || hdr.unitbytes != 2048 || hdr.hunkbytes % 2048 != 0 ||
        hdr.hunkbytes > 65536 || hdr.logicalbytes % 2048 != 0 ||
        hdr.logicalbytes < 17 * 2048 || hdr.logicalbytes > INT32_MAX) {
        errorOut = "Expected a PSP CHD (2048-byte sectors)";
        return false;
    }
    const int64_t sourceSize = StorageManager::fileSize(path);
    if (!hasPspChdMap(path, hdr, sourceSize)) {
        errorOut = "Incomplete PSP CHD";
        return false;
    }
#ifdef __PSP__
    SceDevInf info{};
    SceDevctlCmd cmd{&info};
    if (sceIoDevctl(path.substr(0, 4).c_str(), SCE_PR_GETDEV, &cmd, sizeof(cmd), nullptr, 0) >= 0 &&
        info.sectorSize > 0 && info.sectorCount > 0 &&
        uint64_t(info.freeClusters) * info.sectorSize * info.sectorCount < hdr.logicalbytes) {
        errorOut = "ISO needs " + formatBytesShort(hdr.logicalbytes) + " free on SD";
        return false;
    }
#endif
    const std::string total = formatBytesShort(hdr.logicalbytes);
    if (progress && !progress("Opening PSP CHD", 0.0f, total)) {
        errorOut = "Cancelled";
        return false;
    }
    chd_file* raw = nullptr;
    err = chd_open(path.c_str(), CHD_OPEN_READ, nullptr, &raw);
    if (err != CHDERR_NONE) {
        errorOut = std::string("PSP CHD: ") + chd_error_string(err);
        return false;
    }
    std::unique_ptr<chd_file, decltype(&chd_close)> chd(raw, chd_close);
    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[hdr.hunkbytes]);
    if (!buffer) {
        errorOut = "Not enough RAM for PSP CHD";
        return false;
    }
    const std::string tmp = iso + ".part";
    FILE* out = std::fopen(tmp.c_str(), "wb");
    if (!out) {
        errorOut = "Cannot create temporary PSP ISO";
        return false;
    }
    std::setvbuf(out, nullptr, _IOFBF, 65536);
    uint64_t done = 0, lastUpdate = 0;
    const auto* map = chd_get_header(chd.get())->rawmap;
    for (uint32_t i = 0; i < hdr.totalhunks; ++i) {
        if (!hdr.compression[0] && chdBigEndian32(map + i * 4) >= sourceSize / hdr.hunkbytes) {
            errorOut = "Incomplete PSP CHD hunk";
            break;
        }
        err = chd_read(chd.get(), i, buffer.get());
        if (err != CHDERR_NONE) {
            errorOut = std::string("PSP CHD: ") + chd_error_string(err);
            break;
        }
        const size_t bytes = std::min<uint64_t>(hdr.hunkbytes, hdr.logicalbytes - done);
        if (std::fwrite(buffer.get(), 1, bytes, out) != bytes) {
            errorOut = "ISO write failed; check SD space";
            break;
        }
        done += bytes;
        if (done - lastUpdate >= 512 * 1024 || done == hdr.logicalbytes) {
            keepAwake();
            lastUpdate = done;
            if (progress && !progress("Converting CHD to ISO", float(done) / hdr.logicalbytes,
                                      formatBytesShort(done) + " / " + total)) {
                errorOut = "Cancelled";
                break;
            }
        }
    }
    chd.reset();
    if (std::fclose(out) != 0 || StorageManager::fileSize(tmp) != int64_t(hdr.logicalbytes)) {
        if (errorOut.empty()) errorOut = "Incomplete ISO; check SD space";
    }
    if (errorOut.empty()) {
        const auto meta = readPspIsoMetadata(tmp);
        if (!meta.valid || meta.discId.size() != 9) {
            errorOut = "CHD has no readable PSP disc ID";
        } else if (std::rename(tmp.c_str(), iso.c_str()) != 0) {
            errorOut = "Cannot finalize PSP ISO";
        } else {
            outInstalledPath = iso;
            outDiscId = meta.discId;
            return true;
        }
    }
    if (!StorageManager::removeFile(tmp)) errorOut += "; ISO cleanup failed";
    return false;
}

bool PlatformPSP::installRomFromRomm(
    RommApiClient& api,
    StorageManager& storage,
    const AppSettings& settings,
    const RomDetail& detail,
    const InstallProgressFn& progress,
    std::string& outInstalledPath,
    std::string& outDiscId,
    std::string& errorOut
) {
    outInstalledPath.clear();
    outDiscId.clear();

    std::string slug = EmulatorRegistry::canonicalSystemSlug(detail.platformSlug);
    auto supportedExts = EmulatorRegistry::supportedExtensionsForPlatform(slug);
    if (supportedExts.empty()) {
        errorOut = "Unsupported platform on PSP: " + detail.platformSlug;
        return false;
    }

    std::string romDir = EmulatorRegistry::romDirectoryForPlatform(slug, settings);
    if (!StorageManager::mkdirRecursive(romDir)) {
        errorOut = "Cannot create ROM directory: " + romDir;
        return false;
    }

    std::string safeName = StorageManager::sanitizeFileName(
        detail.fsName.empty() ? (detail.title + ".bin") : detail.fsName
    );
    std::string ext = getExtLower(safeName);
    bool isArchive = (ext == ".zip" || ext == ".7z") && (slug != "arcade");
    if (slug == "psp" && !isArchive &&
        std::find(supportedExts.begin(), supportedExts.end(), ext) == supportedExts.end()) {
        errorOut = "Unsupported PSP file: " + ext;
        return false;
    }

    // Multi-disc PS1: detect either RomM sibling discs ("(Disc 1)..(Disc N)") or multi-file PS1 folders
    // and stream-download + convert one disc at a time into a single Sony PSTITLEIMG000000 EBOOT.PBP!
    if (slug == "psx" && ext != ".pbp") {
        const auto siblingDiscs = collectPsxSiblingDiscs(detail);
        const auto multiFileDiscs = siblingDiscs.empty() ? collectPsxMultiFileDiscs(detail) : std::vector<RomFileInfo>{};
        const size_t totalDiscs = !siblingDiscs.empty() ? siblingDiscs.size() : multiFileDiscs.size();
        if (totalDiscs >= 2 && totalDiscs <= 5) {
            std::string root = (settings.psxGamesDir.size() >= 4 && settings.psxGamesDir[3] == ':')
                ? settings.psxGamesDir.substr(0, 4)
                : std::string("ms0:");
            std::string dataPsp = root + "/PSP/GAME/RomMulus/pops_data.psp";
            const PsxDiscTag cleanTag = parsePsxDiscTag(detail.fsName.empty() ? detail.title : detail.fsName);
            std::string folderName = StorageManager::makePspGameFolderName(
                cleanTag.cleanStem.empty() ? detail.title : cleanTag.cleanStem
            );
            std::string ebootDst = settings.psxGamesDir + "/" + folderName + "/EBOOT.PBP";
            StorageManager::mkdirRecursive(storage.tmpDir());

            if (progress && !progress("Preparing PS1 artwork...", -1.0f,
                                      detail.title + " (" + std::to_string(totalDiscs) + " Discs)")) {
                errorOut = "Cancelled";
                return false;
            }
            PopsArtwork art = fetchPopsArtwork(api, detail);

            auto acquireDisc = [&](size_t idx, std::string& outDiscPath, bool& outCancelled, std::string& errOut) -> bool {
                int64_t dlRomId = detail.id;
                std::string dlFileName;
                int64_t dlExpectedSize = 0;
                const std::string discPrefix = "Disc " + std::to_string(idx + 1) + "/" + std::to_string(totalDiscs) + ": ";

                if (!siblingDiscs.empty()) {
                    const auto& sib = siblingDiscs[idx];
                    dlRomId = sib.romId;
                    if (sib.romId == detail.id && !detail.fsName.empty()) {
                        dlFileName = detail.fsName;
                        dlExpectedSize = detail.fileSizeBytes;
                    } else {
                        if (progress && !progress(discPrefix + "Loading metadata...", 0.0f, sib.fsNameNoExt)) {
                            outCancelled = true;
                            errOut = "Cancelled";
                            return false;
                        }
                        auto sibDet = api.fetchRomDetail(sib.romId);
                        if (!sibDet.success || sibDet.value.fsName.empty()) {
                            errOut = sibDet.errorMessage.empty()
                                ? ("Failed loading metadata for Disc " + std::to_string(idx + 1))
                                : sibDet.errorMessage;
                            return false;
                        }
                        dlFileName = sibDet.value.fsName;
                        dlExpectedSize = sibDet.value.fileSizeBytes;
                    }
                } else {
                    const auto& rf = multiFileDiscs[idx];
                    dlFileName = rf.fileName;
                    dlExpectedSize = rf.sizeBytes;
                }

                std::string dlSafe = StorageManager::sanitizeFileName(dlFileName);
                std::string tmpDlPath = storage.tmpDir() + "/psx_d" + std::to_string(idx + 1) + "_" + dlSafe;
                std::string dlExt = getExtLower(dlSafe);
                bool discIsArchive = (dlExt == ".zip" || dlExt == ".7z");

                int64_t speedStartDone = 0;
                uint32_t speedStartUs = 0;
                int lastSpeedKbps = 0;
#ifdef __PSP__
                speedStartUs = sceKernelGetSystemTimeLow();
#endif
                auto dlRes = api.downloadRomFile(
                    dlRomId,
                    dlFileName,
                    tmpDlPath,
                    [&](int64_t done, int64_t total) -> bool {
                        keepAwake();
                        int64_t denom = total > 0 ? total : dlExpectedSize;
                        float p = (denom > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(denom)) : 0.0f;
#ifdef __PSP__
                        uint32_t nowUs = sceKernelGetSystemTimeLow();
                        uint32_t dtUs = nowUs - speedStartUs;
                        if (dtUs >= 1000000u) {
                            int64_t delta = done - speedStartDone;
                            lastSpeedKbps = (delta > 0) ? static_cast<int>((delta * 1000LL) / static_cast<int64_t>(dtUs)) : 0;
                            speedStartDone = done;
                            speedStartUs = nowUs;
                        }
#endif
                        std::string msg = formatBytesShort(done);
                        if (denom > 0) msg += " / " + formatBytesShort(denom);
                        if (lastSpeedKbps > 0) msg += " (" + std::to_string(lastSpeedKbps) + " KB/s)";
                        return progress ? progress(discPrefix + "Downloading", p, msg) : true;
                    }
                );
                if (!dlRes.ok()) {
                    StorageManager::removeFile(tmpDlPath);
                    outCancelled = dlRes.cancelled;
                    errOut = dlRes.errorMessage.empty() ? ("Download failed for Disc " + std::to_string(idx + 1)) : dlRes.errorMessage;
                    return false;
                }

                if (discIsArchive) {
                    std::string tmpExtDir = storage.tmpDir() + "/psx_ext_d" + std::to_string(idx + 1);
                    StorageManager::removeDirectoryRecursive(tmpExtDir);
                    StorageManager::mkdirRecursive(tmpExtDir);
                    auto ex = extractArchive(
                        tmpDlPath,
                        tmpExtDir,
                        supportedExts,
                        [&](int filesDone, int64_t bytesDone) -> bool {
                            keepAwake();
                            float p = (dlExpectedSize > 0)
                                ? std::min(1.0f, static_cast<float>(bytesDone) / static_cast<float>(dlExpectedSize))
                                : 0.5f;
                            return progress ? progress(discPrefix + "Extracting", p,
                                                       formatBytesShort(bytesDone) + " (" + std::to_string(filesDone) + " files)") : true;
                        }
                    );
                    StorageManager::removeFile(tmpDlPath);
                    if (!ex.success || ex.primaryRomPath.empty()) {
                        StorageManager::removeDirectoryRecursive(tmpExtDir);
                        errOut = ex.errorMessage.empty() ? ("Extraction failed for Disc " + std::to_string(idx + 1)) : ex.errorMessage;
                        return false;
                    }
                    outDiscPath = ex.primaryRomPath;
                } else {
                    outDiscPath = tmpDlPath;
                }
                return true;
            };

            auto releaseDisc = [&](size_t idx, const std::string& discPath) {
                if (!discPath.empty()) StorageManager::removeFile(discPath);
                std::string tmpExtDir = storage.tmpDir() + "/psx_ext_d" + std::to_string(idx + 1);
                StorageManager::removeDirectoryRecursive(tmpExtDir);
            };

            auto conv = convertPsxMultiDiscToPopsEboot(
                totalDiscs,
                acquireDisc,
                releaseDisc,
                ebootDst,
                detail.title.empty() ? folderName : detail.title,
                dataPsp,
                art,
                [&](uint64_t done, uint64_t total, const std::string& st) -> bool {
                    keepAwake();
                    float p = (total > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : 0.0f;
                    std::string det = formatBytesShort(static_cast<int64_t>(done)) + " / " +
                                      formatBytesShort(static_cast<int64_t>(total));
                    return progress ? progress(st, p, det) : true;
                }
            );
            if (!conv.ok) {
                errorOut = conv.errorMessage.empty() ? "Multi-disc PS1 conversion failed" : conv.errorMessage;
                return false;
            }
            outInstalledPath = conv.ebootPath;
            outDiscId = conv.discId;
            return true;
        }
    }

    // PS1 PBP files must live inside their own <=31-char folder: ms0:/PSP/GAME/<folder>/EBOOT.PBP.
    // Non-PBP PS1 discs (.chd/.bin/.img/.iso) stage in tmpDir so PSP/GAME never gets stray files/folders.
    std::string finalDestDir = romDir;
    std::string downloadPath;
    const bool isDirectPsxPbp = (slug == "psx" && !isArchive && ext == ".pbp");
    const bool stagePsxDiscInTmp = (slug == "psx" && !isArchive && ext != ".pbp");
    if (isArchive || stagePsxDiscInTmp) {
        StorageManager::mkdirRecursive(storage.tmpDir());
        downloadPath = storage.tmpDir() + "/" + safeName;
    } else if (isDirectPsxPbp) {
        const PsxDiscTag cleanTag = parsePsxDiscTag(fileStemName(safeName));
        finalDestDir = romDir + "/" + StorageManager::makePspGameFolderName(
            cleanTag.cleanStem.empty() ? fileStemName(safeName) : cleanTag.cleanStem
        );
        StorageManager::mkdirRecursive(finalDestDir);
        downloadPath = finalDestDir + "/EBOOT.PBP";
    } else {
        downloadPath = romDir + "/" + safeName;
    }

    auto cleanupDirectPsxDir = [&]() {
        if (isDirectPsxPbp && !StorageManager::fileExists(downloadPath)) {
            StorageManager::removeEmptyDirectory(finalDestDir);
        }
    };

    if (slug == "psp" && ext == ".chd") {
        if (StorageManager::fileExists(downloadPath)) {
            return convertPspChd(downloadPath, progress, outInstalledPath, outDiscId, errorOut);
        }
        if (StorageManager::fileExists(pspIsoPath(downloadPath))) {
            errorOut = "ISO already exists; check Local games";
            return false;
        }
    }
    if (progress && !progress("Connecting to server...", 0.0f,
                              detail.fileSizeBytes > 0 ? ("0 B / " + formatBytesShort(detail.fileSizeBytes)) : safeName)) {
        cleanupDirectPsxDir();
        errorOut = "Cancelled";
        return false;
    }

    int64_t speedStartDone = 0;
    uint32_t speedStartUs = 0;
    int lastSpeedKbps = 0;
#ifdef __PSP__
    speedStartUs = sceKernelGetSystemTimeLow();
#endif

    auto dlRes = api.downloadRomFile(
        detail.id,
        detail.fsName.empty() ? safeName : detail.fsName,
        downloadPath,
        [&](int64_t done, int64_t total) -> bool {
            keepAwake();
            int64_t denom = total > 0 ? total : detail.fileSizeBytes;
            float p = (denom > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(denom)) : 0.0f;
#ifdef __PSP__
            uint32_t nowUs = sceKernelGetSystemTimeLow();
            uint32_t dtUs = nowUs - speedStartUs;
            if (dtUs >= 1000000u) {
                int64_t delta = done - speedStartDone;
                lastSpeedKbps = (delta > 0) ? static_cast<int>((delta * 1000LL) / static_cast<int64_t>(dtUs)) : 0;
                speedStartDone = done;
                speedStartUs = nowUs;
            }
#endif
            std::string stage = (done == 0) ? "Connecting to server..." : "Downloading ROM";
            std::string msg = formatBytesShort(done);
            if (denom > 0) msg += " / " + formatBytesShort(denom);
            if (lastSpeedKbps > 0) msg += " (" + std::to_string(lastSpeedKbps) + " KB/s)";
            return progress ? progress(stage, isArchive ? p * 0.72f : p, msg) : true;
        }
    );

    if (!dlRes.ok()) {
        StorageManager::removeFile(downloadPath);
        cleanupDirectPsxDir();
        errorOut = dlRes.errorMessage.empty() ? "Download failed" : dlRes.errorMessage;
        return false;
    }

    std::vector<std::string> extractedDiscs;
    std::string psxTmpExtractDir;
    if (isArchive) {
        if (progress && !progress("Extracting archive", 0.74f, safeName)) {
            StorageManager::removeFile(downloadPath);
            errorOut = "Cancelled";
            return false;
        }

        // Extract PS1 archives inside tmpDir first so cancelled/failed extracts or disc conversions
        // never leave empty or oversized folders inside ms0:/PSP/GAME/ ("Corrupted Data" in XMB).
        std::string extractDir = romDir;
        if (slug == "psx") {
            psxTmpExtractDir = storage.tmpDir() + "/psx_extract";
            StorageManager::removeDirectoryRecursive(psxTmpExtractDir);
            extractDir = psxTmpExtractDir;
        }
        StorageManager::mkdirRecursive(extractDir);

        auto ex = extractArchive(
            downloadPath,
            extractDir,
            supportedExts,
            [&](int filesDone, int64_t bytesDone) -> bool {
                keepAwake();
                float p = (detail.fileSizeBytes > 0)
                    ? std::min(1.0f, static_cast<float>(bytesDone) / static_cast<float>(detail.fileSizeBytes))
                    : 0.5f;
                return progress ? progress("Extracting", 0.74f + p * 0.25f,
                                           formatBytesShort(bytesDone) + " (" + std::to_string(filesDone) + " files)") : true;
            }
        );
        StorageManager::removeFile(downloadPath);

        if (!ex.success || ex.primaryRomPath.empty()) {
            if (!psxTmpExtractDir.empty()) StorageManager::removeDirectoryRecursive(psxTmpExtractDir);
            errorOut = ex.errorMessage.empty() ? "Archive extraction failed" : ex.errorMessage;
            return false;
        }
        outInstalledPath = ex.primaryRomPath;
        if (slug == "psx") extractedDiscs = sortPsxDiscPaths(ex.extractedFiles);

        // Move extracted PS1 *.pbp into an XMB-safe <=31-char ms0:/PSP/GAME/<folder>/EBOOT.PBP
        if (slug == "psx" && getExtLower(outInstalledPath) == ".pbp") {
            const PsxDiscTag cleanTag = parsePsxDiscTag(fileStemName(safeName));
            std::string pbpDir = settings.psxGamesDir + "/" + StorageManager::makePspGameFolderName(
                cleanTag.cleanStem.empty() ? fileStemName(safeName) : cleanTag.cleanStem
            );
            StorageManager::mkdirRecursive(pbpDir);
            std::string ebootDst = pbpDir + "/EBOOT.PBP";
            if (StorageManager::fileExists(ebootDst)) StorageManager::removeFile(ebootDst);
            if (std::rename(outInstalledPath.c_str(), ebootDst.c_str()) != 0) {
                StorageManager::removeEmptyDirectory(pbpDir);
                if (!psxTmpExtractDir.empty()) StorageManager::removeDirectoryRecursive(psxTmpExtractDir);
                errorOut = "Failed installing extracted EBOOT.PBP";
                return false;
            }
            outInstalledPath = ebootDst;
            if (!psxTmpExtractDir.empty()) {
                StorageManager::removeDirectoryRecursive(psxTmpExtractDir);
                psxTmpExtractDir.clear();
            }
        }
    } else {
        outInstalledPath = downloadPath;
    }

    // On-device PS1 .chd / .bin / .img / .iso -> Native Sony Hardware POPS EBOOT.PBP converter!
    if (slug == "psx") {
        std::string instExt = getExtLower(outInstalledPath);
        if (instExt == ".chd" || instExt == ".bin" || instExt == ".img" || instExt == ".iso") {
            std::string root = (settings.psxGamesDir.size() >= 4 && settings.psxGamesDir[3] == ':')
                ? settings.psxGamesDir.substr(0, 4)
                : std::string("ms0:");
            std::string dataPsp = root + "/PSP/GAME/RomMulus/pops_data.psp";
            const PsxDiscTag cleanTag = parsePsxDiscTag(fileStemName(outInstalledPath));
            std::string gameFolder = settings.psxGamesDir + "/" +
                                     StorageManager::makePspGameFolderName(
                                         cleanTag.cleanStem.empty() ? fileStemName(outInstalledPath) : cleanTag.cleanStem
                                     );
            std::string ebootDst = gameFolder + "/EBOOT.PBP";
            auto cleanupStagedPsx = [&]() {
                if (!psxTmpExtractDir.empty()) {
                    StorageManager::removeDirectoryRecursive(psxTmpExtractDir);
                    psxTmpExtractDir.clear();
                } else if (stagePsxDiscInTmp) {
                    StorageManager::removeFile(outInstalledPath);
                }
            };
            if (progress && !progress("Preparing PS1 artwork...", -1.0f, detail.title)) {
                cleanupStagedPsx();
                errorOut = "Cancelled";
                return false;
            }
            const bool multiExtracted = extractedDiscs.size() >= 2 && extractedDiscs.size() <= 5;
            auto onConvProgress = [&](uint64_t done, uint64_t total, const std::string& st) -> bool {
                keepAwake();
                float p = (total > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : 0.0f;
                std::string det = formatBytesShort(static_cast<int64_t>(done)) + " / " +
                                  formatBytesShort(static_cast<int64_t>(total));
                return progress ? progress(st, p, det) : true;
            };
            auto conv = multiExtracted
                ? convertPsxDiscsToPopsEboot(
                      extractedDiscs,
                      ebootDst,
                      detail.title.empty() ? fileStemName(outInstalledPath) : detail.title,
                      dataPsp,
                      fetchPopsArtwork(api, detail),
                      onConvProgress
                  )
                : convertPsxDiscToPopsEboot(
                      outInstalledPath,
                      ebootDst,
                      detail.title.empty() ? fileStemName(outInstalledPath) : detail.title,
                      dataPsp,
                      fetchPopsArtwork(api, detail),
                      onConvProgress
                  );
            if (!conv.ok) {
                cleanupStagedPsx();
                errorOut = conv.errorMessage.empty() ? "PS1 to POPS conversion failed" : conv.errorMessage;
                return false;
            }
            // Remove intermediate .chd/.bin/.iso now that native EBOOT.PBP is ready
            if (multiExtracted) {
                for (const auto& dp : extractedDiscs) StorageManager::removeFile(dp);
            } else {
                StorageManager::removeFile(outInstalledPath);
            }
            cleanupStagedPsx();
            outInstalledPath = conv.ebootPath;
            outDiscId = conv.discId;
        }
    }

    // Parse Sony PARAM.SFO metadata for PSP ISOs/CSOs and PS1 PBPs
    if (slug == "psp") {
        const auto instExt = getExtLower(outInstalledPath);
        if (instExt == ".chd") {
            const std::string source = outInstalledPath;
            if (!convertPspChd(source, progress, outInstalledPath, outDiscId, errorOut)) return false;
            if (!StorageManager::removeFile(source)) {
                errorOut = "ISO created but CHD cleanup failed";
                return false;
            }
        } else if (std::find(supportedExts.begin(), supportedExts.end(), instExt) == supportedExts.end()) {
            errorOut = "No supported PSP image in archive";
            outInstalledPath.clear();
            return false;
        } else {
            auto meta = readPspIsoMetadata(outInstalledPath);
            if (meta.valid) outDiscId = meta.discId;
        }
    } else if (slug == "psx" && getExtLower(outInstalledPath) == ".pbp" && outDiscId.empty()) {
        auto meta = readPbpMetadata(outInstalledPath);
        if (meta.valid) outDiscId = meta.discId;
    }

    if (progress) progress("Installed", 1.0f, fileBaseName(outInstalledPath));
    return true;
}

std::vector<LocalScannedRom> PlatformPSP::scanLocalRoms(const AppSettings& settings) {
    std::vector<LocalScannedRom> out;

    // 1. Older installs left CHDs in ISO/. Show them for conversion, not alongside their ISOs.
    if (DIR* d = opendir(settings.pspIsoDir.c_str())) {
        const auto exts = EmulatorRegistry::supportedExtensionsForPlatform("psp");
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string name = ent->d_name;
            std::string ext = getExtLower(name);
            if (std::find(exts.begin(), exts.end(), ext) == exts.end()) continue;
            std::string full = settings.pspIsoDir + "/" + name;
            if (ext == ".chd" && StorageManager::fileExists(pspIsoPath(full))) continue;
            struct stat st{};
            if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;

            LocalScannedRom item;
            item.platformSlug = "psp";
            item.filePath = full;
            item.fileName = name;
            item.fileStem = fileStemName(name);
            item.fileSizeBytes = static_cast<int64_t>(st.st_size);
            if (ext != ".chd") {
                auto sfo = readPspIsoMetadata(full);
                if (sfo.valid) {
                    item.headerTitle = sfo.title;
                    item.discId = sfo.discId;
                }
            }
            out.push_back(std::move(item));
        }
        closedir(d);
    }

    // 2. Scan PS1 POPS EBOOT.PBP titles AND pending raw .chd/.bin/.img/.iso discs under ms0:/PSP/GAME/
    if (DIR* d = opendir(settings.psxGamesDir.c_str())) {
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string entry = ent->d_name;
            if (entry == "RomMulus") continue;
            std::string fullEntry = settings.psxGamesDir + "/" + entry;
            struct stat st{};
            if (stat(fullEntry.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                std::string ext = getExtLower(entry);
                if (ext == ".chd" || ext == ".bin" || ext == ".img" || ext == ".iso") {
                    LocalScannedRom item;
                    item.platformSlug = "psx";
                    item.filePath = fullEntry;
                    item.fileName = entry;
                    item.fileStem = fileStemName(entry);
                    item.fileSizeBytes = static_cast<int64_t>(st.st_size);
                    out.push_back(std::move(item));
                }
                continue;
            }
            std::string eboot = fullEntry + "/EBOOT.PBP";
            if (stat(eboot.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            auto sfo = readPbpMetadata(eboot);
            if (!sfo.valid || sfo.category != "ME") continue; // "ME" = PS1 POPS!

            LocalScannedRom item;
            item.platformSlug = "psx";
            item.filePath = eboot;
            item.fileName = entry;
            item.fileStem = entry;
            item.headerTitle = sfo.title;
            item.discId = sfo.discId;
            item.fileSizeBytes = static_cast<int64_t>(st.st_size);
            out.push_back(std::move(item));
        }
        closedir(d);
    }

    // 3. Scan retro ROM folders under ms0:/ROMS/<sys>/
    static const char* kRetroDirs[] = {
        "gba", "gb", "gbc", "nes", "snes", "n64", "genesis", "sms",
        "gamegear", "segacd", "sega32x", "tg16", "atari7800", "lynx",
        "ngp", "wonderswan", "colecovision", "intellivision", "arcade"
    };
    for (const char* slug : kRetroDirs) {
        std::string dir = settings.romsRootDir + "/" + slug;
        auto exts = EmulatorRegistry::supportedExtensionsForPlatform(slug);
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string name = ent->d_name;
            std::string ext = getExtLower(name);
            if (std::find(exts.begin(), exts.end(), ext) == exts.end()) continue;
            std::string full = dir + "/" + name;
            struct stat st{};
            if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;

            LocalScannedRom item;
            item.platformSlug = slug;
            item.filePath = full;
            item.fileName = name;
            item.fileStem = fileStemName(name);
            item.fileSizeBytes = static_cast<int64_t>(st.st_size);
            out.push_back(std::move(item));
        }
        closedir(d);
    }

    std::sort(out.begin(), out.end(), [](const LocalScannedRom& a, const LocalScannedRom& b) {
        if (a.platformSlug != b.platformSlug) return a.platformSlug < b.platformSlug;
        return a.fileName < b.fileName;
    });
    return out;
}

bool PlatformPSP::launchPreparedRom(
    StorageManager& storage,
    const AppSettings& settings,
    const RomDetail& detail,
    const std::string& romPath,
    const std::string& discId,
    const std::string& saveSlot,
    std::string& errorOut,
    int64_t deferredPopsSaveId,
    const std::function<void()>& beforeHandoff
) {
    if (!StorageManager::fileExists(romPath)) {
        errorOut = "ROM not found: " + romPath;
        return false;
    }
    std::string resolvedDiscId = discId;
    std::string slug = EmulatorRegistry::canonicalSystemSlug(detail.platformSlug);
    if (resolvedDiscId.empty() && slug == "psp") {
        auto sfo = readPspIsoMetadata(romPath);
        if (sfo.valid) resolvedDiscId = sfo.discId;
    } else if (resolvedDiscId.empty() && slug == "psx" && getExtLower(romPath) == ".pbp") {
        auto sfo = readPbpMetadata(romPath);
        if (sfo.valid) resolvedDiscId = sfo.discId;
    }

    auto plan = EmulatorRegistry::planLaunch(slug, romPath, settings, resolvedDiscId);
    if (!plan.ok || !plan.descriptor) {
        errorOut = plan.errorMessage.empty() ? "Launch plan failed" : plan.errorMessage;
        return false;
    }

    // Check PS1 non-PBP files cleanly
    if (plan.strategy == LaunchStrategy::NativePsxPops && getExtLower(romPath) != ".pbp") {
        errorOut = "PS1 ROM is not an EBOOT.PBP yet (CHD/BIN -> PBP converter coming next)";
        return false;
    }
    const std::string root = settings.storageRoot.empty() ? "ms0:" : settings.storageRoot;
    if (plan.strategy == LaunchStrategy::BuiltinLibretro) {
        plan.emulatorBinaryPath = root + "/PSP/GAME/RomMulus/cores/" + plan.descriptor->builtinCoreId + ".pbp";
        if (!StorageManager::fileExists(plan.emulatorBinaryPath)) {
            errorOut = "Emulator binary not found: " + plan.emulatorBinaryPath;
            return false;
        }
    }
    std::vector<uint8_t> popsCard;
    if (plan.strategy == LaunchStrategy::NativePsxPops && StorageManager::fileExists(plan.savePath)) {
        if (!popsSaveInitialized(plan.savePath)) {
            errorOut = "Back up and move incomplete POPS folder: " + plan.discId;
            return false;
        }
        if (!StorageManager::readFileBytes(plan.savePath, popsCard) || !unpackPopsVmp(popsCard)) {
            errorOut = "Back up and move invalid SCEVMC0.VMP for " + plan.discId;
            return false;
        }
    }

    for (const auto& dir : plan.mkdirDirs) {
        StorageManager::mkdirRecursive(dir);
    }
    if (plan.descriptor->isRetroArchCore) {
        ensureRetroArchConfig(settings.storageRoot);
    }
    if (plan.descriptor->id == "tempgba4psp") {
        ensureTempGbaConfig(settings.storageRoot);
    }

    // Arm one-shot return-to-RomMulus plugin so exiting the game boots right back into RomMulus!
    armReturnToRomMulus(storage, settings);

    // Persist pending_sync.json BEFORE leaving RomMulus so next launch auto-uploads modified saves!
    if ((settings.autoSyncSaves || deferredPopsSaveId > 0) && !plan.savePath.empty()) {
        PendingReturnSync prs;
        prs.active = true;
        prs.romId = detail.id;
        prs.romTitle = detail.title;
        prs.platformSlug = slug;
        prs.emulatorTag = plan.descriptor->emulatorTag;
        prs.slot = saveSlot.empty() ? kDefaultSaveSlot : saveSlot;
        prs.savePath = plan.savePath;
        prs.discId = plan.discId;
        prs.isDirectorySave = plan.isDirectorySave;
        prs.uploadFileName = EmulatorRegistry::cloudSaveFileName(
            *plan.descriptor, plan.savePath, romPath, plan.discId
        );
        prs.launchedAtIso = StorageManager::currentIso8601Utc();
        prs.deferredPopsSaveId = deferredPopsSaveId;

        if (plan.isDirectorySave) {
            std::string mtime;
            computePspSavedataDigest(plan.savePath, plan.discId, prs.preLaunchMd5, prs.preLaunchSizeBytes, mtime);
        } else if (plan.strategy == LaunchStrategy::NativePsxPops) {
            if (!popsCard.empty()) {
                prs.preLaunchMd5 = Md5Hasher::hashHex(popsCard.data(), popsCard.size());
                prs.preLaunchSizeBytes = static_cast<int64_t>(popsCard.size());
            }
        } else if (plan.descriptor->emulatorTag == "mupen64plus") {
            std::vector<uint8_t> cur;
            if (n64PackDaedalusToSrm(plan.savePath, cur) && !cur.empty()) {
                prs.preLaunchMd5 = Md5Hasher::hashHex(cur.data(), cur.size());
                prs.preLaunchSizeBytes = static_cast<int64_t>(cur.size());
            }
        } else {
            std::vector<uint8_t> cur;
            if (StorageManager::readFileBytes(plan.savePath, cur) && !cur.empty()) {
                prs.preLaunchMd5 = Md5Hasher::hashHex(cur.data(), cur.size());
                prs.preLaunchSizeBytes = static_cast<int64_t>(cur.size());
            }
        }
        if (!storage.savePendingReturnSync(prs)) {
            errorOut = "Cannot save sync request. Check Memory Stick space.";
            return false;
        }
    }

    beforeHandoff();
    disconnectWifi();

    switch (plan.strategy) {
        case LaunchStrategy::NativePspIso:
            return PspLauncher::launchPspIso(plan.romPath, errorOut);
        case LaunchStrategy::NativePsxPops:
            return PspLauncher::launchPsxPops(plan.romPath, errorOut);
        case LaunchStrategy::BuiltinLibretro: {
            std::string biosDir = root + "/PSP/GAME/RomMulus/bios";
            StorageManager::mkdirRecursive(biosDir);
            std::vector<std::string> coreArgv = {
                plan.emulatorBinaryPath,
                plan.romPath,
                plan.savePath,
                detail.title,
                biosDir,
                settings.selfEbootPath,
                themeStorageKey(settings.theme)
            };
            return PspLauncher::launchHomebrewArgv(plan.emulatorBinaryPath, coreArgv, errorOut);
        }
        case LaunchStrategy::HomebrewArgv:
            return PspLauncher::launchHomebrewArgv(plan.emulatorBinaryPath, plan.argv, errorOut);
    }
    errorOut = "Unknown launch strategy";
    return false;
}

bool PlatformPSP::downloadAndInstallEmulator(
    RommApiClient& api,
    StorageManager& storage,
    const AppSettings& settings,
    const EmulatorDescriptor& emu,
    const InstallProgressFn& progress,
    std::string& errorOut
) {
    if (emu.isBuiltInHardware) return true;
    if (emu.downloadUrl.empty() || emu.installRelPath.empty()) {
        errorOut = "No direct download URL for " + emu.displayName;
        return false;
    }

    std::string root = settings.storageRoot.empty() ? "ms0:" : settings.storageRoot;
    std::string dstPath = root + emu.installRelPath;
    std::string dstDir = parentDir(dstPath);
    StorageManager::mkdirRecursive(dstDir);
    StorageManager::mkdirRecursive(storage.tmpDir());

    std::string urlExt = getExtLower(emu.downloadUrl);
    std::string tmpPath = storage.tmpDir() + "/emu_" + emu.id + urlExt;

    if (progress && !progress("Connecting to GitHub...", -1.0f, emu.displayName)) {
        errorOut = "Cancelled";
        return false;
    }

    auto res = api.downloadExternalFile(
        emu.downloadUrl,
        tmpPath,
        [&](int64_t done, int64_t total) -> bool {
            keepAwake();
            if (done == 0) {
                return progress ? progress("Connecting to GitHub...", -1.0f, emu.displayName) : true;
            }
            float p = (total > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : 0.0f;
            std::string det = formatBytesShort(done);
            if (total > 0) det += " / " + formatBytesShort(total);
            return progress ? progress("Downloading " + emu.displayName, p * 0.7f, det) : true;
        }
    );
    if (!res.ok()) {
        StorageManager::removeFile(tmpPath);
        errorOut = res.errorMessage.empty() ? "Emulator download failed" : res.errorMessage;
        return false;
    }

    if (urlExt == ".zip" || urlExt == ".7z") {
        std::string targetBase = emu.archiveEntry.empty() ? std::string() : fileBaseName(emu.archiveEntry);
        std::string entryPrefix = parentDir(emu.archiveEntry);
        ArchiveExtractResult ex;
        if (urlExt == ".zip" && !entryPrefix.empty()) {
            std::vector<std::string> skips;
            if (emu.id == "tempgba4psp") {
                skips = {"gba_bios.bin", "dir.ini"};
            } else if (emu.id == "daedalusx64") {
                // Skip 500+ optional menu preview PNGs (~35 MB) so reinstall stays fast on Memory Stick.
                skips = {"resources/preview/"};
            }
            ex = extractZipSubtree(
                tmpPath,
                entryPrefix,
                dstDir,
                skips,
                targetBase,
                [&](int files, int64_t bytesDone) -> bool {
                    keepAwake();
                    return progress
                        ? progress("Extracting", 0.85f,
                                   formatBytesShort(bytesDone) + " (" + std::to_string(files) + " files)")
                        : true;
                }
            );
        } else {
            std::vector<std::string> wanted = {".pbp"};
            ex = extractArchive(
                tmpPath,
                dstDir,
                wanted,
                [&](int /*files*/, int64_t bytesDone) -> bool {
                    keepAwake();
                    return progress ? progress("Extracting", 0.85f, formatBytesShort(bytesDone)) : true;
                },
                targetBase
            );
        }
        StorageManager::removeFile(tmpPath);
        if (!ex.success || ex.primaryRomPath.empty()) {
            errorOut = ex.errorMessage.empty() ? "Failed extracting emulator" : ex.errorMessage;
            return false;
        }
        if (ex.primaryRomPath != dstPath) {
            if (StorageManager::fileExists(dstPath)) StorageManager::removeFile(dstPath);
            std::rename(ex.primaryRomPath.c_str(), dstPath.c_str());
        }
    } else {
        if (StorageManager::fileExists(dstPath)) StorageManager::removeFile(dstPath);
        if (std::rename(tmpPath.c_str(), dstPath.c_str()) != 0) {
            errorOut = "Failed moving downloaded emulator into place";
            return false;
        }
    }

    for (const auto& relDir : emu.dataDirs) {
        if (!relDir.empty()) StorageManager::mkdirRecursive(root + relDir);
    }
    if (emu.id == "tempgba4psp") ensureTempGbaConfig(root);
    if (emu.isRetroArchCore) ensureRetroArchConfig(root);
    return StorageManager::fileExists(dstPath);
}

bool PlatformPSP::installBiosFromRomm(
    RommApiClient& api,
    const FirmwareInfo& fw,
    const std::string& destPath,
    const InstallProgressFn& progress,
    std::string& errorOut
) {
    StorageManager::mkdirRecursive(parentDir(destPath));
    auto res = api.downloadFirmware(
        fw.firmwareId,
        fw.fileName,
        destPath,
        [&](int64_t done, int64_t total) -> bool {
            keepAwake();
            float p = (total > 0) ? std::min(1.0f, static_cast<float>(done) / static_cast<float>(total)) : 0.0f;
            return progress ? progress("Downloading BIOS", p, fw.fileName) : true;
        }
    );
    if (!res.ok()) {
        errorOut = res.errorMessage.empty() ? "BIOS download failed" : res.errorMessage;
        return false;
    }
    return true;
}

std::string PlatformPSP::formatBytesShort(int64_t bytes) {
    char buf[32];
    if (bytes >= 1024LL * 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    }
    return buf;
}

} // namespace rommpsp
