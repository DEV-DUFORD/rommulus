#pragma once

#include "romm_types.hpp"
#include <cstdint>
#include <string>

namespace rommdsi {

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

    // Native Nintendo DS 15-bit ABGR1555 pixel (bit 15 = opaque)
    constexpr uint16_t toRGB15() const {
        return static_cast<uint16_t>(
            0x8000u |
            ((static_cast<uint16_t>(b) >> 3) << 10) |
            ((static_cast<uint16_t>(g) >> 3) << 5) |
            (static_cast<uint16_t>(r) >> 3)
        );
    }

    // 5-bit component helpers for DS GX glColor3b / RGB15
    constexpr uint8_t r5() const { return static_cast<uint8_t>(r >> 3); }
    constexpr uint8_t g5() const { return static_cast<uint8_t>(g >> 3); }
    constexpr uint8_t b5() const { return static_cast<uint8_t>(b >> 3); }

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
        return isLight ? romm300.withAlpha(190) : romm500.withAlpha(110);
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

} // namespace rommdsi
