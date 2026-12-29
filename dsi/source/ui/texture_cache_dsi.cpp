#include "texture_cache_dsi.hpp"

#include <nds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb/stb_image.h"

namespace rommdsi {

namespace {
constexpr uint32_t kDimgMagic = 0x474D4944u; // "DIMG"
constexpr int kScrollSettleFrames = 18;      // ~0.3s settle before hitting Wi-Fi
constexpr size_t kMaxCoverBytes = 384 * 1024; // Small covers are ~40-80 KB; never pull giant scans!
} // namespace

TextureCacheDSi::TextureCacheDSi(StorageManager& storage, RommApiClient& api)
    : storage_(storage), api_(api) {}

TextureCacheDSi::~TextureCacheDSi() {
    shutdown();
}

void TextureCacheDSi::init() {
    storage_.ensureDirectories();
    storage_.pruneCoverCacheIfNeeded();
}

void TextureCacheDSi::shutdown() {
    clearAll();
}

void TextureCacheDSi::clearAll() {
    ramCache_.clear();
    sdMisses_.clear();
    netFailedUrls_.clear();
    decodeFailedUrls_.clear();
    pendingFocusUrl_.clear();
    idleFrames_ = 0;
}

void TextureCacheDSi::clearPendingFocus() {
    pendingFocusUrl_.clear();
    idleFrames_ = 0;
}

void TextureCacheDSi::clearTransientFailures() {
    netFailedUrls_.clear();
}

bool TextureCacheDSi::loadDimgFromSd(const std::string& path, CoverBitmap& outBmp) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t hdr[3] = {0, 0, 0};
    if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || hdr[0] != kDimgMagic) {
        std::fclose(f);
        StorageManager::removeFile(path); // Purge corrupt cache file so it isn't retried
        return false;
    }
    int w = static_cast<int>(hdr[1]);
    int h = static_cast<int>(hdr[2]);
    if (w <= 0 || h <= 0 || w > kMaxW || h > kMaxH) {
        std::fclose(f);
        StorageManager::removeFile(path);
        return false;
    }
    size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    outBmp.width = w;
    outBmp.height = h;
    outBmp.pixels.resize(count);
    bool ok = (std::fread(outBmp.pixels.data(), sizeof(uint16_t), count, f) == count);
    std::fclose(f);
    if (!ok) {
        outBmp = CoverBitmap{};
        StorageManager::removeFile(path);
    }
    return ok;
}

bool TextureCacheDSi::saveDimgToSd(const std::string& path, const CoverBitmap& bmp) {
    if (!bmp.valid()) return false;
    size_t pixelBytes = bmp.pixels.size() * sizeof(uint16_t);
    std::vector<uint8_t> buf(12 + pixelBytes);
    uint32_t hdr[3] = {kDimgMagic, static_cast<uint32_t>(bmp.width), static_cast<uint32_t>(bmp.height)};
    std::memcpy(buf.data(), hdr, 12);
    std::memcpy(buf.data() + 12, bmp.pixels.data(), pixelBytes);
    bool ok = StorageManager::writeFileAtomic(path, buf.data(), buf.size());
    if (ok && ++savedSincePrune_ >= 20) {
        savedSincePrune_ = 0;
        storage_.pruneCoverCacheIfNeeded();
    }
    return ok;
}

namespace {

struct StbiDecodeJob {
    const uint8_t* data = nullptr;
    size_t len = 0;
    int w = 0;
    int h = 0;
    int comp = 0;
    unsigned char* rgb = nullptr;
};

int stbiDecodeWorker(void* arg) {
    auto* job = static_cast<StbiDecodeJob*>(arg);
    job->rgb = stbi_load_from_memory(
        job->data, static_cast<int>(job->len), &job->w, &job->h, &job->comp, 3
    );
    return job->rgb ? 1 : 0;
}

} // namespace

bool TextureCacheDSi::decodeSmallCover(const uint8_t* data, size_t len, CoverBitmap& outBmp) {
    if (!data || len < 16) return false;
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(data, static_cast<int>(len), &w, &h, &comp)) return false;
    // Cap decoded RGB buffer to <= ~1.5 MB so DSi 16 MB RAM never risks OOM on large fallback covers
    if (w <= 0 || h <= 0 || w > 800 || h > 1000 || (static_cast<int64_t>(w) * h > 512000LL)) return false;

    // Run stb_image decoding (PNG zlib uses ~8 KB of stack!) on a dedicated 16 KB main-RAM
    // cothread stack so we never overflow DSi ARM9's 9.6 KB DTCM user stack!
    StbiDecodeJob job;
    job.data = data;
    job.len = len;
    cothread_t th = cothread_create(stbiDecodeWorker, &job, 16384, 0);
    if (th < 0) return false;
    while (!cothread_has_joined(th)) {
        cothread_yield();
    }
    int exitCode = cothread_get_exit_code(th);
    cothread_delete(th);
    if (exitCode != 1 || !job.rgb) return false;

    unsigned char* rgb = job.rgb;
    w = job.w;
    h = job.h;

    // Preserve exact cover aspect ratio fitting cleanly inside kMaxW x kMaxH (90 x 120)!
    int dstW = kMaxW;
    int dstH = (h * kMaxW) / std::max(1, w);
    if (dstH > kMaxH) {
        dstH = kMaxH;
        dstW = (w * kMaxH) / std::max(1, h);
    }
    dstW = std::clamp(dstW, 16, kMaxW);
    dstH = std::clamp(dstH, 16, kMaxH);

    outBmp.width = dstW;
    outBmp.height = dstH;
    outBmp.pixels.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH));

    for (int dy = 0; dy < dstH; ++dy) {
        int sy0 = (dy * h) / dstH;
        int sy1 = std::min(h, std::max(sy0 + 1, ((dy + 1) * h) / dstH));
        for (int dx = 0; dx < dstW; ++dx) {
            int sx0 = (dx * w) / dstW;
            int sx1 = std::min(w, std::max(sx0 + 1, ((dx + 1) * w) / dstW));
            uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const unsigned char* row = rgb + (sy * w + sx0) * 3;
                for (int sx = sx0; sx < sx1; ++sx) {
                    sr += row[0]; sg += row[1]; sb += row[2];
                    row += 3;
                    ++cnt;
                }
            }
            if (cnt == 0) cnt = 1;
            uint8_t r = static_cast<uint8_t>(sr / cnt);
            uint8_t g = static_cast<uint8_t>(sg / cnt);
            uint8_t b = static_cast<uint8_t>(sb / cnt);
            outBmp.pixels[static_cast<size_t>(dy * dstW + dx)] = static_cast<uint16_t>(
                0x8000u |
                ((static_cast<uint16_t>(b) >> 3) << 10) |
                ((static_cast<uint16_t>(g) >> 3) << 5) |
                (static_cast<uint16_t>(r) >> 3)
            );
        }
    }

    stbi_image_free(rgb);
    return true;
}

const CoverBitmap* TextureCacheDSi::insertRam(const std::string& url, CoverBitmap&& bmp) {
    while (ramCache_.size() >= kMaxRamEntries) {
        auto victim = ramCache_.begin();
        for (auto it = ramCache_.begin(); it != ramCache_.end(); ++it) {
            if (it->second.lastUseTick < victim->second.lastUseTick) victim = it;
        }
        ramCache_.erase(victim);
    }
    auto& slot = ramCache_[url];
    slot.bmp = std::move(bmp);
    slot.lastUseTick = ++tick_;
    return &slot.bmp;
}

const CoverBitmap* TextureCacheDSi::getCover(const std::string& url) {
    if (url.empty()) {
        clearPendingFocus();
        return nullptr;
    }

    auto it = ramCache_.find(url);
    if (it != ramCache_.end()) {
        clearPendingFocus();
        it->second.lastUseTick = ++tick_;
        return &it->second.bmp;
    }

    // Check failure/miss sets BEFORE touching the SD card (eliminates 60 Hz SD fopen() stalls!)
    if (decodeFailedUrls_.count(url) || netFailedUrls_.count(url)) {
        clearPendingFocus();
        return nullptr;
    }

    if (!sdMisses_.count(url)) {
        std::string cachePath = storage_.coverCachePath("sm:" + url);
        CoverBitmap bmp;
        if (loadDimgFromSd(cachePath, bmp)) {
            clearPendingFocus();
            return insertRam(url, std::move(bmp));
        }
        if (sdMisses_.size() > 256) sdMisses_.clear();
        sdMisses_.insert(url);
    }

    if (pendingFocusUrl_ != url) {
        pendingFocusUrl_ = url;
        idleFrames_ = 0;
    }
    return nullptr;
}

bool TextureCacheDSi::pumpFocusFetch(bool wifiConnected, bool inputIdle) {
    if (!wifiConnected || pendingFocusUrl_.empty()) {
        idleFrames_ = 0;
        return false;
    }
    if (!inputIdle) {
        idleFrames_ = 0;
        return false;
    }
    if (++idleFrames_ < kScrollSettleFrames) {
        return false;
    }

    std::string url = std::move(pendingFocusUrl_);
    pendingFocusUrl_.clear();
    idleFrames_ = 0;

    if (ramCache_.count(url) || decodeFailedUrls_.count(url) || netFailedUrls_.count(url)) return false;

    auto res = api_.downloadBinary(url, 6, kMaxCoverBytes);
    if (!res.success || res.value.empty()) {
        netFailedUrls_.insert(url);
        return false;
    }

    CoverBitmap bmp;
    if (!decodeSmallCover(res.value.data(), res.value.size(), bmp)) {
        decodeFailedUrls_.insert(url);
        return false;
    }

    sdMisses_.erase(url);
    saveDimgToSd(storage_.coverCachePath("sm:" + url), bmp);
    insertRam(url, std::move(bmp));
    return true;
}

} // namespace rommdsi
