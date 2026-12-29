#pragma once

#include "rommdsi/emulator_registry.hpp"
#include "rommdsi/romm_api.hpp"
#include "rommdsi/romm_types.hpp"
#include "rommdsi/save_sync.hpp"
#include "rommdsi/storage.hpp"

#include <functional>
#include <string>
#include <vector>

namespace rommdsi {

struct DsiTelemetry {
    bool isDsiMode = false;
    bool sdReady = false;
    bool nitroFsReady = false;
    bool wifiConnected = false;
    std::string ipAddress;
    int batteryPercent = 100; // Mapped from DS/DSi getBatteryLevel()
    bool charging = false;
    std::string clockText;    // "HH:MM"
};

struct LocalScannedRom {
    std::string platformSlug;
    std::string filePath;
    std::string fileName;
    std::string fileStem;
    std::string headerTitle;  // Parsed from NDS banner/header for .nds files
    int64_t fileSizeBytes = 0;
};

using InstallProgressFn = std::function<bool(const std::string& stage, float progress01, const std::string& detail)>;

class PlatformDSi {
public:
    static bool initHardware(int argc, char* argv[], std::string& outSelfPath);
    static void shutdownHardware();

    static bool connectWifi(const std::function<bool(const std::string& status)>& onStatus = nullptr);
    static bool isWifiConnected();
    static void disconnectWifi();
    static DsiTelemetry readTelemetry();
    static std::string caBundlePath();

    // INI helper (section-aware exact key update — preserves unrelated nds-bootstrap.ini keys)
    static bool setIniKeys(
        const std::string& path,
        const std::string& sectionHeader,
        const std::vector<std::pair<std::string, std::string>>& kvs
    );

    // Download & install ROM (supports raw ROMs and streaming .zip extraction)
    static bool installRomFromRomm(
        RommApiClient& api,
        StorageManager& storage,
        const AppSettings& settings,
        const RomDetail& detail,
        const InstallProgressFn& progress,
        std::string& outInstalledPath,
        std::string& errorOut
    );

    // Scan existing ROMs under sd:/roms/<platform>/ (including sd:/roms/nds/)
    static std::vector<LocalScannedRom> scanLocalRoms(const AppSettings& settings);

    // Prepare pending_sync.json, configure nds-bootstrap.ini if needed, and chainload!
    static bool launchPreparedRom(
        StorageManager& storage,
        const AppSettings& settings,
        const RomDetail& detail,
        const std::string& romPath,
        const std::string& saveSlot,
        std::string& errorOut
    );

    // In-app Emulator Manager: download & install a third-party DS/DSi emulator over Wi-Fi!
    static bool downloadAndInstallEmulator(
        RommApiClient& api,
        StorageManager& storage,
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

} // namespace rommdsi
