#pragma once

#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/romm_api.hpp"
#include "rommpsp/romm_types.hpp"
#include "rommpsp/save_sync.hpp"
#include "rommpsp/storage.hpp"

#include <functional>
#include <string>
#include <vector>

namespace rommpsp {

struct PspTelemetry {
    bool wlanSwitchOn = false;
    bool wifiConnected = false;
    std::string ipAddress;
    int batteryPercent = 100;
    bool charging = false;
    std::string clockText;       // "HH:MM"
    uint32_t freeRamBytes = 0;   // Live user heap free memory
    bool isSlim64Mb = false;
};

struct LocalScannedRom {
    std::string platformSlug;
    std::string filePath;
    std::string fileName;
    std::string fileStem;
    std::string headerTitle;     // Parsed from PARAM.SFO for PSP ISO/CSO & PS1 PBP
    std::string discId;          // Normalized Sony DISC_ID (e.g. "ULUS10505")
    int64_t fileSizeBytes = 0;
};

using InstallProgressFn = std::function<bool(const std::string& stage, float progress01, const std::string& detail)>;

class PlatformPSP {
public:
    static bool initHardware(int argc, char* argv[], std::string& outSelfPath, std::string& outStorageRoot);
    static void shutdownHardware();
    static bool isRunning();
    static void keepAwake();

    static bool connectWifi(const std::function<bool(const std::string& status)>& onStatus = nullptr);
    static bool isWifiConnected();
    static void disconnectWifi();
    static PspTelemetry readTelemetry();
    static std::string caBundlePath(const std::string& selfEbootPath);

    // Ensure RetroArch PSP config uses savefiles_in_content_dir="true" for seamless save sync
    static void ensureRetroArchConfig(const std::string& storageRoot);
    // Ensure TempGBA4PSP dir.ini uses CRLF (\r\n) line endings & valid folders
    static void ensureTempGbaConfig(const std::string& storageRoot);
    // Arm/clear one-shot return-to-RomMulus flag + auto-register rommulus_return.prx in ARK-4 PLUGINS.TXT
    static void armReturnToRomMulus(const StorageManager& storage, const AppSettings& settings);
    static void clearReturnToRomMulus(const StorageManager& storage);

    // Convert a 2048-byte-sector PSP CHD beside the source, keeping the original intact.
    static bool isPspChd(const std::string& platformSlug, const std::string& path);
    static bool convertPspChd(const std::string& path, const InstallProgressFn& progress,
                              std::string& outInstalledPath, std::string& outDiscId, std::string& errorOut);

    // Install raw ROMs, PSP CHDs, streaming .zip and paged .7z archives.
    static bool installRomFromRomm(
        RommApiClient& api,
        StorageManager& storage,
        const AppSettings& settings,
        const RomDetail& detail,
        const InstallProgressFn& progress,
        std::string& outInstalledPath,
        std::string& outDiscId,
        std::string& errorOut
    );

    // Scan ms0:/ISO/ (including pending CHDs), ms0:/PSP/GAME/*/EBOOT.PBP (PS1), and ms0:/ROMS/<sys>/
    static std::vector<LocalScannedRom> scanLocalRoms(const AppSettings& settings);

    // Run beforeHandoff after validation and save preparation, while Wi-Fi is still available.
    static bool launchPreparedRom(
        StorageManager& storage,
        const AppSettings& settings,
        const RomDetail& detail,
        const std::string& romPath,
        const std::string& discId,
        const std::string& saveSlot,
        std::string& errorOut,
        int64_t deferredPopsSaveId,
        const std::function<void()>& beforeHandoff
    );

    // In-app Emulator Manager: download & install a PSP emulator / RetroArch core over Wi-Fi
    static bool downloadAndInstallEmulator(
        RommApiClient& api,
        StorageManager& storage,
        const AppSettings& settings,
        const EmulatorDescriptor& emu,
        const InstallProgressFn& progress,
        std::string& errorOut
    );

    // In-app BIOS Manager: download firmware from RomM to exact emulator BIOS path
    static bool installBiosFromRomm(
        RommApiClient& api,
        const FirmwareInfo& fw,
        const std::string& destPath,
        const InstallProgressFn& progress,
        std::string& errorOut
    );

    static std::string formatBytesShort(int64_t bytes);
};

} // namespace rommpsp
