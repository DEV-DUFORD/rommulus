#include "rommdsi/save_sync.hpp"

#include "rommdsi/crypto_utils.hpp"
#include "rommdsi/emulator_registry.hpp"

namespace rommdsi {

namespace {

std::string isoTimestampKey(const std::string& iso) {
    return iso.size() >= 19 ? iso.substr(0, 19) : iso;
}

bool isNewerOp(const SyncOperation& candidate, const SyncOperation& current) {
    std::string ck = isoTimestampKey(candidate.serverUpdatedAt);
    std::string curk = isoTimestampKey(current.serverUpdatedAt);
    if (ck != curk) return ck > curk;
    return candidate.saveId > current.saveId;
}

// Pick the newest save from a list already sorted newest-first by fetchSavesForRom.
// Only fall back to unslotted/newest saves when slot is empty or the default autosave slot;
// explicit named slots (e.g. "slot2") return nullptr if missing rather than pulling another slot!
const ServerSaveInfo* selectNewestMatchingSave(
    const std::vector<ServerSaveInfo>& savesNewestFirst,
    const std::string& slot
) {
    const ServerSaveInfo* exactMatch = nullptr;
    const ServerSaveInfo* unslottedMatch = nullptr;
    for (const auto& sv : savesNewestFirst) {
        if (!exactMatch && sv.slot == slot) {
            exactMatch = &sv;
        } else if (!unslottedMatch && sv.slot.empty()) {
            unslottedMatch = &sv;
        }
    }
    if (exactMatch) return exactMatch;
    if (slot.empty() || slot == kDefaultSaveSlot) {
        if (unslottedMatch) return unslottedMatch;
        return savesNewestFirst.empty() ? nullptr : &savesNewestFirst.front();
    }
    return nullptr;
}

} // namespace

SaveSyncCoordinator::SaveSyncCoordinator(RommApiClient& api, StorageManager& storage)
    : api_(api), storage_(storage) {}

bool SaveSyncCoordinator::backupExistingFile(int64_t romId, const std::string& filePath, const std::string& reason) {
    if (!StorageManager::fileExists(filePath)) return true;
    std::vector<uint8_t> bytes;
    if (!StorageManager::readFileBytes(filePath, bytes)) return false;

    std::string ts = StorageManager::sanitizeFileName(StorageManager::currentIso8601Utc());
    std::string backupPath = storage_.backupDir(romId) + "/" + ts + "_" + StorageManager::sanitizeFileName(reason) + ".bak";
    return StorageManager::writeFileAtomic(backupPath, bytes.data(), bytes.size());
}

SaveSyncOutcome SaveSyncCoordinator::syncSaveFile(
    const std::string& deviceId,
    int64_t romId,
    const std::string& romTitle,
    const std::string& slot,
    const std::string& emulatorTag,
    const std::string& localFilePath,
    const std::string& uploadFileName,
    const std::string& localUpdatedAtOverride
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = localFilePath;

    if (deviceId.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Device not registered with RomM";
        return outcome;
    }

    const std::string targetSlot = slot.empty() ? kDefaultSaveSlot : slot;
    const bool isUnslotted = (targetSlot == kUnslottedSaveSlot);
    const std::string apiSlot = isUnslotted ? std::string() : targetSlot;

    std::vector<uint8_t> localBytes;
    bool hasLocal = StorageManager::readFileBytes(localFilePath, localBytes) && !localBytes.empty();
    std::string localMd5 = hasLocal ? Md5Hasher::hashHex(localBytes.data(), localBytes.size()) : "";
    auto existingReplica = storage_.findSaveReplica(romId, targetSlot);

    std::vector<ClientSaveState> clientSaves;
    std::string localUpdatedAtIso;
    if (hasLocal) {
        ClientSaveState st;
        st.romId = romId;
        st.fileName = existingReplica && !existingReplica->fileName.empty()
            ? existingReplica->fileName
            : uploadFileName;
        st.slot = apiSlot;
        st.emulator = emulatorTag;
        st.contentHash = localMd5;
        // Preserve the true modification timestamp so we never tell RomM a stale local file is "now".
        if (existingReplica && existingReplica->contentMd5 == localMd5 && !existingReplica->updatedAtIso.empty()) {
            st.updatedAtIso = existingReplica->updatedAtIso;
        } else if (!localUpdatedAtOverride.empty()) {
            st.updatedAtIso = localUpdatedAtOverride;
        } else {
            std::string mtime = StorageManager::fileMtimeIso8601Utc(localFilePath);
            // Never claim "now" when a file's mtime cannot be read — that would falsely
            // beat newer saves from other consoles on /api/sync/negotiate!
            st.updatedAtIso = mtime.empty() ? "1970-01-01T00:00:00Z" : mtime;
        }
        localUpdatedAtIso = st.updatedAtIso;
        st.fileSizeBytes = static_cast<int64_t>(localBytes.size());
        clientSaves.push_back(std::move(st));
    }

    auto neg = api_.negotiateSaveSync(deviceId, clientSaves);
    if (!neg.success) {
        if (neg.authExpired) {
            outcome.status = SaveSyncOutcomeStatus::AuthExpired;
            outcome.message = "Session expired";
            return outcome;
        }
        // Fallback for older RomM servers (< 4.9) without /api/sync/negotiate:
        // fetchSavesForRom returns saves sorted newest-first.
        auto savesRes = api_.fetchSavesForRom(romId);
        if (!savesRes.success) {
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = neg.errorMessage.empty() ? "Offline — using local save" : neg.errorMessage;
            return outcome;
        }
        const ServerSaveInfo* match = selectNewestMatchingSave(savesRes.value, apiSlot);

        if (!match && hasLocal) {
            return pushSaveFile(deviceId, romId, targetSlot, emulatorTag, localFilePath, uploadFileName);
        }
        if (match && !hasLocal) {
            return pullServerSave(
                deviceId, romId, targetSlot, emulatorTag, match->saveId, localFilePath,
                0, match->updatedAtIso, match->fileName
            );
        }
        if (match && hasLocal) {
            if (!match->contentHash.empty() && match->contentHash == localMd5) {
                if (match->saveId > 0) {
                    SaveReplicaRecord synced;
                    synced.romId = romId;
                    synced.slot = targetSlot;
                    synced.emulator = emulatorTag;
                    synced.localPath = localFilePath;
                    synced.fileName = match->fileName.empty() ? uploadFileName : match->fileName;
                    synced.contentMd5 = localMd5;
                    synced.fileSizeBytes = static_cast<int64_t>(localBytes.size());
                    synced.updatedAtIso = match->updatedAtIso.empty() ? localUpdatedAtIso : match->updatedAtIso;
                    synced.serverSaveId = match->saveId;
                    synced.serverContentHash = match->contentHash;
                    synced.pendingUpload = false;
                    storage_.upsertSaveReplica(synced);
                }
                outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
                outcome.message = "Save is up to date";
                return outcome;
            }
            // Local differs from server — ask user to pick
            outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
            outcome.message = "Local and server saves differ";
            outcome.conflict.romId = romId;
            outcome.conflict.romTitle = romTitle;
            outcome.conflict.slot = targetSlot;
            outcome.conflict.localMd5 = localMd5;
            outcome.conflict.localUpdatedAt = localUpdatedAtIso;
            outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
            outcome.conflict.serverSaveId = match->saveId;
            outcome.conflict.serverUpdatedAt = match->updatedAtIso;
            outcome.conflict.serverContentHash = match->contentHash;
            outcome.conflict.serverFileName = match->fileName;
            outcome.conflict.reason = "Hash mismatch";
            return outcome;
        }
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "No save data yet";
        return outcome;
    }

    // Select the single most relevant operation for (romId, apiSlot):
    // prefer exact slot match (newest if multiple), else newest unslotted op.
    const SyncOperation* exactOp = nullptr;
    const SyncOperation* unslottedOp = nullptr;
    for (const auto& op : neg.value.operations) {
        if (op.romId != romId) continue;
        if (!isUnslotted && op.slot == apiSlot) {
            if (!exactOp || isNewerOp(op, *exactOp)) exactOp = &op;
        } else if (op.slot.empty()) {
            if (!unslottedOp || isNewerOp(op, *unslottedOp)) unslottedOp = &op;
        }
    }
    // If both a slotted op and an unslotted op (e.g. Azahar streaming save) exist,
    // only allow the unslotted op to override exactOp for the default autosave slot
    // when exactOp is not an Upload/Conflict and the unslotted cloud save is strictly
    // newer than both exactOp and our local save (and differs in content hash).
    const SyncOperation* chosenOp = exactOp;
    if (!chosenOp && (isUnslotted || targetSlot == kDefaultSaveSlot)) {
        chosenOp = unslottedOp;
    } else if (chosenOp && unslottedOp && targetSlot == kDefaultSaveSlot &&
               (exactOp->action == SyncAction::Download || exactOp->action == SyncAction::Noop) &&
               isNewerOp(*unslottedOp, *exactOp)) {
        std::string uKey = isoTimestampKey(unslottedOp->serverUpdatedAt);
        std::string lKey = isoTimestampKey(localUpdatedAtIso);
        bool hashDiffers = (!hasLocal || unslottedOp->serverContentHash.empty() || unslottedOp->serverContentHash != localMd5);
        bool newerThanLocal = (!hasLocal || lKey.empty() || lKey.rfind("1970-01-01", 0) == 0 || (!uKey.empty() && uKey > lKey));
        if (hashDiffers && newerThanLocal) {
            chosenOp = unslottedOp;
        }
    }

    int completed = 0;
    int failed = 0;

    if (chosenOp) {
        const auto& op = *chosenOp;
        switch (op.action) {
            case SyncAction::Conflict: {
                api_.completeSyncSession(neg.value.sessionId, 0, 1);
                outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
                outcome.message = "Save conflict — choose local or cloud";
                outcome.conflict.romId = romId;
                outcome.conflict.romTitle = romTitle;
                outcome.conflict.slot = targetSlot;
                outcome.conflict.localMd5 = localMd5;
                outcome.conflict.localUpdatedAt = localUpdatedAtIso;
                outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
                outcome.conflict.serverSaveId = op.saveId;
                outcome.conflict.serverUpdatedAt = op.serverUpdatedAt;
                outcome.conflict.serverContentHash = op.serverContentHash;
                outcome.conflict.serverFileName = op.fileName;
                outcome.conflict.reason = op.reason;
                return outcome;
            }
            case SyncAction::Download: {
                if (op.saveId > 0) {
                    // Guard against silently overwriting un-synced local edits when DSi RTC or
                    // FAT32 mtime trails the server timestamp!
                    bool localModifiedOrUntracked =
                        hasLocal &&
                        (op.serverContentHash.empty() || op.serverContentHash != localMd5) &&
                        (!existingReplica ||
                         existingReplica->serverSaveId <= 0 ||
                         existingReplica->pendingUpload ||
                         existingReplica->contentMd5 != localMd5);
                    if (localModifiedOrUntracked) {
                        api_.completeSyncSession(neg.value.sessionId, 0, 1);
                        outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
                        outcome.message = "Local save modified — choose local or cloud";
                        outcome.conflict.romId = romId;
                        outcome.conflict.romTitle = romTitle;
                        outcome.conflict.slot = targetSlot;
                        outcome.conflict.localMd5 = localMd5;
                        outcome.conflict.localUpdatedAt = localUpdatedAtIso;
                        outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
                        outcome.conflict.serverSaveId = op.saveId;
                        outcome.conflict.serverUpdatedAt = op.serverUpdatedAt;
                        outcome.conflict.serverContentHash = op.serverContentHash;
                        outcome.conflict.serverFileName = op.fileName;
                        outcome.conflict.reason = "Unsynced local edits differ from cloud save";
                        return outcome;
                    }
                    auto pulled = pullServerSave(
                        deviceId, romId, targetSlot, emulatorTag, op.saveId, localFilePath,
                        neg.value.sessionId, op.serverUpdatedAt, op.fileName
                    );
                    if (pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer) ++completed;
                    else ++failed;
                    api_.completeSyncSession(neg.value.sessionId, completed, failed);
                    return pulled;
                }
                break;
            }
            case SyncAction::Upload: {
                if (hasLocal) {
                    // Safety guard: never allow an untracked local save (or failed offline replica
                    // with serverSaveId <= 0) or a diverged cloud overwrite to clobber cloud progress!
                    int64_t existingCloudId = 0;
                    std::string existingCloudUpdated;
                    std::string existingCloudHash;
                    std::string existingCloudName;

                    if (!existingReplica || existingReplica->serverSaveId <= 0) {
                        if (op.saveId > 0) {
                            existingCloudId = op.saveId;
                            existingCloudUpdated = op.serverUpdatedAt;
                            existingCloudHash = op.serverContentHash;
                            existingCloudName = op.fileName;
                        } else {
                            auto savesRes = api_.fetchSavesForRom(romId);
                            if (savesRes.success && !savesRes.value.empty()) {
                                const ServerSaveInfo* newest = selectNewestMatchingSave(savesRes.value, apiSlot);
                                if (newest && newest->saveId > 0) {
                                    existingCloudId = newest->saveId;
                                    existingCloudUpdated = newest->updatedAtIso;
                                    existingCloudHash = newest->contentHash;
                                    existingCloudName = newest->fileName;
                                }
                            }
                        }
                        if (existingCloudId > 0) {
                            if (!existingCloudHash.empty() && existingCloudHash == localMd5) {
                                SaveReplicaRecord synced;
                                synced.romId = romId;
                                synced.slot = targetSlot;
                                synced.emulator = emulatorTag;
                                synced.localPath = localFilePath;
                                synced.fileName = existingCloudName.empty() ? uploadFileName : existingCloudName;
                                synced.contentMd5 = localMd5;
                                synced.fileSizeBytes = static_cast<int64_t>(localBytes.size());
                                synced.updatedAtIso = existingCloudUpdated.empty() ? localUpdatedAtIso : existingCloudUpdated;
                                synced.serverSaveId = existingCloudId;
                                synced.serverContentHash = existingCloudHash;
                                synced.pendingUpload = false;
                                storage_.upsertSaveReplica(synced);
                                ++completed;
                                api_.completeSyncSession(neg.value.sessionId, completed, failed);
                                outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
                                outcome.message = "Save is already in sync";
                                return outcome;
                            }
                            api_.completeSyncSession(neg.value.sessionId, 0, 1);
                            outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
                            outcome.message = "Local save differs from cloud — choose which to keep";
                            outcome.conflict.romId = romId;
                            outcome.conflict.romTitle = romTitle;
                            outcome.conflict.slot = targetSlot;
                            outcome.conflict.localMd5 = localMd5;
                            outcome.conflict.localUpdatedAt = localUpdatedAtIso;
                            outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
                            outcome.conflict.serverSaveId = existingCloudId;
                            outcome.conflict.serverUpdatedAt = existingCloudUpdated;
                            outcome.conflict.serverContentHash = existingCloudHash;
                            outcome.conflict.serverFileName = existingCloudName;
                            outcome.conflict.reason = "Untracked local save differs from existing cloud save";
                            return outcome;
                        }
                    } else if (op.saveId > 0 &&
                               (op.serverContentHash.empty() || op.serverContentHash != localMd5) &&
                               ((op.saveId != existingReplica->serverSaveId) ||
                                (!op.serverContentHash.empty() &&
                                 !existingReplica->serverContentHash.empty() &&
                                 op.serverContentHash != existingReplica->serverContentHash))) {
                        api_.completeSyncSession(neg.value.sessionId, 0, 1);
                        outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
                        outcome.message = "Cloud save updated on another device — choose which to keep";
                        outcome.conflict.romId = romId;
                        outcome.conflict.romTitle = romTitle;
                        outcome.conflict.slot = targetSlot;
                        outcome.conflict.localMd5 = localMd5;
                        outcome.conflict.localUpdatedAt = localUpdatedAtIso;
                        outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
                        outcome.conflict.serverSaveId = op.saveId;
                        outcome.conflict.serverUpdatedAt = op.serverUpdatedAt;
                        outcome.conflict.serverContentHash = op.serverContentHash;
                        outcome.conflict.serverFileName = op.fileName;
                        outcome.conflict.reason = "Server save changed since last sync on this device";
                        return outcome;
                    }

                    auto pushed = pushSaveFile(
                        deviceId, romId, targetSlot, emulatorTag, localFilePath, uploadFileName, neg.value.sessionId
                    );
                    if (pushed.status == SaveSyncOutcomeStatus::UploadedToServer) ++completed;
                    else ++failed;
                    api_.completeSyncSession(neg.value.sessionId, completed, failed);
                    return pushed;
                } else if (op.saveId > 0) {
                    auto pulled = pullServerSave(
                        deviceId, romId, targetSlot, emulatorTag, op.saveId, localFilePath,
                        neg.value.sessionId, op.serverUpdatedAt, op.fileName
                    );
                    if (pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer) ++completed;
                    else ++failed;
                    api_.completeSyncSession(neg.value.sessionId, completed, failed);
                    return pulled;
                }
                break;
            }
            case SyncAction::Noop:
                if (hasLocal && op.saveId > 0) {
                    SaveReplicaRecord synced;
                    synced.romId = romId;
                    synced.slot = targetSlot;
                    synced.emulator = emulatorTag;
                    synced.localPath = localFilePath;
                    synced.fileName = op.fileName.empty() ? uploadFileName : op.fileName;
                    synced.contentMd5 = localMd5;
                    synced.fileSizeBytes = static_cast<int64_t>(localBytes.size());
                    synced.updatedAtIso = op.serverUpdatedAt.empty() ? localUpdatedAtIso : op.serverUpdatedAt;
                    synced.serverSaveId = op.saveId;
                    synced.serverContentHash = op.serverContentHash.empty() ? localMd5 : op.serverContentHash;
                    synced.pendingUpload = false;
                    storage_.upsertSaveReplica(synced);
                }
                ++completed;
                api_.completeSyncSession(neg.value.sessionId, completed, failed);
                outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
                outcome.message = "Save is already in sync";
                return outcome;
        }
    }

    api_.completeSyncSession(neg.value.sessionId, completed, failed);

    // If we have no local save and negotiate returned no tracked-slot op (e.g. only unslotted
    // web/streaming/Azahar saves exist on the server), grab the newest available cloud save.
    if (!hasLocal) {
        auto savesRes = api_.fetchSavesForRom(romId);
        if (savesRes.success && !savesRes.value.empty()) {
            const ServerSaveInfo* newest = selectNewestMatchingSave(savesRes.value, apiSlot);
            if (newest && newest->saveId > 0) {
                return pullServerSave(
                    deviceId, romId, targetSlot, emulatorTag, newest->saveId, localFilePath,
                    0, newest->updatedAtIso, newest->fileName
                );
            }
        }
    }

    outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
    outcome.message = hasLocal ? "Local save up to date" : "No save on server";
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::pushSaveFile(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& emulatorTag,
    const std::string& localFilePath,
    const std::string& uploadFileName,
    int64_t sessionId,
    bool skipIfUnchanged
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = localFilePath;

    const std::string targetSlot = slot.empty() ? kDefaultSaveSlot : slot;
    const bool isUnslotted = (targetSlot == kUnslottedSaveSlot);
    const std::string apiSlot = isUnslotted ? std::string() : targetSlot;

    std::vector<uint8_t> bytes;
    if (!StorageManager::readFileBytes(localFilePath, bytes) || bytes.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "No local save file to upload";
        return outcome;
    }

    std::string md5 = Md5Hasher::hashHex(bytes.data(), bytes.size());
    auto prevReplica = storage_.findSaveReplica(romId, targetSlot);
    if (skipIfUnchanged) {
        if (prevReplica && !prevReplica->pendingUpload && prevReplica->contentMd5 == md5 && prevReplica->serverSaveId > 0) {
            outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
            outcome.message = "Save unchanged";
            return outcome;
        }
    }

    const bool autocleanup = (!isUnslotted && targetSlot == kDefaultSaveSlot);
    auto up = api_.uploadSave(
        romId, apiSlot, emulatorTag, deviceId, uploadFileName, bytes,
        sessionId, true, md5, autocleanup, 5
    );
    if (!up.success) {
        // Preserve known serverSaveId/serverContentHash from the prior synced replica so
        // conflict detection stays active if another device updates the cloud save while offline!
        SaveReplicaRecord pending;
        pending.romId = romId;
        pending.slot = targetSlot;
        pending.emulator = emulatorTag;
        pending.localPath = localFilePath;
        pending.fileName = (prevReplica && !prevReplica->fileName.empty()) ? prevReplica->fileName : uploadFileName;
        pending.contentMd5 = md5;
        pending.fileSizeBytes = static_cast<int64_t>(bytes.size());
        pending.updatedAtIso = StorageManager::currentIso8601Utc();
        if (prevReplica) {
            pending.serverSaveId = prevReplica->serverSaveId;
            pending.serverContentHash = prevReplica->serverContentHash;
        }
        pending.pendingUpload = true;
        storage_.upsertSaveReplica(pending);

        outcome.status = up.authExpired ? SaveSyncOutcomeStatus::AuthExpired : SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = up.errorMessage.empty() ? "Upload failed (queued)" : ("Upload: " + up.errorMessage);
        return outcome;
    }

    SaveReplicaRecord synced;
    synced.romId = romId;
    synced.slot = targetSlot;
    synced.emulator = emulatorTag;
    synced.localPath = localFilePath;
    synced.fileName = up.value.fileName.empty() ? uploadFileName : up.value.fileName;
    synced.contentMd5 = md5;
    synced.fileSizeBytes = static_cast<int64_t>(bytes.size());
    synced.updatedAtIso = up.value.updatedAtIso.empty() ? StorageManager::currentIso8601Utc() : up.value.updatedAtIso;
    synced.serverSaveId = up.value.saveId;
    synced.serverContentHash = up.value.contentHash.empty() ? md5 : up.value.contentHash;
    synced.pendingUpload = false;
    storage_.upsertSaveReplica(synced);

    outcome.status = SaveSyncOutcomeStatus::UploadedToServer;
    outcome.message = "Save uploaded to RomM";
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::pullServerSave(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& emulatorTag,
    int64_t serverSaveId,
    const std::string& localFilePath,
    int64_t sessionId,
    const std::string& serverUpdatedAtIso,
    const std::string& serverFileName
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = localFilePath;

    const std::string targetSlot = slot.empty() ? kDefaultSaveSlot : slot;

    auto dl = api_.downloadSaveContent(serverSaveId, deviceId, sessionId);
    if (!dl.success) {
        outcome.status = dl.authExpired ? SaveSyncOutcomeStatus::AuthExpired : SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Failed to download cloud save: " + dl.errorMessage;
        return outcome;
    }
    if (dl.value.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Cloud save response was empty";
        return outcome;
    }

    backupExistingFile(romId, localFilePath, "before_pull");

    if (!StorageManager::writeFileAtomic(localFilePath, dl.value.data(), dl.value.size())) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Failed to write save to SD card";
        return outcome;
    }

    std::string md5 = Md5Hasher::hashHex(dl.value.data(), dl.value.size());
    SaveReplicaRecord synced;
    synced.romId = romId;
    synced.slot = targetSlot;
    synced.emulator = emulatorTag;
    synced.localPath = localFilePath;
    synced.fileName = serverFileName.empty() ? ("save_" + std::to_string(serverSaveId)) : serverFileName;
    synced.contentMd5 = md5;
    synced.fileSizeBytes = static_cast<int64_t>(dl.value.size());
    synced.updatedAtIso = serverUpdatedAtIso.empty() ? StorageManager::currentIso8601Utc() : serverUpdatedAtIso;
    synced.serverSaveId = serverSaveId;
    synced.serverContentHash = md5;
    synced.pendingUpload = false;
    storage_.upsertSaveReplica(synced);

    api_.confirmSaveDownloaded(serverSaveId, deviceId);

    outcome.status = SaveSyncOutcomeStatus::DownloadedFromServer;
    outcome.message = "Cloud save downloaded";
    outcome.downloadedBytes = std::move(dl.value);
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::resolveConflict(
    const std::string& deviceId,
    const SaveConflictInfo& conflict,
    const std::string& emulatorTag,
    const std::string& localFilePath,
    const std::string& uploadFileName,
    ConflictChoice choice
) {
    if (choice == ConflictChoice::KeepLocal) {
        return pushSaveFile(deviceId, conflict.romId, conflict.slot, emulatorTag, localFilePath, uploadFileName);
    }
    return pullServerSave(
        deviceId, conflict.romId, conflict.slot, emulatorTag, conflict.serverSaveId, localFilePath,
        0, conflict.serverUpdatedAt,
        conflict.serverFileName.empty() ? uploadFileName : conflict.serverFileName
    );
}


SaveSyncOutcome SaveSyncCoordinator::processPendingReturnSync(const std::string& deviceId) {
    SaveSyncOutcome outcome;
    auto pending = storage_.loadPendingReturnSync();
    if (!pending || !pending->active) {
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "";
        return outcome;
    }

    outcome.localSavePath = pending->savePath;
    if (deviceId.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Pending save sync waiting for sign-in";
        return outcome;
    }

    auto reportSession = [&]() {
        if (!pending->launchedAtIso.empty()) {
            api_.reportPlaySession(
                deviceId,
                pending->romId,
                pending->slot,
                pending->launchedAtIso,
                StorageManager::currentIso8601Utc(),
                60000
            );
        }
    };

    if (pending->savePath.empty()) {
        reportSession();
        storage_.clearPendingReturnSync();
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "";
        return outcome;
    }

    std::vector<uint8_t> bytes;
    bool exists = StorageManager::readFileBytes(pending->savePath, bytes) && !bytes.empty();
    if (!exists) {
        reportSession();
        storage_.clearPendingReturnSync();
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "";
        return outcome;
    }

    std::string nowMd5 = Md5Hasher::hashHex(bytes.data(), bytes.size());
    if (!pending->preLaunchMd5.empty() && nowMd5 == pending->preLaunchMd5) {
        reportSession();
        storage_.clearPendingReturnSync();
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "";
        return outcome;
    }

    // Negotiate via syncSaveFile so offline edits never blindly overwrite newer cloud saves
    // from another device (surfacing ConflictNeedsChoice instead).
    std::string rawName = pending->uploadFileName.empty() ? pending->savePath : pending->uploadFileName;
    std::string uploadName = EmulatorRegistry::cloudSaveFileName(rawName);
    auto res = syncSaveFile(
        deviceId,
        pending->romId,
        pending->romTitle,
        pending->slot,
        pending->emulatorTag,
        pending->savePath,
        uploadName,
        StorageManager::currentIso8601Utc()
    );

    if (res.status == SaveSyncOutcomeStatus::UploadedToServer ||
        res.status == SaveSyncOutcomeStatus::SyncedUpToDate) {
        reportSession();
        storage_.clearPendingReturnSync();
        if (res.status == SaveSyncOutcomeStatus::UploadedToServer) {
            res.message = "Synced " + pending->romTitle + " save to RomM!";
        }
    }
    return res;
}

} // namespace rommdsi
