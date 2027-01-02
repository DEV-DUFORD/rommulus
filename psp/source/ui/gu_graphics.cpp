#include "gu_graphics.hpp"
#include "font_5x7.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef __PSP__
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspkernel.h>
#endif

namespace rommpsp {

namespace {

#ifdef __PSP__
// 256 KB GU command list (16-byte aligned)
static unsigned int __attribute__((aligned(16))) gDisplayList[65536];

struct Vertex2DColor {
    uint32_t color;
    int16_t x, y, z;
};

struct Vertex2DTex {
    float u, v;
    uint32_t color;
    float x, y, z;
};

struct Vertex3D {
    float u, v;
    uint32_t color;
    float x, y, z;
};

constexpr int kBufW = 512;
constexpr int kScrW = 480;
constexpr int kScrH = 272;
#endif

// Advance UTF-8 codepoint -> ASCII fallback (matches DSi font table 32..126)
uint8_t nextGlyphChar(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    // Skip continuation bytes of multi-byte UTF-8 sequence
    if ((c & 0xE0) == 0xC0 && i < s.size()) {
        unsigned char c2 = static_cast<unsigned char>(s[i++]);
        uint32_t cp = ((c & 0x1Fu) << 6) | (c2 & 0x3Fu);
        if (cp == 0x00D7) return 'x';
        if (cp == 0x00B7) return '.';
        if (cp == 0x00E9 || cp == 0x00E8 || cp == 0x00EA) return 'e';
        if (cp == 0x00E1 || cp == 0x00E0 || cp == 0x00E4) return 'a';
        if (cp == 0x00F3 || cp == 0x00F2 || cp == 0x00F6) return 'o';
        if (cp == 0x00FA || cp == 0x00FC) return 'u';
        return '?';
    }
    if ((c & 0xF0) == 0xE0 && i + 1 < s.size()) {
        unsigned char c2 = static_cast<unsigned char>(s[i++]);
        unsigned char c3 = static_cast<unsigned char>(s[i++]);
        uint32_t cp = ((c & 0x0Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
        if (cp == 0x2013 || cp == 0x2014) return '-';
        if (cp == 0x2018 || cp == 0x2019) return '\'';
        if (cp == 0x201C || cp == 0x201D) return '"';
        if (cp == 0x2022) return '*';
        if (cp == 0x2026) return '.';
        return '?';
    }
    if ((c & 0xF8) == 0xF0 && i + 2 < s.size()) {
        i += 3;
        return '?';
    }
    return '?';
}

int snapFontScale(float scale) {
    return (scale >= 1.6f) ? 2 : 1;
}

int computeGlyphAdvance(uint8_t ch, const uint8_t inkWidths[95]) {
    if (ch < 32 || ch > 126) ch = '?';
    if (ch == ' ') return 5;
    int ink = inkWidths[ch - 32];
    if (ink <= 0) ink = 5;
    // Guaranteed 2 full pixels of breathing room between every pair of glyphs!
    return ink + 2;
}

} // namespace

GuGraphics::~GuGraphics() {
    shutdown();
}

bool GuGraphics::init() {
    if (initialized_) return true;

#ifdef __PSP__
    // VRAM offsets: drawBuf (544 KB), dispBuf (544 KB), depthBuf (272 KB), fontAtlas (64 KB)
    // Total = 1,424 KB out of 2,048 KB VRAM!
    drawBuf_ = reinterpret_cast<void*>(0);
    dispBuf_ = reinterpret_cast<void*>(kBufW * kScrH * 4);
    depthBuf_ = reinterpret_cast<void*>(kBufW * kScrH * 4 * 2);
    uint32_t fontVramOff = static_cast<uint32_t>(kBufW * kScrH * 4 * 2 + kBufW * kScrH * 2);
    fontAtlas_ = reinterpret_cast<uint32_t*>(0x04000000u + fontVramOff);

    buildFontAtlas();

    sceGuInit();
    sceGuStart(GU_DIRECT, gDisplayList);
    sceGuDrawBuffer(GU_PSM_8888, drawBuf_, kBufW);
    sceGuDispBuffer(kScrW, kScrH, dispBuf_, kBufW);
    sceGuDepthBuffer(depthBuf_, kBufW);
    sceGuOffset(2048 - (kScrW / 2), 2048 - (kScrH / 2));
    sceGuViewport(2048, 2048, kScrW, kScrH);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, kScrW, kScrH);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuFrontFace(GU_CW);
    sceGuShadeModel(GU_SMOOTH);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
#endif

    initialized_ = true;
    return true;
}

void GuGraphics::shutdown() {
    if (!initialized_) return;
#ifdef __PSP__
    sceGuDisplay(GU_FALSE);
    sceGuTerm();
#endif
    initialized_ = false;
}

void GuGraphics::buildFontAtlas() {
    // Compute exact trimmed ink width per glyph and left-align ink into each 8x8 atlas cell
    for (int ch = 32; ch <= 126; ++ch) {
        int idx = ch - 32;
        const uint8_t* cols = glyph5x7(static_cast<char>(ch));
        int firstCol = 5, lastCol = -1;
        for (int cx = 0; cx < 5; ++cx) {
            if (cols[cx] != 0) {
                if (cx < firstCol) firstCol = cx;
                if (cx > lastCol) lastCol = cx;
            }
        }
        glyphInkW_[idx] = (lastCol >= firstCol) ? static_cast<uint8_t>(lastCol - firstCol + 1) : 3;
    }
#ifdef __PSP__
    if (!fontAtlas_) return;
    std::memset(fontAtlas_, 0, static_cast<size_t>(fontAtlasW_ * fontAtlasH_) * 4u);
    for (int ch = 32; ch <= 126; ++ch) {
        int idx = ch - 32;
        int cellX = (idx % 16) * 8;
        int cellY = (idx / 16) * 8;
        const uint8_t* cols = glyph5x7(static_cast<char>(ch));
        int firstCol = 5;
        for (int cx = 0; cx < 5; ++cx) {
            if (cols[cx] != 0) { firstCol = cx; break; }
        }
        if (firstCol >= 5) continue;
        for (int cx = firstCol; cx < 5; ++cx) {
            uint8_t colBits = cols[cx];
            int dstX = cx - firstCol;
            for (int cy = 0; cy < 7; ++cy) {
                if (colBits & (1u << cy)) {
                    fontAtlas_[(cellY + cy) * fontAtlasW_ + (cellX + dstX)] = 0xFFFFFFFFu;
                }
            }
        }
    }
    sceKernelDcacheWritebackAll();
#endif
}

void GuGraphics::beginFrame(ColorRGBA clearColor, bool clearDepth) {
#ifdef __PSP__
    sceGuStart(GU_DIRECT, gDisplayList);
    sceGuViewport(2048, 2048, kScrW, kScrH);
    sceGuScissor(0, 0, kScrW, kScrH);
    sceGuClearColor(clearColor.toABGR8888());
    if (clearDepth) {
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
    } else {
        sceGuClear(GU_COLOR_BUFFER_BIT);
    }
    ensure2DState();
#else
    (void)clearColor;
    (void)clearDepth;
#endif
}

void GuGraphics::flushAndSync() {
#ifdef __PSP__
    sceGuFinish();
    sceGuSync(0, 0);
#endif
}

void GuGraphics::swapBuffers(bool waitVblank) {
#ifdef __PSP__
    if (waitVblank) {
        sceDisplayWaitVblankStart();
    }
    sceGuSwapBuffers();
#else
    (void)waitVblank;
#endif
}

void GuGraphics::endFrame(bool waitVblank) {
    flushAndSync();
    swapBuffers(waitVblank);
}

void GuGraphics::ensure2DState() {
#ifdef __PSP__
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
#endif
}

void GuGraphics::fillRect(int x, int y, int w, int h, ColorRGBA col) {
    if (w <= 0 || h <= 0) return;
#ifdef __PSP__
    sceGuDisable(GU_TEXTURE_2D);
    auto* v = static_cast<Vertex2DColor*>(sceGuGetMemory(2 * sizeof(Vertex2DColor)));
    uint32_t c = col.toABGR8888();
    v[0] = {c, static_cast<int16_t>(x), static_cast<int16_t>(y), 0};
    v[1] = {c, static_cast<int16_t>(x + w), static_cast<int16_t>(y + h), 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, nullptr, v);
#else
    (void)x; (void)y; (void)col;
#endif
}

void GuGraphics::fillRectGradientV(int x, int y, int w, int h, ColorRGBA top, ColorRGBA bottom) {
    if (w <= 0 || h <= 0) return;
#ifdef __PSP__
    sceGuDisable(GU_TEXTURE_2D);
    auto* v = static_cast<Vertex2DColor*>(sceGuGetMemory(4 * sizeof(Vertex2DColor)));
    uint32_t ct = top.toABGR8888();
    uint32_t cb = bottom.toABGR8888();
    v[0] = {ct, static_cast<int16_t>(x), static_cast<int16_t>(y), 0};
    v[1] = {ct, static_cast<int16_t>(x + w), static_cast<int16_t>(y), 0};
    v[2] = {cb, static_cast<int16_t>(x), static_cast<int16_t>(y + h), 0};
    v[3] = {cb, static_cast<int16_t>(x + w), static_cast<int16_t>(y + h), 0};
    sceGuDrawArray(GU_TRIANGLE_STRIP, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 4, nullptr, v);
#else
    (void)x; (void)y; (void)top; (void)bottom;
#endif
}

void GuGraphics::drawHLine(int x, int y, int w, ColorRGBA col) {
    fillRect(x, y, w, 1, col);
}

void GuGraphics::drawVLine(int x, int y, int h, ColorRGBA col) {
    fillRect(x, y, 1, h, col);
}

void GuGraphics::drawRectOutline(int x, int y, int w, int h, ColorRGBA col, int thickness) {
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    fillRect(x, y, w, thickness, col);
    fillRect(x, y + h - thickness, w, thickness, col);
    fillRect(x, y, thickness, h, col);
    fillRect(x + w - thickness, y, thickness, h, col);
}

int GuGraphics::measureTextWidth(const std::string& text, float scale) const {
    int iscale = snapFontScale(scale);
    int w = 0;
    size_t i = 0;
    while (i < text.size()) {
        uint8_t ch = nextGlyphChar(text, i);
        w += computeGlyphAdvance(ch, glyphInkW_) * iscale;
    }
    return w;
}

int GuGraphics::drawText(int x, int y, const std::string& text, ColorRGBA col, float scale) {
    if (text.empty()) return 0;
    int iscale = snapFontScale(scale);
#ifdef __PSP__
    struct GlyphRun { uint8_t ch; int gx; int inkW; };
    std::vector<GlyphRun> runs;
    runs.reserve(text.size());
    int curX = x;
    size_t i = 0;
    while (i < text.size()) {
        uint8_t ch = nextGlyphChar(text, i);
        if (ch >= 33 && ch <= 126) {
            runs.push_back({ch, curX, glyphInkW_[ch - 32]});
        }
        curX += computeGlyphAdvance(ch, glyphInkW_) * iscale;
    }
    if (runs.empty()) return curX - x;

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, fontAtlasW_, fontAtlasH_, fontAtlasW_, fontAtlas_);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);

    auto* v = static_cast<Vertex2DTex*>(sceGuGetMemory(runs.size() * 2 * sizeof(Vertex2DTex)));
    uint32_t c = col.toABGR8888();
    float gy = static_cast<float>(y);
    float gh = static_cast<float>(7 * iscale);

    for (size_t k = 0; k < runs.size(); ++k) {
        int idx = runs[k].ch - 32;
        float u0 = static_cast<float>((idx % 16) * 8);
        float v0 = static_cast<float>((idx / 16) * 8);
        float iw = static_cast<float>(runs[k].inkW);
        float gx = static_cast<float>(runs[k].gx);
        v[k * 2 + 0] = {u0, v0, c, gx, gy, 0.0f};
        v[k * 2 + 1] = {u0 + iw, v0 + 7.0f, c, gx + iw * static_cast<float>(iscale), gy + gh, 0.0f};
    }
    sceGuDrawArray(
        GU_SPRITES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
        static_cast<int>(runs.size() * 2),
        nullptr,
        v
    );
    return curX - x;
#else
    (void)x; (void)y; (void)col;
    return measureTextWidth(text, static_cast<float>(iscale));
#endif
}

void GuGraphics::drawTextClipped(int x, int y, int maxW, const std::string& text, ColorRGBA col, float scale) {
    if (maxW <= 0 || text.empty()) return;
    int iscale = snapFontScale(scale);
    if (measureTextWidth(text, scale) <= maxW) {
        drawText(x, y, text, col, scale);
        return;
    }
    const int ellW = measureTextWidth("...", scale);
    int limit = std::max(0, maxW - ellW);
    std::string out;
    int cur = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t prev = i;
        uint8_t ch = nextGlyphChar(text, i);
        int adv = computeGlyphAdvance(ch, glyphInkW_) * iscale;
        if (cur + adv > limit) break;
        out.append(text, prev, i - prev);
        cur += adv;
    }
    out += "...";
    drawText(x, y, out, col, scale);
}

int GuGraphics::drawTextWrapped(
    int x, int y, int maxW, int maxLines,
    const std::string& text, ColorRGBA col, float scale, int lineStep
) {
    if (maxW <= 0 || maxLines <= 0 || text.empty()) return 0;
    int iscale = snapFontScale(scale);
    int linesDrawn = 0;
    size_t pos = 0;
    while (pos < text.size() && linesDrawn < maxLines) {
        while (pos < text.size() && text[pos] == ' ') ++pos;
        if (pos >= text.size()) break;

        size_t lineStart = pos;
        size_t lastBreak = pos;
        int curW = 0;
        bool forcedNewline = false;

        while (pos < text.size()) {
            if (text[pos] == '\n') {
                lastBreak = pos;
                ++pos;
                forcedNewline = true;
                break;
            }
            size_t next = pos;
            uint8_t ch = nextGlyphChar(text, next);
            int adv = computeGlyphAdvance(ch, glyphInkW_) * iscale;
            if (curW + adv > maxW && pos > lineStart) {
                break;
            }
            curW += adv;
            pos = next;
            if (ch == ' ' || ch == '-' || ch == '/' || ch == '_') {
                lastBreak = pos;
            }
        }

        size_t lineEnd = pos;
        if (!forcedNewline && pos < text.size() && lastBreak > lineStart) {
            lineEnd = lastBreak;
            pos = lastBreak;
        }
        std::string line = text.substr(lineStart, lineEnd - lineStart);
        while (!line.empty() && line.back() == ' ') line.pop_back();

        if (linesDrawn == maxLines - 1 && pos < text.size()) {
            drawTextClipped(x, y + linesDrawn * lineStep, maxW, line + "...", col, scale);
        } else {
            drawText(x, y + linesDrawn * lineStep, line, col, scale);
        }
        ++linesDrawn;
    }
    return linesDrawn;
}

void GuGraphics::drawTexture(const PspTexture& tex, int x, int y, int w, int h, ColorRGBA tint) {
    if (!tex.pixels || tex.texW <= 0 || tex.texH <= 0 || w <= 0 || h <= 0) return;
#ifdef __PSP__
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_4444, 0, 0, 0);
    sceGuTexImage(0, tex.texW, tex.texH, tex.texW, tex.pixels);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);

    auto* v = static_cast<Vertex2DTex*>(sceGuGetMemory(2 * sizeof(Vertex2DTex)));
    uint32_t c = tint.toABGR8888();
    v[0] = {0.0f, 0.0f, c, static_cast<float>(x), static_cast<float>(y), 0.0f};
    v[1] = {static_cast<float>(tex.srcW), static_cast<float>(tex.srcH), c,
            static_cast<float>(x + w), static_cast<float>(y + h), 0.0f};
    sceGuDrawArray(
        GU_SPRITES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
        2, nullptr, v
    );
#else
    (void)x; (void)y; (void)w; (void)h; (void)tint;
#endif
}

RectI GuGraphics::fitTextureRect(const PspTexture& tex, const RectI& box) {
    if (box.w <= 0 || box.h <= 0) return {};
    float aspect = tex.aspect > 0.05f ? tex.aspect : 0.75f;
    float boxAspect = static_cast<float>(box.w) / static_cast<float>(box.h);
    int dw = box.w;
    int dh = box.h;
    if (aspect > boxAspect) {
        dh = std::max(1, static_cast<int>(static_cast<float>(box.w) / aspect));
    } else {
        dw = std::max(1, static_cast<int>(static_cast<float>(box.h) * aspect));
    }
    int dx = box.x + (box.w - dw) / 2;
    int dy = box.y + (box.h - dh) / 2;
    return {dx, dy, dw, dh};
}

RectI GuGraphics::drawTextureFit(const PspTexture& tex, const RectI& box, ColorRGBA tint) {
    if (!tex.pixels || box.w <= 0 || box.h <= 0) return {};
    RectI fitted = fitTextureRect(tex, box);
    drawTexture(tex, fitted.x, fitted.y, fitted.w, fitted.h, tint);
    return fitted;
}

void GuGraphics::drawQrCode(const QrMatrix& qr, int x, int y, int maxSize) {
    if (qr.size <= 0 || maxSize < 25) return;
    int quiet = 2;
    int totalModules = qr.size + quiet * 2;
    int modPx = std::max(1, maxSize / totalModules);
    int fullPx = modPx * totalModules;
    int ox = x + (maxSize - fullPx) / 2;
    int oy = y + (maxSize - fullPx) / 2;

    fillRect(ox, oy, fullPx, fullPx, ColorRGBA(255, 255, 255, 255));
    ColorRGBA dark(12, 16, 22, 255);
    for (int my = 0; my < qr.size; ++my) {
        for (int mx = 0; mx < qr.size; ++mx) {
            if (qr.at(mx, my)) {
                fillRect(ox + (mx + quiet) * modPx, oy + (my + quiet) * modPx, modPx, modPx, dark);
            }
        }
    }
}

    // Remove unused 3D box viewer — PSP uses fast 2D cover showcase!
} // namespace rommpsp
