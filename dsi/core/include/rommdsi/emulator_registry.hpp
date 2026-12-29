#pragma once

#include "romm_types.hpp"
#include <string>
#include <vector>

namespace rommdsi {

enum class LaunchStrategy {
    NdsBootstrapRetail,   // Nintendo DS commercial/retail ROM via nds-bootstrap-release.nds + nds-bootstrap.ini
    DirectArgvDsi,        // Direct chainload .nds in DSi/TWL mode passing argv[1] = romPath
    DirectArgvDsMode,     // Direct chainload .nds switching to DS/NTR mode passing argv[1] = romPath
    NdsBootstrapHomebrew, // Legacy ARM7/DLDI homebrew emulator (e.g. GBARunner2, jEnesisDSPlus) via nds-bootstrap-hb
    SnemuldsShim          // SNES via snemulds-shim.nds (translates standard argv -> TGDS argv for SNEmulDS 0.6d)
};

enum class SaveLayout {
    None,                 // Console has no standard battery SRAM (e.g. Atari 2600/5200/7800/Coleco/Intellivision)
    SubfolderSavesSav,    // <romDir>/saves/<stem>.sav  (nds-bootstrap / TWiLight Menu++ convention)
    AdjacentSav,          // <romDir>/<stem>.sav        (GameYob, nesDS, GBARunner2/3)
    AdjacentSrm,          // <romDir>/<stem>.srm        (SNEmulDS, PicoDriveTWL, jEnesisDSPlus)
    AdjacentEep,          // <romDir>/<stem>.eep        (PokeMini)
    DataDirSav            // sd:/<dataDir>/<stem>.sav   (S8DS, NitroGrafx, NitroSwan, NGPDS)
};

struct BiosRequirement {
    std::string fileName;       // Canonical ROMM firmware filename (e.g. "gba_bios.bin" or "bios.bin")
    std::string destPath;       // Exact path on DSi SD card where the emulator expects it (e.g. "sd:/_gba/bios.bin")
    bool optional = true;
    std::string description;
};

struct EmulatorDescriptor {
    std::string id;                       // Stable ID (e.g. "nds-bootstrap", "gbarunner3", "gameyob", "nesds", ...)
    std::string displayName;              // Human-readable name (e.g. "GameYob DS", "GBARunner3")
    std::string emulatorTag;              // RomM save-sync emulator tag (e.g. "nds-bootstrap", "gameyob", "mgba", ...)
    std::vector<std::string> systemSlugs; // Canonical platform slugs handled by this emulator
    std::vector<std::string> extensions;  // Supported ROM extensions (lowercased with dot, e.g. ".gb", ".gbc")
    std::string romSubdir;                // Subfolder under sd:/roms/ (e.g. "nds", "gba", "gb", "nes", "snes", ...)
    LaunchStrategy strategy = LaunchStrategy::DirectArgvDsi;
    SaveLayout saveLayout = SaveLayout::AdjacentSav;
    std::string saveExtension;            // ".sav", ".srm", ".eep", or ""
    std::string saveDataDir;              // Relative path under sd:/ when SaveLayout::DataDirSav (e.g. "data/s8ds")
    std::vector<std::string> dataDirs;    // Directories created on sd:/ before launching
    // Candidate binary paths checked in order on SD card (first existing wins!)
    std::vector<std::string> binaryCandidates;
    // Companion binaries required alongside the primary launcher (e.g. SNEmulDS.srl next to snemulds-shim.nds)
    std::vector<std::string> companionFiles;
    std::vector<BiosRequirement> biosRequirements;
    bool boostCpu = true;
    bool boostVram = true;
    // Upstream release metadata for the SD Bundle packager & in-app Emulator Manager
    std::string upstreamRepo;             // e.g. "DS-Homebrew/NesDS"
    std::string downloadUrl;              // Direct .nds or .zip release URL
    std::string archiveEntry;             // If downloadUrl is a .zip, which file inside to extract
    std::string installFileName;          // Target filename under sd:/_nds/rommulus/emulators/ (or sd:/_nds/)
    bool installInRootNds = false;        // True for nds-bootstrap-release.nds -> sd:/_nds/
};

struct ResolvedEmulatorLaunch {
    bool ok = false;
    const EmulatorDescriptor* descriptor = nullptr;
    std::string emulatorBinaryPath;       // Resolved .nds path on sd:/
    std::string bootstrapHbPath;          // Populated when strategy == NdsBootstrapHomebrew
    std::string romPath;
    std::string savePath;
    std::vector<std::string> argv;        // argv[0] = binary, argv[1...] = ROM / flags
    std::vector<std::string> mkdirDirs;   // Data/save directories to create before launch
    LaunchStrategy strategy = LaunchStrategy::DirectArgvDsi;
    bool boostCpu = true;
    bool boostVram = true;
    std::string errorMessage;
};

struct EmulatorInstallStatus {
    const EmulatorDescriptor* descriptor = nullptr;
    bool installed = false;
    std::string foundPath;
    bool missingBootstrapHb = false;
};

class EmulatorRegistry {
public:
    static std::string canonicalSystemSlug(const std::string& rawSlug);
    static SystemKind systemKindForSlug(const std::string& rawSlug);
    static bool isPlayablePlatform(const std::string& rawSlug);

    // Full ordered list of all DSi-supported emulators (nds-bootstrap + 16 third-party emulators)
    static const std::vector<EmulatorDescriptor>& allEmulators();

    // All candidate emulators for a given platform slug (in preference order, e.g. GBARunner3 before GBARunner2)
    static std::vector<const EmulatorDescriptor*> emulatorsForPlatform(
        const std::string& rawSlug,
        const AppSettings& settings
    );

    // Primary preferred emulator for a platform (even if not yet installed on SD)
    static const EmulatorDescriptor* primaryEmulatorForPlatform(
        const std::string& rawSlug,
        const AppSettings& settings
    );

    // Supported ROM file extensions for a platform (for archive extraction & local SD scanning)
    static std::vector<std::string> supportedExtensionsForPlatform(const std::string& rawSlug);

    // Default ROM install folder on SD card for a platform (e.g. "sd:/roms/gba", "sd:/roms/nds")
    static std::string romDirectoryForPlatform(const std::string& rawSlug, const AppSettings& settings);

    // Resolves the exact save path for a ROM + emulator (checking existing files across candidate folders first!)
    static std::string resolveSavePath(
        const EmulatorDescriptor& emu,
        const std::string& romPath,
        const AppSettings& settings
    );

    // Maps local SD save paths (e.g. "sd:/roms/nds/saves/NSMB.sav") to RomM's canonical
    // RetroArch-compatible cloud filename ("NSMB.srm") so both RomM's web streaming UI and
    // RomMulus RetroArch containers auto-select the newest DSi save while keeping .sav on SD.
    static std::string cloudSaveFileName(const std::string& localSavePath);

    // Checks which emulators are installed on the SD card right now
    static std::vector<EmulatorInstallStatus> inspectInstalledEmulators(const std::string& sdRoot = "sd:");

    // Finds the first installed binary path for an emulator descriptor (empty if not installed)
    static std::string findInstalledBinary(const EmulatorDescriptor& emu, const std::string& sdRoot = "sd:");

    // Plans the complete launch (picks installed preferred emulator, resolves save path, builds argv & mkdirs)
    static ResolvedEmulatorLaunch planLaunch(
        const std::string& rawSlug,
        const std::string& romPath,
        const AppSettings& settings,
        const std::string& sdRoot = "sd:"
    );

    // Generates the [NDS-BOOTSTRAP] INI keys needed for either retail DS games or homebrew via nds-bootstrap-hb
    static std::vector<std::pair<std::string, std::string>> buildNdsBootstrapIniEntries(
        const std::string& romPath,
        const std::string& savPath,
        const AppSettings& settings,
        bool isHomebrew = false,
        const std::string& homebrewArg = {},
        bool hbDsiMode = false
    );
};

} // namespace rommdsi
