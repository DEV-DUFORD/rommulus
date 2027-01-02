#pragma once

#include "romm_types.hpp"
#include <cstdint>
#include <string>

namespace rommpsp {

struct ColorRGBA {
    uint8_t r, g, b, a;

    constexpr ColorRGBA(uint8_t r_, uint8_t g_, uint8_t b_, uint8_t a_ = 255)
        : r(r_), g(g_), b(b_), a(a_) {}

    static constexpr ColorRGBA fromHex(uint32_t hex, uint8_t alpha = 255) {
        return ColorRGBA(
            static_cast<uint8_t>((hex >> 16) & 0xFF),
            static_cast<uint8_t>((hex >> 8) & 0xFF),
            static_cast<uint8_t>(hex & 0xFF),
            alpha
        );
    }

    // Native PSP GU 32-bit ABGR8888 color (GU_COLOR_8888 / GU_PSM_8888)
    constexpr uint32_t toABGR8888() const {
        return (static_cast<uint32_t>(a) << 24) |
               (static_cast<uint32_t>(b) << 16) |
               (static_cast<uint32_t>(g) << 8) |
               static_cast<uint32_t>(r);
    }

    // Native PSP GU 16-bit ABGR4444 color (GU_PSM_4444)
    constexpr uint16_t toABGR4444() const {
        return static_cast<uint16_t>(
            ((static_cast<uint16_t>(a) >> 4) << 12) |
            ((static_cast<uint16_t>(b) >> 4) << 8) |
            ((static_cast<uint16_t>(g) >> 4) << 4) |
            (static_cast<uint16_t>(r) >> 4)
        );
    }

    constexpr ColorRGBA withAlpha(uint8_t alpha) const {
        return ColorRGBA(r, g, b, alpha);
    }
};

struct RommPalette {
    ColorRGBA romm200;
    ColorRGBA romm300;
    ColorRGBA romm400;
    ColorRGBA romm500;
    ColorRGBA romm600;
    ColorRGBA ink;
    ColorRGBA nightHi;
    ColorRGBA nightLo;
    ColorRGBA stageHi;
    ColorRGBA stageLo;
    ColorRGBA textPrimary;
    ColorRGBA textSecondary;
    bool isLight;

    ColorRGBA cardSurface() const {
        return isLight ? ColorRGBA(255, 255, 255, 240) : ink.withAlpha(232);
    }

    ColorRGBA cardBorder() const {
        return isLight ? romm300.withAlpha(190) : romm500.withAlpha(115);
    }

    ColorRGBA accentHighlight() const { return romm400; }
    ColorRGBA badgeSuccess() const { return ColorRGBA::fromHex(0x2EAD6B); }
    ColorRGBA badgeWarning() const { return ColorRGBA::fromHex(0xD99026); }
    ColorRGBA badgeDanger() const { return ColorRGBA::fromHex(0xD64545); }
};

RommPalette paletteForTheme(RommTheme theme);
ColorRGBA spineColorForPlatform(const std::string& platformSlug);

struct BoxDimensions {
    float width;
    float height;
    float depth;
};
BoxDimensions boxDimensionsForPlatform(const std::string& platformSlug);

} // namespace rommpsp
