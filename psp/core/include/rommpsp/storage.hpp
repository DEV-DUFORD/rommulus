#pragma once

#include "romm_types.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rommpsp {

class StorageManager {
public:
    explicit StorageManager(const std::string& baseDir = "ms0:/PSP/GAME/RomMulus/data");

    const std::string& baseDir() const { return baseDir_; }
    bool ensureDirectories() const;

    std::string configPath() const;
    std::string cachedRomsIndexPath() const;
    std::string saveReplicasIndexPath() const;
    std::string pendingReturnSyncPath() const;
    std::string coverCacheDir() const;
    std::string coverCachePath(const std::string& url) const;
    std::string emulatorsDir() const;
    std::string tmpDir() const;
    std::string backupDir(int64_t romId) const;

    AppSettings loadSettings() const;
    bool saveSettings(const AppSettings& settings) const;

    std::vector<CachedRomRecord> loadCachedRoms() const;
    bool upsertCachedRom(const CachedRomRecord& record) const;
    bool removeCachedRom(int64_t romId) const;
    std::optional<CachedRomRecord> findCachedRom(int64_t romId) const;

    int64_t totalCoverCacheBytes() const;
    bool clearCoverCache() const;
    int64_t pruneCoverCacheIfNeeded(int64_t maxBytes = 24LL * 1024 * 1024) const;

    std::vector<SaveReplicaRecord> loadSaveReplicas() const;
    bool upsertSaveReplica(const SaveReplicaRecord& record) const;
    std::optional<SaveReplicaRecord> findSaveReplica(int64_t romId, const std::string& slot) const;

    std::optional<PendingReturnSync> loadPendingReturnSync() const;
    bool savePendingReturnSync(const PendingReturnSync& pending) const;
    bool clearPendingReturnSync() const;

    static bool writeFileAtomic(const std::string& path, const uint8_t* data, size_t len);
    static bool writeFileAtomic(const std::string& path, const std::string& text);
    static bool readFileBytes(const std::string& path, std::vector<uint8_t>& out);
    static bool readFileText(const std::string& path, std::string& out);
    static bool fileExists(const std::string& path);
    static int64_t fileSize(const std::string& path);
    static bool mkdirRecursive(const std::string& dir);
    static bool removeFile(const std::string& path);
    static bool removeEmptyDirectory(const std::string& dir);
    static bool removeDirectoryRecursive(const std::string& dir);
    static std::string sanitizeFileName(const std::string& name);
    // Build a Sony PSP XMB-safe folder name for ms0:/PSP/GAME/<folder>/EBOOT.PBP (<= 31 ASCII chars).
    static std::string makePspGameFolderName(const std::string& rawName);
    static void syncClockFromHttpDate(const std::string& httpDate);
    static bool hasSyncedHttpClock();
    static int64_t currentUtcEpoch();
    static std::string iso8601UtcFromLocalEpoch(int64_t epochSeconds);
    static std::string currentIso8601Utc(int64_t deltaSeconds = 0);
    static std::string fileMtimeIso8601Utc(const std::string& path);
    static std::string generateDeviceUuid();

private:
    std::string baseDir_;
};

} // namespace rommpsp
