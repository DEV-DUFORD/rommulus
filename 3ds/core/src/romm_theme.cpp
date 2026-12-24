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
    if (slug == "3ds")        return ColorRGBA::fromHex(0xF1F3F5); // Iconic NA white 3DS case
    if (slug == "nds")        return ColorRGBA::fromHex(0x2B2E34); // Classic NA dark charcoal DS case
    if (slug == "gba")        return ColorRGBA::fromHex(0x363A74); // Indigo GBA box
    if (slug == "gb")         return ColorRGBA::fromHex(0xC8CCC4); // DMG gray cardboard
    if (slug == "gbc")        return ColorRGBA::fromHex(0x5E3FA3); // Atomic purple GBC
    if (slug == "nes")        return ColorRGBA::fromHex(0x222429); // NA NES black/red box
    if (slug == "snes")       return ColorRGBA::fromHex(0x1D1E24); // NA SNES black box frame
    if (slug == "n64")        return ColorRGBA::fromHex(0x20232B); // NA N64 charcoal box
    if (slug == "ngc")        return ColorRGBA::fromHex(0x1C1E24); // NA GameCube matte black DVD case
    if (slug == "wii")        return ColorRGBA::fromHex(0xF2F5F8); // Iconic white Wii DVD case
    if (slug == "wiiu")       return ColorRGBA::fromHex(0x009AC7); // Iconic cyan-blue Wii U DVD case
    if (slug == "switch")     return ColorRGBA::fromHex(0xD6DCE2); // Clear Switch case
    if (slug == "xbox")       return ColorRGBA::fromHex(0x359B28); // NA OG Xbox translucent emerald-lime green
    if (slug == "xbox360")    return ColorRGBA::fromHex(0x7DC218); // NA Xbox 360 bright translucent lime-green
    if (slug == "xboxone" || slug == "xboxseries")
                              return ColorRGBA::fromHex(0x107C10); // NA Xbox One/Series forest green
    if (slug == "psx")        return ColorRGBA::fromHex(0x23262C); // NA PS1 black-tray jewel case
    if (slug == "ps2")        return ColorRGBA::fromHex(0x1A1C21); // NA PS2 matte black DVD case
    if (slug == "ps3")        return ColorRGBA::fromHex(0xCFD6DE); // NA PS3 clear frosty Blu-ray case
    if (slug == "ps4" || slug == "ps5")
                              return ColorRGBA::fromHex(0x0E55C4); // NA PS4/PS5 royal blue Blu-ray case
    if (slug == "psp")        return ColorRGBA::fromHex(0xD4DBE3); // NA PSP clear UMD case
    if (slug == "psvita")     return ColorRGBA::fromHex(0x0E5FD9); // NA PS Vita vibrant cobalt blue case
    if (slug == "genesis")    return ColorRGBA::fromHex(0x1B1D22); // NA Genesis black clamshell
    if (slug == "sega32")     return ColorRGBA::fromHex(0xE6C21E); // NA Sega 32X bright yellow box
    if (slug == "sms")        return ColorRGBA::fromHex(0x1C1E22); // NA Master System black clamshell
    if (slug == "gamegear")   return ColorRGBA::fromHex(0x252932); // NA Game Gear charcoal box
    if (slug == "segacd" || slug == "saturn")
                              return ColorRGBA::fromHex(0xC6CFD8); // NA Sega CD / Saturn clear longbox
    if (slug == "dc")         return ColorRGBA::fromHex(0xE4E8EE); // NA Dreamcast clear/white jewel case
    if (slug == "tg16")       return ColorRGBA::fromHex(0x23262C); // NA TG-16 black-tray HuCard jewel case
    if (slug == "atari2600" || slug == "atari7800" || slug == "lynx")
                              return ColorRGBA::fromHex(0x222428); // Classic Atari dark cardboard
    if (slug == "dos")        return ColorRGBA::fromHex(0x36312C); // Classic PC big-box cardboard
    return ColorRGBA::fromHex(0x2A2E35); // Neutral dark case fallback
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
    if (slug == "switch") {
        // Tall, slim Nintendo Switch retail case (105mm x 170mm x 12mm, W/H ~0.62)
        return BoxDimensions{0.72f, 1.16f, 0.09f};
    }
    if (slug == "psvita") {
        // Compact PS Vita case (104mm x 134mm x 12mm, W/H ~0.78)
        return BoxDimensions{0.84f, 1.08f, 0.10f};
    }
    if (slug == "ps3" || slug == "ps4" || slug == "ps5" || slug == "xboxone" || slug == "xboxseries") {
        // Standard Blu-ray keep-case (135mm x 170mm x 14mm, W/H ~0.80)
        return BoxDimensions{0.88f, 1.10f, 0.09f};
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
