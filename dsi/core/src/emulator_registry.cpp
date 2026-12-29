#include "rommdsi/emulator_registry.hpp"
#include "rommdsi/storage.hpp"

#include <algorithm>
#include <cctype>
#include <dirent.h>

namespace rommdsi {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string stripExtension(const std::string& pathOrName) {
    size_t slash = pathOrName.rfind('/');
    std::string base = (slash == std::string::npos) ? pathOrName : pathOrName.substr(slash + 1);
    size_t dot = base.rfind('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string parentDir(const std::string& path) {
    size_t slash = path.rfind('/');
    if (slash == std::string::npos) return {};
    return path.substr(0, slash);
}

std::string joinSdRoot(const std::string& sdRoot, const std::string& relPath) {
    if (relPath.empty()) return sdRoot;
    if (relPath.rfind("sd:/", 0) == 0 || relPath.rfind("fat:/", 0) == 0) {
        if (sdRoot == "sd:") return relPath;
        size_t colon = relPath.find(':');
        return sdRoot + relPath.substr(colon + 1);
    }
    std::string root = sdRoot;
    while (!root.empty() && root.back() == '/') root.pop_back();
    if (relPath.front() == '/') return root + relPath;
    return root + "/" + relPath;
}

std::string findCaseInsensitiveFile(const std::string& dir, const std::string& fileName) {
    std::string exact = dir + "/" + fileName;
    if (StorageManager::fileExists(exact)) return exact;
    std::string wantLow = toLowerAscii(fileName);
    DIR* d = opendir(dir.c_str());
    if (!d) return {};
    std::string found;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        std::string name(ent->d_name);
        if (toLowerAscii(name) == wantLow) {
            found = dir + "/" + name;
            break;
        }
    }
    closedir(d);
    return found;
}

std::string findBootstrapHbBinary(const std::string& sdRoot) {
    static const char* kCandidates[] = {
        "/_nds/nds-bootstrap-hb-release.nds",
        "/_nds/rommulus/emulators/nds-bootstrap-hb-release.nds",
        "/_nds/nds-bootstrap-hb-nightly.nds",
    };
    for (const char* rel : kCandidates) {
        std::string full = joinSdRoot(sdRoot, rel);
        if (StorageManager::fileExists(full)) return full;
    }
    return {};
}

std::string toTwlPath(const std::string& p) {
    if (p.rfind("sdmc:/", 0) == 0) return "sd:/" + p.substr(6);
    if (p.rfind("sd:/", 0) == 0 || p.rfind("fat:/", 0) == 0) return p;
    if (!p.empty() && p.front() == '/') return "sd:" + p;
    return p;
}

} // namespace

std::string EmulatorRegistry::canonicalSystemSlug(const std::string& rawSlug) {
    std::string s = toLowerAscii(rawSlug);
    if (s == "nds" || s == "ds" || s == "nintendo-ds" || s == "dsi" || s == "dsiware") return "nds";
    if (s == "gba" || s == "game-boy-advance" || s == "gameboy-advance") return "gba";
    if (s == "gb" || s == "game-boy" || s == "gameboy" || s == "sgb") return "gb";
    if (s == "gbc" || s == "game-boy-color" || s == "gameboy-color") return "gbc";
    if (s == "nes" || s == "famicom" || s == "fc" || s == "nintendo-entertainment-system") return "nes";
    if (s == "fds" || s == "famicom-disk-system") return "fds";
    if (s == "snes" || s == "sfam" || s == "sfc" || s == "super-nintendo" || s == "super-famicom") return "snes";
    if (s == "genesis" || s == "megadrive" || s == "mega-drive" || s == "md" || s == "genesis-slash-megadrive" ||
        s == "sega-genesis" || s == "sega-mega-drive") return "genesis";
    if (s == "sms" || s == "master-system" || s == "sega-master-system" || s == "mastersystem") return "sms";
    if (s == "gamegear" || s == "gg" || s == "game-gear" || s == "sega-game-gear") return "gamegear";
    if (s == "sg1000" || s == "sg-1000" || s == "sega-sg-1000") return "sg-1000";
    if (s == "tg16" || s == "pce" || s == "pc-engine" || s == "turbografx-16" || s == "turbografx16" ||
        s == "turbografx-16-slash-pc-engine" || s == "pcengine") return "tg16";
    if (s == "atari2600" || s == "a26" || s == "atari-2600" || s == "2600") return "atari2600";
    if (s == "atari5200" || s == "a52" || s == "atari-5200" || s == "5200") return "atari5200";
    if (s == "atari7800" || s == "a78" || s == "atari-7800" || s == "7800") return "atari7800";
    if (s == "colecovision" || s == "coleco" || s == "col") return "colecovision";
    if (s == "intellivision" || s == "intv" || s == "int") return "intellivision";
    if (s == "wonderswan" || s == "ws" || s == "wonderswan-color" || s == "wsc") return "wonderswan";
    if (s == "ngp" || s == "ngpc" || s == "neo-geo-pocket" || s == "neo-geo-pocket-color" ||
        s == "neogeopocket" || s == "neogeopocketcolor") return "ngp";
    if (s == "pokemini" || s == "pokemon-mini" || s == "pokemonmini") return "pokemini";
    return s;
}

static void appendDescriptor(std::vector<EmulatorDescriptor>& reg, EmulatorDescriptor&& d) __attribute__((noinline));
static void appendDescriptor(std::vector<EmulatorDescriptor>& reg, EmulatorDescriptor&& d) {
    reg.push_back(std::move(d));
}

const std::vector<EmulatorDescriptor>& EmulatorRegistry::allEmulators() {
    // Build incrementally (instead of a giant braced initializer_list) so DSi ARM9's 9.6 KB DTCM stack
    // never materializes 18 EmulatorDescriptor temporaries simultaneously!
    static const std::vector<EmulatorDescriptor> kRegistry = []() {
        std::vector<EmulatorDescriptor> reg;
        reg.reserve(18);
        auto add = [&](EmulatorDescriptor&& d) { appendDescriptor(reg, std::move(d)); };
        // 1. Nintendo DS (First-class native launch via nds-bootstrap with QUIT_PATH back to RomMulus)
        add(EmulatorDescriptor{
            "nds-bootstrap",
            "nds-bootstrap",
            "nds-bootstrap",
            {"nds"},
            {".nds", ".dsi", ".srl"},
            "nds",
            LaunchStrategy::NdsBootstrapRetail,
            SaveLayout::SubfolderSavesSav,
            ".sav",
            "",
            {"_nds", "_nds/nds-bootstrap", "roms/nds", "roms/nds/saves"},
            {
                "/_nds/nds-bootstrap-release.nds",
                "/_nds/rommulus/emulators/nds-bootstrap-release.nds",
                "/_nds/nds-bootstrap-nightly.nds",
            },
            {},
            {},
            true,
            true,
            "DS-Homebrew/nds-bootstrap",
            "https://github.com/DS-Homebrew/nds-bootstrap/releases/latest/download/nds-bootstrap.zip",
            "nds-bootstrap-release.nds",
            "nds-bootstrap-release.nds",
            true
        });

        // 2. Game Boy Advance — GBARunner3 (preferred when installed: direct argv, DSi native SD!)
        add(EmulatorDescriptor{
            "gbarunner3",
            "GBARunner3",
            "gbarunner",
            {"gba"},
            {".gba", ".agb"},
            "gba",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::AdjacentSav,
            ".sav",
            "",
            {"_gba", "roms/gba"},
            {
                "/_nds/rommulus/emulators/GBARunner3.nds",
                "/_nds/TWiLightMenu/emulators/GBARunner3.nds",
                "/_nds/GBARunner3.nds",
            },
            {},
            {{"gba_bios.bin", "sd:/_gba/bios.bin", true, "GBA BIOS (recommended for compatibility)"}},
            true,
            true,
            "Gericom/GBARunner3",
            "",
            "",
            "GBARunner3.nds",
            false
        });

        // 3. Game Boy Advance — GBARunner2 DSi (boots cleanly via nds-bootstrap-hb on DSi SD)
        add(EmulatorDescriptor{
            "gbarunner2",
            "GBARunner2 (DSi)",
            "gbarunner",
            {"gba"},
            {".gba", ".agb"},
            "gba",
            LaunchStrategy::NdsBootstrapHomebrew,
            SaveLayout::AdjacentSav,
            ".sav",
            "",
            {"_gba", "roms/gba"},
            {
                "/_nds/rommulus/emulators/GBARunner2_arm7dldi_dsi.nds",
                "/_nds/GBARunner2_arm7dldi_dsi.nds",
                "/_nds/TWiLightMenu/emulators/GBARunner2_arm7dldi_dsi.nds",
            },
            {"GBARunner2_arm7dldi_nodsp_dsi.nds"},
            {{"gba_bios.bin", "sd:/_gba/bios.bin", true, "GBA BIOS (improves compatibility)"}},
            true,
            false,
            "DS-Homebrew/TWiLightMenu (GBARunner2 DSi)",
            "https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/f40a056d1af930adbda52850f41ef9fd3f16a059/7zfile/DSi%20-%20SD%20card%20users/_nds/GBARunner2_arm7dldi_dsi.nds",
            "",
            "GBARunner2_arm7dldi_dsi.nds",
            false
        });

        // 4. Game Boy & Game Boy Color — GameYob DS (direct argv, native DSi SD, auto .sav)
        add(EmulatorDescriptor{
            "gameyob",
            "GameYob DS",
            "gameyob",
            {"gb", "gbc"},
            {".gb", ".gbc", ".sgb"},
            "gb",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::AdjacentSav,
            ".sav",
            "",
            {"roms/gb", "roms/gbc"},
            {
                "/_nds/rommulus/emulators/gameyob.nds",
                "/_nds/TWiLightMenu/emulators/gameyob.nds",
                "/_nds/gameyob.nds",
            },
            {},
            {{"gbc_bios.bin", "sd:/gbc_bios.bin", true, "GBC Boot ROM (optional palettes)"}},
            true,
            true,
            "DS-Homebrew/TWiLightMenu (GameYob DSi)",
            "https://raw.githubusercontent.com/DS-Homebrew/TWiLightMenu/f40a056d1af930adbda52850f41ef9fd3f16a059/7zfile/Virtual%20Console%20(DSi%20or%20Flashcard)/_nds/TWiLightMenu/emulators/gameyob.nds",
            "",
            "gameyob.nds",
            false
        });

        // 5. NES / Famicom / FDS — DS-Homebrew nesDS (direct argv, native DSi SD, auto .sav)
        add(EmulatorDescriptor{
            "nesds",
            "nesDS",
            "nesds",
            {"nes", "fds"},
            {".nes", ".fds"},
            "nes",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::AdjacentSav,
            ".sav",
            "",
            {"roms/nes"},
            {
                "/_nds/rommulus/emulators/nesDS.nds",
                "/_nds/TWiLightMenu/emulators/nesds.nds",
                "/_nds/TWiLightMenu/emulators/nesDS.nds",
            },
            {},
            {{"disksys.rom", "sd:/disksys.rom", true, "Famicom Disk System BIOS"}},
            true,
            true,
            "DS-Homebrew/NesDS",
            "https://github.com/DS-Homebrew/NesDS/releases/latest/download/nesDS.nds",
            "",
            "nesDS.nds",
            false
        });

        // 6. SNES / Super Famicom — SNEmulDS 0.6d via snemulds-shim (standard argv -> TGDS TWL)
        add(EmulatorDescriptor{
            "snemulds",
            "SNEmulDS (Shim)",
            "snemulds",
            {"snes"},
            {".sfc", ".smc"},
            "snes",
            LaunchStrategy::SnemuldsShim,
            SaveLayout::AdjacentSrm,
            ".srm",
            "",
            {"roms/snes"},
            {
                "/_nds/rommulus/emulators/snemulds-shim.nds",
                "/_nds/TWiLightMenu/emulators/snemulds-shim.nds",
            },
            {"SNEmulDS.srl", "SNEmulDS.nds"},
            {},
            true,
            true,
            "Sanrax/snemulds-shim",
            "https://github.com/Sanrax/snemulds-shim/releases/latest/download/snemulds-shim.nds",
            "",
            "snemulds-shim.nds",
            false
        });

        // 7. Sega Genesis / Mega Drive — PicoDriveTWL (BlocksDS native DSi SD, direct argv, >4MB ROMs!)
        add(EmulatorDescriptor{
            "picodrivetwl",
            "PicoDriveTWL",
            "picodrive",
            {"genesis"},
            {".md", ".gen", ".smd", ".bin"},
            "genesis",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::AdjacentSrm,
            ".srm",
            "",
            {"roms/genesis"},
            {
                "/_nds/rommulus/emulators/PicoDriveTWL.nds",
                "/_nds/TWiLightMenu/emulators/PicoDriveTWL.nds",
            },
            {},
            {},
            true,
            true,
            "DS-Homebrew/PicoDriveTWL",
            "https://github.com/DS-Homebrew/PicoDriveTWL/releases/download/v2.1.0/PicoDriveTWL.nds",
            "",
            "PicoDriveTWL.nds",
            false
        });

        // 8. Sega Genesis / Mega Drive — jEnesisDSPlus (alternative via nds-bootstrap-hb)
        add(EmulatorDescriptor{
            "jenesisds",
            "jEnesisDSPlus",
            "jenesisds",
            {"genesis"},
            {".md", ".gen", ".bin"},
            "genesis",
            LaunchStrategy::NdsBootstrapHomebrew,
            SaveLayout::AdjacentSrm,
            ".srm",
            "",
            {"roms/genesis"},
            {
                "/_nds/rommulus/emulators/jEnesisDSPlus.nds",
                "/_nds/TWiLightMenu/emulators/jEnesisDSPlus.nds",
            },
            {},
            {},
            true,
            false,
            "DS-Homebrew/jEnesisDSPlus",
            "https://github.com/DS-Homebrew/jEnesisDSPlus/releases/latest/download/jEnesisDSPlus.nds",
            "",
            "jEnesisDSPlus.nds",
            false
        });

        // 9. Sega Master System / Game Gear / SG-1000 — S8DS (direct argv, sd:/data/s8ds saves)
        add(EmulatorDescriptor{
            "s8ds",
            "S8DS",
            "s8ds",
            {"sms", "gamegear", "sg-1000"},
            {".sms", ".gg", ".sg"},
            "sms",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::DataDirSav,
            ".sav",
            "data/s8ds",
            {"data/s8ds", "roms/sms", "roms/gg"},
            {
                "/_nds/rommulus/emulators/S8DS.nds",
                "/_nds/TWiLightMenu/emulators/S8DS.nds",
            },
            {},
            {},
            true,
            true,
            "FluBBaOfWard/S8DS",
            "https://github.com/FluBBaOfWard/S8DS/releases/latest/download/S8DS.zip",
            "S8DS.nds",
            "S8DS.nds",
            false
        });

        // 10. TurboGrafx-16 / PC Engine — NitroGrafx (direct argv, sd:/data/NitroGrafx)
        add(EmulatorDescriptor{
            "nitrografx",
            "NitroGrafx",
            "nitrografx",
            {"tg16"},
            {".pce"},
            "tg16",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::DataDirSav,
            ".sav",
            "data/NitroGrafx",
            {"data/NitroGrafx", "roms/tg16"},
            {
                "/_nds/rommulus/emulators/NitroGrafx.nds",
                "/_nds/TWiLightMenu/emulators/NitroGrafx.nds",
            },
            {},
            {{"syscard3.pce", "sd:/data/NitroGrafx/syscard3.pce", true, "PC Engine CD System Card 3"}},
            true,
            true,
            "FluBBaOfWard/NitroGrafx",
            "https://github.com/FluBBaOfWard/NitroGrafx/releases/download/v0.9.2/NitroGrafx0_9_2.zip",
            "NitroGrafx.nds",
            "NitroGrafx.nds",
            false
        });

        // 11. WonderSwan / WonderSwan Color — NitroSwan
        add(EmulatorDescriptor{
            "nitroswan",
            "NitroSwan",
            "nitroswan",
            {"wonderswan"},
            {".ws", ".wsc"},
            "ws",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::DataDirSav,
            ".sav",
            "data/nitroswan",
            {"data/nitroswan", "roms/ws"},
            {
                "/_nds/rommulus/emulators/NitroSwan.nds",
                "/_nds/TWiLightMenu/emulators/NitroSwan.nds",
            },
            {},
            {},
            true,
            true,
            "FluBBaOfWard/NitroSwan",
            "https://github.com/FluBBaOfWard/NitroSwan/releases/latest/download/NitroSwan.zip",
            "NitroSwan.nds",
            "NitroSwan.nds",
            false
        });

        // 12. Neo Geo Pocket / Color — NGPDS
        add(EmulatorDescriptor{
            "ngpds",
            "NGPDS",
            "ngpds",
            {"ngp"},
            {".ngp", ".ngc"},
            "ngp",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::DataDirSav,
            ".sav",
            "data/ngpds",
            {"data/ngpds", "roms/ngp"},
            {
                "/_nds/rommulus/emulators/NGPDS.nds",
                "/_nds/TWiLightMenu/emulators/NGPDS.nds",
            },
            {},
            {},
            true,
            true,
            "FluBBaOfWard/NGPDS",
            "https://github.com/FluBBaOfWard/NGPDS/releases/latest/download/NGPDS.zip",
            "NGPDS.nds",
            "NGPDS.nds",
            false
        });

        // 13. Atari 2600 — StellaDS
        add(EmulatorDescriptor{
            "stellads",
            "StellaDS",
            "stellads",
            {"atari2600"},
            {".a26", ".bin"},
            "a26",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::None,
            "",
            "",
            {"roms/a26"},
            {
                "/_nds/rommulus/emulators/StellaDS.nds",
                "/_nds/TWiLightMenu/emulators/StellaDS.nds",
            },
            {},
            {},
            true,
            true,
            "wavemotion-dave/StellaDS",
            "https://github.com/wavemotion-dave/StellaDS/releases/latest/download/StellaDS.nds",
            "",
            "StellaDS.nds",
            false
        });

        // 14. Atari 5200 — A5200DS (v4.0+ universal DS/DSi build)
        add(EmulatorDescriptor{
            "a5200ds",
            "A5200DS",
            "a5200ds",
            {"atari5200"},
            {".a52", ".bin"},
            "a52",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::None,
            "",
            "",
            {"roms/a52"},
            {
                "/_nds/rommulus/emulators/A5200DS.nds",
                "/_nds/rommulus/emulators/A5200DSi.nds",
                "/_nds/TWiLightMenu/emulators/A5200DS.nds",
                "/_nds/TWiLightMenu/emulators/A5200DSi.nds",
            },
            {},
            {{"5200.rom", "sd:/roms/bios/5200.rom", true, "Atari 5200 BIOS"}},
            true,
            true,
            "wavemotion-dave/A5200DS",
            "https://github.com/wavemotion-dave/A5200DS/releases/latest/download/A5200DS.nds",
            "",
            "A5200DS.nds",
            false
        });

        // 15. Atari 7800 — A7800DS
        add(EmulatorDescriptor{
            "a7800ds",
            "A7800DS",
            "a7800ds",
            {"atari7800"},
            {".a78"},
            "a78",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::None,
            "",
            "",
            {"roms/a78"},
            {
                "/_nds/rommulus/emulators/A7800DS.nds",
                "/_nds/TWiLightMenu/emulators/A7800DS.nds",
            },
            {},
            {},
            true,
            true,
            "wavemotion-dave/A7800DS",
            "https://github.com/wavemotion-dave/A7800DS/releases/latest/download/A7800DS.nds",
            "",
            "A7800DS.nds",
            false
        });

        // 16. ColecoVision — ColecoDS
        add(EmulatorDescriptor{
            "colecods",
            "ColecoDS",
            "colecods",
            {"colecovision"},
            {".col", ".rom"},
            "col",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::None,
            "",
            "",
            {"roms/col"},
            {
                "/_nds/rommulus/emulators/ColecoDS.nds",
                "/_nds/TWiLightMenu/emulators/ColecoDS.nds",
            },
            {},
            {{"coleco.rom", "sd:/roms/bios/coleco.rom", false, "ColecoVision BIOS"}},
            true,
            true,
            "wavemotion-dave/ColecoDS",
            "https://github.com/wavemotion-dave/ColecoDS/releases/latest/download/ColecoDS.nds",
            "",
            "ColecoDS.nds",
            false
        });

        // 17. Intellivision — NINTV-DS
        add(EmulatorDescriptor{
            "nintvds",
            "NINTV-DS",
            "nintvds",
            {"intellivision"},
            {".int", ".bin", ".rom"},
            "int",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::None,
            "",
            "",
            {"roms/int"},
            {
                "/_nds/rommulus/emulators/NINTV-DS.nds",
                "/_nds/TWiLightMenu/emulators/NINTV-DS.nds",
            },
            {},
            {
                {"exec.bin", "sd:/roms/bios/exec.bin", false, "Intellivision EXEC BIOS"},
                {"grom.bin", "sd:/roms/bios/grom.bin", false, "Intellivision GROM BIOS"}
            },
            true,
            true,
            "wavemotion-dave/NINTV-DS",
            "https://github.com/wavemotion-dave/NINTV-DS/releases/latest/download/NINTV-DS.nds",
            "",
            "NINTV-DS.nds",
            false
        });

        // 18. Pokemon Mini — PokeMini
        add(EmulatorDescriptor{
            "pokemini",
            "PokeMini",
            "pokemini",
            {"pokemini"},
            {".min"},
            "pokemini",
            LaunchStrategy::DirectArgvDsi,
            SaveLayout::AdjacentEep,
            ".eep",
            "",
            {"roms/pokemini"},
            {
                "/_nds/rommulus/emulators/PokeMini.nds",
                "/_nds/TWiLightMenu/emulators/PokeMini.nds",
            },
            {},
            {{"bios.min", "sd:/roms/pokemini/bios.min", true, "Pokemon Mini BIOS"}},
            true,
            true,
            "DS-Homebrew/PokeMini",
            "https://github.com/DS-Homebrew/PokeMini/releases/latest/download/PokeMini.nds",
            "",
            "PokeMini.nds",
            false
        });
        return reg;
    }();
    return kRegistry;
}

SystemKind EmulatorRegistry::systemKindForSlug(const std::string& rawSlug) {
    std::string slug = canonicalSystemSlug(rawSlug);
    if (slug == "nds") return SystemKind::NintendoDS;
    for (const auto& emu : allEmulators()) {
        for (const auto& s : emu.systemSlugs) {
            if (s == slug) return SystemKind::ThirdPartyEmulator;
        }
    }
    return SystemKind::Unsupported;
}

bool EmulatorRegistry::isPlayablePlatform(const std::string& rawSlug) {
    return systemKindForSlug(rawSlug) != SystemKind::Unsupported;
}

std::vector<const EmulatorDescriptor*> EmulatorRegistry::emulatorsForPlatform(
    const std::string& rawSlug,
    const AppSettings& settings
) {
    std::string slug = canonicalSystemSlug(rawSlug);
    std::vector<const EmulatorDescriptor*> out;
    for (const auto& emu : allEmulators()) {
        for (const auto& s : emu.systemSlugs) {
            if (s == slug) {
                out.push_back(&emu);
                break;
            }
        }
    }
    // Honor user preference for Genesis (PicoDriveTWL vs jEnesisDSPlus)
    if (slug == "genesis" && !settings.preferPicoDriveForMd && out.size() >= 2) {
        std::stable_sort(out.begin(), out.end(), [](const EmulatorDescriptor* a, const EmulatorDescriptor* b) {
            return (a->id == "jenesisds") && (b->id != "jenesisds");
        });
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
        bool matches = false;
        for (const auto& s : emu.systemSlugs) {
            if (s == slug) { matches = true; break; }
        }
        if (!matches) continue;
        for (const auto& e : emu.extensions) {
            if (std::find(exts.begin(), exts.end(), e) == exts.end()) {
                exts.push_back(e);
            }
        }
    }
    return exts;
}

std::string EmulatorRegistry::romDirectoryForPlatform(const std::string& rawSlug, const AppSettings& settings) {
    std::string slug = canonicalSystemSlug(rawSlug);
    if (slug == "nds") return settings.ndsRomsDir;
    if (slug == "gbc") return settings.romsRootDir + "/gbc";
    if (slug == "gamegear") return settings.romsRootDir + "/gg";
    const auto* emu = primaryEmulatorForPlatform(slug, settings);
    std::string sub = emu ? emu->romSubdir : slug;
    return settings.romsRootDir + "/" + sub;
}

std::string EmulatorRegistry::resolveSavePath(
    const EmulatorDescriptor& emu,
    const std::string& romPath,
    const AppSettings& settings
) {
    if (emu.saveLayout == SaveLayout::None || emu.saveExtension.empty()) return {};

    std::string stem = stripExtension(romPath);
    std::string romDir = parentDir(romPath);
    if (romDir.empty()) romDir = settings.romsRootDir;
    std::string saveFile = stem + emu.saveExtension;

    // Extract sd root prefix from romPath (e.g. "sd:" or a test temp dir on host!)
    std::string sdRoot = "sd:";
    if (romPath.rfind("sd:/", 0) == 0) {
        sdRoot = "sd:";
    } else if (romPath.rfind("fat:/", 0) == 0) {
        sdRoot = "fat:";
    } else {
        // Host unit test path (e.g. /tmp/.../roms/sms/sonic.sms) -> derive root above /roms/
        size_t pos = romPath.find("/roms/");
        if (pos != std::string::npos) sdRoot = romPath.substr(0, pos);
    }

    switch (emu.saveLayout) {
        case SaveLayout::SubfolderSavesSav: {
            std::string savesSub = romDir + "/saves";
            if (auto p = findCaseInsensitiveFile(savesSub, saveFile); !p.empty()) return p;
            if (auto p = findCaseInsensitiveFile(romDir, saveFile); !p.empty()) return p;
            if (!settings.ndsSavesDir.empty() && settings.ndsSavesDir != savesSub) {
                if (auto p = findCaseInsensitiveFile(settings.ndsSavesDir, saveFile); !p.empty()) return p;
            }
            return savesSub + "/" + saveFile;
        }
        case SaveLayout::AdjacentSav:
        case SaveLayout::AdjacentSrm:
        case SaveLayout::AdjacentEep: {
            // Third-party emulators read/write strictly at <romDir>/<stem><saveExtension>
            if (auto p = findCaseInsensitiveFile(romDir, saveFile); !p.empty()) return p;
            return romDir + "/" + saveFile;
        }
        case SaveLayout::DataDirSav: {
            // FluBBa emulators (S8DS/NitroGrafx/NitroSwan/NGPDS) read/write strictly in <sdRoot>/<saveDataDir>/
            std::string dataDir = joinSdRoot(sdRoot, emu.saveDataDir);
            if (auto p = findCaseInsensitiveFile(dataDir, saveFile); !p.empty()) return p;
            return dataDir + "/" + saveFile;
        }
        case SaveLayout::None:
            break;
    }
    return {};
}

std::string EmulatorRegistry::cloudSaveFileName(const std::string& localSavePath) {
    if (localSavePath.empty()) return "save.srm";
    size_t slash = localSavePath.rfind('/');
    std::string base = (slash == std::string::npos) ? localSavePath : localSavePath.substr(slash + 1);
    if (base.empty()) return "save.srm";
    if (base.size() >= 4) {
        std::string tail = base.substr(base.size() - 4);
        for (char& c : tail) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (tail == ".sav") {
            return base.substr(0, base.size() - 4) + ".srm";
        }
    }
    return base;
}

std::string EmulatorRegistry::findInstalledBinary(const EmulatorDescriptor& emu, const std::string& sdRoot) {
    for (const auto& cand : emu.binaryCandidates) {
        std::string full = joinSdRoot(sdRoot, cand);
        if (!StorageManager::fileExists(full)) continue;
        // For launchers like snemulds-shim.nds that require a companion emulator binary next to them,
        // verify at least one companion file exists in the same directory!
        if (!emu.companionFiles.empty() && emu.id == "snemulds") {
            std::string dir = parentDir(full);
            bool hasComp = false;
            for (const auto& comp : emu.companionFiles) {
                if (StorageManager::fileExists(dir + "/" + comp)) {
                    hasComp = true;
                    break;
                }
            }
            if (!hasComp) continue;
        }
        return full;
    }
    return {};
}

std::vector<EmulatorInstallStatus> EmulatorRegistry::inspectInstalledEmulators(const std::string& sdRoot) {
    std::vector<EmulatorInstallStatus> out;
    std::string hbPath = findBootstrapHbBinary(sdRoot);
    for (const auto& emu : allEmulators()) {
        EmulatorInstallStatus st;
        st.descriptor = &emu;
        st.foundPath = findInstalledBinary(emu, sdRoot);
        st.installed = !st.foundPath.empty();
        if (st.installed && emu.strategy == LaunchStrategy::NdsBootstrapHomebrew && hbPath.empty()) {
            st.missingBootstrapHb = true;
        }
        out.push_back(std::move(st));
    }
    return out;
}

ResolvedEmulatorLaunch EmulatorRegistry::planLaunch(
    const std::string& rawSlug,
    const std::string& romPath,
    const AppSettings& settings,
    const std::string& sdRoot
) {
    ResolvedEmulatorLaunch plan;
    plan.romPath = romPath;

    auto candidates = emulatorsForPlatform(rawSlug, settings);
    if (candidates.empty()) {
        plan.errorMessage = "No DSi emulator configured for platform: " + rawSlug;
        return plan;
    }

    const EmulatorDescriptor* chosen = nullptr;
    std::string chosenBin;
    std::string hbBin = findBootstrapHbBinary(sdRoot);

    for (const auto* cand : candidates) {
        std::string found = findInstalledBinary(*cand, sdRoot);
        if (found.empty()) continue;
        // If this candidate needs nds-bootstrap-hb, only choose it if nds-bootstrap-hb is present (or keep looking)
        if (cand->strategy == LaunchStrategy::NdsBootstrapHomebrew && hbBin.empty()) {
            continue;
        }
        chosen = cand;
        chosenBin = found;
        break;
    }

    if (!chosen) {
        const auto* primary = candidates.front();
        plan.descriptor = primary;
        plan.errorMessage = primary->displayName + " not found. Install via Settings -> Emulators or SD Bundle.";
        return plan;
    }

    plan.descriptor = chosen;
    plan.emulatorBinaryPath = chosenBin;
    plan.strategy = chosen->strategy;
    plan.boostCpu = chosen->boostCpu;
    plan.boostVram = chosen->boostVram;
    plan.savePath = resolveSavePath(*chosen, romPath, settings);

    for (const auto& dirRel : chosen->dataDirs) {
        plan.mkdirDirs.push_back(joinSdRoot(sdRoot, dirRel));
    }
    if (!plan.savePath.empty()) {
        std::string spDir = parentDir(plan.savePath);
        if (!spDir.empty() && std::find(plan.mkdirDirs.begin(), plan.mkdirDirs.end(), spDir) == plan.mkdirDirs.end()) {
            plan.mkdirDirs.push_back(spDir);
        }
    }

    switch (chosen->strategy) {
        case LaunchStrategy::NdsBootstrapRetail:
            plan.argv.push_back(chosenBin);
            break;
        case LaunchStrategy::DirectArgvDsi:
        case LaunchStrategy::DirectArgvDsMode:
        case LaunchStrategy::SnemuldsShim:
            plan.argv.push_back(chosenBin);
            plan.argv.push_back(romPath);
            break;
        case LaunchStrategy::NdsBootstrapHomebrew:
            plan.bootstrapHbPath = hbBin;
            plan.argv.push_back(hbBin);
            break;
    }

    plan.ok = true;
    return plan;
}

std::vector<std::pair<std::string, std::string>> EmulatorRegistry::buildNdsBootstrapIniEntries(
    const std::string& romPath,
    const std::string& savPath,
    const AppSettings& settings,
    bool isHomebrew,
    const std::string& homebrewArg,
    bool hbDsiMode
) {
    std::vector<std::pair<std::string, std::string>> kvs;
    if (isHomebrew) {
        // nds-bootstrap-hb-release.nds reads NDS_PATH (the homebrew .nds), HOMEBREW_ARG, and RAM_DRIVE_PATH!
        kvs.emplace_back("NDS_PATH", toTwlPath(romPath));
        kvs.emplace_back("SAV_PATH", "");
        kvs.emplace_back("HOMEBREW_ARG", toTwlPath(homebrewArg));
        kvs.emplace_back("RAM_DRIVE_PATH", "sd:/null.img");
        kvs.emplace_back("DSI_MODE", hbDsiMode ? "1" : "0");
        kvs.emplace_back("BOOST_CPU", "1");
        kvs.emplace_back("BOOST_VRAM", "0");
    } else {
        kvs.emplace_back("NDS_PATH", toTwlPath(romPath));
        kvs.emplace_back("SAV_PATH", savPath.empty() ? "" : toTwlPath(savPath));
        kvs.emplace_back("HOMEBREW_ARG", "");
        kvs.emplace_back("RAM_DRIVE_PATH", "sd:/null.img");
        kvs.emplace_back("DSI_MODE", "1");
        kvs.emplace_back("BOOST_CPU", settings.ndsBoostCpu ? "1" : "0");
        kvs.emplace_back("BOOST_VRAM", settings.ndsBoostVram ? "1" : "0");
    }
    if (!settings.selfNdsPath.empty()) {
        kvs.emplace_back("QUIT_PATH", toTwlPath(settings.selfNdsPath));
    }
    kvs.emplace_back("CONSOLE_MODEL", "0"); // 0 = Nintendo DSi retail
    kvs.emplace_back("GAME_SOFT_RESET", "1");
    return kvs;
}

} // namespace rommdsi
