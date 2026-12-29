#pragma once

#include "romm_api.hpp"
#include "storage.hpp"
#include <string>
#include <vector>

namespace rommdsi {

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
    std::string serverFileName;
    std::string reason;
};

struct SaveSyncOutcome {
    SaveSyncOutcomeStatus status = SaveSyncOutcomeStatus::OfflineOrFailed;
    std::string message;
    std::string localSavePath;
    SaveConflictInfo conflict;
    std::vector<uint8_t> downloadedBytes;
};

enum class ConflictChoice {
    KeepLocal,
    KeepServer
};

class SaveSyncCoordinator {
public:
    SaveSyncCoordinator(RommApiClient& api, StorageManager& storage);

    SaveSyncOutcome syncSaveFile(
        const std::string& deviceId,
        int64_t romId,
        const std::string& romTitle,
        const std::string& slot,
        const std::string& emulatorTag,
        const std::string& localFilePath,
        const std::string& uploadFileName,
        const std::string& localUpdatedAtOverride = {}
    );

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

    SaveSyncOutcome pullServerSave(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& emulatorTag,
        int64_t serverSaveId,
        const std::string& localFilePath,
        int64_t sessionId = 0,
        const std::string& serverUpdatedAtIso = "",
        const std::string& serverFileName = ""
    );

    SaveSyncOutcome resolveConflict(
        const std::string& deviceId,
        const SaveConflictInfo& conflict,
        const std::string& emulatorTag,
        const std::string& localFilePath,
        const std::string& uploadFileName,
        ConflictChoice choice
    );

    // Checks pending_sync.json saved prior to chainloading nds-bootstrap / emulator;
    // if the save file changed during gameplay, pushes it back to RomM (and reports play session)!
    SaveSyncOutcome processPendingReturnSync(const std::string& deviceId);

    bool backupExistingFile(int64_t romId, const std::string& filePath, const std::string& reason);

private:
    RommApiClient& api_;
    StorageManager& storage_;
};

} // namespace rommdsi
