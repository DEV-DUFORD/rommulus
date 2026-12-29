#pragma once

#include "rommdsi/qr_code.hpp"
#include "rommdsi/romm_theme.hpp"
#include <cstdint>
#include <string>

namespace rommdsi {

struct RectI {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

enum class TabIconId {
    Home,
    Platforms,
    Collections,
    Search,
    Local,
    Settings
};

// Lightweight 256x192 ABGR1555 framebuffer canvas for both:
//   - Sub Engine (Bottom Screen full UI)
//   - Main Engine BG2 (Top Screen HUD / QR overlay composited over 3D GX!)
class FbCanvas {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 192;

    explicit FbCanvas(uint16_t* pixels = nullptr) : buf_(pixels) {}
    void setBuffer(uint16_t* pixels) { buf_ = pixels; }
    uint16_t* data() { return buf_; }
    const uint16_t* data() const { return buf_; }

    void clear(ColorRGBA c);
    void clearTransparent(); // Sets pixels to 0x0000 (bit 15 = 0 -> lets Main 3D GX shine through!)
    void fillVerticalGradient(int x, int y, int w, int h, ColorRGBA top, ColorRGBA bottom);

    void putPixel(int x, int y, uint16_t c15);
    void fillRect(int x, int y, int w, int h, ColorRGBA c);
    void fillRectBlend(int x, int y, int w, int h, ColorRGBA c, int alpha256); // 0..256 blend
    void fillRoundedRect(int x, int y, int w, int h, ColorRGBA c);
    void drawRectBorder(int x, int y, int w, int h, ColorRGBA c);
    void drawHLine(int x, int y, int w, ColorRGBA c);
    void drawVLine(int x, int y, int h, ColorRGBA c);

    int drawText(int x, int y, ColorRGBA c, const std::string& text, int scale = 1, int maxWidth = 0);
    void drawTextCentered(int cx, int y, ColorRGBA c, const std::string& text, int scale = 1, int maxWidth = 0);
    int drawTextWrapped(int x, int y, int maxWidth, int maxLines, int lineHeight, ColorRGBA c, const std::string& text);
    static int measureText(const std::string& text, int scale = 1);

    void blitRgb15(int x, int y, int w, int h, const uint16_t* pixels);

    void drawTabIcon(TabIconId icon, int cx, int cy, ColorRGBA c);
    void drawWifiIcon(int x, int y, bool connected, ColorRGBA activeColor, ColorRGBA dimColor);
    void drawBatteryIcon(int x, int y, int percent, bool charging, ColorRGBA borderColor);
    void drawQrCode(const QrMatrix& qr, int cx, int cy, int maxPixels);

    // Blit into DS 256x256 VRAM BgType_Bmp16 (rows 0..191)
    void presentToVram(uint16_t* vramDst) const;

private:
    uint16_t* buf_ = nullptr;
};

} // namespace rommdsi
