#pragma once

#include "romm_api.hpp"
#include "storage.hpp"
#include <functional>
#include <string>
#include <vector>

namespace romm3ds {

// Optional post-download apply callback (e.g. importing a 3DS save ZIP into ARCHIVE_USER_SAVEDATA).
// Returning false aborts replica upsert & confirmSaveDownloaded so failed imports never poison sync state.
// If the callback succeeds and populates `canonicalLocalMd5Out`, that MD5 is stored as replica.contentMd5.
using PostDownloadApplyFn = std::function<bool(
    const std::string& downloadedFilePath,
    std::string& canonicalLocalMd5Out,
    std::string& errorOut
)>;

inline constexpr const char* kDefaultSaveSlot = "autosave";
inline constexpr const char* kUnslottedSaveSlot = "__unslotted__";

enum class SaveSyncOutcomeStatus {
    SyncedUpToDate,
    UploadedToServer,
    DownloadedFromServer,
    ConflictNeedsChoice,
    AuthExpired,
    OfflineOrFailed
};

struct SaveConflictInfo {
    int64_t romId = 0;
    std::string romTitle;
    std::string slot;
    std::string localMd5;
    std::string localUpdatedAt;
    int64_t localSizeBytes = 0;
    int64_t serverSaveId = 0;
    std::string serverUpdatedAt;
    std::string serverContentHash;
    std::string reason;
};

struct SaveSyncOutcome {
    SaveSyncOutcomeStatus status = SaveSyncOutcomeStatus::OfflineOrFailed;
    std::string message;
    std::string localSavePath;
    SaveConflictInfo conflict;
    std::vector<uint8_t> downloadedBytes; // Populated when DownloadedFromServer
};

enum class ConflictChoice {
    KeepLocal,
    KeepServer
};

// Coordinates RomM 5.4+ negotiated save sync for:
// - Native retro libretro SRAM (.srm/.sav)
// - Nintendo 3DS ARCHIVE_USER_SAVEDATA (.zip save archive)
// - Nintendo DS TWiLight Menu++ / nds-bootstrap (.sav)
class SaveSyncCoordinator {
public:
    SaveSyncCoordinator(RommApiClient& api, StorageManager& storage);

    // Negotiates sync for a single save file on disk (or in-memory bytes for 3DS save archives).
    SaveSyncOutcome syncSaveFile(
        const std::string& deviceId,
        int64_t romId,
        const std::string& romTitle,
        const std::string& slot,
        const std::string& emulatorTag,
        const std::string& localFilePath,
        const std::string& uploadFileName,
        const std::string& localUpdatedAtOverride = {},
        const PostDownloadApplyFn& postDownloadApply = nullptr
    );

    // Explicitly push local save bytes to server (e.g. post-gameplay or KeepLocal conflict resolution).
    SaveSyncOutcome pushSaveFile(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& emulatorTag,
        const std::string& localFilePath,
        const std::string& uploadFileName,
        int64_t sessionId = 0,
        bool skipIfUnchanged = false
    );

    // Explicitly pull a specific server save ID to localFilePath (backups existing file first).
    SaveSyncOutcome pullServerSave(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& emulatorTag,
        int64_t serverSaveId,
        const std::string& localFilePath,
        int64_t sessionId = 0,
        const std::string& serverUpdatedAtIso = "",
        const std::string& serverFileName = "",
        const PostDownloadApplyFn& postDownloadApply = nullptr
    );

    // Resolve a previously reported conflict.
    SaveSyncOutcome resolveConflict(
        const std::string& deviceId,
        const SaveConflictInfo& conflict,
        const std::string& emulatorTag,
        const std::string& localFilePath,
        const std::string& uploadFileName,
        ConflictChoice choice,
        const PostDownloadApplyFn& postDownloadApply = nullptr
    );

    // Back up an existing file to sdmc:/3ds/rommulus/backups/<romId>/ before overwriting.
    bool backupExistingFile(int64_t romId, const std::string& filePath, const std::string& reason);

private:
    RommApiClient& api_;
    StorageManager& storage_;
};

} // namespace romm3ds
