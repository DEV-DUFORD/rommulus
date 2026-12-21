#pragma once

#include "romm_types.hpp"
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace romm3ds {

class StorageManager {
public:
    explicit StorageManager(const std::string& baseDir = "sdmc:/3ds/rommulus");

    const std::string& baseDir() const { return baseDir_; }
    bool ensureDirectories() const;

    // Paths
    std::string configPath() const;
    std::string cachedRomsIndexPath() const;
    std::string saveReplicasIndexPath() const;
    std::string coverCacheDir() const;
    std::string coverCachePath(const std::string& url) const;
    std::string romCacheDir(int64_t romId) const;
    std::string saveDir(int64_t romId) const;
    std::string savePath(int64_t romId, const std::string& slot) const;
    std::string statePath(int64_t romId, int stateSlot) const;
    std::string biosDir() const;
    std::string biosFilePath(const std::string& fileName) const;
    std::string tmpDir() const;
    std::string backupDir(int64_t romId) const;

    // Config persistence
    AppSettings loadSettings() const;
    bool saveSettings(const AppSettings& settings) const;

    // Cached / Installed ROMs index
    std::vector<CachedRomRecord> loadCachedRoms() const;
    bool upsertCachedRom(const CachedRomRecord& record) const;
    bool removeCachedRom(int64_t romId) const;
    std::optional<CachedRomRecord> findCachedRom(int64_t romId) const;
    int64_t totalRomCacheBytes() const;
    int64_t totalCoverCacheBytes() const;
    bool hasCachedCoverCacheBytes() const { return cachedCoverBytes_.load(std::memory_order_relaxed) >= 0; }
    int64_t cachedCoverCacheBytes() const; // Non-blocking O(1) read of last computed cover cache size
    void loadSavedCoverCacheBytes() const;
    void saveCoverCacheBytes() const;
    void addCoverCacheBytes(int64_t delta) const;
    int64_t totalSdCacheBytes() const;
    bool clearRomCache() const; // Preserves saves, states, and BIOS files!
    bool clearCoverCache() const; // Removes cached .p3d covers and resets saved cover cache size
    int64_t pruneCoverCacheIfNeeded(int64_t maxBytes = 128LL * 1024 * 1024) const; // Prunes oldest .p3d covers past cap

    // Save replicas index
    std::vector<SaveReplicaRecord> loadSaveReplicas() const;
    bool upsertSaveReplica(const SaveReplicaRecord& record) const;
    std::optional<SaveReplicaRecord> findSaveReplica(int64_t romId, const std::string& slot) const;

    // BIOS presence check
    bool hasBiosFile(const std::string& fileName) const;
    std::vector<std::string> missingBiosFiles(const std::string& platformSlug) const;

    // Atomic file helpers
    static bool writeFileAtomic(const std::string& path, const uint8_t* data, size_t len);
    static bool writeFileAtomic(const std::string& path, const std::string& text);
    static bool readFileBytes(const std::string& path, std::vector<uint8_t>& out);
    static bool readFileText(const std::string& path, std::string& out);
    static bool fileExists(const std::string& path);
    static int64_t fileSize(const std::string& path);
    static bool mkdirRecursive(const std::string& dir);
    static bool removeFile(const std::string& path);
    static bool removeDirectoryRecursive(const std::string& dir);
    static std::string sanitizeFileName(const std::string& name);
    static void syncClockFromHttpDate(const std::string& httpDate);
    static std::string currentIso8601Utc(int64_t deltaSeconds = 0);
    static std::string fileMtimeIso8601Utc(const std::string& path);

    // Generates a stable per-device UUID if not already present in settings
    static std::string generateDeviceUuid();

private:
    std::string baseDir_;
    mutable std::atomic<int64_t> cachedCoverBytes_{-1};
};

} // namespace romm3ds
