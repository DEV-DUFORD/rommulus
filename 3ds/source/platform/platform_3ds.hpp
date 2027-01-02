#pragma once

#include "romm3ds/romm_api.hpp"
#include "romm3ds/romm_types.hpp"
#include "romm3ds/save_sync.hpp"
#include "romm3ds/storage.hpp"
#include <3ds.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace romm3ds {

struct SystemTelemetry {
    u8 batteryLevel = 5;  // 0..5
    bool charging = false;
    bool wifiConnected = false;
    u8 wifiStrength = 0;  // 0..3
    bool isNew3ds = false;
    bool amAvailable = false;
};

struct Installed3dsTitleInfo {
    uint64_t titleId = 0;
    FS_MediaType mediaType = MEDIATYPE_SD;
    std::string productCode;
    std::string shortTitle;
    std::string longTitle;
};

using InstallProgressFn = std::function<bool(const std::string& stage, float progress01, const std::string& detail)>;

struct InstalledNdsRomInfo {
    std::string fullPath;
    std::string fileStem;
    std::string headerTitle; // 12-byte NDS ROM header title
    std::string gameCode;    // 4-byte NDS game code (e.g. "IPKE")
};

class Platform3DS {
public:
    static bool initServices();
    static void exitServices();

    static SystemTelemetry getTelemetry();
    static void ensureWifiConnectedAsync();
    static void setBottomBacklight(bool enabled);
    static bool isBottomDimmed();
    static bool isOld2ds();
    static bool has3dScreen();
    static bool hasDspFirmware();
    static bool hasCore1Offload();

    // Native 3DS Software Keyboard (returns true if user confirmed input)
    static bool showKeyboard(
        const std::string& hint,
        const std::string& initialText,
        bool passwordMode,
        int maxLength,
        std::string& outText
    );

    // --- Nintendo 3DS Title Management (AM service) ---
    static bool is3dsTitleInstalled(uint64_t titleId);
    static std::vector<uint64_t> listInstalled3dsTitles();
    static const std::vector<Installed3dsTitleInfo>& scanInstalled3dsTitles(bool forceRefresh = false);
    static bool findMatchingInstalled3dsTitle(
        const RomDetail& detail,
        const std::string& cachedTitleIdHex,
        Installed3dsTitleInfo& outMatch
    );
    static bool findMatchingInstalled3dsTitle(
        const LibraryRom& rom,
        Installed3dsTitleInfo& outMatch
    );
    static float scoreMatchingInstalled3dsTitle(
        const LibraryRom& rom,
        const Installed3dsTitleInfo& installed
    );
    static const std::vector<InstalledNdsRomInfo>& scanInstalledNdsRoms(
        const std::string& ndsRomsDir,
        bool forceRefresh = false,
        bool readHeaders = false
    );
    static void readNdsRomHeader(InstalledNdsRomInfo& info);
    static bool findMatchingInstalledNdsRom(
        const std::string& romTitle,
        const std::string& romFsName,
        const std::string& ndsRomsDir,
        std::string& outFullPath
    );
    static bool uninstall3dsTitle(uint64_t titleId, std::string& errorOut);
    static bool launch3dsTitle(uint64_t titleId, FS_MediaType mediaType = MEDIATYPE_SD);

    // First-class 3DS installer: handles .cia (direct stream to AM), decrypted .3ds (NCSD->CIA),
    // and .zip/.7z archives containing .cia or .3ds!
    static bool install3dsGameFromRomm(
        RommApiClient& api,
        StorageManager& storage,
        const RomDetail& detail,
        const InstallProgressFn& progress,
        std::string& errorOut,
        uint64_t* outInstalledTitleId = nullptr
    );

    // --- Nintendo 3DS Native Save Archive Sync (ARCHIVE_USER_SAVEDATA; optional Azahar .saves.zip compat) ---
    static bool export3dsTitleSaveToZip(
        uint64_t titleId,
        std::vector<uint8_t>& outZipBytes,
        std::string& errorOut,
        FS_MediaType mediaType = MEDIATYPE_SD,
        bool azaharCompatFormat = false,
        int64_t romId = 0,
        const std::string& romTitle = {}
    );

    static bool import3dsTitleSaveFromZip(
        uint64_t titleId,
        const uint8_t* zipData,
        size_t zipLen,
        std::string& errorOut,
        FS_MediaType mediaType = MEDIATYPE_SD
    );

    static SaveSyncOutcome sync3dsTitleSave(
        SaveSyncCoordinator& sync,
        StorageManager& storage,
        const std::string& deviceId,
        const RomDetail& detail,
        uint64_t titleId,
        const std::string& slot,
        FS_MediaType mediaType = MEDIATYPE_SD,
        bool azaharCompatFormat = false
    );

    // --- Nintendo DS First-Class Support (TWiLight Menu++ / nds-bootstrap) ---
    static constexpr uint64_t kTwilightMenuTitleId = 0x0004800453524C41ULL;
    static bool isTwilightMenuInstalled();

    static bool installNdsGameFromRomm(
        RommApiClient& api,
        StorageManager& storage,
        const AppSettings& settings,
        const RomDetail& detail,
        const InstallProgressFn& progress,
        std::string& outInstalledPath,
        std::string& errorOut
    );

    static std::string ndsSavePathForRom(const AppSettings& settings, const std::string& ndsRomPath);
    static bool launchNdsViaTwilightMenu(const std::string& ndsRomPath, std::string& errorOut, const std::string& resolvedSavPath = {});

    static SaveSyncOutcome syncNdsGameSave(
        SaveSyncCoordinator& sync,
        const AppSettings& settings,
        const std::string& deviceId,
        const RomDetail& detail,
        const std::string& ndsRomPath,
        const std::string& slot
    );
};

} // namespace romm3ds
