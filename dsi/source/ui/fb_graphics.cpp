#include "fb_graphics.hpp"
#include "font_5x7.hpp"

#include <algorithm>
#include <cstring>
#include <nds.h>
#include <vector>

namespace rommdsi {

namespace {

inline uint16_t blendRgb15(uint16_t dst, uint16_t src, int alpha256) {
    if (alpha256 >= 256) return src;
    if (alpha256 <= 0) return dst;
    int inv = 256 - alpha256;
    int dr = dst & 31, dg = (dst >> 5) & 31, db = (dst >> 10) & 31;
    int sr = src & 31, sg = (src >> 5) & 31, sb = (src >> 10) & 31;
    int r = (sr * alpha256 + dr * inv) >> 8;
    int g = (sg * alpha256 + dg * inv) >> 8;
    int b = (sb * alpha256 + db * inv) >> 8;
    return static_cast<uint16_t>(0x8000u | (b << 10) | (g << 5) | r);
}

} // namespace

void FbCanvas::clear(ColorRGBA c) {
    if (!buf_) return;
    uint16_t v = c.toRGB15();
    uint32_t v32 = static_cast<uint32_t>(v) | (static_cast<uint32_t>(v) << 16);
    uint32_t* p = reinterpret_cast<uint32_t*>(buf_);
    constexpr size_t count = (kWidth * kHeight) / 2;
    for (size_t i = 0; i < count; ++i) p[i] = v32;
}

void FbCanvas::clearTransparent() {
    if (!buf_) return;
    std::memset(buf_, 0, kWidth * kHeight * sizeof(uint16_t));
}

void FbCanvas::fillVerticalGradient(int x, int y, int w, int h, ColorRGBA top, ColorRGBA bottom) {
    if (!buf_ || w <= 0 || h <= 0) return;
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kWidth, x + w), y1 = std::min(kHeight, y + h);
    if (x0 >= x1 || y0 >= y1) return;
    int span = std::max(1, h - 1);
    for (int py = y0; py < y1; ++py) {
        int t = ((py - y) * 256) / span;
        int inv = 256 - t;
        uint8_t r = static_cast<uint8_t>((top.r * inv + bottom.r * t) >> 8);
        uint8_t g = static_cast<uint8_t>((top.g * inv + bottom.g * t) >> 8);
        uint8_t b = static_cast<uint8_t>((top.b * inv + bottom.b * t) >> 8);
        uint16_t c15 = ColorRGBA(r, g, b).toRGB15();
        uint16_t* row = buf_ + py * kWidth + x0;
        for (int px = x0; px < x1; ++px) *row++ = c15;
    }
}

void FbCanvas::putPixel(int x, int y, uint16_t c15) {
    if (!buf_ || x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
    buf_[y * kWidth + x] = c15;
}

void FbCanvas::fillRect(int x, int y, int w, int h, ColorRGBA c) {
    if (!buf_ || w <= 0 || h <= 0) return;
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kWidth, x + w), y1 = std::min(kHeight, y + h);
    if (x0 >= x1 || y0 >= y1) return;
    uint16_t c15 = c.toRGB15();
    for (int py = y0; py < y1; ++py) {
        uint16_t* row = buf_ + py * kWidth + x0;
        for (int px = x0; px < x1; ++px) *row++ = c15;
    }
}

void FbCanvas::fillRectBlend(int x, int y, int w, int h, ColorRGBA c, int alpha256) {
    if (!buf_ || w <= 0 || h <= 0) return;
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kWidth, x + w), y1 = std::min(kHeight, y + h);
    if (x0 >= x1 || y0 >= y1) return;
    uint16_t src = c.toRGB15();
    for (int py = y0; py < y1; ++py) {
        uint16_t* row = buf_ + py * kWidth + x0;
        for (int px = x0; px < x1; ++px) {
            *row = blendRgb15(*row, src, alpha256);
            ++row;
        }
    }
}

void FbCanvas::fillRoundedRect(int x, int y, int w, int h, ColorRGBA c) {
    if (w < 4 || h < 4) {
        fillRect(x, y, w, h, c);
        return;
    }
    fillRect(x + 1, y, w - 2, h, c);
    fillRect(x, y + 1, 1, h - 2, c);
    fillRect(x + w - 1, y + 1, 1, h - 2, c);
}

void FbCanvas::drawRectBorder(int x, int y, int w, int h, ColorRGBA c) {
    if (w <= 0 || h <= 0) return;
    drawHLine(x, y, w, c);
    drawHLine(x, y + h - 1, w, c);
    drawVLine(x, y, h, c);
    drawVLine(x + w - 1, y, h, c);
}

void FbCanvas::drawHLine(int x, int y, int w, ColorRGBA c) {
    if (!buf_ || y < 0 || y >= kHeight || w <= 0) return;
    int x0 = std::max(0, x), x1 = std::min(kWidth, x + w);
    uint16_t c15 = c.toRGB15();
    uint16_t* row = buf_ + y * kWidth + x0;
    for (int px = x0; px < x1; ++px) *row++ = c15;
}

void FbCanvas::drawVLine(int x, int y, int h, ColorRGBA c) {
    if (!buf_ || x < 0 || x >= kWidth || h <= 0) return;
    int y0 = std::max(0, y), y1 = std::min(kHeight, y + h);
    uint16_t c15 = c.toRGB15();
    for (int py = y0; py < y1; ++py) buf_[py * kWidth + x] = c15;
}

static std::vector<uint32_t> decodeUtf8Codepoints(const std::string& text) {
    std::vector<uint32_t> cps;
    cps.reserve(text.size());
    auto isCont = [&](size_t idx) -> bool {
        return idx < text.size() && ((static_cast<unsigned char>(text[idx]) & 0xC0u) == 0x80u);
    };
    size_t i = 0;
    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        uint32_t cp = '?';
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && isCont(i + 1)) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && isCont(i + 1) && isCont(i + 2)) {
            cp = ((c & 0x0Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && isCont(i + 1) && isCont(i + 2) && isCont(i + 3)) {
            cp = ((c & 0x07u) << 18) |
                 ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            // Non-UTF-8 Latin-1 byte (e.g. FAT32 CP1252): treat as single Latin-1 codepoint without eating next ASCII char!
            cp = c;
            i += 1;
        }

        // Expand common multi-char symbols cleanly
        if (cp == 0x2122) { // ™
            cps.push_back('T'); cps.push_back('M');
        } else if (cp == 0x00AE) { // ®
            cps.push_back('('); cps.push_back('R'); cps.push_back(')');
        } else if (cp == 0x00A9) { // ©
            cps.push_back('('); cps.push_back('C'); cps.push_back(')');
        } else if (cp == 0x2026) { // …
            cps.push_back('.'); cps.push_back('.'); cps.push_back('.');
        } else {
            cps.push_back(cp);
        }
    }
    return cps;
}

// Returns tight proportional pixel width (including 1px inter-char gap) for a 5x7 glyph
static int glyphAdvance(uint32_t cp, int scale, int& outLeftCol, int& outRightCol) {
    if (cp == ' ') {
        outLeftCol = 0;
        outRightCol = -1;
        return 3 * scale;
    }
    const uint8_t* cols = glyph5x7Codepoint(cp);
    int left = 5, right = -1;
    for (int c = 0; c < 5; ++c) {
        if (cols[c] != 0) {
            if (c < left) left = c;
            right = c;
        }
    }
    if (right < left) {
        outLeftCol = 0;
        outRightCol = -1;
        return 3 * scale;
    }
    outLeftCol = left;
    outRightCol = right;
    return (right - left + 2) * scale; // ink width + 1px gap
}

int FbCanvas::measureText(const std::string& text, int scale) {
    if (text.empty() || scale <= 0) return 0;
    auto cps = decodeUtf8Codepoints(text);
    if (cps.empty()) return 0;
    int total = 0;
    for (uint32_t cp : cps) {
        int l = 0, r = 0;
        total += glyphAdvance(cp, scale, l, r);
    }
    return std::max(0, total - scale);
}

int FbCanvas::drawText(int x, int y, ColorRGBA c, const std::string& text, int scale, int maxWidth) {
    if (!buf_ || text.empty() || scale <= 0) return x;
    uint16_t c15 = c.toRGB15();
    int curX = x;
    int limitX = (maxWidth > 0) ? (x + maxWidth) : kWidth;

    auto cps = decodeUtf8Codepoints(text);
    if (maxWidth > 0) {
        int totalW = 0;
        for (uint32_t cp : cps) {
            int l = 0, r = 0;
            totalW += glyphAdvance(cp, scale, l, r);
        }
        if (totalW > 0) totalW -= scale;

        if (totalW > maxWidth) {
            int ellW = measureText("..", scale);
            int budget = std::max(0, maxWidth - ellW);
            int acc = 0;
            size_t keep = 0;
            while (keep < cps.size()) {
                int l = 0, r = 0;
                int adv = glyphAdvance(cps[keep], scale, l, r);
                if (acc + adv > budget) break;
                acc += adv;
                ++keep;
            }
            cps.resize(keep);
            if (maxWidth >= ellW + 6 * scale) {
                cps.push_back('.');
                cps.push_back('.');
            }
        }
    }

    for (uint32_t cp : cps) {
        int leftCol = 0, rightCol = -1;
        int adv = glyphAdvance(cp, scale, leftCol, rightCol);
        int inkW = (rightCol >= leftCol) ? (rightCol - leftCol + 1) * scale : 0;
        if (curX + inkW > limitX) break;
        if (rightCol >= leftCol) {
            const uint8_t* cols = glyph5x7Codepoint(cp);
            for (int col = leftCol; col <= rightCol; ++col) {
                uint8_t bits = cols[col];
                int dx = (col - leftCol) * scale;
                for (int row = 0; row < 7; ++row) {
                    if (bits & (1u << row)) {
                        if (scale == 1) {
                            putPixel(curX + dx, y + row, c15);
                        } else {
                            for (int sy = 0; sy < scale; ++sy) {
                                for (int sx = 0; sx < scale; ++sx) {
                                    putPixel(curX + dx + sx, y + row * scale + sy, c15);
                                }
                            }
                        }
                    }
                }
            }
        }
        curX += adv;
    }
    return curX;
}

void FbCanvas::drawTextCentered(int cx, int y, ColorRGBA c, const std::string& text, int scale, int maxWidth) {
    int w = measureText(text, scale);
    if (maxWidth > 0 && w > maxWidth) w = maxWidth;
    drawText(cx - w / 2, y, c, text, scale, maxWidth);
}

int FbCanvas::drawTextWrapped(int x, int y, int maxWidth, int maxLines, int lineHeight, ColorRGBA c, const std::string& text) {
    if (!buf_ || text.empty() || maxWidth < 12 || maxLines <= 0) return y;
    auto cps = decodeUtf8Codepoints(text);
    int curY = y;
    size_t pos = 0;
    int line = 0;

    auto renderSlice = [&](size_t a, size_t b, bool addEllipsis) {
        std::string s;
        // Re-render directly from decoded codepoints for exact proportional widths
        int curX = x;
        uint16_t c15 = c.toRGB15();
        int limitX = x + maxWidth;
        size_t endIdx = b;
        if (addEllipsis) {
            int ellW = measureText("..", 1);
            int acc = 0;
            size_t k = a;
            while (k < b) {
                int l = 0, r = 0;
                int adv = glyphAdvance(cps[k], 1, l, r);
                if (acc + adv > maxWidth - ellW) break;
                acc += adv;
                ++k;
            }
            endIdx = k;
        }
        for (size_t i = a; i < endIdx; ++i) {
            int l = 0, r = -1;
            int adv = glyphAdvance(cps[i], 1, l, r);
            if (r >= l && curX + (r - l + 1) <= limitX) {
                const uint8_t* cols = glyph5x7Codepoint(cps[i]);
                for (int col = l; col <= r; ++col) {
                    uint8_t bits = cols[col];
                    for (int row = 0; row < 7; ++row) {
                        if (bits & (1u << row)) putPixel(curX + (col - l), curY + row, c15);
                    }
                }
            }
            curX += adv;
        }
        if (addEllipsis) {
            drawText(curX, curY, c, "..", 1, std::max(0, limitX - curX));
        }
    };

    while (pos < cps.size() && line < maxLines) {
        while (pos < cps.size() && cps[pos] == ' ') ++pos;
        if (pos >= cps.size()) break;

        size_t p = pos;
        size_t lastSpace = std::string::npos;
        int w = 0;
        while (p < cps.size()) {
            if (cps[p] == '\n' || cps[p] == '\r') {
                lastSpace = p;
                break;
            }
            int l = 0, r = -1;
            int adv = glyphAdvance(cps[p], 1, l, r);
            int inkW = (r >= l) ? (r - l + 1) : 0;
            if (w + inkW > maxWidth && p > pos) break;
            if (cps[p] == ' ' || cps[p] == '-' || cps[p] == '_') lastSpace = p;
            w += adv;
            ++p;
        }

        size_t cut = p;
        bool isLastLine = (line == maxLines - 1);
        if (!isLastLine && p < cps.size() && cps[p] != ' ' && cps[p] != '\n' && cps[p] != '\r' &&
            lastSpace != std::string::npos && lastSpace > pos) {
            cut = (cps[lastSpace] == ' ') ? lastSpace : (lastSpace + 1);
        }
        renderSlice(pos, cut, isLastLine && cut < cps.size());
        pos = cut;
        while (pos < cps.size() && (cps[pos] == ' ' || cps[pos] == '\n' || cps[pos] == '\r')) ++pos;
        curY += lineHeight;
        ++line;
    }
    return curY;
}

void FbCanvas::blitRgb15(int x, int y, int w, int h, const uint16_t* pixels) {
    if (!buf_ || !pixels || w <= 0 || h <= 0) return;
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kWidth, x + w), y1 = std::min(kHeight, y + h);
    if (x0 >= x1 || y0 >= y1) return;
    int copyW = x1 - x0;
    for (int py = y0; py < y1; ++py) {
        const uint16_t* srcRow = pixels + (py - y) * w + (x0 - x);
        uint16_t* dstRow = buf_ + py * kWidth + x0;
        std::memcpy(dstRow, srcRow, static_cast<size_t>(copyW) * sizeof(uint16_t));
    }
}

void FbCanvas::drawTabIcon(TabIconId icon, int cx, int cy, ColorRGBA c) {
    switch (icon) {
        case TabIconId::Home:
            // Tiny house
            drawHLine(cx - 1, cy - 4, 3, c);
            drawHLine(cx - 3, cy - 3, 7, c);
            drawHLine(cx - 4, cy - 2, 9, c);
            fillRect(cx - 3, cy - 1, 7, 5, c);
            break;
        case TabIconId::Platforms:
            // 2x2 grid
            fillRect(cx - 4, cy - 4, 3, 3, c);
            fillRect(cx + 1, cy - 4, 3, 3, c);
            fillRect(cx - 4, cy + 1, 3, 3, c);
            fillRect(cx + 1, cy + 1, 3, 3, c);
            break;
        case TabIconId::Collections:
            // Stacked cards / bookmark
            fillRect(cx - 4, cy - 3, 8, 2, c);
            fillRect(cx - 4, cy, 8, 2, c);
            fillRect(cx - 4, cy + 3, 6, 2, c);
            break;
        case TabIconId::Search:
            // Magnifying glass
            drawRectBorder(cx - 4, cy - 4, 6, 6, c);
            drawHLine(cx + 1, cy + 1, 2, c);
            drawHLine(cx + 2, cy + 2, 2, c);
            drawHLine(cx + 3, cy + 3, 2, c);
            break;
        case TabIconId::Local:
            // SD card silhouette
            fillRect(cx - 3, cy - 4, 6, 8, c);
            drawHLine(cx - 2, cy - 2, 4, ColorRGBA::fromHex(0x0A1719));
            break;
        case TabIconId::Settings:
            // Gear / sliders
            drawHLine(cx - 4, cy - 3, 9, c);
            fillRect(cx - 2, cy - 4, 2, 3, c);
            drawHLine(cx - 4, cy, 9, c);
            fillRect(cx + 1, cy - 1, 2, 3, c);
            drawHLine(cx - 4, cy + 3, 9, c);
            fillRect(cx - 1, cy + 2, 2, 3, c);
            break;
    }
}

void FbCanvas::drawWifiIcon(int x, int y, bool connected, ColorRGBA activeColor, ColorRGBA dimColor) {
    ColorRGBA c = connected ? activeColor : dimColor;
    fillRect(x,     y + 5, 2, 2, c);
    fillRect(x + 3, y + 3, 2, 4, c);
    fillRect(x + 6, y + 1, 2, 6, connected ? activeColor : dimColor);
}

void FbCanvas::drawBatteryIcon(int x, int y, int percent, bool charging, ColorRGBA borderColor) {
    drawRectBorder(x, y, 14, 7, borderColor);
    fillRect(x + 14, y + 2, 2, 3, borderColor);
    int fillW = (std::clamp(percent, 0, 100) * 10) / 100;
    ColorRGBA fillCol = charging
        ? ColorRGBA::fromHex(0x4FC3F7)
        : (percent <= 20 ? ColorRGBA::fromHex(0xE04848) : ColorRGBA::fromHex(0x38C172));
    if (fillW > 0) {
        fillRect(x + 2, y + 2, fillW, 3, fillCol);
    }
}

void FbCanvas::drawQrCode(const QrMatrix& qr, int cx, int cy, int maxPixels) {
    if (qr.size <= 0 || maxPixels < 32) return;
    int quiet = 2;
    int totalModules = qr.size + quiet * 2;
    int modPx = std::max(1, maxPixels / totalModules);
    int drawSize = totalModules * modPx;
    int x0 = cx - drawSize / 2;
    int y0 = cy - drawSize / 2;

    // Bright white quiet zone for effortless phone scanning
    fillRect(x0, y0, drawSize, drawSize, ColorRGBA(255, 255, 255));
    ColorRGBA black(0, 0, 0);
    for (int my = 0; my < qr.size; ++my) {
        for (int mx = 0; mx < qr.size; ++mx) {
            if (qr.at(mx, my)) {
                fillRect(x0 + (mx + quiet) * modPx, y0 + (my + quiet) * modPx, modPx, modPx, black);
            }
        }
    }
}

void FbCanvas::presentToVram(uint16_t* vramDst) const {
    if (!buf_ || !vramDst) return;
    DC_FlushRange(buf_, kWidth * kHeight * sizeof(uint16_t));
    dmaCopy(buf_, vramDst, kWidth * kHeight * sizeof(uint16_t));
}

} // namespace rommdsi
