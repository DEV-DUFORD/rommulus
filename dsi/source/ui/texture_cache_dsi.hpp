#pragma once

#include "rommdsi/romm_api.hpp"
#include "rommdsi/storage.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rommdsi {

struct CoverBitmap {
    int width = 0;
    int height = 0;
    std::vector<uint16_t> pixels; // Native ABGR1555 ready for instant memcpy to Top Screen!
    bool valid() const { return width > 0 && height > 0 && !pixels.empty(); }
};

// Lightweight 2D cover art cache (max 90x120 ABGR1555, aspect-preserving, ~21 KB each)
// ONLY fetches RomM's tiny coverSmall thumbnails (~40-60 KB), with an in-RAM LRU of 24 covers
// + persistent .dimg SD cache + scroll-settle debouncing so UI stays silky-smooth 60 FPS!
class TextureCacheDSi {
public:
    static constexpr int kMaxW = 90;
    static constexpr int kMaxH = 120;
    static constexpr size_t kMaxRamEntries = 24;

    TextureCacheDSi(StorageManager& storage, RommApiClient& api);
    ~TextureCacheDSi();

    void init();
    void shutdown();
    void clearAll();
    void clearPendingFocus();
    void clearTransientFailures(); // Call on Wi-Fi reconnect / wake so transient misses retry

    // Non-blocking lookup: returns pointer to cached CoverBitmap if in RAM or SD .dimg cache.
    // Otherwise records url as the single pending focus URL (never queues a backlog!).
    const CoverBitmap* getCover(const std::string& url);

    // Call once per frame with whether user is currently idle (not scrolling).
    // Fetches ONLY the focused URL after scroll settles for ~18 frames (~0.3s).
    bool pumpFocusFetch(bool wifiConnected, bool inputIdle);

private:
    struct RamEntry {
        CoverBitmap bmp;
        uint32_t lastUseTick = 0;
    };

    const CoverBitmap* insertRam(const std::string& url, CoverBitmap&& bmp);
    bool decodeSmallCover(const uint8_t* data, size_t len, CoverBitmap& outBmp);
    bool loadDimgFromSd(const std::string& path, CoverBitmap& outBmp);
    bool saveDimgToSd(const std::string& path, const CoverBitmap& bmp);

    StorageManager& storage_;
    RommApiClient& api_;
    uint32_t tick_ = 1;
    std::unordered_map<std::string, RamEntry> ramCache_;
    std::unordered_set<std::string> sdMisses_;       // Avoids 60 Hz SD fopen() for uncached covers!
    std::unordered_set<std::string> netFailedUrls_;  // Cleared on Wi-Fi reconnect / wake
    std::unordered_set<std::string> decodeFailedUrls_;
    std::string pendingFocusUrl_;
    int idleFrames_ = 0;
    int savedSincePrune_ = 0;
};

} // namespace rommdsi
