#pragma once

#include "romm_api.hpp"
#include "storage.hpp"
#include <string>
#include <vector>

namespace rommpsp {

inline constexpr const char* kDefaultSaveSlot = "autosave";
inline constexpr const char* kUnslottedSaveSlot = "__unslotted__";

enum class SaveSyncOutcomeStatus {
    SyncedUpToDate,
    UploadedToServer,
    DownloadedFromServer,
    ConflictNeedsChoice,
    NeedsPopsSetup,
    IncompatibleSave,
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
    bool isDirectorySave = false;
    std::string discId;
};

struct SaveSyncOutcome {
    SaveSyncOutcomeStatus status = SaveSyncOutcomeStatus::OfflineOrFailed;
    std::string message;
    std::string localSavePath;
    SaveConflictInfo conflict;
    int64_t deferredPopsSaveId = 0;
    std::vector<uint8_t> downloadedBytes;
};

enum class ConflictChoice {
    KeepLocal,
    KeepServer
};

class SaveSyncCoordinator {
public:
    SaveSyncCoordinator(RommApiClient& api, StorageManager& storage);

    // POPS uses a VMP locally and a raw 128 KiB PS1 card on RomM.
    // Let POPS initialize both cards before importing; never upload a blank card.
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

    // Syncs a PSP SAVEDATA/<DISC_ID>* directory as a RomM/PPSSPP-compatible ZIP archive
    SaveSyncOutcome syncPspSavedataFolder(
        const std::string& deviceId,
        int64_t romId,
        const std::string& romTitle,
        const std::string& slot,
        const std::string& emulatorTag,
        const std::string& savedataRoot,
        const std::string& discId,
        const std::string& uploadFileName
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

    SaveSyncOutcome pushPspSavedataFolder(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& emulatorTag,
        const std::string& savedataRoot,
        const std::string& discId,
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

    SaveSyncOutcome pullServerPspSavedata(
        const std::string& deviceId,
        int64_t romId,
        const std::string& slot,
        const std::string& emulatorTag,
        int64_t serverSaveId,
        const std::string& savedataRoot,
        const std::string& discId,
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

    // Checks pending_sync.json written before launching a game/emulator;
    // if the save file OR PSP SAVEDATA folder changed, pushes it back to RomM!
    SaveSyncOutcome processPendingReturnSync(const std::string& deviceId);

    bool backupExistingFile(int64_t romId, const std::string& filePath, const std::string& reason);

private:
    RommApiClient& api_;
    StorageManager& storage_;
};

} // namespace rommpsp
