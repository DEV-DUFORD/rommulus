#include "texture_cache.hpp"
#include "romm3ds/core_manifest.hpp"
#include "romm3ds/romm_theme.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <png.h>
#include <jpeglib.h>
#ifdef ROMM3DS_HAS_WEBP
#include <webp/decode.h>
#endif

namespace romm3ds {

namespace {

// Standard PICA200 8x8 Morton Z-order swizzle LUT
static const uint8_t kMortonLut[64] = {
     0,  1,  8,  9,  2,  3, 10, 11,
    16, 17, 24, 25, 18, 19, 26, 27,
     4,  5, 12, 13,  6,  7, 14, 15,
    20, 21, 28, 29, 22, 23, 30, 31,
    32, 33, 40, 41, 34, 35, 42, 43,
    48, 49, 56, 57, 50, 51, 58, 59,
    36, 37, 44, 45, 38, 39, 46, 47,
    52, 53, 60, 61, 54, 55, 62, 63
};

int nextPow2(int v, int maxCap) {
    int p = 16;
    while (p < v && p < maxCap) p <<= 1;
    return std::min(p, maxCap);
}

// Convert linear RGBA8888 (top-down) into PICA200 Morton-tiled ABGR8888 (bottom-up for GPU_RGBA8)
void swizzleRgbaToPica(
    const uint8_t* srcRgba,
    int srcW,
    int srcH,
    int texW,
    int texH,
    std::vector<uint8_t>& outTiled
) {
    outTiled.assign(static_cast<size_t>(texW) * texH * 4, 0);
    for (int ty = 0; ty < texH; ty += 8) {
        for (int tx = 0; tx < texW; tx += 8) {
            for (int i = 0; i < 64; ++i) {
                int px = tx + (kMortonLut[i] & 7);
                int py = ty + (kMortonLut[i] >> 3);
                // PICA200 maps py=0 to UV v=1.0 (top) and py=texH-1 to UV v=0.0 (bottom)
                int srcY = py;
                size_t dstIdx = (static_cast<size_t>((ty >> 3) * (texW >> 3) + (tx >> 3)) * 64 + i) * 4;
                if (px < srcW && srcY >= 0 && srcY < srcH) {
                    size_t srcIdx = (static_cast<size_t>(srcY) * srcW + px) * 4;
                    // GPU_RGBA8 memory byte order on 3DS is [A, B, G, R]
                    outTiled[dstIdx + 0] = srcRgba[srcIdx + 3];
                    outTiled[dstIdx + 1] = srcRgba[srcIdx + 2];
                    outTiled[dstIdx + 2] = srcRgba[srcIdx + 1];
                    outTiled[dstIdx + 3] = srcRgba[srcIdx + 0];
                } else {
                    outTiled[dstIdx + 0] = 0;
                    outTiled[dstIdx + 1] = 0;
                    outTiled[dstIdx + 2] = 0;
                    outTiled[dstIdx + 3] = 0;
                }
            }
        }
    }
}

// Bilinear downscale RGBA8888 to fit within maxDim x maxDim (saves RAM & VRAM on 3DS!)
void resizeRgbaFit(
    const std::vector<uint8_t>& src,
    int srcW,
    int srcH,
    int maxDim,
    std::vector<uint8_t>& dst,
    int& dstW,
    int& dstH
) {
    if (srcW <= maxDim && srcH <= maxDim) {
        dst = src;
        dstW = srcW;
        dstH = srcH;
        return;
    }
    float scale = std::min(static_cast<float>(maxDim) / static_cast<float>(srcW),
                           static_cast<float>(maxDim) / static_cast<float>(srcH));
    dstW = std::max(1, static_cast<int>(srcW * scale));
    dstH = std::max(1, static_cast<int>(srcH * scale));
    dst.resize(static_cast<size_t>(dstW) * dstH * 4);

    for (int y = 0; y < dstH; ++y) {
        int sy = std::min(srcH - 1, (y * srcH) / dstH);
        for (int x = 0; x < dstW; ++x) {
            int sx = std::min(srcW - 1, (x * srcW) / dstW);
            const uint8_t* sp = &src[(static_cast<size_t>(sy) * srcW + sx) * 4];
            uint8_t* dp = &dst[(static_cast<size_t>(y) * dstW + x) * 4];
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
        }
    }
}

struct PngMemReader {
    const uint8_t* data;
    size_t size;
    size_t offset;
};

void pngReadFromMem(png_structp pngPtr, png_bytep outBytes, png_size_t byteCount) {
    auto* r = static_cast<PngMemReader*>(png_get_io_ptr(pngPtr));
    if (r->offset + byteCount > r->size) {
        png_error(pngPtr, "PNG EOF");
        return;
    }
    std::memcpy(outBytes, r->data + r->offset, byteCount);
    r->offset += byteCount;
}

bool decodePngRgba(const uint8_t* data, size_t len, std::vector<uint8_t>& outRgba, int& w, int& h, int maxDim = 256) {
    if (len < 8 || png_sig_cmp(data, 0, 8) != 0) return false;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    PngMemReader reader{data, len, 0};
    png_set_read_fn(png, &reader, pngReadFromMem);
    png_read_info(png, info);

    png_uint_32 pw = 0, ph = 0;
    int bitDepth = 0, colorType = 0, interlaceType = 0;
    png_get_IHDR(png, info, &pw, &ph, &bitDepth, &colorType, &interlaceType, nullptr, nullptr);
    if (pw == 0 || ph == 0 || pw > 16384 || ph > 16384) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }

    if (bitDepth == 16) png_set_strip_16(png);
    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) png_set_expand_gray_1_2_4_to_8(png);
    bool hasTrns = (png_get_valid(png, info, PNG_INFO_tRNS) != 0);
    if (hasTrns) png_set_tRNS_to_alpha(png);
    if (!hasTrns && (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_PALETTE)) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }
    int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);

    int srcW = static_cast<int>(pw);
    int srcH = static_cast<int>(ph);

    // For non-interlaced large LaunchBox PNG scans (e.g. 3025x4294 = 52 MB raw RGBA!), stream row-by-row
    // directly into a <=256x256 buffer (<300 KB RAM total!) so 3DS never OOMs on huge box scans!
    if (passes == 1 && (srcW > maxDim || srcH > maxDim)) {
        float scale = std::min(static_cast<float>(maxDim) / static_cast<float>(srcW),
                               static_cast<float>(maxDim) / static_cast<float>(srcH));
        w = std::max(1, static_cast<int>(srcW * scale));
        h = std::max(1, static_cast<int>(srcH * scale));
        outRgba.assign(static_cast<size_t>(w) * h * 4, 0);

        std::vector<uint8_t> rowBuf(static_cast<size_t>(srcW) * 4);
        int nextDstY = 0;
        for (int sy = 0; sy < srcH; ++sy) {
            png_read_row(png, rowBuf.data(), nullptr);
            while (nextDstY < h) {
                int wantSy = std::min(srcH - 1, (nextDstY * srcH) / h);
                if (wantSy != sy) break;
                uint8_t* dp = outRgba.data() + static_cast<size_t>(nextDstY) * w * 4;
                for (int dx = 0; dx < w; ++dx) {
                    int sx = std::min(srcW - 1, (dx * srcW) / w);
                    const uint8_t* sp = rowBuf.data() + static_cast<size_t>(sx) * 4;
                    dp[dx * 4 + 0] = sp[0];
                    dp[dx * 4 + 1] = sp[1];
                    dp[dx * 4 + 2] = sp[2];
                    dp[dx * 4 + 3] = sp[3];
                }
                ++nextDstY;
            }
        }
        png_destroy_read_struct(&png, &info, nullptr);
        return true;
    }

    // Small or interlaced PNG (cap interlaced at 2048px to stay safely inside 3DS heap)
    if (srcW > 2048 || srcH > 2048) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    w = srcW;
    h = srcH;
    outRgba.resize(static_cast<size_t>(w) * h * 4);
    std::vector<png_bytep> rows(static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) rows[y] = outRgba.data() + static_cast<size_t>(y) * w * 4;
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

struct JpegErrMgr {
    jpeg_error_mgr pub;
    jmp_buf setjmpBuf;
};

void jpegErrExit(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErrMgr*>(cinfo->err);
    longjmp(err->setjmpBuf, 1);
}

bool decodeJpegRgba(const uint8_t* data, size_t len, std::vector<uint8_t>& outRgba, int& w, int& h) {
    if (len < 3 || data[0] != 0xFF || data[1] != 0xD8) return false;
    jpeg_decompress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegErrExit;
    if (setjmp(jerr.setjmpBuf)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, static_cast<unsigned long>(len));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    cinfo.out_color_space = JCS_RGB;
    // Use hardware-friendly IDCT downscaling on very large covers/spines (>512px) to save 3DS RAM!
    if (cinfo.image_width > 2048 || cinfo.image_height > 2048) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 8;
    } else if (cinfo.image_width > 1024 || cinfo.image_height > 1024) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 4;
    } else if (cinfo.image_width > 512 || cinfo.image_height > 512) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 2;
    }

    jpeg_start_decompress(&cinfo);
    w = static_cast<int>(cinfo.output_width);
    h = static_cast<int>(cinfo.output_height);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    outRgba.resize(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> rowBuf(static_cast<size_t>(w) * 3);
    while (cinfo.output_scanline < cinfo.output_height) {
        int y = static_cast<int>(cinfo.output_scanline);
        JSAMPROW rowPtr = rowBuf.data();
        jpeg_read_scanlines(&cinfo, &rowPtr, 1);
        uint8_t* dst = outRgba.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = rowBuf[x * 3 + 0];
            dst[x * 4 + 1] = rowBuf[x * 3 + 1];
            dst[x * 4 + 2] = rowBuf[x * 3 + 2];
            dst[x * 4 + 3] = 255;
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return true;
}

// Stream-decode a PNG directly from FILE* into <=256x256 RGBA (<300 KB RAM even for 12+ MB 4K scans!)
bool decodePngFileRgba(const std::string& path, std::vector<uint8_t>& outRgba, int& w, int& h, int maxDim = 256) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    uint8_t sig[8];
    if (std::fread(sig, 1, 8, fp) != 8 || png_sig_cmp(sig, 0, 8) != 0) {
        std::fclose(fp);
        return false;
    }
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) { std::fclose(fp); return false; }
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        std::fclose(fp);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return false;
    }
    png_init_io(png, fp);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);

    png_uint_32 pw = 0, ph = 0;
    int bitDepth = 0, colorType = 0, interlaceType = 0;
    png_get_IHDR(png, info, &pw, &ph, &bitDepth, &colorType, &interlaceType, nullptr, nullptr);
    if (pw == 0 || ph == 0 || pw > 16384 || ph > 16384) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return false;
    }

    if (bitDepth == 16) png_set_strip_16(png);
    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) png_set_expand_gray_1_2_4_to_8(png);
    bool hasTrns = (png_get_valid(png, info, PNG_INFO_tRNS) != 0);
    if (hasTrns) png_set_tRNS_to_alpha(png);
    if (!hasTrns && (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_PALETTE)) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }
    int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);

    int srcW = static_cast<int>(pw);
    int srcH = static_cast<int>(ph);

    if (passes == 1 && (srcW > maxDim || srcH > maxDim)) {
        float scale = std::min(static_cast<float>(maxDim) / static_cast<float>(srcW),
                               static_cast<float>(maxDim) / static_cast<float>(srcH));
        w = std::max(1, static_cast<int>(srcW * scale));
        h = std::max(1, static_cast<int>(srcH * scale));
        outRgba.assign(static_cast<size_t>(w) * h * 4, 0);

        std::vector<uint8_t> rowBuf(static_cast<size_t>(srcW) * 4);
        int nextDstY = 0;
        for (int sy = 0; sy < srcH; ++sy) {
            png_read_row(png, rowBuf.data(), nullptr);
            while (nextDstY < h) {
                int wantSy = std::min(srcH - 1, (nextDstY * srcH) / h);
                if (wantSy != sy) break;
                uint8_t* dp = outRgba.data() + static_cast<size_t>(nextDstY) * w * 4;
                for (int dx = 0; dx < w; ++dx) {
                    int sx = std::min(srcW - 1, (dx * srcW) / w);
                    const uint8_t* sp = rowBuf.data() + static_cast<size_t>(sx) * 4;
                    dp[dx * 4 + 0] = sp[0];
                    dp[dx * 4 + 1] = sp[1];
                    dp[dx * 4 + 2] = sp[2];
                    dp[dx * 4 + 3] = sp[3];
                }
                ++nextDstY;
            }
        }
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return true;
    }

    if (srcW > 2048 || srcH > 2048) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return false;
    }
    w = srcW;
    h = srcH;
    outRgba.resize(static_cast<size_t>(w) * h * 4);
    std::vector<png_bytep> rows(static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) rows[y] = outRgba.data() + static_cast<size_t>(y) * w * 4;
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(fp);
    return true;
}

bool decodeJpegFileRgba(const std::string& path, std::vector<uint8_t>& outRgba, int& w, int& h) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    uint8_t hdr[3];
    if (std::fread(hdr, 1, 3, fp) != 3 || hdr[0] != 0xFF || hdr[1] != 0xD8) {
        std::fclose(fp);
        return false;
    }
    std::fseek(fp, 0, SEEK_SET);

    jpeg_decompress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegErrExit;
    if (setjmp(jerr.setjmpBuf)) {
        jpeg_destroy_decompress(&cinfo);
        std::fclose(fp);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, fp);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        std::fclose(fp);
        return false;
    }
    cinfo.out_color_space = JCS_RGB;
    if (cinfo.image_width > 2048 || cinfo.image_height > 2048) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 8;
    } else if (cinfo.image_width > 1024 || cinfo.image_height > 1024) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 4;
    } else if (cinfo.image_width > 512 || cinfo.image_height > 512) {
        cinfo.scale_num = 1;
        cinfo.scale_denom = 2;
    }

    jpeg_start_decompress(&cinfo);
    w = static_cast<int>(cinfo.output_width);
    h = static_cast<int>(cinfo.output_height);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) {
        jpeg_destroy_decompress(&cinfo);
        std::fclose(fp);
        return false;
    }

    outRgba.resize(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> rowBuf(static_cast<size_t>(w) * 3);
    while (cinfo.output_scanline < cinfo.output_height) {
        int y = static_cast<int>(cinfo.output_scanline);
        JSAMPROW rowPtr = rowBuf.data();
        jpeg_read_scanlines(&cinfo, &rowPtr, 1);
        uint8_t* dst = outRgba.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = rowBuf[x * 3 + 0];
            dst[x * 4 + 1] = rowBuf[x * 3 + 1];
            dst[x * 4 + 2] = rowBuf[x * 3 + 2];
            dst[x * 4 + 3] = 255;
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    std::fclose(fp);
    return true;
}

#ifdef ROMM3DS_HAS_WEBP
bool decodeWebpRgba(const uint8_t* data, size_t len, std::vector<uint8_t>& outRgba, int& w, int& h, int maxDim = 256) {
    if (!data || len < 12) return false;
    if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WEBP", 4) != 0) return false;

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) return false;
    if (WebPGetFeatures(data, len, &config.input) != VP8_STATUS_OK) return false;
    int srcW = config.input.width;
    int srcH = config.input.height;
    if (srcW <= 0 || srcH <= 0 || srcW > 16384 || srcH > 16384) return false;

    int dstW = srcW;
    int dstH = srcH;
    if (srcW > maxDim || srcH > maxDim) {
        float scale = std::min(static_cast<float>(maxDim) / static_cast<float>(srcW),
                               static_cast<float>(maxDim) / static_cast<float>(srcH));
        dstW = std::max(1, static_cast<int>(srcW * scale));
        dstH = std::max(1, static_cast<int>(srcH * scale));
        config.options.use_scaling = 1;
        config.options.scaled_width = dstW;
        config.options.scaled_height = dstH;
    }

    outRgba.assign(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u, 0);
    config.output.colorspace = MODE_RGBA;
    config.output.is_external_memory = 1;
    config.output.u.RGBA.rgba = outRgba.data();
    config.output.u.RGBA.stride = dstW * 4;
    config.output.u.RGBA.size = outRgba.size();

    VP8StatusCode st = WebPDecode(data, len, &config);
    WebPFreeDecBuffer(&config.output);
    if (st != VP8_STATUS_OK) {
        outRgba.clear();
        return false;
    }
    w = dstW;
    h = dstH;
    return true;
}

bool decodeWebpFileRgba(const std::string& path, std::vector<uint8_t>& outRgba, int& w, int& h, int maxDim = 256) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    uint8_t hdr[12];
    if (std::fread(hdr, 1, 12, fp) != 12 ||
        std::memcmp(hdr, "RIFF", 4) != 0 ||
        std::memcmp(hdr + 8, "WEBP", 4) != 0) {
        std::fclose(fp);
        return false;
    }
    std::fseek(fp, 0, SEEK_END);
    long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz <= 12 || sz > 8L * 1024L * 1024L) {
        std::fclose(fp);
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    size_t got = std::fread(bytes.data(), 1, bytes.size(), fp);
    std::fclose(fp);
    if (got != bytes.size()) return false;
    return decodeWebpRgba(bytes.data(), bytes.size(), outRgba, w, h, maxDim);
}
#endif

} // namespace

TextureCache3DS::TextureCache3DS(RommApiClient& api, StorageManager& storage, size_t maxTextures)
    : api_(api), workerHttp_(), workerApi_(workerHttp_), storage_(storage), maxTextures_(maxTextures) {
    LightLock_Init(&queueLock_);
    LightEvent_Init(&queueEvent_, RESET_ONESHOT);
}

void TextureCache3DS::configureAuth(const std::string& origin, const std::string& bearerToken, const std::string& sessionCookie) {
    LightLock_Lock(&queueLock_);
    workerApi_.setOrigin(origin);
    workerHttp_.setBearerToken(bearerToken);
    workerHttp_.setSessionCookie(sessionCookie);
    LightLock_Unlock(&queueLock_);
}

void TextureCache3DS::startWorker() {
    if (workerThread_) return;
    shutdown_ = false;
    paused_ = false;
    workerHttp_.clearAbort();
    // Spawn low-priority background loader thread (64KB stack) on app core
    s32 prio = 0;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    workerThread_ = threadCreate(workerThreadMain, this, 64 * 1024, prio + 2, -2, false);
}

void TextureCache3DS::requestStop() {
    shutdown_ = true;
    workerHttp_.requestAbort();
    LightEvent_Signal(&queueEvent_);
}

void TextureCache3DS::stopWorker() {
    shutdown_ = true;
    paused_ = false;
    workerHttp_.requestAbort();
    LightEvent_Signal(&queueEvent_);
    if (workerThread_) {
        // workerHttp_.requestAbort() cancels any in-flight curl transfer within <100ms via xferinfo/write cb.
        // Never free a thread's stack or tear down workerHttp_ if join somehow timed out!
        Result jr = threadJoin(workerThread_, 10000000000ULL);
        if (R_SUCCEEDED(jr)) {
            threadFree(workerThread_);
            workerThread_ = nullptr;
            workerHttp_.closePersistentHandle();
        }
        return;
    }
    // Close persistent Keep-Alive TLS handle while soc:U is still alive!
    workerHttp_.closePersistentHandle();
}

void TextureCache3DS::setPaused(bool paused) {
    paused_ = paused;
    if (!paused) {
        LightEvent_Signal(&queueEvent_);
    }
}

void TextureCache3DS::clearPending() {
    LightLock_Lock(&queueLock_);
    pendingUrls_.clear();
    LightLock_Unlock(&queueLock_);
}

TextureCache3DS::~TextureCache3DS() {
    stopWorker();
    clearGpuCache();
    for (auto& kv : platformTexCache_) {
        if (kv.second.valid) C3D_TexDelete(&kv.second.tex);
    }
    platformTexCache_.clear();
    if (fallbackTex_.valid) C3D_TexDelete(&fallbackTex_.tex);
    if (whiteTex_.valid) C3D_TexDelete(&whiteTex_.tex);
}

void TextureCache3DS::clearGpuCache() {
    for (auto& kv : cache_) {
        if (kv.second.valid) C3D_TexDelete(&kv.second.tex);
    }
    cache_.clear();
    lruOrder_.clear();
    lruMap_.clear();
    LightLock_Lock(&queueLock_);
    pendingUrls_.clear();
    readyBitmaps_.clear();
    failedCount_.clear();
    LightLock_Unlock(&queueLock_);
}

const CachedTexture& TextureCache3DS::whiteTexture() {
    if (!whiteTex_.valid) {
        DecodedBitmap bmp;
        bmp.origW = 16;
        bmp.origH = 16;
        bmp.texW = 16;
        bmp.texH = 16;
        std::vector<uint8_t> solid(16 * 16 * 4, 255);
        swizzleRgbaToPica(solid.data(), 16, 16, 16, 16, bmp.tiledPixels);
        bmp.ok = true;
        uploadBitmap(bmp, whiteTex_);
    }
    return whiteTex_;
}

const CachedTexture& TextureCache3DS::fallbackTexture() {
    if (!fallbackTex_.valid) {
        const int sz = 64;
        std::vector<uint8_t> rgba(sz * sz * 4);
        for (int y = 0; y < sz; ++y) {
            for (int x = 0; x < sz; ++x) {
                bool border = (x < 3 || x >= sz - 3 || y < 3 || y >= sz - 3);
                bool diag = ((x + y) % 16) < 2;
                uint8_t r = border ? 63 : (diag ? 32 : 20);
                uint8_t g = border ? 144 : (diag ? 62 : 42);
                uint8_t b = border ? 153 : (diag ? 68 : 48);
                size_t idx = (static_cast<size_t>(y) * sz + x) * 4;
                rgba[idx + 0] = r;
                rgba[idx + 1] = g;
                rgba[idx + 2] = b;
                rgba[idx + 3] = 255;
            }
        }
        DecodedBitmap bmp;
        bmp.origW = sz;
        bmp.origH = sz;
        bmp.texW = sz;
        bmp.texH = sz;
        swizzleRgbaToPica(rgba.data(), sz, sz, sz, sz, bmp.tiledPixels);
        bmp.ok = true;
        uploadBitmap(bmp, fallbackTex_);
    }
    return fallbackTex_;
}

namespace {

struct PlatformCaseStyle {
    ColorRGBA shell;      // Main North American plastic/cardboard case color
    ColorRGBA header;     // Top console branding band
    ColorRGBA accent;     // Secondary stripe / badge accent
    ColorRGBA accent2;    // Optional third accent (e.g. N64 / Genesis grid)
    bool hasRedGrid = false;
    bool hasFourBar = false;
    bool isJewelCase = false;
    bool isCardboard = false;
};

PlatformCaseStyle styleForPlatform(const std::string& slug) {
    std::string c = CoreManifest::canonicalSystemSlug(slug);
    // Nintendo handhelds & home consoles (North American retail cases)
    if (c == "3ds")      return {ColorRGBA::fromHex(0xF1F3F5), ColorRGBA::fromHex(0xD8262E), ColorRGBA::fromHex(0x9BA4AE), ColorRGBA::fromHex(0xE60012), false, false, false, false};
    if (c == "nds")      return {ColorRGBA::fromHex(0x2B2E34), ColorRGBA::fromHex(0xEEF2F6), ColorRGBA::fromHex(0x74808E), ColorRGBA::fromHex(0xCFD6DE), false, false, false, false};
    if (c == "wii")      return {ColorRGBA::fromHex(0xF2F5F8), ColorRGBA::fromHex(0x4AB3E8), ColorRGBA::fromHex(0xB8C7D4), ColorRGBA::fromHex(0x2299D6), false, false, false, false};
    if (c == "wiiu")     return {ColorRGBA::fromHex(0x009AC7), ColorRGBA::fromHex(0xF5F8FA), ColorRGBA::fromHex(0x63C8F2), ColorRGBA::fromHex(0xFFFFFF), false, false, false, false};
    if (c == "switch")   return {ColorRGBA::fromHex(0xD6DCE2), ColorRGBA::fromHex(0xE60012), ColorRGBA::fromHex(0xB82026), ColorRGBA::fromHex(0xFFFFFF), false, false, false, false};
    if (c == "ngc")      return {ColorRGBA::fromHex(0x1C1E24), ColorRGBA::fromHex(0x5B4BB8), ColorRGBA::fromHex(0x887CE0), ColorRGBA::fromHex(0xD0D5DF), false, false, false, false}; // NA black DVD case
    if (c == "n64")      return {ColorRGBA::fromHex(0x20232B), ColorRGBA::fromHex(0x1E7B3A), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0xF4B400), false, true,  false, true};
    if (c == "snes")     return {ColorRGBA::fromHex(0x1D1E24), ColorRGBA::fromHex(0x6A57B8), ColorRGBA::fromHex(0xD62839), ColorRGBA::fromHex(0x9B8CE0), false, false, false, true};
    if (c == "nes")      return {ColorRGBA::fromHex(0x222429), ColorRGBA::fromHex(0xC81D25), ColorRGBA::fromHex(0xB9C0C8), ColorRGBA::fromHex(0xE63946), false, false, false, true};
    if (c == "gba")      return {ColorRGBA::fromHex(0x363A74), ColorRGBA::fromHex(0xC2CAD6), ColorRGBA::fromHex(0x636AC2), ColorRGBA::fromHex(0xE0E5EE), false, false, false, true};
    if (c == "gb" || c == "gbc")
                         return {ColorRGBA::fromHex(0xD8DCE0), ColorRGBA::fromHex(0x2D3C8A), ColorRGBA::fromHex(0xB82E6B), ColorRGBA::fromHex(0x26897E), false, false, false, true};

    // Microsoft Xbox family (North American translucent green cases)
    if (c == "xbox")     return {ColorRGBA::fromHex(0x359B28), ColorRGBA::fromHex(0x141816), ColorRGBA::fromHex(0x86E33B), ColorRGBA::fromHex(0xE8F5E0), false, false, false, false}; // NA OG Xbox emerald-lime green
    if (c == "xbox360")  return {ColorRGBA::fromHex(0x7DC218), ColorRGBA::fromHex(0xF2F4F7), ColorRGBA::fromHex(0x4E8F10), ColorRGBA::fromHex(0xD8E8C8), false, false, false, false}; // NA Xbox 360 bright lime-green
    if (c == "xboxone" || c == "xboxseries")
                         return {ColorRGBA::fromHex(0x107C10), ColorRGBA::fromHex(0x1A1E1B), ColorRGBA::fromHex(0x52B848), ColorRGBA::fromHex(0xF0F4F0), false, false, false, false}; // NA Xbox One/Series forest green

    // Sony PlayStation family (North American retail cases)
    if (c == "psx")      return {ColorRGBA::fromHex(0x23262C), ColorRGBA::fromHex(0xE6E9EE), ColorRGBA::fromHex(0x7B838E), ColorRGBA::fromHex(0x2F52B2), false, false, true,  false}; // NA black-tray CD jewel
    if (c == "ps2")      return {ColorRGBA::fromHex(0x1A1C21), ColorRGBA::fromHex(0x1D5FD6), ColorRGBA::fromHex(0x4A90FF), ColorRGBA::fromHex(0xD6E4FF), false, false, false, false}; // NA matte black DVD case
    if (c == "ps3")      return {ColorRGBA::fromHex(0xCFD6DE), ColorRGBA::fromHex(0x181A1F), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0xEEF2F6), false, false, false, false}; // NA clear frosty Blu-ray
    if (c == "ps4")      return {ColorRGBA::fromHex(0x0E55C4), ColorRGBA::fromHex(0x0B3D91), ColorRGBA::fromHex(0x4E94FF), ColorRGBA::fromHex(0xFFFFFF), false, false, false, false}; // NA PS4 royal blue
    if (c == "ps5")      return {ColorRGBA::fromHex(0x0E55C4), ColorRGBA::fromHex(0xF2F5F8), ColorRGBA::fromHex(0x3B82F6), ColorRGBA::fromHex(0x151820), false, false, false, false}; // NA PS5 royal blue w/ white banner
    if (c == "psp")      return {ColorRGBA::fromHex(0xD4DBE3), ColorRGBA::fromHex(0x171A21), ColorRGBA::fromHex(0x9AA5B4), ColorRGBA::fromHex(0xFFFFFF), false, false, false, false}; // NA clear UMD case
    if (c == "psvita")   return {ColorRGBA::fromHex(0x0E5FD9), ColorRGBA::fromHex(0xF2F6FC), ColorRGBA::fromHex(0x5DA0FF), ColorRGBA::fromHex(0x0A3D91), false, false, false, false}; // NA cobalt blue Vita case

    // Sega family (North American retail cases)
    if (c == "genesis")  return {ColorRGBA::fromHex(0x1B1D22), ColorRGBA::fromHex(0xC92127), ColorRGBA::fromHex(0x8E1920), ColorRGBA::fromHex(0xD8DDE4), true,  false, false, false}; // NA black clamshell
    if (c == "sega32")   return {ColorRGBA::fromHex(0xE6C21E), ColorRGBA::fromHex(0x1B1D22), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0xFFF3A8), false, false, false, true};  // NA yellow cardboard box
    if (c == "sms")      return {ColorRGBA::fromHex(0x1C1E22), ColorRGBA::fromHex(0xECEFF3), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0x9CA4B0), false, false, false, false}; // NA black clamshell
    if (c == "gamegear") return {ColorRGBA::fromHex(0x252932), ColorRGBA::fromHex(0x1E60B8), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0x1F9B4E), false, false, false, true};  // NA charcoal cardboard
    if (c == "segacd")   return {ColorRGBA::fromHex(0xC6CFD8), ColorRGBA::fromHex(0x1646A8), ColorRGBA::fromHex(0x4A88E8), ColorRGBA::fromHex(0xE8EEF4), false, false, true,  false}; // NA clear longbox
    if (c == "saturn")   return {ColorRGBA::fromHex(0xC6CFD8), ColorRGBA::fromHex(0x181B22), ColorRGBA::fromHex(0x2B6FD6), ColorRGBA::fromHex(0xE8EEF4), false, false, true,  false}; // NA clear longbox
    if (c == "dc")       return {ColorRGBA::fromHex(0xE4E8EE), ColorRGBA::fromHex(0xE85D24), ColorRGBA::fromHex(0xBAC2CC), ColorRGBA::fromHex(0xF47C3C), false, false, true,  false}; // NA white-tray jewel

    // NEC / Atari / Classic PC (North American retail cases)
    if (c == "tg16")     return {ColorRGBA::fromHex(0x23262C), ColorRGBA::fromHex(0xF26522), ColorRGBA::fromHex(0xF4C41A), ColorRGBA::fromHex(0xE8ECEF), false, false, true,  false}; // NA HuCard jewel case
    if (c == "atari2600" || c == "atari7800" || c == "lynx")
                         return {ColorRGBA::fromHex(0x222428), ColorRGBA::fromHex(0xC82828), ColorRGBA::fromHex(0xD4D8DE), ColorRGBA::fromHex(0xF0B429), false, false, false, true};
    if (c == "neo-geo-pocket" || c == "neo-geo-pocket-color" || c == "wonderswan" || c == "wonderswan-color")
                         return {ColorRGBA::fromHex(0x2A2E38), ColorRGBA::fromHex(0xD8DCE4), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0x2874C8), false, false, false, true};
    if (c == "dos")      return {ColorRGBA::fromHex(0x36312C), ColorRGBA::fromHex(0xD8D2C5), ColorRGBA::fromHex(0x8C7B65), ColorRGBA::fromHex(0xF0EAE0), false, false, false, true};

    ColorRGBA base = spineColorForPlatform(slug);
    return {base, ColorRGBA::fromHex(0xE6ECEE), ColorRGBA::fromHex(0x7B8794), ColorRGBA::fromHex(0x1D2228), false, false, false, false};
}

inline uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline void setPx(std::vector<uint8_t>& buf, int w, int x, int y, ColorRGBA c, int shadeDelta = 0) {
    size_t idx = (static_cast<size_t>(y) * w + x) * 4;
    buf[idx + 0] = clampByte(static_cast<int>(c.r) + shadeDelta);
    buf[idx + 1] = clampByte(static_cast<int>(c.g) + shadeDelta);
    buf[idx + 2] = clampByte(static_cast<int>(c.b) + shadeDelta);
    buf[idx + 3] = 255;
}

inline void blendPx(std::vector<uint8_t>& buf, int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || x >= w || y < 0 || y >= h || a == 0) return;
    size_t idx = (static_cast<size_t>(y) * w + x) * 4;
    if (a == 255) {
        buf[idx + 0] = r; buf[idx + 1] = g; buf[idx + 2] = b; buf[idx + 3] = 255;
        return;
    }
    int ia = 255 - a;
    buf[idx + 0] = static_cast<uint8_t>((static_cast<int>(r) * a + static_cast<int>(buf[idx + 0]) * ia) / 255);
    buf[idx + 1] = static_cast<uint8_t>((static_cast<int>(g) * a + static_cast<int>(buf[idx + 1]) * ia) / 255);
    buf[idx + 2] = static_cast<uint8_t>((static_cast<int>(b) * a + static_cast<int>(buf[idx + 2]) * ia) / 255);
    buf[idx + 3] = 255;
}

inline ColorRGBA lerpColor(ColorRGBA a, ColorRGBA b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return ColorRGBA(
        clampByte(static_cast<int>(a.r + (b.r - a.r) * t)),
        clampByte(static_cast<int>(a.g + (b.g - a.g) * t)),
        clampByte(static_cast<int>(a.b + (b.b - a.b) * t)),
        255
    );
}

void fillRoundedRect(std::vector<uint8_t>& buf, int w, int h, int rx, int ry, int rw, int rh, int radius, ColorRGBA col, uint8_t alpha) {
    if (rw <= 0 || rh <= 0) return;
    int r = std::min(radius, std::min(rw / 2, rh / 2));
    int r2 = r * r;
    int x0 = std::max(0, rx);
    int y0 = std::max(0, ry);
    int x1 = std::min(w, rx + rw);
    int y1 = std::min(h, ry + rh);
    for (int y = y0; y < y1; ++y) {
        int dy = 0;
        if (y < ry + r) dy = (ry + r) - y;
        else if (y >= ry + rh - r) dy = y - (ry + rh - r - 1);
        for (int x = x0; x < x1; ++x) {
            int dx = 0;
            if (x < rx + r) dx = (rx + r) - x;
            else if (x >= rx + rw - r) dx = x - (rx + rw - r - 1);
            if (dx > 0 && dy > 0 && (dx * dx + dy * dy) > r2) continue;
            blendPx(buf, w, h, x, y, col.r, col.g, col.b, alpha);
        }
    }
}

void strokeRoundedRect(std::vector<uint8_t>& buf, int w, int h, int rx, int ry, int rw, int rh, int radius, ColorRGBA col, uint8_t alpha) {
    if (rw <= 2 || rh <= 2) return;
    int r = std::min(radius, std::min(rw / 2, rh / 2));
    int r2 = r * r;
    int ri = std::max(0, r - 2);
    int ri2 = ri * ri;
    int x0 = std::max(0, rx);
    int y0 = std::max(0, ry);
    int x1 = std::min(w, rx + rw);
    int y1 = std::min(h, ry + rh);
    for (int y = y0; y < y1; ++y) {
        int dy = 0;
        if (y < ry + r) dy = (ry + r) - y;
        else if (y >= ry + rh - r) dy = y - (ry + rh - r - 1);
        bool onEdgeY = (y == ry || y == ry + rh - 1);
        for (int x = x0; x < x1; ++x) {
            int dx = 0;
            if (x < rx + r) dx = (rx + r) - x;
            else if (x >= rx + rw - r) dx = x - (rx + rw - r - 1);
            bool inCorner = (dx > 0 && dy > 0);
            if (inCorner) {
                int d2 = dx * dx + dy * dy;
                if (d2 > r2 || d2 < ri2) continue;
                blendPx(buf, w, h, x, y, col.r, col.g, col.b, alpha);
            } else if (onEdgeY || x == rx || x == rx + rw - 1) {
                blendPx(buf, w, h, x, y, col.r, col.g, col.b, alpha);
            }
        }
    }
}

// Renders a crisp 256x256 North American retail front box template for any platform and
// returns the inner artwork window (artX, artY, artW, artH) safe for compositing official logos.
void renderPlatformFrontCanvas(
    const std::string& platformSlug,
    std::vector<uint8_t>& rgba,
    int& artX, int& artY, int& artW, int& artH,
    bool drawFallbackBadge
) {
    constexpr int W = 256;
    constexpr int H = 256;
    rgba.assign(W * H * 4, 255);

    const std::string c = CoreManifest::canonicalSystemSlug(platformSlug);
    const PlatformCaseStyle st = styleForPlatform(platformSlug);

    // Default inner artwork gradient colors derived from each console's NA identity
    ColorRGBA bgTop = ColorRGBA::fromHex(0x242A36);
    ColorRGBA bgBot = ColorRGBA::fromHex(0x11151C);
    if (c == "3ds")      { bgTop = ColorRGBA::fromHex(0xC82029); bgBot = ColorRGBA::fromHex(0x6D1019); }
    else if (c == "nds") { bgTop = ColorRGBA::fromHex(0x47505E); bgBot = ColorRGBA::fromHex(0x1E232C); }
    else if (c == "wii") { bgTop = ColorRGBA::fromHex(0xF3F7FB); bgBot = ColorRGBA::fromHex(0xD3E3F0); }
    else if (c == "wiiu"){ bgTop = ColorRGBA::fromHex(0xE8F8FD); bgBot = ColorRGBA::fromHex(0xB4E6F8); }
    else if (c == "ngc") { bgTop = ColorRGBA::fromHex(0x403585); bgBot = ColorRGBA::fromHex(0x181333); }
    else if (c == "snes"){ bgTop = ColorRGBA::fromHex(0x3B335C); bgBot = ColorRGBA::fromHex(0x1C182C); }
    else if (c == "n64") { bgTop = ColorRGBA::fromHex(0x283142); bgBot = ColorRGBA::fromHex(0x141924); }
    else if (c == "nes") { bgTop = ColorRGBA::fromHex(0x343740); bgBot = ColorRGBA::fromHex(0x1A1C22); }
    else if (c == "gba") { bgTop = ColorRGBA::fromHex(0x4B51A8); bgBot = ColorRGBA::fromHex(0x25285C); }
    else if (c == "gb")  { bgTop = ColorRGBA::fromHex(0xD5D9D2); bgBot = ColorRGBA::fromHex(0xA6ACA3); }
    else if (c == "gbc") { bgTop = ColorRGBA::fromHex(0x6742B8); bgBot = ColorRGBA::fromHex(0x2E1D5E); }
    else if (c == "xbox"){ bgTop = ColorRGBA::fromHex(0x1B2B17); bgBot = ColorRGBA::fromHex(0x0B110A); }
    else if (c == "xbox360") { bgTop = ColorRGBA::fromHex(0x263A1B); bgBot = ColorRGBA::fromHex(0x101A0C); }
    else if (c == "xboxone" || c == "xboxseries") { bgTop = ColorRGBA::fromHex(0x163816); bgBot = ColorRGBA::fromHex(0x0A180A); }
    else if (c == "psx") { bgTop = ColorRGBA::fromHex(0x2D3340); bgBot = ColorRGBA::fromHex(0x151820); }
    else if (c == "ps2") { bgTop = ColorRGBA::fromHex(0x172A5C); bgBot = ColorRGBA::fromHex(0x0B1226); }
    else if (c == "ps3") { bgTop = ColorRGBA::fromHex(0x2D313B); bgBot = ColorRGBA::fromHex(0x15171D); }
    else if (c == "ps4" || c == "ps5") { bgTop = ColorRGBA::fromHex(0x1348A8); bgBot = ColorRGBA::fromHex(0x081F4F); }
    else if (c == "psp") { bgTop = ColorRGBA::fromHex(0x2D323D); bgBot = ColorRGBA::fromHex(0x14171E); }
    else if (c == "psvita") { bgTop = ColorRGBA::fromHex(0x1866E0); bgBot = ColorRGBA::fromHex(0x082A6B); }
    else if (c == "switch") { bgTop = ColorRGBA::fromHex(0x2A2D36); bgBot = ColorRGBA::fromHex(0x14161C); }
    else if (c == "genesis") { bgTop = ColorRGBA::fromHex(0x1E1F25); bgBot = ColorRGBA::fromHex(0x111216); }
    else if (c == "sega32") { bgTop = ColorRGBA::fromHex(0x222328); bgBot = ColorRGBA::fromHex(0x121317); }
    else if (c == "sms") { bgTop = ColorRGBA::fromHex(0xF3F5F8); bgBot = ColorRGBA::fromHex(0xDCE1E8); }
    else if (c == "gamegear") { bgTop = ColorRGBA::fromHex(0x2D3342); bgBot = ColorRGBA::fromHex(0x161922); }
    else if (c == "segacd") { bgTop = ColorRGBA::fromHex(0x1B3E80); bgBot = ColorRGBA::fromHex(0x0D1E42); }
    else if (c == "saturn") { bgTop = ColorRGBA::fromHex(0x262C3B); bgBot = ColorRGBA::fromHex(0x12151E); }
    else if (c == "dc")  { bgTop = ColorRGBA::fromHex(0xEC6E34); bgBot = ColorRGBA::fromHex(0x8C2C0E); }
    else if (c == "tg16"){ bgTop = ColorRGBA::fromHex(0x292B33); bgBot = ColorRGBA::fromHex(0x14151A); }
    else if (c == "dos") { bgTop = ColorRGBA::fromHex(0x474038); bgBot = ColorRGBA::fromHex(0x25211D); }

    // 1. Base outer shell + inner gradient fill
    const int rim = (c == "snes") ? 14 : 8;
    for (int y = 0; y < H; ++y) {
        float ty = static_cast<float>(y) / static_cast<float>(H - 1);
        for (int x = 0; x < W; ++x) {
            bool inRim = (x < rim || x >= W - rim || y < rim || y >= H - rim);
            if (inRim) {
                int bevel = 0;
                if (x < 3 || y < 3) bevel = +14;
                else if (x >= W - 3 || y >= H - 3) bevel = -22;
                setPx(rgba, W, x, y, st.shell, bevel);
            } else {
                float tx = static_cast<float>(x) / static_cast<float>(W - 1);
                float g = ty * 0.72f + tx * 0.28f;
                ColorRGBA col = lerpColor(bgTop, bgBot, g);
                // Subtle sheen across top-left of case artwork sleeve
                int sheen = static_cast<int>(10.0f * std::max(0.0f, 1.0f - (tx + ty) * 0.85f));
                setPx(rgba, W, x, y, col, sheen);
            }
        }
    }

    // 2. Signature North American retail banner / sidebar geometry per console!
    artX = rim + 8; artY = rim + 42; artW = W - 2 * rim - 16; artH = H - 2 * rim - 50;

    if (c == "3ds") {
        // Iconic NA Nintendo 3DS white vertical strip on the RIGHT + red 3DS block
        for (int y = rim; y < H - rim; ++y) {
            for (int x = W - rim - 44; x < W - rim; ++x) {
                setPx(rgba, W, x, y, ColorRGBA::fromHex(0xFFFFFF));
            }
            setPx(rgba, W, W - rim - 45, y, ColorRGBA::fromHex(0xC2C8D0));
        }
        fillRoundedRect(rgba, W, H, W - rim - 39, rim + 10, 34, 54, 4, ColorRGBA::fromHex(0xD8262E), 255);
        artX = rim + 6; artY = rim + 8; artW = W - 2 * rim - 56; artH = H - 2 * rim - 16;
    } else if (c == "nds") {
        // Iconic NA Nintendo DS white vertical sidebar on the LEFT + dual-screen glyph
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 44; ++x) {
                setPx(rgba, W, x, y, ColorRGBA::fromHex(0xF3F5F8));
            }
            setPx(rgba, W, rim + 44, y, ColorRGBA::fromHex(0x9EA6B2));
        }
        strokeRoundedRect(rgba, W, H, rim + 10, rim + 16, 24, 16, 2, ColorRGBA::fromHex(0x4E5663), 255);
        strokeRoundedRect(rgba, W, H, rim + 10, rim + 36, 24, 16, 2, ColorRGBA::fromHex(0x4E5663), 255);
        artX = rim + 50; artY = rim + 8; artW = W - 2 * rim - 56; artH = H - 2 * rim - 16;
    } else if (c == "dc") {
        // Iconic NA Dreamcast white left strip + orange swirl disc
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 42; ++x) {
                setPx(rgba, W, x, y, ColorRGBA::fromHex(0xFFFFFF));
            }
            setPx(rgba, W, rim + 42, y, ColorRGBA::fromHex(0xCCD3DC));
        }
        fillRoundedRect(rgba, W, H, rim + 10, rim + 16, 22, 22, 11, ColorRGBA::fromHex(0xE85D24), 255);
        fillRoundedRect(rgba, W, H, rim + 15, rim + 21, 12, 12, 6, ColorRGBA::fromHex(0xFFFFFF), 255);
        fillRoundedRect(rgba, W, H, rim + 18, rim + 24, 6, 6, 3, ColorRGBA::fromHex(0xE85D24), 255);
        artX = rim + 48; artY = rim + 8; artW = W - 2 * rim - 54; artH = H - 2 * rim - 16;
    } else if (c == "psx") {
        // Classic NA PlayStation black left vertical bar + crisp white separator
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 38; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x111317));
            setPx(rgba, W, rim + 38, y, ColorRGBA::fromHex(0xE6E9EE));
            setPx(rgba, W, rim + 39, y, ColorRGBA::fromHex(0xE6E9EE));
        }
        artX = rim + 46; artY = rim + 8; artW = W - 2 * rim - 52; artH = H - 2 * rim - 16;
    } else if (c == "genesis") {
        // Iconic NA Sega Genesis red left bar + subtle red grid over black clamshell
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 36; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xC92127));
            for (int x = rim + 36; x < W - rim; ++x) {
                if (((x - rim) % 24) == 0 || ((y - rim) % 24) == 0) {
                    blendPx(rgba, W, H, x, y, 165, 34, 42, 110);
                }
            }
        }
        artX = rim + 42; artY = rim + 8; artW = W - 2 * rim - 48; artH = H - 2 * rim - 16;
    } else if (c == "sega32") {
        // Iconic NA Sega 32X bright yellow left bar + crimson inner stripe
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 38; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xE6C21E));
            for (int x = rim + 38; x < rim + 42; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xD62828));
        }
        artX = rim + 48; artY = rim + 8; artW = W - 2 * rim - 54; artH = H - 2 * rim - 16;
    } else if (c == "saturn" || c == "segacd") {
        ColorRGBA barCol = (c == "saturn") ? ColorRGBA::fromHex(0x161920) : ColorRGBA::fromHex(0x1646A8);
        ColorRGBA lineCol = (c == "saturn") ? ColorRGBA::fromHex(0x2B6FD6) : ColorRGBA::fromHex(0xDCE6F5);
        for (int y = rim; y < H - rim; ++y) {
            for (int x = rim; x < rim + 36; ++x) setPx(rgba, W, x, y, barCol);
            setPx(rgba, W, rim + 36, y, lineCol);
            setPx(rgba, W, rim + 37, y, lineCol);
        }
        artX = rim + 44; artY = rim + 8; artW = W - 2 * rim - 50; artH = H - 2 * rim - 16;
    } else if (c == "gba") {
        // Iconic NA GBA silver-indigo vertical right strip
        for (int y = rim; y < H - rim; ++y) {
            for (int x = W - rim - 36; x < W - rim; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xCDD4E2));
            setPx(rgba, W, W - rim - 37, y, ColorRGBA::fromHex(0x636AC2));
        }
        artX = rim + 6; artY = rim + 8; artW = W - 2 * rim - 48; artH = H - 2 * rim - 16;
    } else if (c == "xbox360") {
        // Iconic NA Xbox 360 curved white top wave banner + glowing lime sweep
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            int waveY = rim + 34 + static_cast<int>(13.0f * std::sin(u * 3.14159265f));
            for (int y = rim; y < waveY; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xF3F6F9));
            for (int y = waveY; y < waveY + 8; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x88D91A));
        }
        artX = rim + 8; artY = rim + 58; artW = W - 2 * rim - 16; artH = H - 2 * rim - 66;
    } else if (c == "xbox") {
        // Iconic NA Original Xbox angled emerald top header + bright neon stripe
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            int cutY = rim + 44 - static_cast<int>(10.0f * u);
            for (int y = rim; y < cutY; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x36A128));
            for (int y = cutY; y < cutY + 6; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x8CF03C));
        }
        artX = rim + 8; artY = rim + 56; artW = W - 2 * rim - 16; artH = H - 2 * rim - 64;
    } else if (c == "wiiu") {
        // Iconic NA Wii U cyan curved top arch + yellow swoop line
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            int waveY = rim + 34 + static_cast<int>(11.0f * std::sin(u * 3.14159265f));
            for (int y = rim; y < waveY; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x009AC7));
            for (int y = waveY; y < waveY + 5; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xFFD426));
        }
        artX = rim + 8; artY = rim + 54; artW = W - 2 * rim - 16; artH = H - 2 * rim - 62;
    } else if (c == "wii") {
        // Iconic glossy white Wii curved top header + subtle sky-blue line
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            int waveY = rim + 34 + static_cast<int>(8.0f * std::sin(u * 3.14159265f));
            for (int y = rim; y < waveY; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xFFFFFF));
            for (int y = waveY; y < waveY + 4; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x4AB3E8));
        }
        artX = rim + 8; artY = rim + 50; artW = W - 2 * rim - 16; artH = H - 2 * rim - 58;
    } else if (c == "ngc") {
        // Iconic NA GameCube curved black top arch + indigo accent
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            int waveY = rim + 42 - static_cast<int>(10.0f * std::sin(u * 3.14159265f));
            for (int y = rim; y < waveY; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x111318));
            for (int y = waveY; y < waveY + 4; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x7F6FE6));
        }
        artX = rim + 8; artY = rim + 50; artW = W - 2 * rim - 16; artH = H - 2 * rim - 58;
    } else if (c == "ps2") {
        // Iconic NA PS2 black top banner + royal-blue gradient bar
        for (int x = rim; x < W - rim; ++x) {
            float u = static_cast<float>(x - rim) / static_cast<float>(W - 2 * rim);
            float peak = 1.0f - std::fabs(u * 2.0f - 1.0f);
            ColorRGBA barCol = lerpColor(ColorRGBA::fromHex(0x0E307A), ColorRGBA::fromHex(0x4B95FF), peak);
            for (int y = rim; y < rim + 36; ++y) setPx(rgba, W, x, y, ColorRGBA::fromHex(0x0B0D12));
            for (int y = rim + 36; y < rim + 42; ++y) setPx(rgba, W, x, y, barCol);
        }
        artX = rim + 8; artY = rim + 48; artW = W - 2 * rim - 16; artH = H - 2 * rim - 56;
    } else if (c == "ps3" || c == "psp" || c == "ps4" || c == "ps5" || c == "psvita" || c == "xboxone" || c == "xboxseries") {
        for (int y = rim; y < rim + 36; ++y) {
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, st.header);
        }
        for (int y = rim + 36; y < rim + 41; ++y) {
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, st.accent);
        }
        artX = rim + 8; artY = rim + 48; artW = W - 2 * rim - 16; artH = H - 2 * rim - 56;
    } else if (c == "switch") {
        // Iconic Nintendo Switch red top-left square emblem
        fillRoundedRect(rgba, W, H, rim + 6, rim + 6, 48, 48, 4, ColorRGBA::fromHex(0xE60012), 255);
        artX = rim + 10; artY = rim + 60; artW = W - 2 * rim - 20; artH = H - 2 * rim - 68;
    } else if (c == "snes") {
        // NA SNES classic black frame + bold crimson top-left diagonal corner slash + purple hairline
        strokeRoundedRect(rgba, W, H, rim, rim, W - 2 * rim, H - 2 * rim, 2, ColorRGBA::fromHex(0x7C69C9), 255);
        for (int y = rim; y < rim + 44; ++y) {
            int maxX = rim + 105 - (y - rim) * 2;
            for (int x = rim; x < std::min(W - rim, maxX); ++x) {
                setPx(rgba, W, x, y, ColorRGBA::fromHex(0xD62839));
            }
        }
        artX = rim + 8; artY = rim + 38; artW = W - 2 * rim - 16; artH = H - 2 * rim - 46;
    } else if (c == "n64") {
        // NA N64 iconic 4-color red/green/blue/yellow horizontal bar
        const ColorRGBA n64Cols[4] = {
            ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0x1E8E3E),
            ColorRGBA::fromHex(0x1A65C9), ColorRGBA::fromHex(0xF4B400)
        };
        for (int y = rim; y < rim + 24; ++y) {
            for (int x = rim; x < W - rim; ++x) {
                int band = std::clamp(((x - rim) * 4) / (W - 2 * rim), 0, 3);
                setPx(rgba, W, x, y, n64Cols[band]);
            }
        }
        artX = rim + 8; artY = rim + 32; artW = W - 2 * rim - 16; artH = H - 2 * rim - 40;
    } else if (c == "nes") {
        // NA NES classic crimson top + left accent border
        for (int y = rim; y < rim + 18; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xC81D25));
        for (int y = rim; y < H - rim; ++y)
            for (int x = rim; x < rim + 14; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xC81D25));
        artX = rim + 20; artY = rim + 26; artW = W - 2 * rim - 28; artH = H - 2 * rim - 34;
    } else if (c == "sms") {
        // Iconic NA Sega Master System white graph-paper grid + crimson top strip
        for (int y = rim + 24; y < H - rim; ++y) {
            for (int x = rim; x < W - rim; ++x) {
                if (((x - rim) % 20) == 0 || ((y - rim) % 20) == 0) {
                    setPx(rgba, W, x, y, ColorRGBA::fromHex(0xBCC4CE));
                }
            }
        }
        for (int y = rim; y < rim + 24; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xD62828));
        artX = rim + 8; artY = rim + 32; artW = W - 2 * rim - 16; artH = H - 2 * rim - 40;
    } else if (c == "gamegear") {
        // Classic Game Gear blue/red/green top RGB stripes
        const ColorRGBA ggCols[3] = {
            ColorRGBA::fromHex(0x1E60B8), ColorRGBA::fromHex(0xD62828), ColorRGBA::fromHex(0x1F9B4E)
        };
        for (int y = rim; y < rim + 24; ++y) {
            for (int x = rim; x < W - rim; ++x) {
                int band = std::clamp(((x - rim) * 3) / (W - 2 * rim), 0, 2);
                setPx(rgba, W, x, y, ggCols[band]);
            }
        }
        artX = rim + 8; artY = rim + 32; artW = W - 2 * rim - 16; artH = H - 2 * rim - 40;
    } else if (c == "tg16") {
        // Classic TurboGrafx-16 bold orange & yellow racing stripes
        for (int y = rim; y < rim + 20; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xF26522));
        for (int y = rim + 20; y < rim + 28; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, ColorRGBA::fromHex(0xF4C41A));
        artX = rim + 8; artY = rim + 36; artW = W - 2 * rim - 16; artH = H - 2 * rim - 44;
    } else {
        // Generic NA console header strip (GB / GBC / Atari / DOS / others)
        for (int y = rim; y < rim + 30; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, st.header);
        for (int y = rim + 30; y < rim + 35; ++y)
            for (int x = rim; x < W - rim; ++x) setPx(rgba, W, x, y, st.accent);
        artX = rim + 8; artY = rim + 42; artW = W - 2 * rim - 16; artH = H - 2 * rim - 50;
    }

    if (drawFallbackBadge) {
        // Clean tactile center emblem shown immediately on frame 0 (or offline) before logo arrives
        int bw = std::min(artW - 28, 124);
        int bh = std::min(artH - 48, 72);
        int bx = artX + (artW - bw) / 2;
        int by = artY + (artH - bh) / 2;
        fillRoundedRect(rgba, W, H, bx + 2, by + 4, bw, bh, 12, ColorRGBA(0, 0, 0, 255), 85);
        fillRoundedRect(rgba, W, H, bx, by, bw, bh, 12, st.header, 230);
        strokeRoundedRect(rgba, W, H, bx, by, bw, bh, 12, st.accent, 255);
        fillRoundedRect(rgba, W, H, bx + 14, by + bh / 2 - 4, bw - 28, 8, 4, st.accent2, 235);
    }
}

// Crisp 5x7 uppercase/digit glyph table for clean North American retail box lettering
const uint8_t* glyphRows5x7(char ch) {
    static const uint8_t kBlank[7] = {0,0,0,0,0,0,0};
    static const uint8_t kDash[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    static const uint8_t kDigits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, // 2
        {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E}, // 3
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
    };
    static const uint8_t kAlpha[26][7] = {
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // A
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // B
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // C
        {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, // D
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // E
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // F
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // G
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // H
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // I
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // J
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // K
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // L
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // M
        {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, // N
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // O
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // P
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // Q
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // R
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // S
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // T
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // U
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // V
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, // W
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // X
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // Y
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // Z
    };
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    if (ch >= '0' && ch <= '9') return kDigits[ch - '0'];
    if (ch >= 'A' && ch <= 'Z') return kAlpha[ch - 'A'];
    if (ch == '-') return kDash;
    return kBlank;
}

void drawPixelTextCentered(
    std::vector<uint8_t>& buf, int w, int h,
    int cx, int cy, int scale,
    const std::string& text, ColorRGBA col, bool withShadow = true
) {
    if (text.empty() || scale <= 0) return;
    int charW = 6 * scale;
    int totalW = static_cast<int>(text.size()) * charW - scale;
    int totalH = 7 * scale;
    int x0 = cx - totalW / 2;
    int y0 = cy - totalH / 2;
    int shOff = std::max(1, scale / 2);

    auto stamp = [&](int ox, int oy, ColorRGBA c, uint8_t a) {
        for (size_t i = 0; i < text.size(); ++i) {
            const uint8_t* rows = glyphRows5x7(text[i]);
            int gx = ox + static_cast<int>(i) * charW;
            for (int r = 0; r < 7; ++r) {
                uint8_t bits = rows[r];
                for (int b = 0; b < 5; ++b) {
                    if (bits & (1u << (4 - b))) {
                        for (int dy = 0; dy < scale; ++dy) {
                            for (int dx = 0; dx < scale; ++dx) {
                                blendPx(buf, w, h, gx + b * scale + dx, oy + r * scale + dy, c.r, c.g, c.b, a);
                            }
                        }
                    }
                }
            }
        }
    };
    if (withShadow) {
        stamp(x0 + shOff, y0 + shOff, ColorRGBA(0, 0, 0, 255), 110);
    }
    stamp(x0, y0, col, 255);
}

void drawThickLine(std::vector<uint8_t>& buf, int w, int h, int x0, int y0, int x1, int y1, int halfThick, ColorRGBA col, uint8_t alpha) {
    int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
    int steps = std::max(dx, dy);
    if (steps == 0) return;
    int r2 = halfThick * halfThick;
    for (int i = 0; i <= steps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(steps);
        int cx = static_cast<int>(x0 + (x1 - x0) * t);
        int cy = static_cast<int>(y0 + (y1 - y0) * t);
        for (int oy = -halfThick; oy <= halfThick; ++oy) {
            for (int ox = -halfThick; ox <= halfThick; ++ox) {
                if (ox * ox + oy * oy <= r2) {
                    blendPx(buf, w, h, cx + ox, cy + oy, col.r, col.g, col.b, alpha);
                }
            }
        }
    }
}

void drawPlatformBoxBranding(
    const std::string& c,
    const PlatformCaseStyle& st,
    std::vector<uint8_t>& rgba,
    int artX, int artY, int artW, int artH
) {
    constexpr int W = 256;
    constexpr int H = 256;
    const int cx = artX + artW / 2;
    const int cy = artY + artH / 2;

    std::string mainLbl;
    std::string subLbl;
    ColorRGBA mainCol = ColorRGBA(248, 250, 252, 255);
    ColorRGBA subCol  = ColorRGBA(210, 220, 232, 255);
    bool lightBg = (c == "wii" || c == "wiiu" || c == "gb" || c == "sms");
    if (lightBg) {
        mainCol = ColorRGBA::fromHex(0x2B3340);
        subCol  = ColorRGBA::fromHex(0x5B6675);
    }

    if (c == "3ds")          { mainLbl = "3DS";       subLbl = "NINTENDO"; }
    else if (c == "nds")     { mainLbl = "DS";        subLbl = "NINTENDO"; }
    else if (c == "wii")     { mainLbl = "WII";       subLbl = "NINTENDO"; mainCol = ColorRGBA::fromHex(0x566270); subCol = ColorRGBA::fromHex(0x2998D4); }
    else if (c == "wiiu")    { mainLbl = "WII U";     subLbl = "NINTENDO"; mainCol = ColorRGBA::fromHex(0x0088B8); subCol = ColorRGBA::fromHex(0x4E5B68); }
    else if (c == "switch")  { mainLbl = "SWITCH";    subLbl = "NINTENDO"; }
    else if (c == "ngc")     { mainLbl = "GAMECUBE";  subLbl = "NINTENDO"; subCol = ColorRGBA::fromHex(0xA69BF0); }
    else if (c == "n64")     { mainLbl = "N64";       subLbl = "NINTENDO 64"; subCol = ColorRGBA::fromHex(0xF4C430); }
    else if (c == "snes")    { mainLbl = "SNES";      subLbl = "SUPER NES"; subCol = ColorRGBA::fromHex(0xB8A8F5); }
    else if (c == "nes")     { mainLbl = "NES";       subLbl = "NINTENDO"; subCol = ColorRGBA::fromHex(0xE85A60); }
    else if (c == "gba")     { mainLbl = "GBA";       subLbl = "GAME BOY ADV"; subCol = ColorRGBA::fromHex(0xD2D8EA); }
    else if (c == "gbc")     { mainLbl = "GBC";       subLbl = "GAME BOY COLOR"; subCol = ColorRGBA::fromHex(0x7DE3D4); }
    else if (c == "gb")      { mainLbl = "GAME BOY";  subLbl = "NINTENDO"; mainCol = ColorRGBA::fromHex(0x243478); subCol = ColorRGBA::fromHex(0x9E265B); }
    else if (c == "xbox")    { mainLbl = "XBOX";      subLbl = "MICROSOFT"; mainCol = ColorRGBA::fromHex(0x96F244); subCol = ColorRGBA::fromHex(0xCBE8BA); }
    else if (c == "xbox360") { mainLbl = "XBOX 360";  subLbl = "MICROSOFT"; mainCol = ColorRGBA::fromHex(0xA6EE2E); subCol = ColorRGBA::fromHex(0xE6F4D8); }
    else if (c == "xboxone") { mainLbl = "XBOX ONE";  subLbl = "MICROSOFT"; mainCol = ColorRGBA::fromHex(0x7CE068); }
    else if (c == "xboxseries") { mainLbl = "XBOX";   subLbl = "SERIES X";  mainCol = ColorRGBA::fromHex(0x7CE068); }
    else if (c == "psx")     { mainLbl = "PS1";       subLbl = "PLAYSTATION"; }
    else if (c == "ps2")     { mainLbl = "PS2";       subLbl = "PLAYSTATION 2"; mainCol = ColorRGBA::fromHex(0x63A4FF); }
    else if (c == "ps3")     { mainLbl = "PS3";       subLbl = "PLAYSTATION 3"; }
    else if (c == "ps4")     { mainLbl = "PS4";       subLbl = "PLAYSTATION 4"; }
    else if (c == "ps5")     { mainLbl = "PS5";       subLbl = "PLAYSTATION 5"; }
    else if (c == "psp")     { mainLbl = "PSP";       subLbl = "PLAYSTATION"; }
    else if (c == "psvita")  { mainLbl = "PS VITA";   subLbl = "PLAYSTATION"; }
    else if (c == "genesis") { mainLbl = "GENESIS";   subLbl = "16-BIT SEGA"; subCol = ColorRGBA::fromHex(0xF05258); }
    else if (c == "sega32")  { mainLbl = "32X";       subLbl = "SEGA GENESIS"; mainCol = ColorRGBA::fromHex(0xF5D22B); subCol = ColorRGBA::fromHex(0xE84242); }
    else if (c == "sms")     { mainLbl = "MASTER";    subLbl = "SEGA SYSTEM"; mainCol = ColorRGBA::fromHex(0x1E232B); subCol = ColorRGBA::fromHex(0xD62828); }
    else if (c == "gamegear"){ mainLbl = "GAME GEAR"; subLbl = "SEGA"; }
    else if (c == "segacd")  { mainLbl = "SEGA CD";   subLbl = "16-BIT CD"; }
    else if (c == "saturn")  { mainLbl = "SATURN";    subLbl = "SEGA"; subCol = ColorRGBA::fromHex(0x6EA4F5); }
    else if (c == "dc")      { mainLbl = "DREAMCAST"; subLbl = "SEGA"; subCol = ColorRGBA::fromHex(0xFFE0CC); }
    else if (c == "tg16")    { mainLbl = "TG-16";     subLbl = "TURBOGRAFX"; mainCol = ColorRGBA::fromHex(0xFF8833); subCol = ColorRGBA::fromHex(0xF4C41A); }
    else if (c == "dos")     { mainLbl = "MS-DOS";    subLbl = "PC CLASSIC"; mainCol = ColorRGBA::fromHex(0xF0E6D2); }
    else if (c == "atari2600"){ mainLbl = "2600";     subLbl = "ATARI"; mainCol = ColorRGBA::fromHex(0xF4C430); }
    else if (c == "atari7800"){ mainLbl = "7800";     subLbl = "ATARI"; mainCol = ColorRGBA::fromHex(0xF4C430); }
    else if (c == "lynx")    { mainLbl = "LYNX";      subLbl = "ATARI"; mainCol = ColorRGBA::fromHex(0xF4C430); }
    else if (c == "neo-geo-pocket" || c == "neo-geo-pocket-color") { mainLbl = "NGP"; subLbl = "SNK"; }
    else if (c == "wonderswan" || c == "wonderswan-color")         { mainLbl = "WSWAN"; subLbl = "BANDAI"; }
    else {
        mainLbl = c.empty() ? "RETRO" : c.substr(0, 9);
        subLbl = "SYSTEM";
    }

    // Add iconic minimal header text or decorative motif for signature NA retail recognition!
    if (c == "3ds") {
        drawPixelTextCentered(rgba, W, H, W - 8 - 22, 8 + 37, 2, "3DS", ColorRGBA(255, 255, 255, 255), false);
    } else if (c == "xbox360") {
        drawPixelTextCentered(rgba, W, H, W / 2, 26, 2, "XBOX 360", ColorRGBA::fromHex(0x28560B), false);
        // Classic glowing Xbox 360 X-orb emblem in center
        fillRoundedRect(rgba, W, H, cx - 28, cy - 42, 56, 56, 28, ColorRGBA::fromHex(0x1E3315), 230);
        strokeRoundedRect(rgba, W, H, cx - 28, cy - 42, 56, 56, 28, ColorRGBA::fromHex(0x88D91A), 255);
        drawThickLine(rgba, W, H, cx - 15, cy - 29, cx + 15, cy + 1, 4, ColorRGBA::fromHex(0x9BE824), 255);
        drawThickLine(rgba, W, H, cx + 15, cy - 29, cx - 15, cy + 1, 4, ColorRGBA::fromHex(0x9BE824), 255);
    } else if (c == "xbox") {
        drawPixelTextCentered(rgba, W, H, W / 2, 25, 2, "XBOX", ColorRGBA::fromHex(0x0D140E), false);
        drawThickLine(rgba, W, H, cx - 24, cy - 38, cx + 24, cy + 6, 6, ColorRGBA::fromHex(0x52C92E), 255);
        drawThickLine(rgba, W, H, cx + 24, cy - 38, cx - 24, cy + 6, 6, ColorRGBA::fromHex(0x52C92E), 255);
        drawThickLine(rgba, W, H, cx - 24, cy - 38, cx + 24, cy + 6, 2, ColorRGBA::fromHex(0xC6FF8A), 230);
        drawThickLine(rgba, W, H, cx + 24, cy - 38, cx - 24, cy + 6, 2, ColorRGBA::fromHex(0xC6FF8A), 230);
    } else if (c == "wiiu") {
        drawPixelTextCentered(rgba, W, H, W / 2, 25, 2, "WII U", ColorRGBA(255, 255, 255, 255), false);
    } else if (c == "ps2") {
        drawPixelTextCentered(rgba, W, H, W / 2, 26, 2, "PS2", ColorRGBA::fromHex(0xDCE8FF), false);
    } else if (c == "ps3") {
        drawPixelTextCentered(rgba, W, H, W / 2, 26, 2, "PS3", ColorRGBA::fromHex(0xF2F5F8), false);
    } else if (c == "psvita") {
        drawPixelTextCentered(rgba, W, H, W / 2, 26, 2, "PS VITA", ColorRGBA::fromHex(0xFFFFFF), false);
    } else if (c == "ngc") {
        // Subtle geometric cube outline emblem
        strokeRoundedRect(rgba, W, H, cx - 22, cy - 42, 44, 44, 6, ColorRGBA::fromHex(0x887CE0), 235);
        fillRoundedRect(rgba, W, H, cx - 10, cy - 30, 20, 20, 3, ColorRGBA::fromHex(0x6D5BD0), 240);
    }

    // Center main title + subtle accent rule + subtitle
    int mainScale = (mainLbl.size() <= 3) ? 6 : ((mainLbl.size() <= 6) ? 4 : 3);
    int maxCharsPx = static_cast<int>(mainLbl.size()) * 6 * mainScale;
    while (mainScale > 2 && maxCharsPx > artW - 22) {
        --mainScale;
        maxCharsPx = static_cast<int>(mainLbl.size()) * 6 * mainScale;
    }

    int textY = (c == "xbox" || c == "xbox360" || c == "ngc") ? (cy + 34) : (cy - 10);
    drawPixelTextCentered(rgba, W, H, cx, textY, mainScale, mainLbl, mainCol, !lightBg);

    int ruleW = std::min(artW - 44, std::max(56, maxCharsPx));
    int ruleY = textY + (7 * mainScale) / 2 + 12;
    fillRoundedRect(rgba, W, H, cx - ruleW / 2, ruleY, ruleW, 3, 1, st.accent, 220);

    int subScale = (subLbl.size() <= 10) ? 2 : 1;
    drawPixelTextCentered(rgba, W, H, cx, ruleY + 18, subScale, subLbl, subCol, !lightBg);
}

} // namespace

const CachedTexture& TextureCache3DS::platformFrontTexture(const std::string& platformSlug) {
    std::string canon = CoreManifest::canonicalSystemSlug(platformSlug);
    std::string key = "front:" + canon;
    auto it = platformTexCache_.find(key);
    if (it != platformTexCache_.end() && it->second.valid) return it->second;

    std::vector<uint8_t> rgba256;
    int ax = 0, ay = 0, aw = 0, ah = 0;
    renderPlatformFrontCanvas(platformSlug, rgba256, ax, ay, aw, ah, false);
    drawPlatformBoxBranding(canon, styleForPlatform(platformSlug), rgba256, ax, ay, aw, ah);

    // 2x2 box-filter supersample to 128x128: smooths curved waves/diagonals & bold text,
    // and keeps non-LRU platform front memory at 64 KB (Old 2DS friendly)!
    std::vector<uint8_t> rgba128(128 * 128 * 4, 255);
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            const uint8_t* p00 = rgba256.data() + ((y * 2 + 0) * 256 + (x * 2 + 0)) * 4;
            const uint8_t* p10 = rgba256.data() + ((y * 2 + 0) * 256 + (x * 2 + 1)) * 4;
            const uint8_t* p01 = rgba256.data() + ((y * 2 + 1) * 256 + (x * 2 + 0)) * 4;
            const uint8_t* p11 = rgba256.data() + ((y * 2 + 1) * 256 + (x * 2 + 1)) * 4;
            uint8_t* dst = rgba128.data() + (y * 128 + x) * 4;
            for (int ch = 0; ch < 3; ++ch) {
                dst[ch] = static_cast<uint8_t>((p00[ch] + p10[ch] + p01[ch] + p11[ch] + 2) >> 2);
            }
            dst[3] = 255;
        }
    }

    DecodedBitmap bmp;
    bmp.origW = 128; bmp.origH = 128; bmp.texW = 128; bmp.texH = 128;
    swizzleRgbaToPica(rgba128.data(), 128, 128, 128, 128, bmp.tiledPixels);
    bmp.primaryColor = spineColorForPlatform(platformSlug);
    bmp.hasPrimaryColor = true;
    bmp.ok = true;
    CachedTexture& slot = platformTexCache_[key];
    uploadBitmap(bmp, slot);
    slot.image.tex = &slot.tex;
    slot.image.subtex = &slot.subtex;
    return slot;
}

const CachedTexture& TextureCache3DS::platformSpineTexture(const std::string& platformSlug) {
    std::string canon = CoreManifest::canonicalSystemSlug(platformSlug);
    std::string key = "spine:" + canon;
    auto it = platformTexCache_.find(key);
    if (it != platformTexCache_.end() && it->second.valid) return it->second;

    PlatformCaseStyle st = styleForPlatform(platformSlug);
    const int w = 64, h = 256;
    std::vector<uint8_t> rgba(w * h * 4, 255);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            ColorRGBA col = st.shell;
            // Molded left/right vertical plastic bevel shading
            int bevel = 0;
            if (x < 5) bevel = -24 + x * 4;
            else if (x >= w - 5) bevel = -24 + (w - 1 - x) * 4;
            else if (x == 6 || x == 7) bevel = +14; // Specular ridge

            // Classic Genesis red-grid background pattern
            if (st.hasRedGrid && y >= 48 && y < h - 34) {
                if ((x % 12) == 0 || (y % 12) == 0) col = st.accent;
            }
            // Classic PS1/Dreamcast CD jewel-case vertical side serrations
            if (st.isJewelCase && (x < 7 || x >= w - 7) && (y % 4) < 2) {
                bevel -= 16;
            }

            // Top console header banner (y = 8..44)
            if (y >= 8 && y < 44 && x >= 6 && x < w - 6) {
                col = st.header;
                if (st.hasFourBar && y >= 14 && y < 38) {
                    int band = ((x - 6) * 4) / (w - 12);
                    if (band == 0) col = ColorRGBA::fromHex(0xD62828);
                    else if (band == 1) col = ColorRGBA::fromHex(0x1E8E3E);
                    else if (band == 2) col = ColorRGBA::fromHex(0x1A65C9);
                    else col = ColorRGBA::fromHex(0xF4B400);
                } else if (y >= 40) {
                    col = st.accent;
                }
            } else if (y >= 46 && y < 50 && x >= 8 && x < w - 8) {
                col = st.accent;
            }

            // Center subtle emblem / title bar stripes (y = 84..186)
            if (y >= 92 && y < 176 && x >= 24 && x < 40) {
                if (x == 24 || x == 39) col = st.accent;
                else if (x >= 28 && x < 36 && ((y - 92) % 16) < 10) col = st.accent2;
            }

            // Bottom publisher / console seal pill (y = h-28..h-10)
            if (y >= h - 28 && y < h - 10 && x >= 12 && x < w - 12) {
                bool border = (y == h - 28 || y == h - 11 || x == 12 || x == w - 13);
                col = border ? st.accent : st.header;
            }

            setPx(rgba, w, x, y, col, bevel);
        }
    }

    DecodedBitmap bmp;
    bmp.origW = w; bmp.origH = h; bmp.texW = w; bmp.texH = h;
    swizzleRgbaToPica(rgba.data(), w, h, w, h, bmp.tiledPixels);
    bmp.ok = true;
    CachedTexture& slot = platformTexCache_[key];
    uploadBitmap(bmp, slot);
    slot.image.tex = &slot.tex;
    slot.image.subtex = &slot.subtex;
    return slot;
}

const CachedTexture& TextureCache3DS::platformBackTexture(const std::string& platformSlug) {
    std::string canon = CoreManifest::canonicalSystemSlug(platformSlug);
    std::string key = "back:" + canon;
    auto it = platformTexCache_.find(key);
    if (it != platformTexCache_.end() && it->second.valid) return it->second;

    PlatformCaseStyle st = styleForPlatform(platformSlug);
    const int w = 128, h = 128;
    std::vector<uint8_t> rgba(w * h * 4, 255);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            ColorRGBA col = st.shell;
            // Subtle tactile plastic grain
            int grain = (((x * 37 + y * 91) ^ (x * y)) & 7) - 3;
            int shade = grain;

            // Outer molded bevel border
            if (x < 4 || x >= w - 4 || y < 4 || y >= h - 4) {
                shade -= 18;
            } else if (x == 5 || y == 5) {
                shade += 12;
            }

            // Genesis classic red-grid back
            if (st.hasRedGrid && x >= 8 && x < w - 8 && y >= 22 && y < h - 8) {
                if ((x % 12) == 0 || (y % 12) == 0) col = st.accent;
            }

            // Top console header strip
            if (y >= 6 && y < 18 && x >= 6 && x < w - 6) {
                col = st.header;
                if (st.hasFourBar && y >= 8 && y < 16 && x >= 10 && x < 42) {
                    int band = ((x - 10) * 4) / 32;
                    if (band == 0) col = ColorRGBA::fromHex(0xD62828);
                    else if (band == 1) col = ColorRGBA::fromHex(0x1E8E3E);
                    else if (band == 2) col = ColorRGBA::fromHex(0x1A65C9);
                    else col = ColorRGBA::fromHex(0xF4B400);
                }
            } else if (y >= 18 && y < 20 && x >= 6 && x < w - 6) {
                col = st.accent;
            }

            // Recessed inner sleeve frame (y = 26..88)
            if (x >= 12 && x < w - 12 && y >= 26 && y < 86) {
                bool frameEdge = (x == 12 || x == w - 13 || y == 26 || y == 85);
                if (frameEdge) shade -= 22;
                else shade -= 6;
                // Subtle placeholder blurb lines inside back sleeve
                if (x >= 18 && x < w - 22 && y >= 34 && y < 78 && ((y - 34) % 8) < 2) {
                    shade += (st.shell.r > 160 ? -24 : +26);
                }
            }

            // Molded hinge notches on right edge (adjacent to spine)
            if (x >= w - 9 && x < w - 4 && ((y >= 22 && y < 34) || (y >= h - 34 && y < h - 22))) {
                shade -= 28;
            }

            // Mini white UPC barcode rectangle in bottom-right corner
            if (x >= w - 46 && x < w - 12 && y >= h - 28 && y < h - 10) {
                col = ColorRGBA::fromHex(0xF4F6F8);
                shade = 0;
                if (x >= w - 43 && x < w - 15 && y >= h - 25 && y < h - 13) {
                    // Crisp vertical barcode bars
                    uint32_t bit = ((x * 2654435761u) >> 24) & 3u;
                    if (bit != 0) col = ColorRGBA::fromHex(0x1A1D22);
                }
            }

            // Mini rating/console badge box in bottom-left
            if (x >= 12 && x < 30 && y >= h - 28 && y < h - 10) {
                bool bdr = (x == 12 || x == 29 || y == h - 28 || y == h - 11);
                col = bdr ? st.accent : ColorRGBA::fromHex(0xEFF2F5);
                shade = 0;
                if (!bdr && y < h - 23) col = ColorRGBA::fromHex(0x1A1D22);
            }

            setPx(rgba, w, x, y, col, shade);
        }
    }

    DecodedBitmap bmp;
    bmp.origW = w; bmp.origH = h; bmp.texW = w; bmp.texH = h;
    swizzleRgbaToPica(rgba.data(), w, h, w, h, bmp.tiledPixels);
    bmp.ok = true;
    CachedTexture& slot = platformTexCache_[key];
    uploadBitmap(bmp, slot);
    slot.image.tex = &slot.tex;
    slot.image.subtex = &slot.subtex;
    return slot;
}

const CachedTexture& TextureCache3DS::platformEdgeTexture(const std::string& platformSlug) {
    std::string canon = CoreManifest::canonicalSystemSlug(platformSlug);
    std::string key = "edge:" + canon;
    auto it = platformTexCache_.find(key);
    if (it != platformTexCache_.end() && it->second.valid) return it->second;

    PlatformCaseStyle st = styleForPlatform(platformSlug);
    const int w = 32, h = 128;
    std::vector<uint8_t> rgba(w * h * 4, 255);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int shade = 0;
            if (st.isCardboard) {
                // Cardboard retail box flap: subtle paperboard grain + folded tuck seam (no plastic thumb notch)
                int grain = (((x * 29 + y * 53) ^ (x * y)) & 7) - 3;
                shade = grain;
                if (x < 2 || x >= w - 2) shade -= 16;
                else if (x == 6 || x == w - 7) shade -= 10;
            } else if (st.isJewelCase) {
                // Clear/dark acrylic CD jewel case edge with fine ridge lines & hinge seam
                if (x == 11 || x == 20) shade = -28;
                else if (x == 12 || x == 19) shade = +18;
                else if (x < 3 || x >= w - 3) shade = -18;
                if ((x >= 4 && x < 9) || (x >= w - 9 && x < w - 4)) {
                    if ((y % 4) < 2) shade -= 12;
                }
            } else {
                // Standard molded plastic clamshell / DVD / Blu-ray keep-case seam + thumb notch
                if (x == 15 || x == 16) shade = -42;
                else if (x == 14 || x == 17) shade = +14;
                else if (x < 3 || x >= w - 3) shade = -20;
                if (y >= 50 && y < 78 && x >= 11 && x < 21) {
                    shade -= 18;
                }
            }
            setPx(rgba, w, x, y, st.shell, shade);
        }
    }

    DecodedBitmap bmp;
    bmp.origW = w; bmp.origH = h; bmp.texW = w; bmp.texH = h;
    swizzleRgbaToPica(rgba.data(), w, h, w, h, bmp.tiledPixels);
    bmp.ok = true;
    CachedTexture& slot = platformTexCache_[key];
    uploadBitmap(bmp, slot);
    slot.image.tex = &slot.tex;
    slot.image.subtex = &slot.subtex;
    return slot;
}

bool TextureCache3DS::hasFailed(const std::string& url) {
    if (url.empty()) return true;
    LightLock_Lock(&queueLock_);
    auto it = failedCount_.find(url);
    bool failed = (it != failedCount_.end() && it->second >= 2);
    LightLock_Unlock(&queueLock_);
    return failed;
}

const CachedTexture* TextureCache3DS::getIfCached(const std::string& url) {
    if (url.empty()) return nullptr;
    auto it = cache_.find(url);
    if (it == cache_.end()) return nullptr;
    auto lruIt = lruMap_.find(url);
    if (lruIt != lruMap_.end()) {
        lruOrder_.erase(lruIt->second);
        lruOrder_.push_front(url);
        lruIt->second = lruOrder_.begin();
    }
    return &it->second;
}

const CachedTexture* TextureCache3DS::getIfCachedWithFallback(const std::string& primaryUrl, const std::string& fallbackUrl) {
    if (!primaryUrl.empty() && !hasFailed(primaryUrl)) {
        if (const auto* t = getIfCached(primaryUrl)) return t;
    }
    if (!fallbackUrl.empty()) {
        return getIfCached(fallbackUrl);
    }
    return nullptr;
}

const CachedTexture* TextureCache3DS::getOrQueueWithFallback(const std::string& primaryUrl, const std::string& fallbackUrl) {
    if (!primaryUrl.empty() && !hasFailed(primaryUrl)) {
        return getOrQueue(primaryUrl);
    }
    if (!fallbackUrl.empty()) {
        return getOrQueue(fallbackUrl);
    }
    return nullptr;
}

const CachedTexture* TextureCache3DS::getOrQueue(const std::string& url) {
    if (url.empty()) return nullptr;
    auto it = cache_.find(url);
    if (it != cache_.end()) {
        // Touch LRU
        auto lruIt = lruMap_.find(url);
        if (lruIt != lruMap_.end()) {
            lruOrder_.erase(lruIt->second);
            lruOrder_.push_front(url);
            lruIt->second = lruOrder_.begin();
        }
        return &it->second;
    }

    LightLock_Lock(&queueLock_);
    auto failIt = failedCount_.find(url);
    if (failIt != failedCount_.end() && failIt->second >= 2) {
        LightLock_Unlock(&queueLock_);
        return nullptr;
    }
    // Check live worker/queue/ready state directly so no URL can ever become stranded "in-flight"!
    if (activeWorkerUrl_ == url) {
        LightLock_Unlock(&queueLock_);
        return nullptr;
    }
    for (const auto& rb : readyBitmaps_) {
        if (rb.url == url) {
            LightLock_Unlock(&queueLock_);
            return nullptr;
        }
    }
    for (auto qit = pendingUrls_.begin(); qit != pendingUrls_.end(); ++qit) {
        if (*qit == url) {
            if (qit != pendingUrls_.begin()) {
                pendingUrls_.erase(qit);
                pendingUrls_.push_front(url);
            }
            LightLock_Unlock(&queueLock_);
            return nullptr;
        }
    }
    // Keep queue bounded so fast scrolling prioritizes the most recently visible covers!
    if (pendingUrls_.size() >= 12) {
        pendingUrls_.pop_back();
    }
    pendingUrls_.push_front(url);
    LightEvent_Signal(&queueEvent_);
    LightLock_Unlock(&queueLock_);
    return nullptr;
}

void TextureCache3DS::pumpUploads() {
    // Upload up to 3 ready bitmaps per frame so SD-cached covers pop in instantly!
    for (int uploaded = 0; uploaded < 3; ++uploaded) {
        DecodedBitmap bmp;
        bool hasOne = false;

        LightLock_Lock(&queueLock_);
        if (!readyBitmaps_.empty()) {
            bmp = std::move(readyBitmaps_.front());
            readyBitmaps_.pop_front();
            hasOne = true;
        }
        LightLock_Unlock(&queueLock_);

        if (!hasOne) break;
        if (!bmp.ok) continue;

        // Deduplicate if already present in GPU cache (prevents orphaned LRU entries & texture leaks!)
        auto existingIt = cache_.find(bmp.url);
        if (existingIt != cache_.end()) {
            if (existingIt->second.valid) C3D_TexDelete(&existingIt->second.tex);
            cache_.erase(existingIt);
            auto lm = lruMap_.find(bmp.url);
            if (lm != lruMap_.end()) {
                lruOrder_.erase(lm->second);
                lruMap_.erase(lm);
            }
        }

        evictIfNeeded();
        CachedTexture& slot = cache_[bmp.url];
        if (uploadBitmap(bmp, slot)) {
            slot.image.tex = &slot.tex;
            slot.image.subtex = &slot.subtex;
            lruOrder_.push_front(bmp.url);
            lruMap_[bmp.url] = lruOrder_.begin();
        } else {
            cache_.erase(bmp.url);
        }
    }
}

bool TextureCache3DS::loadFromMemory(const std::string& key, const uint8_t* data, size_t len) {
    DecodedBitmap bmp;
    bmp.url = key;
    if (!decodeImageBytes(data, len, bmp)) return false;
    evictIfNeeded();
    CachedTexture& slot = cache_[key];
    if (!uploadBitmap(bmp, slot)) {
        cache_.erase(key);
        return false;
    }
    slot.image.tex = &slot.tex;
    slot.image.subtex = &slot.subtex;
    lruOrder_.push_front(key);
    lruMap_[key] = lruOrder_.begin();
    return true;
}

void TextureCache3DS::evictIfNeeded() {
    while (cache_.size() >= maxTextures_ && !lruOrder_.empty()) {
        std::string victim = lruOrder_.back();
        lruOrder_.pop_back();
        lruMap_.erase(victim);
        auto it = cache_.find(victim);
        if (it != cache_.end()) {
            if (it->second.valid) C3D_TexDelete(&it->second.tex);
            cache_.erase(it);
        }
    }
}

bool TextureCache3DS::uploadBitmap(const DecodedBitmap& bmp, CachedTexture& outTex) {
    if (!C3D_TexInit(&outTex.tex, bmp.texW, bmp.texH, GPU_RGBA8)) {
        return false;
    }
    C3D_TexSetFilter(&outTex.tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&outTex.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    std::memcpy(outTex.tex.data, bmp.tiledPixels.data(), bmp.tiledPixels.size());
    GSPGPU_FlushDataCache(outTex.tex.data, bmp.tiledPixels.size());

    outTex.width = bmp.origW;
    outTex.height = bmp.origH;
    outTex.texWidth = bmp.texW;
    outTex.texHeight = bmp.texH;
    outTex.subtex.width = static_cast<u16>(bmp.origW);
    outTex.subtex.height = static_cast<u16>(bmp.origH);
    outTex.subtex.left = 0.0f;
    outTex.subtex.top = 1.0f;
    outTex.subtex.right = static_cast<float>(bmp.origW) / static_cast<float>(bmp.texW);
    outTex.subtex.bottom = 1.0f - (static_cast<float>(bmp.origH) / static_cast<float>(bmp.texH));
    outTex.image.tex = &outTex.tex;
    outTex.image.subtex = &outTex.subtex;
    outTex.primaryColor = bmp.primaryColor;
    outTex.hasPrimaryColor = bmp.hasPrimaryColor;
    outTex.valid = true;
    return true;
}

namespace {

// Extracts the dominant/primary cardboard color of a cover image using a fast 4-bit-per-channel
// histogram weighted toward the outer box border and colorful pixels (so white/black logos don't dominate).
ColorRGBA computePrimaryBoxColorRgba(const uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return ColorRGBA(80, 88, 100, 255);
    static uint32_t bucketWeight[4096];
    static uint32_t bucketR[4096];
    static uint32_t bucketG[4096];
    static uint32_t bucketB[4096];
    std::memset(bucketWeight, 0, sizeof(bucketWeight));
    std::memset(bucketR, 0, sizeof(bucketR));
    std::memset(bucketG, 0, sizeof(bucketG));
    std::memset(bucketB, 0, sizeof(bucketB));

    int borderX = std::max(2, w / 8);
    int borderY = std::max(2, h / 8);
    int step = std::max(1, std::min(w, h) / 64);

    uint64_t fallR = 0, fallG = 0, fallB = 0, fallW = 0;
    for (int y = 0; y < h; y += step) {
        bool nearY = (y < borderY || y >= h - borderY);
        for (int x = 0; x < w; x += step) {
            const uint8_t* p = rgba + (static_cast<size_t>(y) * w + x) * 4;
            if (p[3] < 200) continue;
            uint32_t r = p[0], g = p[1], b = p[2];
            uint32_t mx = std::max(r, std::max(g, b));
            uint32_t mn = std::min(r, std::min(g, b));
            uint32_t sat = mx - mn;

            bool nearEdge = nearY || (x < borderX || x >= w - borderX);
            uint32_t wt = nearEdge ? 4u : 1u;
            fallR += r * wt;
            fallG += g * wt;
            fallB += b * wt;
            fallW += wt;

            // Give vibrant box colors higher weight than pure white/black text/logos
            uint32_t colorWt = wt;
            if (sat >= 36) colorWt *= 5u;
            else if (mx < 28 || mn > 228) continue; // skip near-black/near-white unless box is monochrome

            uint32_t bin = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
            bucketWeight[bin] += colorWt;
            bucketR[bin] += r * colorWt;
            bucketG[bin] += g * colorWt;
            bucketB[bin] += b * colorWt;
        }
    }

    uint32_t bestW = 0;
    uint32_t bestBin = 0;
    for (uint32_t i = 0; i < 4096; ++i) {
        if (bucketWeight[i] > bestW) {
            bestW = bucketWeight[i];
            bestBin = i;
        }
    }
    if (bestW > 0) {
        return ColorRGBA(
            static_cast<uint8_t>(bucketR[bestBin] / bestW),
            static_cast<uint8_t>(bucketG[bestBin] / bestW),
            static_cast<uint8_t>(bucketB[bestBin] / bestW),
            255
        );
    }
    if (fallW > 0) {
        return ColorRGBA(
            static_cast<uint8_t>(fallR / fallW),
            static_cast<uint8_t>(fallG / fallW),
            static_cast<uint8_t>(fallB / fallW),
            255
        );
    }
    return ColorRGBA(80, 88, 100, 255);
}

// Fast fallback extractor from legacy P3D1 Morton-tiled ABGR8888 pixels (preserves instant SD cache!)
ColorRGBA computePrimaryBoxColorPica(const uint8_t* tiled, int origW, int origH, int texW, int texH) {
    if (!tiled || origW <= 0 || origH <= 0 || texW < 8 || texH < 8) return ColorRGBA(80, 88, 100, 255);
    std::vector<uint8_t> linear(static_cast<size_t>(origW) * origH * 4, 0);
    for (int ty = 0; ty < texH; ty += 8) {
        if (ty >= origH) break;
        for (int tx = 0; tx < texW; tx += 8) {
            if (tx >= origW) break;
            size_t tileBase = static_cast<size_t>((ty >> 3) * (texW >> 3) + (tx >> 3)) * 64 * 4;
            for (int i = 0; i < 64; ++i) {
                int px = tx + (kMortonLut[i] & 7);
                int py = ty + (kMortonLut[i] >> 3);
                if (px < origW && py < origH) {
                    const uint8_t* s = tiled + tileBase + static_cast<size_t>(i) * 4;
                    uint8_t* d = linear.data() + (static_cast<size_t>(py) * origW + px) * 4;
                    d[0] = s[3]; d[1] = s[2]; d[2] = s[1]; d[3] = s[0];
                }
            }
        }
    }
    return computePrimaryBoxColorRgba(linear.data(), origW, origH);
}

} // namespace

bool TextureCache3DS::decodeImageBytes(const uint8_t* data, size_t len, DecodedBitmap& out) {
    std::vector<uint8_t> rawRgba;
    int w = 0, h = 0;
    bool ok = decodePngRgba(data, len, rawRgba, w, h) ||
              decodeJpegRgba(data, len, rawRgba, w, h);
#ifdef ROMM3DS_HAS_WEBP
    if (!ok) ok = decodeWebpRgba(data, len, rawRgba, w, h);
#endif
    if (!ok) return false;

    // Cap decoded cover art to 256x256 on 3DS (crisp on 400x240 top screen, only 256KB GPU tex!)
    std::vector<uint8_t> fitted;
    int fw = 0, fh = 0;
    resizeRgbaFit(rawRgba, w, h, 256, fitted, fw, fh);

    out.primaryColor = computePrimaryBoxColorRgba(fitted.data(), fw, fh);
    out.hasPrimaryColor = true;

    int tw = nextPow2(fw, 256);
    int th = nextPow2(fh, 256);
    swizzleRgbaToPica(fitted.data(), fw, fh, tw, th, out.tiledPixels);
    out.origW = fw;
    out.origH = fh;
    out.texW = tw;
    out.texH = th;
    out.ok = true;
    return true;
}

bool TextureCache3DS::decodeImageFile(const std::string& filePath, DecodedBitmap& out) {
    std::vector<uint8_t> rawRgba;
    int w = 0, h = 0;
    bool ok = decodePngFileRgba(filePath, rawRgba, w, h) ||
              decodeJpegFileRgba(filePath, rawRgba, w, h);
#ifdef ROMM3DS_HAS_WEBP
    if (!ok) ok = decodeWebpFileRgba(filePath, rawRgba, w, h);
#endif
    if (!ok) return false;

    std::vector<uint8_t> fitted;
    int fw = 0, fh = 0;
    resizeRgbaFit(rawRgba, w, h, 256, fitted, fw, fh);

    out.primaryColor = computePrimaryBoxColorRgba(fitted.data(), fw, fh);
    out.hasPrimaryColor = true;

    int tw = nextPow2(fw, 256);
    int th = nextPow2(fh, 256);
    swizzleRgbaToPica(fitted.data(), fw, fh, tw, th, out.tiledPixels);
    out.origW = fw;
    out.origH = fh;
    out.texW = tw;
    out.texH = th;
    out.ok = true;
    return true;
}

TextureCache3DS::DecodedBitmap TextureCache3DS::fetchAndDecode(const std::string& url) {
    DecodedBitmap bmp;
    bmp.url = url;
    if (shutdown_ || paused_) return bmp;

    // Fast path: load pre-decoded, pre-swizzled PICA200 texture (.p3d) directly from SD (~8ms, zero PNG/JPEG decode!)
    struct P3dHeaderV1 {
        char magic[4];
        uint32_t origW;
        uint32_t origH;
        uint32_t texW;
        uint32_t texH;
    };
    struct P3dHeaderV2 {
        char magic[4];
        uint32_t origW;
        uint32_t origH;
        uint32_t texW;
        uint32_t texH;
        uint8_t primaryR;
        uint8_t primaryG;
        uint8_t primaryB;
        uint8_t pad;
    };
    std::string rawDiskPath = storage_.coverCachePath(url);
    std::string p3dPath = rawDiskPath + ".p3d";

    std::vector<uint8_t> p3dBytes;
    if (StorageManager::readFileBytes(p3dPath, p3dBytes) && p3dBytes.size() > sizeof(P3dHeaderV1)) {
        if (p3dBytes.size() > sizeof(P3dHeaderV2) && std::memcmp(p3dBytes.data(), "P3D2", 4) == 0) {
            P3dHeaderV2 hdr{};
            std::memcpy(&hdr, p3dBytes.data(), sizeof(hdr));
            size_t expectedBytes = static_cast<size_t>(hdr.texW) * static_cast<size_t>(hdr.texH) * 4u;
            if (hdr.texW >= 16 && hdr.texW <= 256 && hdr.texH >= 16 && hdr.texH <= 256 &&
                p3dBytes.size() == sizeof(P3dHeaderV2) + expectedBytes) {
                bmp.origW = static_cast<int>(hdr.origW);
                bmp.origH = static_cast<int>(hdr.origH);
                bmp.texW = static_cast<int>(hdr.texW);
                bmp.texH = static_cast<int>(hdr.texH);
                bmp.primaryColor = ColorRGBA(hdr.primaryR, hdr.primaryG, hdr.primaryB, 255);
                bmp.hasPrimaryColor = true;
                bmp.tiledPixels.assign(p3dBytes.begin() + sizeof(P3dHeaderV2), p3dBytes.end());
                bmp.ok = true;
                return bmp;
            }
        } else if (std::memcmp(p3dBytes.data(), "P3D1", 4) == 0) {
            P3dHeaderV1 hdr{};
            std::memcpy(&hdr, p3dBytes.data(), sizeof(hdr));
            size_t expectedBytes = static_cast<size_t>(hdr.texW) * static_cast<size_t>(hdr.texH) * 4u;
            if (hdr.texW >= 16 && hdr.texW <= 256 && hdr.texH >= 16 && hdr.texH <= 256 &&
                p3dBytes.size() == sizeof(P3dHeaderV1) + expectedBytes) {
                bmp.origW = static_cast<int>(hdr.origW);
                bmp.origH = static_cast<int>(hdr.origH);
                bmp.texW = static_cast<int>(hdr.texW);
                bmp.texH = static_cast<int>(hdr.texH);
                bmp.tiledPixels.assign(p3dBytes.begin() + sizeof(P3dHeaderV1), p3dBytes.end());
                bmp.primaryColor = computePrimaryBoxColorPica(bmp.tiledPixels.data(), bmp.origW, bmp.origH, bmp.texW, bmp.texH);
                bmp.hasPrimaryColor = true;
                bmp.ok = true;
                return bmp;
            }
        }
        // Corrupt or outdated .p3d file on SD — remove it so we cleanly re-download
        StorageManager::removeFile(p3dPath);
    }

    bool permanentFailure = false;
    // Slow path: decode legacy cached .img or stream fresh from RomM straight to SD temp file (zero RAM buffer!)
    bool fromLegacyRaw = StorageManager::fileExists(rawDiskPath);
    if (fromLegacyRaw) {
        if (!decodeImageFile(rawDiskPath, bmp) || !bmp.ok) {
            StorageManager::removeFile(rawDiskPath);
            fromLegacyRaw = false;
        }
    }
    if (!fromLegacyRaw) {
        // Local RomM server assets can be huge raw LaunchBox PNG scans (e.g. 12.7 MB Super Mario World);
        // stream straight to an SD temp file via persistent Keep-Alive TLS and decode row-by-row from FILE*
        // so peak RAM stays <300 KB and the real LaunchBox box2d.png caches permanently as .p3d (~8ms next load)!
        const std::string& origin = workerApi_.origin();
        bool isLocalRomm = (!origin.empty() && url.rfind(origin, 0) == 0);
        std::string tmpPath = storage_.coverCacheDir() + "/_fetch_tmp.bin";
        HttpRequest req;
        req.method = "GET";
        req.url = url;
        req.headers["Accept"] = "image/webp, image/png, image/jpeg, */*;q=0.8";
        req.timeoutSeconds = isLocalRomm ? 30 : 6;
        req.maxResponseBytes = 32 * 1024 * 1024; // 32 MB safety ceiling (streams straight to SD, zero RAM!)
        req.responseFilePath = tmpPath;
        req.omitAuth = !isLocalRomm;
        auto resp = workerHttp_.execute(req);
        if (!resp.ok()) {
            StorageManager::removeFile(tmpPath);
            if (resp.statusCode >= 400 && resp.statusCode < 500) {
                permanentFailure = true; // 403/404/413 won't succeed on retry — fail fast to fallback cover!
            }
            bmp.permanentFailure = permanentFailure;
            return bmp;
        }
        if (shutdown_) {
            StorageManager::removeFile(tmpPath);
            return bmp;
        }
        if (!decodeImageFile(tmpPath, bmp)) {
            bmp.permanentFailure = true; // Undecodable format — fall back immediately!
        }
        StorageManager::removeFile(tmpPath);
    }

    if (shutdown_) return bmp;
    if (bmp.ok) {
        // Persist pre-swizzled .p3d (v2 with primary box color) on SD so future loads are instant!
        P3dHeaderV2 hdr{{'P', '3', 'D', '2'},
                        static_cast<uint32_t>(bmp.origW), static_cast<uint32_t>(bmp.origH),
                        static_cast<uint32_t>(bmp.texW),  static_cast<uint32_t>(bmp.texH),
                        bmp.primaryColor.r, bmp.primaryColor.g, bmp.primaryColor.b, 0};
        std::vector<uint8_t> out(sizeof(P3dHeaderV2) + bmp.tiledPixels.size());
        std::memcpy(out.data(), &hdr, sizeof(P3dHeaderV2));
        std::memcpy(out.data() + sizeof(P3dHeaderV2), bmp.tiledPixels.data(), bmp.tiledPixels.size());
        if (StorageManager::writeFileAtomic(p3dPath, out.data(), out.size())) {
            storage_.addCoverCacheBytes(static_cast<int64_t>(out.size()));
            storage_.pruneCoverCacheIfNeeded(); // Automatic 128 MB LRU cap on background thread
        }
        if (fromLegacyRaw) StorageManager::removeFile(rawDiskPath);
    }
    return bmp;
}

void TextureCache3DS::workerThreadMain(void* arg) {
    auto* self = static_cast<TextureCache3DS*>(arg);
    while (!self->shutdown_) {
        if (self->paused_) {
            LightEvent_WaitTimeout(&self->queueEvent_, 100000000LL); // 100ms
            continue;
        }
        std::string nextUrl;
        LightLock_Lock(&self->queueLock_);
        if (!self->pendingUrls_.empty()) {
            nextUrl = std::move(self->pendingUrls_.front());
            self->pendingUrls_.pop_front();
            self->activeWorkerUrl_ = nextUrl;
        }
        LightLock_Unlock(&self->queueLock_);

        if (nextUrl.empty()) {
            LightEvent_WaitTimeout(&self->queueEvent_, 100000000LL); // 100ms
            continue;
        }

        auto bmp = self->fetchAndDecode(nextUrl);
        LightLock_Lock(&self->queueLock_);
        self->activeWorkerUrl_.clear();
        if (bmp.ok) {
            self->failedCount_.erase(nextUrl);
            if (self->readyBitmaps_.size() < 8) {
                self->readyBitmaps_.push_back(std::move(bmp));
            }
        } else {
            if (!self->shutdown_ && !self->paused_) {
                self->failedCount_[nextUrl] = bmp.permanentFailure ? 2 : (self->failedCount_[nextUrl] + 1);
            }
        }
        LightLock_Unlock(&self->queueLock_);
    }
}

} // namespace romm3ds
