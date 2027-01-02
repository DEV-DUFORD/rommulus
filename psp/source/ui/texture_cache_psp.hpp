#pragma once

#include "gu_graphics.hpp"
#include "rommpsp/romm_api.hpp"
#include "rommpsp/storage.hpp"

#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>

namespace rommpsp {

// Memory-safe cover texture cache for 32 MB PSP-1000:
// - Stores pre-converted 128x128 ABGR4444 .ptex bitmaps on Memory Stick (~32 KB each)
// - Keeps at most 16 textures in RAM LRU (~512 KB total)
// - Debounces network fetches while scrolling so browsing stays locked at 60 FPS!
class TextureCachePSP {
public:
    TextureCachePSP(StorageManager& storage, RommApiClient& api);
    ~TextureCachePSP();

    void clearRamCache();

    // Non-blocking lookup (checks RAM LRU -> fast disk .ptex cache; schedules debounced net fetch if missing)
    const PspTexture* getOrRequest(const std::string& url, bool highPriority = false);

    // Call once per frame; performs at most ONE network fetch after debounce settles
    void pumpNetworkFetch(bool wifiConnected, int debounceFrames = 12);

    // Reset debounce timer whenever user moves selection
    void notifyNavigationMoved();

    // Returns true if a new texture became ready since last frame
    bool consumeDirtyFlag();

private:
    struct CacheEntry {
        std::string url;
        PspTexture tex;
    };

    const PspTexture* loadFromDiskPtex(const std::string& url);
    bool decodeAndCacheBytes(const std::string& url, const uint8_t* data, size_t len);
    const PspTexture* insertRamEntry(const std::string& url, PspTexture&& tex);
    void freeTexture(PspTexture& tex);

    StorageManager& storage_;
    RommApiClient& api_;

    static constexpr size_t kMaxRamEntries = 16;
    std::list<CacheEntry> lru_;
    std::unordered_map<std::string, std::list<CacheEntry>::iterator> index_;
    std::unordered_map<std::string, int> failedUrls_;

    std::string pendingUrl_;
    bool pendingHighPriority_ = false;
    int idleFramesSinceMove_ = 0;
    bool dirty_ = false;
};

} // namespace rommpsp
