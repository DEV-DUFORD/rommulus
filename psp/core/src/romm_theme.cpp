#include "rommpsp/romm_theme.hpp"
#include "rommpsp/emulator_registry.hpp"
#include <ctime>

namespace rommpsp {

const char* themeDisplayName(RommTheme theme) {
    switch (theme) {
        case RommTheme::RomMulus: return "RomMulus";
        case RommTheme::RomM:     return "RomM";
        case RommTheme::Crimson:  return "Crimson";
        case RommTheme::Mono:     return "Monochrome";
        case RommTheme::Light:    return "Light";
        case RommTheme::Olive:    return "Olive Drab";
    }
    return "RomMulus";
}

const char* themeStorageKey(RommTheme theme) {
    switch (theme) {
        case RommTheme::RomMulus: return "RomMulus";
        case RommTheme::RomM:     return "RomM";
        case RommTheme::Crimson:  return "Crimson";
        case RommTheme::Mono:     return "Mono";
        case RommTheme::Light:    return "Light";
        case RommTheme::Olive:    return "Olive";
    }
    return "RomMulus";
}

RommTheme themeFromStorage(const std::string& key) {
    if (key == "RomM") return RommTheme::RomM;
    if (key == "Crimson") return RommTheme::Crimson;
    if (key == "Mono") return RommTheme::Mono;
    if (key == "Light") return RommTheme::Light;
    if (key == "Olive") return RommTheme::Olive;
    return RommTheme::RomMulus;
}

std::string RomDetail::releaseYear() const {
    if (firstReleaseDateEpoch <= 0) return "";
    int64_t secs = firstReleaseDateEpoch > 10000000000LL
        ? (firstReleaseDateEpoch / 1000LL)
        : firstReleaseDateEpoch;
    std::time_t tt = static_cast<std::time_t>(secs);
    struct tm* utc = std::gmtime(&tt);
    if (!utc) return "";
    int year = utc->tm_year + 1900;
    if (year >= 1970 && year <= 2100) {
        return std::to_string(year);
    }
    return "";
}

RommPalette paletteForTheme(RommTheme theme) {
    switch (theme) {
        case RommTheme::RomMulus:
            return RommPalette{
                ColorRGBA::fromHex(0xCDE2E5),
                ColorRGBA::fromHex(0xA5C8CF),
                ColorRGBA::fromHex(0x6FA9B3),
                ColorRGBA::fromHex(0x3F9099),
                ColorRGBA::fromHex(0x28616A),
                ColorRGBA::fromHex(0x102427),
                ColorRGBA::fromHex(0x0A1719),
                ColorRGBA::fromHex(0x0F1F21),
                ColorRGBA::fromHex(0x0B1A1C),
                ColorRGBA::fromHex(0x1C4449),
                ColorRGBA::fromHex(0xFFFFFF),
                ColorRGBA::fromHex(0xB3C6CA),
                false
            };
        case RommTheme::RomM:
            return RommPalette{
                ColorRGBA::fromHex(0xC8BDF3),
                ColorRGBA::fromHex(0xA494EB),
                ColorRGBA::fromHex(0x8B74E8),
                ColorRGBA::fromHex(0x7259D1),
                ColorRGBA::fromHex(0x5C47AD),
                ColorRGBA::fromHex(0x201A33),
                ColorRGBA::fromHex(0x0D1117),
                ColorRGBA::fromHex(0x14101F),
                ColorRGBA::fromHex(0x0E0B17),
                ColorRGBA::fromHex(0x241A45),
                ColorRGBA::fromHex(0xFFFFFF),
                ColorRGBA::fromHex(0xB6B0C6),
                false
            };
        case RommTheme::Crimson:
            return RommPalette{
                ColorRGBA::fromHex(0xF0C4C4),
                ColorRGBA::fromHex(0xE39A9A),
                ColorRGBA::fromHex(0xD16969),
                ColorRGBA::fromHex(0xB23A3A),
                ColorRGBA::fromHex(0x8E2C2C),
                ColorRGBA::fromHex(0x2B1111),
                ColorRGBA::fromHex(0x1A0A0A),
                ColorRGBA::fromHex(0x221010),
                ColorRGBA::fromHex(0x1B0B0B),
                ColorRGBA::fromHex(0x4A1C1C),
                ColorRGBA::fromHex(0xFFFFFF),
                ColorRGBA::fromHex(0xD9B3B3),
                false
            };
        case RommTheme::Mono:
            return RommPalette{
                ColorRGBA::fromHex(0xE0E0E0),
                ColorRGBA::fromHex(0xBDBDBD),
                ColorRGBA::fromHex(0x9E9E9E),
                ColorRGBA::fromHex(0x757575),
                ColorRGBA::fromHex(0x616161),
                ColorRGBA::fromHex(0x111111),
                ColorRGBA::fromHex(0x0A0A0A),
                ColorRGBA::fromHex(0x141414),
                ColorRGBA::fromHex(0x0B0B0B),
                ColorRGBA::fromHex(0x2E2E2E),
                ColorRGBA::fromHex(0xFFFFFF),
                ColorRGBA::fromHex(0xBDBDBD),
                false
            };
        case RommTheme::Light:
            return RommPalette{
                ColorRGBA::fromHex(0xD6E6F2),
                ColorRGBA::fromHex(0xAFCEE3),
                ColorRGBA::fromHex(0x5E9CC9),
                ColorRGBA::fromHex(0x2F7DB4),
                ColorRGBA::fromHex(0x1F5F8C),
                ColorRGBA::fromHex(0x0F2434),
                ColorRGBA::fromHex(0xF4F6F8),
                ColorRGBA::fromHex(0xE6EBF0),
                ColorRGBA::fromHex(0xFDFDFE),
                ColorRGBA::fromHex(0xC9D9E6),
                ColorRGBA::fromHex(0x1A2733),
                ColorRGBA::fromHex(0x5A6B7A),
                true
            };
        case RommTheme::Olive:
            return RommPalette{
                ColorRGBA::fromHex(0xD9D6B3),
                ColorRGBA::fromHex(0xBDB97F),
                ColorRGBA::fromHex(0xA09A55),
                ColorRGBA::fromHex(0x7C7836),
                ColorRGBA::fromHex(0x5E5B29),
                ColorRGBA::fromHex(0x1E1E10),
                ColorRGBA::fromHex(0x0F100A),
                ColorRGBA::fromHex(0x181910),
                ColorRGBA::fromHex(0x101109),
                ColorRGBA::fromHex(0x34351B),
                ColorRGBA::fromHex(0xFFFFFF),
                ColorRGBA::fromHex(0xB8B89A),
                false
            };
    }
    return paletteForTheme(RommTheme::RomMulus);
}

ColorRGBA spineColorForPlatform(const std::string& platformSlug) {
    std::string slug = EmulatorRegistry::canonicalSystemSlug(platformSlug);
    if (slug == "psp") return ColorRGBA::fromHex(0xD4DBE3);         // Clear frosted PSP UMD case
    if (slug == "psx") return ColorRGBA::fromHex(0x23262C);         // Black-tray PS1 jewel case
    if (slug == "gba") return ColorRGBA::fromHex(0x3B2F7E);         // Indigo GBA box
    if (slug == "gb")  return ColorRGBA::fromHex(0x7E8773);         // DMG olive-grey
    if (slug == "gbc") return ColorRGBA::fromHex(0x6B3FA0);         // Atomic purple
    if (slug == "nes" || slug == "fds") return ColorRGBA::fromHex(0xB82626);
    if (slug == "snes") return ColorRGBA::fromHex(0x5B4B9E);
    if (slug == "n64") return ColorRGBA::fromHex(0x226840);
    if (slug == "genesis" || slug == "segacd" || slug == "sega32x") return ColorRGBA::fromHex(0x1A3E8C);
    if (slug == "sms" || slug == "gamegear") return ColorRGBA::fromHex(0x1E5E8A);
    if (slug == "tg16") return ColorRGBA::fromHex(0xD46A1E);
    if (slug == "atari7800" || slug == "lynx") return ColorRGBA::fromHex(0x8C3A1E);
    if (slug == "wonderswan") return ColorRGBA::fromHex(0x2E7D6B);
    if (slug == "ngp") return ColorRGBA::fromHex(0x2C5E9E);
    if (slug == "colecovision" || slug == "intellivision") return ColorRGBA::fromHex(0x6B4C2A);
    if (slug == "arcade") return ColorRGBA::fromHex(0xC23D3D);
    return ColorRGBA::fromHex(0x2E4A52);
}

BoxDimensions boxDimensionsForPlatform(const std::string& platformSlug) {
    std::string slug = EmulatorRegistry::canonicalSystemSlug(platformSlug);
    if (slug == "psp") return {0.72f, 1.20f, 0.14f};                // Tall sleek PSP UMD case!
    if (slug == "psx" || slug == "tg16") return {1.02f, 1.02f, 0.12f}; // Square PS1/PCE jewel case
    if (slug == "gba" || slug == "gb" || slug == "gbc") return {1.00f, 1.00f, 0.18f};
    if (slug == "snes" || slug == "n64") return {1.22f, 0.86f, 0.20f};
    if (slug == "nes" || slug == "genesis" || slug == "sms") return {0.82f, 1.12f, 0.18f};
    return {0.84f, 1.12f, 0.16f};
}

} // namespace rommpsp
