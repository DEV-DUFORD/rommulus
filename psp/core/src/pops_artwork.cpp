#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/romm_api.hpp"
#include "pops_defaults.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <src/webp/decode.h>
extern "C" {
#include <ps2png.h>
}

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#include <stb/stb_image.h>

namespace rommpsp {
namespace {

bool decodeArtRegion(const uint8_t* data, size_t size, bool cropToFill,
                     int maxW, int maxH, int& outW, int& outH, std::vector<uint8_t>& pixels) {
    if (!data || size < 12 || size > 2 * 1024 * 1024 || maxW <= 0 || maxH <= 0) return false;
    int w = 0, h = 0, components = 0;
    const bool webp = !std::memcmp(data, "RIFF", 4) && !std::memcmp(data + 8, "WEBP", 4);
    bool canScaleInDecoder = false;
    if (webp) {
        WebPBitstreamFeatures features{};
        if (WebPGetFeatures(data, size, &features) != VP8_STATUS_OK) return false;
        w = features.width;
        h = features.height;
        // Opaque VP8 scales in rows. Lossless and alpha planes can require a full-size buffer.
        canScaleInDecoder = features.format == 1 && !features.has_alpha && !features.has_animation;
    } else if (!stbi_info_from_memory(data, static_cast<int>(size), &w, &h, &components)) {
        return false;
    }
    // Bound decoded memory on the 32 MB PSP-1000, independently of compressed size.
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (!canScaleInDecoder && w * h > 2097152)) return false;

    int cropW = w, cropH = h, left = 0, top = 0;
    int dstW = maxW, dstH = maxH;
    if (cropToFill) {
        cropW = std::max(1, std::min(w, h * maxW / maxH));
        cropH = std::max(1, std::min(h, w * maxH / maxW));
        left = (w - cropW) / 2;
        top = (h - cropH) / 2;
    } else {
        if (static_cast<int64_t>(w) * maxH >= static_cast<int64_t>(h) * maxW) {
            dstW = maxW;
            dstH = std::max(1, static_cast<int>((static_cast<int64_t>(h) * maxW + w / 2) / w));
        } else {
            dstH = maxH;
            dstW = std::max(1, static_cast<int>((static_cast<int64_t>(w) * maxH + h / 2) / h));
        }
    }

    if (webp) {
        WebPDecoderConfig config;
        if (!WebPInitDecoderConfig(&config)) return false;
        if (cropToFill) {
            config.options.use_cropping = 1;
            config.options.crop_left = left;
            config.options.crop_top = top;
            config.options.crop_width = cropW;
            config.options.crop_height = cropH;
        }
        config.options.use_scaling = 1;
        config.options.scaled_width = dstW;
        config.options.scaled_height = dstH;
        pixels.resize(static_cast<size_t>(dstW) * dstH * 4);
        config.output.colorspace = MODE_RGBA;
        config.output.is_external_memory = 1;
        config.output.u.RGBA.rgba = pixels.data();
        config.output.u.RGBA.stride = dstW * 4;
        config.output.u.RGBA.size = pixels.size();
        VP8StatusCode rc = WebPDecode(data, size, &config);
        WebPFreeDecBuffer(&config.output);
        if (rc != VP8_STATUS_OK) {
            pixels.clear();
            return false;
        }
        outW = dstW;
        outH = dstH;
        return true;
    }

    uint8_t* rgba = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &components, 4);
    if (!rgba) return false;
    pixels.resize(static_cast<size_t>(dstW) * dstH * 4);
    for (int y = 0; y < dstH; ++y) {
        int y0 = y * cropH / dstH, y1 = std::max(y0 + 1, (y + 1) * cropH / dstH);
        for (int x = 0; x < dstW; ++x) {
            int x0 = x * cropW / dstW, x1 = std::max(x0 + 1, (x + 1) * cropW / dstW);
            unsigned sum[4] = {};
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* p = rgba + ((sy + top) * w + x0 + left) * 4;
                for (int sx = x0; sx < x1; ++sx, p += 4) {
                    for (int c = 0; c < 4; ++c) sum[c] += p[c];
                }
            }
            const unsigned area = static_cast<unsigned>((x1 - x0) * (y1 - y0));
            for (int c = 0; c < 4; ++c) {
                pixels[(y * dstW + x) * 4 + c] = static_cast<uint8_t>(sum[c] / area);
            }
        }
    }
    stbi_image_free(rgba);
    outW = dstW;
    outH = dstH;
    return true;
}

bool decodeArt(const uint8_t* data, size_t size, int width, int height, std::vector<uint8_t>& pixels) {
    int outW = 0, outH = 0;
    return decodeArtRegion(data, size, true, width, height, outW, outH, pixels);
}

void boxBlurSeparable(std::vector<uint8_t>& rgba, int w, int h, int radius, int passes) {
    if (radius <= 0 || passes <= 0 || w <= 0 || h <= 0) return;
    std::vector<uint8_t> tmp(rgba.size());
    const int span = radius * 2 + 1;

    for (int pass = 0; pass < passes; ++pass) {
        // Horizontal pass
        for (int y = 0; y < h; ++y) {
            const uint8_t* srcRow = rgba.data() + static_cast<size_t>(y) * w * 4;
            uint8_t* dstRow = tmp.data() + static_cast<size_t>(y) * w * 4;
            int sum[3] = {};
            for (int k = -radius; k <= radius; ++k) {
                int cx = std::clamp(k, 0, w - 1);
                for (int c = 0; c < 3; ++c) sum[c] += srcRow[cx * 4 + c];
            }
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 3; ++c) dstRow[x * 4 + c] = static_cast<uint8_t>(sum[c] / span);
                dstRow[x * 4 + 3] = 255;
                int xOut = std::clamp(x - radius, 0, w - 1);
                int xIn = std::clamp(x + radius + 1, 0, w - 1);
                for (int c = 0; c < 3; ++c) sum[c] += srcRow[xIn * 4 + c] - srcRow[xOut * 4 + c];
            }
        }
        // Vertical pass
        for (int x = 0; x < w; ++x) {
            int sum[3] = {};
            for (int k = -radius; k <= radius; ++k) {
                int cy = std::clamp(k, 0, h - 1);
                const uint8_t* p = tmp.data() + (static_cast<size_t>(cy) * w + x) * 4;
                for (int c = 0; c < 3; ++c) sum[c] += p[c];
            }
            for (int y = 0; y < h; ++y) {
                uint8_t* dst = rgba.data() + (static_cast<size_t>(y) * w + x) * 4;
                for (int c = 0; c < 3; ++c) dst[c] = static_cast<uint8_t>(sum[c] / span);
                dst[3] = 255;
                int yOut = std::clamp(y - radius, 0, h - 1);
                int yIn = std::clamp(y + radius + 1, 0, h - 1);
                const uint8_t* pOut = tmp.data() + (static_cast<size_t>(yOut) * w + x) * 4;
                const uint8_t* pIn = tmp.data() + (static_cast<size_t>(yIn) * w + x) * 4;
                for (int c = 0; c < 3; ++c) sum[c] += pIn[c] - pOut[c];
            }
        }
    }
}

// Signed distance to a rounded rectangle centered at (cx, cy) with half-extents (hx, hy).
float roundedBoxSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float qx = std::fabs(px - cx) - (hx - r);
    float qy = std::fabs(py - cy) - (hy - r);
    float outDist = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
    float inDist = std::min(std::max(qx, qy), 0.0f);
    return outDist + inDist - r;
}

inline void blendOver(uint8_t* dst, uint8_t sr, uint8_t sg, uint8_t sb, int alpha255) {
    if (alpha255 <= 0) return;
    if (alpha255 >= 255) {
        dst[0] = sr; dst[1] = sg; dst[2] = sb; dst[3] = 255;
        return;
    }
    const int inv = 255 - alpha255;
    dst[0] = static_cast<uint8_t>((sr * alpha255 + dst[0] * inv + 127) / 255);
    dst[1] = static_cast<uint8_t>((sg * alpha255 + dst[1] * inv + 127) / 255);
    dst[2] = static_cast<uint8_t>((sb * alpha255 + dst[2] * inv + 127) / 255);
    dst[3] = 255;
}

// Option A: Ambient blurred backdrop + left XMB readability scrim + crisp uncropped right-framed screenshot.
bool composeAmbientFramedBackground(const uint8_t* data, size_t size, std::vector<uint8_t>& outRgba) {
    constexpr int kW = 480;
    constexpr int kH = 272;
    constexpr int kSlotX = 236;
    constexpr int kSlotY = 42;
    constexpr int kSlotW = 228;
    constexpr int kSlotH = 188;

    std::vector<uint8_t> backdrop;
    if (!decodeArt(data, size, kW, kH, backdrop)) return false;

    int fw = 0, fh = 0;
    std::vector<uint8_t> framed;
    if (!decodeArtRegion(data, size, false, kSlotW, kSlotH, fw, fh, framed)) return false;

    // 1. Soften backdrop into a color-matched ambient wallpaper (3-pass box blur ~ Gaussian r=14).
    boxBlurSeparable(backdrop, kW, kH, 10, 3);

    // 2. Smooth left-to-right XMB readability scrim so white XMB title text & 80x80 ICON0 always pop.
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            float t = std::clamp((static_cast<float>(x) - kW * 0.12f) / (kW * 0.62f), 0.0f, 1.0f);
            t = t * t * (3.0f - 2.0f * t);
            int alpha = static_cast<int>(185.0f + (95.0f - 185.0f) * t);
            if (y < 32 && x > 350) alpha = std::min(230, alpha + 40);
            uint8_t* p = backdrop.data() + (static_cast<size_t>(y) * kW + x) * 4;
            blendOver(p, 8, 12, 20, alpha);
        }
    }

    // 3. Center the uncropped screenshot inside the right showcase slot with drop shadow & rounded border.
    const int fx = kSlotX + (kSlotW - fw) / 2;
    const int fy = kSlotY + (kSlotH - fh) / 2;
    const float cx = fx + fw * 0.5f;
    const float cy = fy + fh * 0.5f;
    const float hx = fw * 0.5f;
    const float hy = fh * 0.5f;
    const float radius = std::min(6.0f, std::min(hx, hy) * 0.5f);

    // Soft drop shadow
    const int shPad = 14;
    const int sx0 = std::max(0, fx - shPad);
    const int sy0 = std::max(0, fy - shPad + 5);
    const int sx1 = std::min(kW, fx + fw + shPad);
    const int sy1 = std::min(kH, fy + fh + shPad + 5);
    for (int y = sy0; y < sy1; ++y) {
        for (int x = sx0; x < sx1; ++x) {
            float d = roundedBoxSdf(x + 0.5f, y + 0.5f, cx, cy + 5.0f, hx + 1.0f, hy + 1.0f, radius + 1.0f);
            if (d >= 12.0f) continue;
            float falloff = (d <= 0.0f) ? 1.0f : std::max(0.0f, 1.0f - d / 12.0f);
            int sa = static_cast<int>(165.0f * falloff * falloff);
            blendOver(backdrop.data() + (static_cast<size_t>(y) * kW + x) * 4, 0, 0, 0, sa);
        }
    }

    // Anti-aliased rounded screenshot fill + 1 px subtle bright rim
    const int bx0 = std::max(0, fx - 2);
    const int by0 = std::max(0, fy - 2);
    const int bx1 = std::min(kW, fx + fw + 2);
    const int by1 = std::min(kH, fy + fh + 2);
    for (int y = by0; y < by1; ++y) {
        for (int x = bx0; x < bx1; ++x) {
            float d = roundedBoxSdf(x + 0.5f, y + 0.5f, cx, cy, hx, hy, radius);
            uint8_t* dst = backdrop.data() + (static_cast<size_t>(y) * kW + x) * 4;
            if (d < 0.5f) {
                int lx = std::clamp(x - fx, 0, fw - 1);
                int ly = std::clamp(y - fy, 0, fh - 1);
                const uint8_t* sp = framed.data() + (static_cast<size_t>(ly) * fw + lx) * 4;
                int cov = static_cast<int>(std::clamp(0.5f - d, 0.0f, 1.0f) * 255.0f + 0.5f);
                blendOver(dst, sp[0], sp[1], sp[2], cov);
            }
            if (d >= -1.0f && d <= 0.8f) {
                float rim = 1.0f - std::fabs(d + 0.1f) / 0.9f;
                int ra = static_cast<int>(std::clamp(rim, 0.0f, 1.0f) * 180.0f);
                blendOver(dst, 220, 236, 255, ra);
            }
        }
    }

    outRgba = std::move(backdrop);
    return true;
}

} // namespace

PopsArtwork fetchPopsArtwork(RommApiClient& api, const RomDetail& detail) {
    PopsArtwork art;
    auto fetch = [&](const std::string& url, int w, int h, std::vector<uint8_t>& pixels) {
        auto image = api.downloadBinary(url, 10, 2 * 1024 * 1024);
        return image.success && decodeArt(image.value.data(), image.value.size(), w, h, pixels);
    };
    const auto& box = detail.boxArt;
    auto tryCover = [&](const std::string& url) {
        if (art.iconRgba.empty() && !url.empty()) fetch(url, 80, 80, art.iconRgba);
    };
    // RomM may advertise the original large JPEG as box2d.png, or only return a cover path.
    // Prefer its scaled-decode-friendly WebP sibling before falling back to the thumbnail.
    const std::string base = api.origin() + "/assets/romm/resources/roms/";
    std::string webp;
    for (const auto* url : {&box.box2dFront, &box.coverSmall, &box.coverLarge}) {
        if (url->compare(0, base.size(), base) != 0) continue;
        const auto folder = url->rfind(url == &box.box2dFront ? "/box2d/box2d." : "/cover/");
        if (folder != std::string::npos) {
            webp = url->substr(0, folder) + "/box2d/box2d.webp";
            break;
        }
    }
    tryCover(webp);
    if (box.box2dFront != webp) tryCover(box.box2dFront);
    if (box.coverSmall != box.box2dFront) tryCover(box.coverSmall);
    if (box.coverLarge != box.coverSmall && box.coverLarge != box.box2dFront) {
        tryCover(box.coverLarge);
    }
    if (!detail.screenshotUrls.empty() && !detail.screenshotUrls.front().empty()) {
        auto image = api.downloadBinary(detail.screenshotUrls.front(), 10, 2 * 1024 * 1024);
        if (image.success) {
            composeAmbientFramedBackground(image.value.data(), image.value.size(), art.backgroundRgba);
        }
    }
    return art;
}

bool writePopsArtwork(FILE* out, const PopsArtwork& art, uint32_t& iconEnd, uint32_t& backgroundEnd) {
    std::vector<uint8_t> logo;
    if (art.iconRgba.empty() && !decodeArt(kICON0, sizeof(kICON0), 80, 80, logo)) return false;
    const auto& icon = art.iconRgba.empty() ? logo : art.iconRgba;
    if (icon.size() != 80 * 80 * 4 || png_write_rgba(out, icon.data(), 80, 80) != 0) return false;
    long pos = std::ftell(out);
    if (pos < 0) return false;
    iconEnd = static_cast<uint32_t>(pos);
    if (art.backgroundRgba.empty()) {
        if (std::fwrite(kPIC1, 1, sizeof(kPIC1), out) != sizeof(kPIC1)) return false;
    } else if (art.backgroundRgba.size() != 480 * 272 * 4 ||
               png_write_rgba(out, art.backgroundRgba.data(), 480, 272) != 0) {
        return false;
    }
    pos = std::ftell(out);
    if (pos < 0) return false;
    backgroundEnd = static_cast<uint32_t>(pos);
    return true;
}

} // namespace rommpsp
