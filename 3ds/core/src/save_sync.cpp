#include "romm3ds/save_sync.hpp"
#include "romm3ds/crypto_utils.hpp"

namespace romm3ds {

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

// Pick the newest save from a list already sorted newest-first by fetchSavesForRom,
// preferring an exact slot match and falling back to the newest overall save.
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
    if (unslottedMatch) return unslottedMatch;
    return savesNewestFirst.empty() ? nullptr : &savesNewestFirst.front();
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
    const std::string& localUpdatedAtOverride,
    const PostDownloadApplyFn& postDownloadApply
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
        // For pendingUpload replicas captured while offline (possibly with skewed 3DS RTC), recompute from
        // the clock-corrected override/file mtime once online instead of reusing the offline timestamp.
        if (existingReplica && !existingReplica->pendingUpload &&
            existingReplica->contentMd5 == localMd5 && !existingReplica->updatedAtIso.empty()) {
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
                0, match->updatedAtIso, match->fileName, postDownloadApply
            );
        }
        if (match && hasLocal) {
            if (!match->contentHash.empty() && match->contentHash == localMd5) {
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
    if (!chosenOp) {
        chosenOp = unslottedOp;
    } else if (unslottedOp && targetSlot == kDefaultSaveSlot &&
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
                outcome.conflict.reason = op.reason;
                return outcome;
            }
            case SyncAction::Download: {
                if (op.saveId > 0) {
                    // Safety guard: never silently overwrite an untracked, pendingUpload, or locally
                    // modified save when RomM says Download (e.g. offline play with skewed RTC or
                    // pre-existing local save whose mtime was unknown/older).
                    if (hasLocal) {
                        if (!op.serverContentHash.empty() && op.serverContentHash == localMd5) {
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
                            synced.serverContentHash = op.serverContentHash;
                            synced.pendingUpload = false;
                            storage_.upsertSaveReplica(synced);
                            ++completed;
                            api_.completeSyncSession(neg.value.sessionId, completed, failed);
                            outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
                            outcome.message = "Save is already in sync";
                            return outcome;
                        }
                        const bool hasUnsyncedLocal =
                            !existingReplica ||
                            existingReplica->serverSaveId == 0 ||
                            existingReplica->pendingUpload ||
                            existingReplica->contentMd5 != localMd5;
                        if (hasUnsyncedLocal) {
                            api_.completeSyncSession(neg.value.sessionId, 0, 1);
                            outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
                            outcome.message = "Local save has unsynced changes — choose local or cloud";
                            outcome.conflict.romId = romId;
                            outcome.conflict.romTitle = romTitle;
                            outcome.conflict.slot = targetSlot;
                            outcome.conflict.localMd5 = localMd5;
                            outcome.conflict.localUpdatedAt = localUpdatedAtIso;
                            outcome.conflict.localSizeBytes = static_cast<int64_t>(localBytes.size());
                            outcome.conflict.serverSaveId = op.saveId;
                            outcome.conflict.serverUpdatedAt = op.serverUpdatedAt;
                            outcome.conflict.serverContentHash = op.serverContentHash;
                            outcome.conflict.reason = (!existingReplica || existingReplica->serverSaveId == 0)
                                ? "Untracked local save differs from cloud save"
                                : "Local save was modified offline and differs from cloud save";
                            return outcome;
                        }
                    }

                    auto pulled = pullServerSave(
                        deviceId, romId, targetSlot, emulatorTag, op.saveId, localFilePath,
                        neg.value.sessionId, op.serverUpdatedAt, op.fileName, postDownloadApply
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
                    // Safety guard: never allow an untracked local save (never synced before on this
                    // device — including after a failed first upload where serverSaveId == 0) or a
                    // diverged offline edit to silently overwrite an existing cloud save!
                    int64_t existingCloudId = 0;
                    std::string existingCloudUpdated;
                    std::string existingCloudHash;
                    std::string existingCloudName;

                    if (!existingReplica || existingReplica->serverSaveId == 0) {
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
                            outcome.conflict.reason = "Untracked local save differs from existing cloud save";
                            return outcome;
                        }
                    } else if (op.saveId > 0 &&
                               !op.serverContentHash.empty() &&
                               op.serverContentHash != localMd5 &&
                               op.serverContentHash != existingReplica->serverContentHash) {
                        // Also catches in-place overwrite=true updates on the server that preserve saveId!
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
                        neg.value.sessionId, op.serverUpdatedAt, op.fileName, postDownloadApply
                    );
                    if (pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer) ++completed;
                    else ++failed;
                    api_.completeSyncSession(neg.value.sessionId, completed, failed);
                    return pulled;
                }
                break;
            }
            case SyncAction::Noop:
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
                    0, newest->updatedAtIso, newest->fileName, postDownloadApply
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
        outcome.message = "Upload failed (queued locally): " + up.errorMessage;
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
    const std::string& serverFileName,
    const PostDownloadApplyFn& postDownloadApply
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

    if (!backupExistingFile(romId, localFilePath, "before_pull")) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Failed to back up existing local save (SD card full?)";
        return outcome;
    }

    std::string serverMd5 = Md5Hasher::hashHex(dl.value.data(), dl.value.size());
    std::string canonicalLocalMd5 = serverMd5;
    if (postDownloadApply) {
        // Stage to a temporary path so a failed postDownloadApply never clobbers an existing localFilePath!
        std::string stagePath = localFilePath + ".download";
        if (!StorageManager::writeFileAtomic(stagePath, dl.value.data(), dl.value.size())) {
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = "Failed to write save to SD card";
            return outcome;
        }
        std::string applyErr;
        std::string postMd5;
        if (!postDownloadApply(stagePath, postMd5, applyErr)) {
            StorageManager::removeFile(stagePath);
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = applyErr.empty() ? "Failed to apply downloaded save" : applyErr;
            return outcome;
        }
        if (!postMd5.empty()) {
            canonicalLocalMd5 = postMd5;
        }
        // Finalize staged file into localFilePath using FAT32-safe .old swap / writeFileAtomic fallback
        if (StorageManager::fileExists(stagePath)) {
            bool finalized = false;
            std::string oldPath = localFilePath + ".old";
            bool hadOld = StorageManager::fileExists(localFilePath);
            if (hadOld) {
                StorageManager::removeFile(oldPath);
                if (std::rename(localFilePath.c_str(), oldPath.c_str()) == 0) {
                    if (std::rename(stagePath.c_str(), localFilePath.c_str()) == 0) {
                        StorageManager::removeFile(oldPath);
                        finalized = true;
                    } else {
                        std::rename(oldPath.c_str(), localFilePath.c_str());
                    }
                }
            } else if (std::rename(stagePath.c_str(), localFilePath.c_str()) == 0) {
                finalized = true;
            }
            if (!finalized) {
                finalized = StorageManager::writeFileAtomic(localFilePath, dl.value.data(), dl.value.size());
                StorageManager::removeFile(stagePath);
            }
            if (!finalized) {
                outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
                outcome.message = "Failed to finalize downloaded save on SD card";
                return outcome;
            }
        }
    } else {
        if (!StorageManager::writeFileAtomic(localFilePath, dl.value.data(), dl.value.size())) {
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = "Failed to write save to SD card";
            return outcome;
        }
    }

    SaveReplicaRecord synced;
    synced.romId = romId;
    synced.slot = targetSlot;
    synced.emulator = emulatorTag;
    synced.localPath = localFilePath;
    synced.fileName = serverFileName.empty() ? ("save_" + std::to_string(serverSaveId)) : serverFileName;
    synced.contentMd5 = canonicalLocalMd5;
    synced.fileSizeBytes = static_cast<int64_t>(dl.value.size());
    synced.updatedAtIso = serverUpdatedAtIso.empty() ? StorageManager::currentIso8601Utc() : serverUpdatedAtIso;
    synced.serverSaveId = serverSaveId;
    synced.serverContentHash = serverMd5;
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
    ConflictChoice choice,
    const PostDownloadApplyFn& postDownloadApply
) {
    if (choice == ConflictChoice::KeepLocal) {
        return pushSaveFile(deviceId, conflict.romId, conflict.slot, emulatorTag, localFilePath, uploadFileName);
    }
    return pullServerSave(
        deviceId, conflict.romId, conflict.slot, emulatorTag, conflict.serverSaveId, localFilePath,
        0, conflict.serverUpdatedAt, "", postDownloadApply
    );
}

} // namespace romm3ds
