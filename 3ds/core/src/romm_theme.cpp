#include "romm3ds/romm_theme.hpp"
#include "romm3ds/core_manifest.hpp"
#include <algorithm>
#include <cctype>
#include <ctime>

namespace romm3ds {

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
    struct tm utc{};
    gmtime_r(&tt, &utc);
    int year = utc.tm_year + 1900;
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
    std::string slug = CoreManifest::canonicalSystemSlug(platformSlug);
    if (slug == "3ds")      return ColorRGBA::fromHex(0xE8E8EC); // Iconic white 3DS case
    if (slug == "nds")      return ColorRGBA::fromHex(0x2B2D33); // Classic charcoal DS case
    if (slug == "gba")      return ColorRGBA::fromHex(0x4B3D8F); // Indigo GBA box
    if (slug == "gb")       return ColorRGBA::fromHex(0x9BA196); // DMG gray
    if (slug == "gbc")      return ColorRGBA::fromHex(0x5E3FA3); // Atomic purple GBC
    if (slug == "nes")      return ColorRGBA::fromHex(0xC62828); // NES crimson
    if (slug == "snes")     return ColorRGBA::fromHex(0x6D5A9E); // SNES purple
    if (slug == "genesis")  return ColorRGBA::fromHex(0x1C1E24); // Genesis black clamshell
    if (slug == "sms")      return ColorRGBA::fromHex(0xD9D9DF); // Master System grid white
    if (slug == "gamegear") return ColorRGBA::fromHex(0x23262E); // Game Gear black
    if (slug == "segacd")   return ColorRGBA::fromHex(0x1A2E4C); // Sega CD blue
    if (slug == "tg16")     return ColorRGBA::fromHex(0x34343B); // HuCard jewel case
    if (slug == "n64")      return ColorRGBA::fromHex(0x264D99); // N64 blue
    if (slug == "ngc")      return ColorRGBA::fromHex(0x4A3B8C); // GameCube indigo
    if (slug == "wii")      return ColorRGBA::fromHex(0xEEF2F5); // Wii white
    if (slug == "psx")      return ColorRGBA::fromHex(0x1D1D22); // PS1 jewel case
    if (slug == "ps2")      return ColorRGBA::fromHex(0x15357A); // PS2 blue
    if (slug == "psp")      return ColorRGBA::fromHex(0x252830); // PSP UMD case
    return ColorRGBA::fromHex(0x28616A); // RomMulus teal default
}

BoxDimensions boxDimensionsForPlatform(const std::string& platformSlug) {
    std::string slug = CoreManifest::canonicalSystemSlug(platformSlug);
    if (slug == "3ds") {
        // Nintendo 3DS retail case (measured LaunchBox W/H ~1.12, Side W/H ~0.11)
        return BoxDimensions{1.08f, 0.96f, 0.11f};
    }
    if (slug == "nds") {
        // Nintendo DS retail case (slightly thicker than 3DS: W/H ~1.11, Side W/H ~0.14)
        return BoxDimensions{1.08f, 0.97f, 0.14f};
    }
    if (slug == "gb" || slug == "gbc") {
        // Square Game Boy / GBC cardboard box (W/H ~1.00, Side W/H ~0.15)
        return BoxDimensions{1.00f, 1.00f, 0.15f};
    }
    if (slug == "gba") {
        // Square Game Boy Advance cardboard box (slimmer than GB: W/H ~1.00, Side W/H ~0.13)
        return BoxDimensions{1.00f, 1.00f, 0.13f};
    }
    if (slug == "snes" || slug == "n64") {
        // Classic horizontal Nintendo cardboard box (LaunchBox W/H ~1.37-1.39, Side W/H ~0.22)
        return BoxDimensions{1.22f, 0.88f, 0.20f};
    }
    if (slug == "psx" || slug == "dc" || slug == "tg16") {
        // Slim square CD jewel case (LaunchBox W/H ~1.02, slim 10mm spine)
        return BoxDimensions{1.02f, 1.00f, 0.08f};
    }
    if (slug == "psp") {
        // Iconic tall, slim PSP UMD case (105mm x 176mm x 15mm, W/H ~0.59)
        return BoxDimensions{0.70f, 1.18f, 0.10f};
    }
    if (slug == "psvita") {
        // Compact PS Vita case (104mm x 134mm x 12mm, W/H ~0.78)
        return BoxDimensions{0.84f, 1.08f, 0.10f};
    }
    if (slug == "ps3") {
        // Shorter Blu-ray keep-case (135mm x 158mm x 14mm, W/H ~0.85)
        return BoxDimensions{0.91f, 1.06f, 0.09f};
    }
    if (slug == "ngc" || slug == "ps2" || slug == "wii" || slug == "wiiu" ||
        slug == "xbox" || slug == "xbox360") {
        // Standard DVD keep-case (LaunchBox W/H ~0.71, slim Side W/H ~0.076)
        return BoxDimensions{0.81f, 1.14f, 0.09f};
    }
    if (slug == "saturn" || slug == "segacd") {
        // Classic tall Sega longbox jewel case
        return BoxDimensions{0.78f, 1.16f, 0.13f};
    }
    if (slug == "dos") {
        // Classic PC big-box cardboard (LaunchBox W/H ~0.86)
        return BoxDimensions{0.92f, 1.08f, 0.18f};
    }
    if (slug == "nes") {
        // NES vertical cardboard box (LaunchBox W/H ~0.72, Side W/H ~0.14)
        return BoxDimensions{0.82f, 1.14f, 0.16f};
    }
    // Sega Genesis / Mega Drive / Master System / Game Gear / 32X / Atari clamshell & cardboard
    return BoxDimensions{0.82f, 1.14f, 0.17f};
}

} // namespace romm3ds
