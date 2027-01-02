#include "texture_cache_psp.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __PSP__
#include <malloc.h>
#include <pspkernel.h>
#endif

#include <stb/stb_image.h>

namespace rommpsp {

namespace {

constexpr uint32_t kPtexMagic = 0x58455450u; // "PTEX"
constexpr int kTexDim = 128;

struct PtexHeader {
    uint32_t magic;
    uint16_t texW;
    uint16_t texH;
    uint16_t srcW;
    uint16_t srcH;
    float aspect;
};

uint16_t* allocAligned16(size_t numPixels) {
    size_t bytes = numPixels * sizeof(uint16_t);
#ifdef __PSP__
    return static_cast<uint16_t*>(memalign(16, bytes));
#else
    void* p = nullptr;
    if (posix_memalign(&p, 16, bytes) != 0) return nullptr;
    return static_cast<uint16_t*>(p);
#endif
}

} // namespace

TextureCachePSP::TextureCachePSP(StorageManager& storage, RommApiClient& api)
    : storage_(storage), api_(api) {}

TextureCachePSP::~TextureCachePSP() {
    clearRamCache();
}

void TextureCachePSP::freeTexture(PspTexture& tex) {
    if (tex.pixels) {
        std::free(tex.pixels);
        tex.pixels = nullptr;
    }
    tex.texW = tex.texH = tex.srcW = tex.srcH = 0;
}

void TextureCachePSP::clearRamCache() {
    for (auto& e : lru_) freeTexture(e.tex);
    lru_.clear();
    index_.clear();
    failedUrls_.clear();
    pendingUrl_.clear();
}

void TextureCachePSP::notifyNavigationMoved() {
    idleFramesSinceMove_ = 0;
}

bool TextureCachePSP::consumeDirtyFlag() {
    bool d = dirty_;
    dirty_ = false;
    return d;
}

const PspTexture* TextureCachePSP::insertRamEntry(const std::string& url, PspTexture&& tex) {
    auto it = index_.find(url);
    if (it != index_.end()) {
        freeTexture(it->second->tex);
        it->second->tex = tex;
        lru_.splice(lru_.begin(), lru_, it->second);
        return &it->second->tex;
    }
    while (lru_.size() >= kMaxRamEntries) {
        auto last = std::prev(lru_.end());
        index_.erase(last->url);
        freeTexture(last->tex);
        lru_.erase(last);
    }
    lru_.push_front(CacheEntry{url, tex});
    index_[url] = lru_.begin();
    return &lru_.front().tex;
}

const PspTexture* TextureCachePSP::loadFromDiskPtex(const std::string& url) {
    std::string path = storage_.coverCachePath(url);
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return nullptr;

    PtexHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != kPtexMagic ||
        hdr.texW != kTexDim || hdr.texH != kTexDim ||
        hdr.srcW == 0 || hdr.srcW > kTexDim || hdr.srcH == 0 || hdr.srcH > kTexDim) {
        std::fclose(f);
        return nullptr;
    }

    size_t count = static_cast<size_t>(hdr.texW) * static_cast<size_t>(hdr.texH);
    uint16_t* pix = allocAligned16(count);
    if (!pix) {
        std::fclose(f);
        return nullptr;
    }
    if (std::fread(pix, sizeof(uint16_t), count, f) != count) {
        std::free(pix);
        std::fclose(f);
        return nullptr;
    }
    std::fclose(f);

#ifdef __PSP__
    sceKernelDcacheWritebackRange(pix, count * sizeof(uint16_t));
#endif

    PspTexture tex;
    tex.pixels = pix;
    tex.texW = hdr.texW;
    tex.texH = hdr.texH;
    tex.srcW = hdr.srcW;
    tex.srcH = hdr.srcH;
    tex.aspect = hdr.aspect > 0.05f ? hdr.aspect : 0.75f;
    return insertRamEntry(url, std::move(tex));
}

bool TextureCachePSP::decodeAndCacheBytes(const std::string& url, const uint8_t* data, size_t len) {
    if (!data || len < 16) return false;
    int w = 0, h = 0, comp = 0;
    uint8_t* rgba = stbi_load_from_memory(data, static_cast<int>(len), &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return false;
    }

    float aspect = static_cast<float>(w) / static_cast<float>(h);
    int dstW = kTexDim;
    int dstH = kTexDim;
    if (w >= h) {
        dstW = kTexDim;
        dstH = std::max(1, std::min(kTexDim, static_cast<int>(static_cast<float>(kTexDim) / aspect + 0.5f)));
    } else {
        dstH = kTexDim;
        dstW = std::max(1, std::min(kTexDim, static_cast<int>(static_cast<float>(kTexDim) * aspect + 0.5f)));
    }

    size_t count = static_cast<size_t>(kTexDim) * static_cast<size_t>(kTexDim);
    uint16_t* pix = allocAligned16(count);
    if (!pix) {
        stbi_image_free(rgba);
        return false;
    }
    std::memset(pix, 0, count * sizeof(uint16_t));

    // Area-averaged box downsample into ABGR4444 (sharp & anti-aliased on PSP 480x272!)
    for (int dy = 0; dy < dstH; ++dy) {
        int sy0 = (dy * h) / dstH;
        int sy1 = std::max(sy0 + 1, ((dy + 1) * h) / dstH);
        sy1 = std::min(sy1, h);
        for (int dx = 0; dx < dstW; ++dx) {
            int sx0 = (dx * w) / dstW;
            int sx1 = std::max(sx0 + 1, ((dx + 1) * w) / dstW);
            sx1 = std::min(sx1, w);
            uint32_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t* row = rgba + static_cast<size_t>(sy * w) * 4u;
                for (int sx = sx0; sx < sx1; ++sx) {
                    sr += row[sx * 4 + 0];
                    sg += row[sx * 4 + 1];
                    sb += row[sx * 4 + 2];
                    sa += row[sx * 4 + 3];
                    ++n;
                }
            }
            uint8_t r = static_cast<uint8_t>(n ? sr / n : 0);
            uint8_t g = static_cast<uint8_t>(n ? sg / n : 0);
            uint8_t b = static_cast<uint8_t>(n ? sb / n : 0);
            uint8_t a = static_cast<uint8_t>(n ? sa / n : 255);
            pix[dy * kTexDim + dx] = ColorRGBA(r, g, b, a).toABGR4444();
        }
    }
    stbi_image_free(rgba);

#ifdef __PSP__
    sceKernelDcacheWritebackRange(pix, count * sizeof(uint16_t));
#endif

    // Write pre-converted .ptex cache to Memory Stick
    PtexHeader hdr{};
    hdr.magic = kPtexMagic;
    hdr.texW = kTexDim;
    hdr.texH = kTexDim;
    hdr.srcW = static_cast<uint16_t>(dstW);
    hdr.srcH = static_cast<uint16_t>(dstH);
    hdr.aspect = aspect;

    std::vector<uint8_t> diskBuf(sizeof(hdr) + count * sizeof(uint16_t));
    std::memcpy(diskBuf.data(), &hdr, sizeof(hdr));
    std::memcpy(diskBuf.data() + sizeof(hdr), pix, count * sizeof(uint16_t));
    StorageManager::writeFileAtomic(storage_.coverCachePath(url), diskBuf.data(), diskBuf.size());

    PspTexture tex;
    tex.pixels = pix;
    tex.texW = kTexDim;
    tex.texH = kTexDim;
    tex.srcW = dstW;
    tex.srcH = dstH;
    tex.aspect = aspect;
    insertRamEntry(url, std::move(tex));
    dirty_ = true;
    return true;
}

const PspTexture* TextureCachePSP::getOrRequest(const std::string& url, bool highPriority) {
    if (url.empty()) return nullptr;
    auto it = index_.find(url);
    if (it != index_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return &it->second->tex;
    }

    if (const PspTexture* fromDisk = loadFromDiskPtex(url)) {
        return fromDisk;
    }

    auto failIt = failedUrls_.find(url);
    if (failIt != failedUrls_.end() && failIt->second >= 2) {
        return nullptr;
    }

    if (highPriority || pendingUrl_.empty() || !pendingHighPriority_) {
        pendingUrl_ = url;
        pendingHighPriority_ = highPriority;
    }
    return nullptr;
}

void TextureCachePSP::pumpNetworkFetch(bool wifiConnected, int debounceFrames) {
    ++idleFramesSinceMove_;
    if (!wifiConnected || pendingUrl_.empty()) return;
    if (!pendingHighPriority_ && idleFramesSinceMove_ < debounceFrames) return;

    std::string url = pendingUrl_;
    pendingUrl_.clear();
    pendingHighPriority_ = false;

    // Cap cover download to 512 KB so a giant unoptimized cover never OOMs PSP-1000!
    auto res = api_.downloadBinary(url, 8, 512 * 1024);
    if (!res.success || res.value.empty() || !decodeAndCacheBytes(url, res.value.data(), res.value.size())) {
        failedUrls_[url]++;
    }
}

} // namespace rommpsp
