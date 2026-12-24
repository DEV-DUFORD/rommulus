#include "romm3ds/core_manifest.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace romm3ds {

namespace {

std::string normalizeLower(const std::string& raw) {
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    std::string out = raw.substr(start, end - start);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

const std::vector<CoreDescriptor>& CoreManifest::allCores() {
    static const std::vector<CoreDescriptor> kCores = {
        {
            "gambatte",
            "Gambatte (GB / GBC)",
            {"gb", "gbc"},
            {".gb", ".gbc"},
            {},
            {"gb_bios.bin", "gbc_bios.bin"},
            false,
            false
        },
        {
            "fceumm",
            "FCEUmm (NES / Famicom)",
            {"nes", "famicom"},
            {".nes", ".unf", ".fds"},
            {},
            {"disksys.rom"},
            false,
            false
        },
        {
            "mgba",
            "mGBA (Game Boy Advance)",
            {"gba"},
            {".gba", ".agb"},
            {},
            {"gba_bios.bin"},
            false,
            true
        },
        {
            "snes9x",
            "Snes9x (SNES / Super Famicom)",
            {"snes", "sfc"},
            {".sfc", ".smc"},
            {},
            {},
            false,
            true
        },
        {
            "genesis_plus_gx",
            "Genesis Plus GX (Genesis / SMS / GG / Sega CD)",
            {"genesis", "megadrive", "sms", "gamegear", "segacd"},
            {".md", ".gen", ".bin", ".sms", ".gg", ".cue", ".iso", ".chd"},
            {"bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin"},
            {},
            true,
            false
        },
        {
            "beetle_pce_fast",
            "Beetle PCE Fast (TG-16 / PC Engine)",
            {"tg16", "pce"},
            {".pce", ".cue", ".chd"},
            {},
            {"syscard3.pce"},
            true,
            false
        },
        {
            "stella",
            "Stella (Atari 2600)",
            {"atari2600"},
            {".a26", ".bin"},
            {},
            {},
            false,
            false
        },
        {
            "prosystem",
            "ProSystem (Atari 7800)",
            {"atari7800"},
            {".a78", ".bin", ".cdf"},
            {},
            {},
            false,
            false
        },
        {
            "handy",
            "Handy (Atari Lynx)",
            {"lynx"},
            {".lnx", ".lyx", ".o"},
            {},
            {"lynxboot.img"},
            false,
            false
        },
        {
            "mednafen_ngp",
            "Beetle NeoPop (Neo Geo Pocket / Color)",
            {"neo-geo-pocket", "neo-geo-pocket-color", "ngp", "ngpc"},
            {".ngp", ".ngc", ".ngpc", ".npc"},
            {},
            {},
            false,
            false
        },
        {
            "mednafen_wswan",
            "Beetle WonderSwan",
            {"wonderswan", "wonderswan-color", "ws", "wsc"},
            {".ws", ".wsc", ".pc2"},
            {},
            {},
            false,
            false
        }
    };
    return kCores;
}

std::string CoreManifest::canonicalSystemSlug(const std::string& rawSlug) {
    static const std::unordered_map<std::string, std::string> kAliases = {
        {"megadrive", "genesis"},
        {"smd", "genesis"},
        {"md", "genesis"},
        {"sega-genesis", "genesis"},
        {"sega-mega-drive", "genesis"},
        {"gg", "gamegear"},
        {"sega-game-gear", "gamegear"},
        {"sega-cd", "segacd"},
        {"mega-cd", "segacd"},
        {"sfc", "snes"},
        {"super-nintendo", "snes"},
        {"famicom", "nes"},
        {"pce", "tg16"},
        {"turbografx16", "tg16"},
        {"turbografx-16", "tg16"},
        {"pc-engine", "tg16"},
        {"ngp", "neo-geo-pocket"},
        {"ngpc", "neo-geo-pocket-color"},
        {"ws", "wonderswan"},
        {"wsc", "wonderswan-color"},
        {"atari-2600", "atari2600"},
        {"atari-7800", "atari7800"},
        {"atari-lynx", "lynx"},
        {"nintendo-3ds", "3ds"},
        {"new-nintendo-3ds", "3ds"},
        {"n3ds", "3ds"},
        {"ctr", "3ds"},
        {"nintendo-ds", "nds"},
        {"nintendo-dsi", "nds"},
        {"dsi", "nds"},
        {"ds", "nds"},
        {"ps1", "psx"},
        {"playstation", "psx"},
        {"ps-vita", "psvita"},
        {"vita", "psvita"},
        {"gamecube", "ngc"},
        {"gc", "ngc"},
        {"dreamcast", "dc"},
        {"sega-saturn", "saturn"},
        {"sega32x", "sega32"},
        {"32x", "sega32"},
        {"sega-32x", "sega32"},
        {"wii-u", "wiiu"},
        {"xbox-360", "xbox360"},
        {"xbox-one", "xboxone"},
        {"xbox-series-x", "xboxseries"},
        {"nintendo-switch", "switch"},
        {"ms-dos", "dos"},
        {"pc-dos", "dos"}
    };
    std::string lower = normalizeLower(rawSlug);
    auto it = kAliases.find(lower);
    return it != kAliases.end() ? it->second : lower;
}

const CoreDescriptor* CoreManifest::coreForId(const std::string& coreId) {
    for (const auto& core : allCores()) {
        if (core.coreId == coreId) return &core;
    }
    return nullptr;
}

const CoreDescriptor* CoreManifest::coreForPlatformSlug(const std::string& rawSlug) {
    std::string lower = normalizeLower(rawSlug);
    std::string canonical = canonicalSystemSlug(lower);
    if (canonical.empty()) return nullptr;
    for (const auto& core : allCores()) {
        for (const auto& sys : core.supportedSystems) {
            if (sys == lower || sys == canonical) return &core;
        }
    }
    return nullptr;
}

bool CoreManifest::isNintendo3DS(const std::string& rawSlug) {
    return canonicalSystemSlug(rawSlug) == "3ds";
}

bool CoreManifest::isNintendoDS(const std::string& rawSlug) {
    return canonicalSystemSlug(rawSlug) == "nds";
}

bool CoreManifest::isNativelyEmulated(const std::string& rawSlug) {
    return coreForPlatformSlug(rawSlug) != nullptr;
}

SystemKind CoreManifest::classifySystem(const std::string& rawSlug) {
    if (isNintendo3DS(rawSlug)) return SystemKind::Nintendo3DS;
    if (isNintendoDS(rawSlug)) return SystemKind::NintendoDS;
    if (isNativelyEmulated(rawSlug)) return SystemKind::NativeRetro;
    return SystemKind::Unsupported;
}

bool CoreManifest::requiresBios(const std::string& rawSlug) {
    return canonicalSystemSlug(rawSlug) == "segacd";
}

ControllerMapping CoreManifest::defaultMappingForSystem(const std::string& rawSlug) {
    ControllerMapping m;
    // Standard Nintendo diamond (3DS A/B/X/Y matches SNES/GBA/GB/NES naturally!)
    // RETRO_DEVICE_ID_JOYPAD_B=0, Y=1, SELECT=2, START=3, A=8, X=9, L=10, R=11, L2=12, R2=13
    std::string slug = canonicalSystemSlug(rawSlug);
    if (slug == "genesis") {
        // 3-button / 6-button Genesis ergonomic layout on 3DS diamond:
        // Y -> A (JOYPAD_Y=1), B -> B (JOYPAD_B=0), A -> C (JOYPAD_A=8), X -> Y (JOYPAD_X=9)
        m.mapY = 1;
        m.mapB = 0;
        m.mapA = 8;
        m.mapX = 9;
    }
    return m;
}

} // namespace romm3ds
