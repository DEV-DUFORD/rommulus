#pragma once

#include "rommpsp/romm_theme.hpp"
#include "rommpsp/qr_code.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace rommpsp {

inline constexpr int kScreenW = 480;
inline constexpr int kScreenH = 272;

struct RectI {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct PspTexture {
    uint16_t* pixels = nullptr; // 16-byte aligned ABGR4444 (GU_PSM_4444)
    int texW = 0;               // Power-of-two texture width (e.g. 128)
    int texH = 0;               // Power-of-two texture height (e.g. 128)
    int srcW = 0;               // Content width inside tex (<= texW)
    int srcH = 0;               // Content height inside tex (<= texH)
    float aspect = 0.75f;       // Original image aspect ratio (w / h)
};

class GuGraphics {
public:
    GuGraphics() = default;
    ~GuGraphics();

    bool init();
    void shutdown();

    void beginFrame(ColorRGBA clearColor, bool clearDepth = true);
    void flushAndSync();
    void swapBuffers(bool waitVblank = true);
    void endFrame(bool waitVblank = true);

    // 2D GPU Primitives (480x272 screen coordinates)
    void fillRect(int x, int y, int w, int h, ColorRGBA col);
    void fillRectGradientV(int x, int y, int w, int h, ColorRGBA top, ColorRGBA bottom);
    void drawRectOutline(int x, int y, int w, int h, ColorRGBA col, int thickness = 1);
    void drawHLine(int x, int y, int w, ColorRGBA col);
    void drawVLine(int x, int y, int h, ColorRGBA col);

    // Crisp VRAM-backed proportional bitmap font
    int measureTextWidth(const std::string& text, float scale = 1.0f) const;
    int drawText(int x, int y, const std::string& text, ColorRGBA col, float scale = 1.0f);
    void drawTextClipped(int x, int y, int maxW, const std::string& text, ColorRGBA col, float scale = 1.0f);
    int drawTextWrapped(int x, int y, int maxW, int maxLines, const std::string& text, ColorRGBA col, float scale = 1.0f, int lineStep = 11);

    // Texture drawing (hardware bilinear filtered ABGR4444)
    static RectI fitTextureRect(const PspTexture& tex, const RectI& box);
    void drawTexture(const PspTexture& tex, int x, int y, int w, int h, ColorRGBA tint = ColorRGBA(255, 255, 255, 255));
    RectI drawTextureFit(const PspTexture& tex, const RectI& box, ColorRGBA tint = ColorRGBA(255, 255, 255, 255));

    // QR Code renderer
    void drawQrCode(const QrMatrix& qr, int x, int y, int maxSize);

private:
    void buildFontAtlas();
    void ensure2DState();

    bool initialized_ = false;
    void* drawBuf_ = nullptr;
    void* dispBuf_ = nullptr;
    void* depthBuf_ = nullptr;
    uint32_t* fontAtlas_ = nullptr; // 128x128 RGBA8888 in VRAM
    int fontAtlasW_ = 128;
    int fontAtlasH_ = 128;
    uint8_t glyphInkW_[95] = {};    // Exact trimmed ink width (1..5 px) per ASCII 32..126
};

} // namespace rommpsp
