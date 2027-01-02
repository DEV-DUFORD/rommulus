#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/psp_formats.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <cctype>

namespace rommpsp {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string parentDir(const std::string& path) {
    size_t pos = path.rfind('/');
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
}

std::string fileStem(const std::string& path) {
    size_t slash = path.rfind('/');
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.rfind('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string joinRoot(const std::string& root, const std::string& rel) {
    if (rel.empty()) return root;
    if (rel.front() == '/') return root + rel;
    return root + "/" + rel;
}

} // namespace

std::string EmulatorRegistry::canonicalSystemSlug(const std::string& rawSlug) {
    std::string s = toLowerAscii(rawSlug);
    if (s == "psp" || s == "playstation-portable" || s == "playstation portable") return "psp";
    if (s == "psx" || s == "ps1" || s == "ps" || s == "playstation" || s == "psone") return "psx";
    if (s == "gba" || s == "game-boy-advance" || s == "gameboyadvance") return "gba";
    if (s == "gb" || s == "game-boy" || s == "gameboy") return "gb";
    if (s == "gbc" || s == "game-boy-color" || s == "gameboycolor") return "gbc";
    if (s == "nes" || s == "famicom" || s == "fc" || s == "fds" || s == "famicom-disk-system") return "nes";
    if (s == "snes" || s == "sfc" || s == "sfam" || s == "super-nintendo" || s == "super-famicom") return "snes";
    if (s == "n64" || s == "nintendo-64" || s == "nintendo64") return "n64";
    if (s == "genesis" || s == "md" || s == "megadrive" || s == "mega-drive" ||
        s == "genesis-slash-megadrive" || s == "sega-genesis" || s == "sega genesis (mega drive)") return "genesis";
    if (s == "segacd" || s == "sega-cd" || s == "mega-cd" || s == "megacd") return "segacd";
    if (s == "sega32" || s == "sega32x" || s == "32x" || s == "sega-32x") return "sega32x";
    if (s == "sms" || s == "master-system" || s == "sega-master-system") return "sms";
    if (s == "gamegear" || s == "gg" || s == "game-gear" || s == "sega-game-gear") return "gamegear";
    if (s == "tg16" || s == "pce" || s == "pc-engine" || s == "turbografx-16" ||
        s == "turbografx16-slash-pc-engine" || s == "turbografx" || s == "supergrafx") return "tg16";
    if (s == "atari2600" || s == "a2600" || s == "atari-2600") return "atari2600";
    if (s == "atari7800" || s == "a7800" || s == "atari-7800") return "atari7800";
    if (s == "lynx" || s == "atari-lynx" || s == "atarilynx") return "lynx";
    if (s == "wonderswan" || s == "wswan" || s == "ws" || s == "wonderswan-color" || s == "wswanc" || s == "wsc") return "wonderswan";
    if (s == "ngp" || s == "ngpc" || s == "neo-geo-pocket" || s == "neo-geo-pocket-color") return "ngp";
    if (s == "colecovision" || s == "coleco") return "colecovision";
    if (s == "intellivision" || s == "intv") return "intellivision";
    if (s == "arcade" || s == "mame" || s == "fba" || s == "fbneo" || s == "neogeo") return "arcade";
    return s;
}

SystemKind EmulatorRegistry::systemKindForSlug(const std::string& rawSlug) {
    std::string slug = canonicalSystemSlug(rawSlug);
    if (slug == "psp") return SystemKind::NativePsp;
    if (slug == "psx") return SystemKind::NativePsxPops;
    for (const auto& emu : allEmulators()) {
        for (const auto& handled : emu.systemSlugs) {
            if (handled == slug) return SystemKind::ThirdPartyEmulator;
        }
    }
    return SystemKind::Unsupported;
}

bool EmulatorRegistry::isPlayablePlatform(const std::string& rawSlug) {
    return systemKindForSlug(rawSlug) != SystemKind::Unsupported;
}

const std::vector<EmulatorDescriptor>& EmulatorRegistry::allEmulators() {
    static const std::vector<EmulatorDescriptor> kList = {
        // CHD is an install source only; Inferno boots the converted ISO.
        EmulatorDescriptor{
            "psp-native", "PSP Native (CFW Inferno)", "ppsspp",
            {"psp"}, {".iso", ".cso", ".zso", ".dax", ".chd"}, "",
            LaunchStrategy::NativePspIso, SaveLayout::PspSavedataFolder, ".zip", "",
            {"/ISO", "/PSP/SAVEDATA"},
            {}, {}, true, false, "",
            "PSP-Archive/ARK-4", "", "", ""
        },
        // 2. Native PS1 / PSX (Official Sony POPS)
        EmulatorDescriptor{
            "psx-pops", "PS1 Native (Sony POPS)", "pcsx-rearmed",
            {"psx"}, {".pbp", ".bin", ".iso", ".img", ".chd"}, "psx",
            LaunchStrategy::NativePsxPops, SaveLayout::PsxPopsVmp, ".vmp", "",
            {"/PSP/GAME", "/PSP/SAVEDATA"},
            {}, {}, true, false, "",
            "PSP-Archive/ARK-4", "", "", ""
        },
        // 3. GBA — TempGBA4PSP-mod (Full-speed MIPS dynarec, 32MB PSP-1000 safe, native argv[1]!)
        EmulatorDescriptor{
            "tempgba4psp", "TempGBA4PSP-mod (GBA)", "mgba",
            {"gba"}, {".gba", ".agb", ".bin"}, "gba",
            LaunchStrategy::HomebrewArgv, SaveLayout::AdjacentSav, ".sav", "",
            {"/ROMS/gba"},
            {
                "/PSP/GAME/RomMulus/emulators/TempGBA4PSP/EBOOT.PBP",
                "/PSP/GAME/TempGBA4PSP/EBOOT.PBP",
                "/PSP/GAME/TempGBA/EBOOT.PBP"
            },
            {{"gba_bios.bin", "/PSP/GAME/RomMulus/emulators/TempGBA4PSP/gba_bios.bin", false, "GBA BIOS (auto-fetched from RomM)"}},
            false, false, "",
            "phoe-nix/TempGBA4PSP-mod",
            "https://github.com/phoe-nix/TempGBA4PSP-mod/releases/download/20160527/TempGBA4PSP_mod.zip",
            "TempGBA/EBOOT.PBP",
            "/PSP/GAME/RomMulus/emulators/TempGBA4PSP/EBOOT.PBP"
        },
        // 4. Genesis / Mega Drive / SMS / GG / Sega CD / 32X — Standalone PicoDrive v2.05
        EmulatorDescriptor{
            "picodrive-psp", "PicoDrive PSP v2.05", "picodrive",
            {"genesis", "sms", "gamegear", "segacd", "sega32x"},
            {".md", ".gen", ".smd", ".bin", ".sms", ".gg", ".32x", ".cue", ".chd", ".iso"},
            "genesis",
            LaunchStrategy::HomebrewArgv, SaveLayout::EmulatorSubdirSrm, ".srm", "srm",
            {"/ROMS/genesis", "/ROMS/sms", "/ROMS/gamegear", "/ROMS/segacd", "/ROMS/sega32x",
             "/PSP/GAME/RomMulus/emulators/PicoDrive/srm"},
            {
                "/PSP/GAME/RomMulus/emulators/PicoDrive/EBOOT.PBP",
                "/PSP/GAME/PicoDrive/EBOOT.PBP"
            },
            {
                {"bios_CD_U.bin", "/PSP/GAME/RomMulus/emulators/PicoDrive/bios_CD_U.bin", true, "Sega CD USA BIOS"},
                {"bios_CD_E.bin", "/PSP/GAME/RomMulus/emulators/PicoDrive/bios_CD_E.bin", true, "Sega CD Europe BIOS"},
                {"bios_CD_J.bin", "/PSP/GAME/RomMulus/emulators/PicoDrive/bios_CD_J.bin", true, "Sega CD Japan BIOS"}
            },
            false, false, "",
            "irixxxx/picodrive",
            "https://github.com/irixxxx/picodrive/releases/download/v2.05/PicoDrive_psp_2.05-19d4108.zip",
            "PicoDrive/EBOOT.PBP",
            "/PSP/GAME/RomMulus/emulators/PicoDrive/EBOOT.PBP"
        },
        // 5. Nintendo 64 — DaedalusX64 v1.1.8 (MIPS dynarec, native argv[1]!)
        EmulatorDescriptor{
            "daedalusx64", "DaedalusX64 (N64)", "mupen64plus",
            {"n64"}, {".z64", ".n64", ".v64"}, "n64",
            LaunchStrategy::HomebrewArgv, SaveLayout::EmulatorSubdirSav, ".sav", "SaveGames",
            {"/ROMS/n64", "/PSP/GAME/RomMulus/emulators/DaedalusX64/SaveGames"},
            {
                "/PSP/GAME/RomMulus/emulators/DaedalusX64/EBOOT.PBP",
                "/PSP/GAME/DaedalusX64/EBOOT.PBP"
            },
            {}, false, false, "",
            "DaedalusX64/daedalus",
            "https://github.com/DaedalusX64/daedalus/releases/download/1.1.8/DaedalusX64_1_1_8.zip",
            "DaedalusX64/EBOOT.PBP",
            "/PSP/GAME/RomMulus/emulators/DaedalusX64/EBOOT.PBP"
        },
        // 6. GB / GBC — Built-In Gambatte (in-app, zero reboot, instant save sync!)
        EmulatorDescriptor{
            "builtin-gambatte", "Gambatte (Built-In)", "gambatte",
            {"gb", "gbc"}, {".gb", ".gbc", ".sgb"}, "gb",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/gb", "/ROMS/gbc", "/PSP/GAME/RomMulus/bios"},
            {}, {}, true, false, "gambatte",
            "libretro/gambatte-libretro", "", "", ""
        },
        // 7. NES / Famicom — Built-In QuickNES (60 FPS locked on PSP-1000!)
        EmulatorDescriptor{
            "builtin-quicknes", "QuickNES (Built-In)", "quicknes",
            {"nes"}, {".nes", ".unf"}, "nes",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/nes", "/PSP/GAME/RomMulus/bios"},
            {}, {}, true, false, "quicknes",
            "libretro/QuickNES_Core", "", "", ""
        },
        // 8. SNES / Super Famicom — Built-In Snes9x 2005 (32 MB PSP-1000 safe & fast!)
        EmulatorDescriptor{
            "builtin-snes9x2005", "Snes9x 2005 (Built-In)", "snes9x",
            {"snes"}, {".sfc", ".smc", ".fig", ".swc"}, "snes",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/snes", "/PSP/GAME/RomMulus/bios"},
            {}, {}, true, false, "snes9x2005",
            "libretro/snes9x2005", "", "", ""
        },
        // 9. TG-16 / PC Engine — Built-In Beetle PCE Fast
        EmulatorDescriptor{
            "builtin-pce", "Beetle PCE Fast (Built-In)", "mednafen_pce_fast",
            {"tg16"}, {".pce", ".sgx"}, "tg16",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/tg16", "/PSP/GAME/RomMulus/bios"},
            {}, {{"syscard3.pce", "/PSP/GAME/RomMulus/bios/syscard3.pce", true, "PC Engine CD Super System Card"}},
            true, false, "beetle_pce_fast",
            "libretro/beetle-pce-fast-libretro", "", "", ""
        },
        // 10. Atari 2600 — Built-In Stella
        EmulatorDescriptor{
            "builtin-stella", "Stella (Built-In)", "stella",
            {"atari2600"}, {".a26", ".bin"}, "atari2600",
            LaunchStrategy::BuiltinLibretro, SaveLayout::None, "", "",
            {"/ROMS/atari2600"},
            {}, {}, true, false, "stella",
            "libretro/stella-libretro", "", "", ""
        },
        // 11. Atari 7800 — Built-In ProSystem
        EmulatorDescriptor{
            "builtin-prosystem", "ProSystem (Built-In)", "prosystem",
            {"atari7800"}, {".a78", ".bin"}, "atari7800",
            LaunchStrategy::BuiltinLibretro, SaveLayout::None, "", "",
            {"/ROMS/atari7800"},
            {}, {}, true, false, "prosystem",
            "libretro/prosystem-libretro", "", "", ""
        },
        // 12. Atari Lynx — Built-In Handy
        EmulatorDescriptor{
            "builtin-handy", "Handy (Built-In)", "handy",
            {"lynx"}, {".lnx", ".lyx"}, "lynx",
            LaunchStrategy::BuiltinLibretro, SaveLayout::None, "", "",
            {"/ROMS/lynx", "/PSP/GAME/RomMulus/bios"},
            {}, {{"lynxboot.img", "/PSP/GAME/RomMulus/bios/lynxboot.img", true, "Atari Lynx Boot ROM"}},
            true, false, "handy",
            "libretro/libretro-handy", "", "", ""
        },
        // 13. Neo Geo Pocket / Color — Built-In Beetle NeoPop
        EmulatorDescriptor{
            "builtin-ngp", "Beetle NeoPop (Built-In)", "mednafen_ngp",
            {"ngp"}, {".ngp", ".ngc", ".npc"}, "ngp",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/ngp"},
            {}, {}, true, false, "mednafen_ngp",
            "libretro/beetle-ngp-libretro", "", "", ""
        },
        // 14. WonderSwan / Color — Built-In Beetle WonderSwan
        EmulatorDescriptor{
            "builtin-wswan", "Beetle WonderSwan (Built-In)", "mednafen_wswan",
            {"wonderswan"}, {".ws", ".wsc", ".pc2"}, "wonderswan",
            LaunchStrategy::BuiltinLibretro, SaveLayout::AdjacentSrm, ".srm", "",
            {"/ROMS/wonderswan"},
            {}, {}, true, false, "mednafen_wswan",
            "libretro/beetle-wswan-libretro", "", "", ""
        }
    };
    return kList;
}

std::vector<const EmulatorDescriptor*> EmulatorRegistry::emulatorsForPlatform(
    const std::string& rawSlug,
    const AppSettings& settings
) {
    std::string slug = canonicalSystemSlug(rawSlug);
    std::vector<const EmulatorDescriptor*> out;
    for (const auto& emu : allEmulators()) {
        for (const auto& handled : emu.systemSlugs) {
            if (handled == slug) {
                out.push_back(&emu);
                break;
            }
        }
    }
    if (slug == "gba" && !settings.preferStandaloneGba && out.size() >= 2) {
        std::reverse(out.begin(), out.end());
    }
    if ((slug == "genesis" || slug == "sms" || slug == "gamegear" || slug == "segacd" || slug == "sega32x") &&
        !settings.preferStandaloneGenesis && out.size() >= 2) {
        std::reverse(out.begin(), out.end());
    }
    if (slug == "nes" && !settings.preferQuickNes && out.size() >= 2) {
        std::reverse(out.begin(), out.end());
    }
    return out;
}

const EmulatorDescriptor* EmulatorRegistry::primaryEmulatorForPlatform(
    const std::string& rawSlug,
    const AppSettings& settings
) {
    auto list = emulatorsForPlatform(rawSlug, settings);
    return list.empty() ? nullptr : list.front();
}

std::vector<std::string> EmulatorRegistry::supportedExtensionsForPlatform(const std::string& rawSlug) {
    std::string slug = canonicalSystemSlug(rawSlug);
    std::vector<std::string> exts;
    for (const auto& emu : allEmulators()) {
        bool handles = false;
        for (const auto& h : emu.systemSlugs) {
            if (h == slug) { handles = true; break; }
        }
        if (!handles) continue;
        for (const auto& e : emu.extensions) {
            if (std::find(exts.begin(), exts.end(), e) == exts.end()) exts.push_back(e);
        }
    }
    return exts;
}

std::string EmulatorRegistry::romDirectoryForPlatform(const std::string& rawSlug, const AppSettings& settings) {
    std::string slug = canonicalSystemSlug(rawSlug);
    if (slug == "psp") return settings.pspIsoDir;
    if (slug == "psx") return settings.psxGamesDir;
    return settings.romsRootDir + "/" + slug;
}

std::string EmulatorRegistry::resolveSavePath(
    const EmulatorDescriptor& emu,
    const std::string& romPath,
    const AppSettings& settings,
    const std::string& discId
) {
    std::string root = settings.storageRoot.empty() ? "ms0:" : settings.storageRoot;
    std::string dir = parentDir(romPath);
    std::string stem = fileStem(romPath);

    switch (emu.saveLayout) {
        case SaveLayout::None:
            return "";
        case SaveLayout::PspSavedataFolder:
            return root + "/PSP/SAVEDATA";
        case SaveLayout::PsxPopsVmp: {
            std::string normId = normalizeSonyDiscId(discId);
            if (normId.empty()) return "";
            return root + "/PSP/SAVEDATA/" + normId + "/SCEVMC0.VMP";
        }
        case SaveLayout::AdjacentSrm: {
            std::string adj = dir + "/" + stem + ".srm";
            if (StorageManager::fileExists(adj)) return adj;
            std::string raSave = root + "/PSP/RETROARCH/SAVEFILES/" + stem + ".srm";
            if (emu.isRetroArchCore && StorageManager::fileExists(raSave)) return raSave;
            return adj;
        }
        case SaveLayout::AdjacentSav: {
            return dir + "/" + stem + ".sav";
        }
        case SaveLayout::EmulatorSubdirSrm: {
            std::string emuBin = findInstalledBinary(emu, root);
            std::string emuDir = emuBin.empty()
                ? (root + "/PSP/GAME/RomMulus/emulators/PicoDrive")
                : parentDir(emuBin);
            return emuDir + "/" + emu.saveSubdir + "/" + stem + ".srm";
        }
        case SaveLayout::EmulatorSubdirSav: {
            std::string emuBin = findInstalledBinary(emu, root);
            std::string emuDir = emuBin.empty()
                ? (root + "/PSP/GAME/RomMulus/emulators/DaedalusX64")
                : parentDir(emuBin);
            return emuDir + "/" + emu.saveSubdir + "/" + stem + ".sav";
        }
    }
    return "";
}

std::string EmulatorRegistry::cloudSaveFileName(
    const EmulatorDescriptor& emu,
    const std::string& localSavePath,
    const std::string& romPath,
    const std::string& discId
) {
    if (emu.saveLayout == SaveLayout::PspSavedataFolder) {
        std::string norm = normalizeSonyDiscId(discId);
        return (norm.empty() ? fileStem(romPath) : norm) + ".zip";
    }
    if (emu.saveLayout == SaveLayout::PsxPopsVmp) {
        std::string name = normalizeSonyDiscId(discId);
        return (name.empty() ? fileStem(romPath) : name) + ".srm";
    }
    std::string stem = fileStem(localSavePath.empty() ? romPath : localSavePath);
    return stem + ".srm";
}

std::string EmulatorRegistry::findInstalledBinary(const EmulatorDescriptor& emu, const std::string& storageRoot) {
    if (emu.isBuiltInHardware) return "<native-cfw>";
    for (const auto& rel : emu.binaryCandidates) {
        std::string full = joinRoot(storageRoot, rel);
        if (StorageManager::fileExists(full)) return full;
    }
    return "";
}

std::vector<EmulatorInstallStatus> EmulatorRegistry::inspectInstalledEmulators(const std::string& storageRoot) {
    std::vector<EmulatorInstallStatus> out;
    const auto& all = allEmulators();
    out.reserve(all.size());
    for (const auto& emu : all) {
        EmulatorInstallStatus st;
        st.descriptor = &emu;
        st.foundPath = findInstalledBinary(emu, storageRoot);
        st.installed = !st.foundPath.empty();
        out.push_back(std::move(st));
    }
    return out;
}

ResolvedEmulatorLaunch EmulatorRegistry::planLaunch(
    const std::string& rawSlug,
    const std::string& romPath,
    const AppSettings& settings,
    const std::string& discId
) {
    ResolvedEmulatorLaunch plan;
    plan.romPath = romPath;
    std::string root = settings.storageRoot.empty() ? "ms0:" : settings.storageRoot;

    auto candidates = emulatorsForPlatform(rawSlug, settings);
    if (candidates.empty()) {
        plan.errorMessage = "Unsupported platform on PSP: " + rawSlug;
        return plan;
    }
    if (candidates.front()->strategy == LaunchStrategy::NativePspIso) {
        const auto dot = romPath.rfind('.');
        const auto ext = dot == std::string::npos ? "" : toLowerAscii(romPath.substr(dot));
        const auto& extensions = candidates.front()->extensions;
        if (ext == ".chd" || std::find(extensions.begin(), extensions.end(), ext) == extensions.end()) {
            plan.errorMessage = "PSP launch requires ISO, CSO, ZSO or DAX";
            return plan;
        }
    }

    const EmulatorDescriptor* chosen = nullptr;
    std::string chosenBin;
    for (const auto* emu : candidates) {
        std::string bin = findInstalledBinary(*emu, root);
        if (bin.empty()) continue;
        // TempGBA4PSP requires gba_bios.bin; if missing and RetroArch gpSP (HLE BIOS) is available, prefer gpSP!
        if (emu->id == "tempgba4psp" && candidates.size() > 1) {
            std::string biosPath = parentDir(bin) + "/gba_bios.bin";
            if (!StorageManager::fileExists(biosPath)) {
                if (!chosen) { chosen = emu; chosenBin = bin; }
                continue;
            }
        }
        chosen = emu;
        chosenBin = bin;
        break;
    }
    if (!chosen) {
        plan.descriptor = candidates.front();
        plan.errorMessage = "Emulator not installed: " + candidates.front()->displayName +
                            " (open Settings -> Emulator Manager)";
        return plan;
    }

    plan.descriptor = chosen;
    plan.strategy = chosen->strategy;
    plan.emulatorBinaryPath = chosen->isBuiltInHardware ? "" : chosenBin;
    plan.discId = normalizeSonyDiscId(discId);
    plan.isDirectorySave = (chosen->saveLayout == SaveLayout::PspSavedataFolder);
    plan.savePath = resolveSavePath(*chosen, romPath, settings, plan.discId);

    for (const auto& d : chosen->dataDirs) {
        plan.mkdirDirs.push_back(joinRoot(root, d));
    }
    // POPS must create the per-disc directory and both cards itself on first boot.
    if (!plan.savePath.empty() && !plan.isDirectorySave && chosen->saveLayout != SaveLayout::PsxPopsVmp) {
        std::string sp = parentDir(plan.savePath);
        if (!sp.empty()) plan.mkdirDirs.push_back(sp);
    }

    if (chosen->strategy == LaunchStrategy::NativePspIso) {
        plan.argv = {"disc0:/PSP_GAME/SYSDIR/EBOOT.BIN"};
        plan.ok = true;
    } else if (chosen->strategy == LaunchStrategy::NativePsxPops) {
        plan.argv = {romPath};
        plan.ok = true;
    } else if (chosen->strategy == LaunchStrategy::BuiltinLibretro) {
        plan.argv = {chosen->builtinCoreId, romPath};
        plan.ok = true;
    } else {
        plan.argv = {chosenBin, romPath};
        plan.ok = true;
    }
    return plan;
}

} // namespace rommpsp
