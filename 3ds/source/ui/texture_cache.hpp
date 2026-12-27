#pragma once

#include "romm3ds/http_client.hpp"
#include "romm3ds/romm_api.hpp"
#include "romm3ds/romm_theme.hpp"
#include "romm3ds/storage.hpp"
#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace romm3ds {

struct CachedTexture {
    C3D_Tex tex{};
    Tex3DS_SubTexture subtex{};
    C2D_Image image{};
    int width = 0;
    int height = 0;
    int texWidth = 0;
    int texHeight = 0;
    ColorRGBA primaryColor{255, 255, 255, 255};
    bool hasPrimaryColor = false;
    bool valid = false;
};

// Decodes PNG/JPEG cover & 3D box textures from RomM, caches raw bytes on SD card,
// and maintains a bounded VRAM/linear LRU cache of Morton-tiled PICA200 C3D_Tex textures.
class TextureCache3DS {
public:
    TextureCache3DS(RommApiClient& api, StorageManager& storage, size_t maxTextures = 48);
    ~TextureCache3DS();

    // Start background cover fetch/decode thread (call AFTER socInit() and gfxInitDefault()!)
    void startWorker();
    void stopWorker();
    void requestStop();
    void setPaused(bool paused);
    void waitUntilIdle();
    void resetHttpHandle();
    void clearPending();
    void beginFrame();
    void flushDeferredDeletes();
    void setMaxTextures(size_t maxTex) { maxTextures_ = maxTex; }
    void configureAuth(
        const std::string& origin,
        const std::string& bearerToken,
        const std::string& sessionCookie,
        bool allowInsecureTls = false
    );

    // Non-blocking lookup: returns pointer if already uploaded to GPU, or queues background download.
    const CachedTexture* getOrQueue(const std::string& url);
    const CachedTexture* getOrQueueWithFallback(const std::string& primaryUrl, const std::string& fallbackUrl);
    // Non-queuing VRAM lookup (0ms, never triggers SD/network work — used during fast list scrolling!)
    const CachedTexture* getIfCached(const std::string& url);
    const CachedTexture* getIfCachedWithFallback(const std::string& primaryUrl, const std::string& fallbackUrl);
    bool hasFailed(const std::string& url);

    // Call once per frame on main thread to upload at most 1 newly decoded texture to GPU.
    void pumpUploads();

    // Synchronous load from already-downloaded image bytes (used for splash/icons).
    bool loadFromMemory(const std::string& key, const uint8_t* data, size_t len);

    // Generates a crisp procedural fallback cover texture (always valid).
    const CachedTexture& fallbackTexture();

    // Generates a solid white 16x16 texture for colored 3D box faces (spine/plastic/back).
    const CachedTexture& whiteTexture();

    // Procedural platform-specific 3D retail case textures (cached once per canonical console slug)
    const CachedTexture& platformFrontTexture(const std::string& platformSlug);
    const CachedTexture& platformSpineTexture(const std::string& platformSlug);
    const CachedTexture& platformBackTexture(const std::string& platformSlug);
    const CachedTexture& platformEdgeTexture(const std::string& platformSlug);

    void clearGpuCache(bool syncGpu = true);
    void releaseAllGpuResources();

private:
    struct DecodedBitmap {
        std::string url;
        int origW = 0;
        int origH = 0;
        int texW = 0;
        int texH = 0;
        // Morton-tiled RGBA8888 (ABGR8888 in PICA200 byte order) ready for C3D_TexUpload
        std::vector<uint8_t> tiledPixels;
        ColorRGBA primaryColor{255, 255, 255, 255};
        bool hasPrimaryColor = false;
        bool permanentFailure = false;
        bool ok = false;
    };

    static void workerThreadMain(void* arg);
    DecodedBitmap fetchAndDecode(const std::string& url);
    bool decodeImageBytes(const uint8_t* data, size_t len, DecodedBitmap& out);
    bool decodeImageFile(const std::string& filePath, DecodedBitmap& out);
    bool uploadBitmap(const DecodedBitmap& bmp, CachedTexture& outTex);
    void evictIfNeeded();
    void evictForLinearSpace(size_t neededBytes, const std::string& protectPlatformSlug = {}, bool deferTexDelete = false);
    void touchPlatformTex(const std::string& key, const std::string& protectPlatformSlug);
    void deleteOrDeferTex(C3D_Tex& tex, bool defer);

    RommApiClient& api_;
    CurlHttpClient workerHttp_;
    RommApiClient workerApi_;
    StorageManager& storage_;
    size_t maxTextures_;

    std::unordered_map<std::string, CachedTexture> cache_;
    std::list<std::string> lruOrder_;
    std::unordered_map<std::string, std::list<std::string>::iterator> lruMap_;

    CachedTexture fallbackTex_;
    CachedTexture whiteTex_;
    std::unordered_map<std::string, CachedTexture> platformTexCache_;
    std::list<std::string> platformTexOrder_;
    std::unordered_set<const CachedTexture*> pinnedFrameTex_;
    std::vector<C3D_Tex> deferredDeletes_;

    // Background fetch/decode queue (protected by LightLock)
    LightLock queueLock_{};
    LightEvent queueEvent_{};
    Thread workerThread_ = nullptr;
    volatile bool shutdown_ = false;
    volatile bool paused_ = false;
    volatile bool pendingHttpReset_ = false;
    std::string pendingAuthOrigin_;
    std::string pendingAuthBearer_;
    std::string pendingAuthCookie_;
    bool pendingAuthInsecure_ = false;
    bool pendingAuthDirty_ = false;
    std::list<std::string> pendingUrls_;
    std::string activeWorkerUrl_;
    std::unordered_map<std::string, int> failedCount_;
    std::unordered_map<std::string, u64> retryAfterMs_;
    std::list<DecodedBitmap> readyBitmaps_;
};

} // namespace romm3ds
