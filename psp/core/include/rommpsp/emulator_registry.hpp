#pragma once

#include "romm_types.hpp"
#include <string>
#include <vector>

namespace rommpsp {

enum class LaunchStrategy {
    NativePspIso,          // CFW SystemControl Inferno ISO/CSO/ZSO boot (apitype 0x123 / 0x125)
    NativePsxPops,         // Official Sony hardware POPS EBOOT.PBP boot (apitype 0x144 / 0x155)
    BuiltinLibretro,       // Statically linked in-app libretro core (zero reboot, instant cloud save sync!)
    HomebrewArgv           // Standalone MIPS-dynarec PSP emulator EBOOT.PBP with argv[1] = romPath
};

enum class SaveLayout {
    None,                  // Console has no standard battery SRAM
    PspSavedataFolder,     // ms0:/PSP/SAVEDATA/<DISC_ID>* folder (zipped for cloud sync)
    PsxPopsVmp,            // ms0:/PSP/SAVEDATA/<DISC_ID>/SCEVMC0.VMP
    AdjacentSrm,           // <romDir>/<stem>.srm (Built-in libretro cores)
    AdjacentSav,           // <romDir>/<stem>.sav (TempGBA4PSP-mod)
    EmulatorSubdirSrm,     // <emuDir>/<saveSubdir>/<stem>.srm (PicoDrive PSP srm/)
    EmulatorSubdirSav      // <emuDir>/<saveSubdir>/<stem>.sav (DaedalusX64 SaveGames/)
};

struct BiosRequirement {
    std::string fileName;       // Canonical RomM firmware filename (e.g. "gba_bios.bin", "syscard3.pce")
    std::string destPath;       // Exact path on Memory Stick relative to storageRoot (e.g. "/PSP/RETROARCH/SYSTEM/syscard3.pce")
    bool optional = true;
    std::string description;
};

struct EmulatorDescriptor {
    std::string id;                       // Stable ID (e.g. "psp-native", "psx-pops", "tempgba4psp", "picodrive", ...)
    std::string displayName;              // Human-readable name
    std::string emulatorTag;              // RomM save-sync emulator tag (e.g. "ppsspp", "pcsx-rearmed", "mgba", "snes9x", ...)
    std::vector<std::string> systemSlugs; // Canonical platform slugs handled by this emulator
    std::vector<std::string> extensions;  // Supported ROM extensions (lowercased with dot)
    std::string romSubdir;                // Subfolder under ms0:/ROMS/ (unused for NativePspIso -> ms0:/ISO)
    LaunchStrategy strategy = LaunchStrategy::HomebrewArgv;
    SaveLayout saveLayout = SaveLayout::AdjacentSrm;
    std::string saveExtension;            // ".srm", ".sav", ".zip", ".vmp", or ""
    std::string saveSubdir;               // Used when SaveLayout::EmulatorSubdirSav
    std::vector<std::string> dataDirs;    // Directories created on storageRoot before launch
    // Candidate EBOOT.PBP / *_libretro.PBP paths relative to storageRoot (first existing wins!)
    std::vector<std::string> binaryCandidates;
    std::vector<BiosRequirement> biosRequirements;
    bool isBuiltInHardware = false;       // True for Native PSP/POPS & Built-in static libretro cores
    bool isRetroArchCore = false;         // True for external RetroArch *_libretro.PBP cores (unused now)
    std::string builtinCoreId;            // Populated for LaunchStrategy::BuiltinLibretro (e.g. "gambatte")
    // Upstream metadata for MS Bundle packager & in-app Emulator Manager
    std::string upstreamRepo;
    std::string downloadUrl;
    std::string archiveEntry;             // If downloadUrl is an archive, entry inside to extract
    std::string installRelPath;           // Target path relative to storageRoot
};

struct ResolvedEmulatorLaunch {
    bool ok = false;
    const EmulatorDescriptor* descriptor = nullptr;
    std::string emulatorBinaryPath;       // Resolved EBOOT.PBP / *_libretro.PBP path (empty for NativePspIso)
    std::string romPath;
    std::string savePath;                 // File path OR SAVEDATA root dir (when isDirectorySave == true)
    std::string discId;                   // PARAM.SFO DISC_ID for PSP/PSX titles
    bool isDirectorySave = false;
    std::vector<std::string> argv;        // argv[0] = binary, argv[1] = ROM
    std::vector<std::string> mkdirDirs;   // Data/save directories to create before launch
    LaunchStrategy strategy = LaunchStrategy::HomebrewArgv;
    std::string errorMessage;
};

struct EmulatorInstallStatus {
    const EmulatorDescriptor* descriptor = nullptr;
    bool installed = false;
    std::string foundPath;
};

class EmulatorRegistry {
public:
    static std::string canonicalSystemSlug(const std::string& rawSlug);
    static SystemKind systemKindForSlug(const std::string& rawSlug);
    static bool isPlayablePlatform(const std::string& rawSlug);

    // Full ordered list of all PSP-supported launchers/emulators
    static const std::vector<EmulatorDescriptor>& allEmulators();

    // Candidate emulators for a platform in preference order
    static std::vector<const EmulatorDescriptor*> emulatorsForPlatform(
        const std::string& rawSlug,
        const AppSettings& settings
    );

    static const EmulatorDescriptor* primaryEmulatorForPlatform(
        const std::string& rawSlug,
        const AppSettings& settings
    );

    static std::vector<std::string> supportedExtensionsForPlatform(const std::string& rawSlug);

    // Default ROM install folder on Memory Stick for a platform
    static std::string romDirectoryForPlatform(const std::string& rawSlug, const AppSettings& settings);

    // Resolves local save path (file path or SAVEDATA root dir for PSP)
    static std::string resolveSavePath(
        const EmulatorDescriptor& emu,
        const std::string& romPath,
        const AppSettings& settings,
        const std::string& discId = {}
    );

    // Canonical cloud save filename (e.g. "Game.srm" for RetroArch/TempGBA, "ULUS10505.zip" for PSP SAVEDATA)
    static std::string cloudSaveFileName(
        const EmulatorDescriptor& emu,
        const std::string& localSavePath,
        const std::string& romPath,
        const std::string& discId = {}
    );

    static std::vector<EmulatorInstallStatus> inspectInstalledEmulators(const std::string& storageRoot = "ms0:");
    static std::string findInstalledBinary(const EmulatorDescriptor& emu, const std::string& storageRoot = "ms0:");

    static ResolvedEmulatorLaunch planLaunch(
        const std::string& rawSlug,
        const std::string& romPath,
        const AppSettings& settings,
        const std::string& discId = {}
    );
};

} // namespace rommpsp
