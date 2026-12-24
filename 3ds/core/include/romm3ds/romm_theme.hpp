#pragma once

#include "romm_types.hpp"
#include <cstdint>
#include <string>

namespace romm3ds {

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

    // citro2d C2D_Color32 layout: (a << 24) | (b << 16) | (g << 8) | r
    constexpr uint32_t toC2D() const {
        return (static_cast<uint32_t>(a) << 24) |
               (static_cast<uint32_t>(b) << 16) |
               (static_cast<uint32_t>(g) << 8) |
               static_cast<uint32_t>(r);
    }

    // citro3d clear color layout: (r << 24) | (g << 16) | (b << 8) | a
    constexpr uint32_t toC3DClear() const {
        return (static_cast<uint32_t>(r) << 24) |
               (static_cast<uint32_t>(g) << 16) |
               (static_cast<uint32_t>(b) << 8) |
               static_cast<uint32_t>(a);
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
        return isLight ? romm300.withAlpha(190) : romm500.withAlpha(110);
    }

    ColorRGBA accentHighlight() const {
        return romm400;
    }

    ColorRGBA badgeSuccess() const {
        return ColorRGBA::fromHex(0x2EAD6B);
    }

    ColorRGBA badgeWarning() const {
        return ColorRGBA::fromHex(0xD99026);
    }

    ColorRGBA badgeDanger() const {
        return ColorRGBA::fromHex(0xD64545);
    }
};

RommPalette paletteForTheme(RommTheme theme);

// Returns iconic console case/spine color for 3D box rendering when no spine texture exists
ColorRGBA spineColorForPlatform(const std::string& platformSlug);

// Returns iconic console case aspect ratio (width / height) and thickness ratio
struct BoxDimensions {
    float width;
    float height;
    float depth;
};
BoxDimensions boxDimensionsForPlatform(const std::string& platformSlug);

} // namespace romm3ds
