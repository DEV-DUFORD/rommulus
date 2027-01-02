#include "rommpsp/save_sync.hpp"

#include "rommpsp/archive_extract.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/emulator_registry.hpp"
#include "rommpsp/psp_formats.hpp"

#include <algorithm>
#include <cstdio>
extern "C" {
#include <ps1card.h>
}

namespace rommpsp {

namespace {

bool exportPopsVmp(const std::vector<uint8_t>& raw, const std::string& tmpDir, std::vector<uint8_t>& vmp) {
    vmp.clear();
    if (!isRawPsxCard(raw) || !StorageManager::mkdirRecursive(tmpDir)) return false;
    // PS1VMC exports to a file. Never let it write directly over the player's card.
    const std::string tmp = tmpDir + "/pops-export.vmp";
    openMemoryCardStream(raw.data(), 0);
    bool ok = saveMemoryCard(tmp.c_str(), PS1CARD_VMP, 0) &&
              StorageManager::readFileBytes(tmp, vmp) && hasPopsVmpLayout(vmp) &&
              std::equal(raw.begin(), raw.end(), vmp.begin() + PS1CARD_HEADER_SIZE);
    if (!StorageManager::removeFile(tmp) || !ok) {
        vmp.clear();
        return false;
    }
    return true;
}

std::string isoTimestampKey(const std::string& iso) {
    return iso.size() >= 19 ? iso.substr(0, 19) : iso;
}

bool isNewerOp(const SyncOperation& candidate, const SyncOperation& current) {
    std::string ck = isoTimestampKey(candidate.serverUpdatedAt);
    std::string curk = isoTimestampKey(current.serverUpdatedAt);
    if (ck != curk) return ck > curk;
    return candidate.saveId > current.saveId;
}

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

// Memory Stick drivers can reject directory moves between different parents.
// Keep both backups and installs file-based, with bounded memory and readback.
bool copySaveFile(const std::string& source, const std::string& dest) {
    FILE* in = std::fopen(source.c_str(), "rb");
    if (!in) return false;
    FILE* out = std::fopen(dest.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        return false;
    }
    Md5Hasher digest;
    uint8_t buffer[8192];
    bool ok = true;
    while (size_t n = std::fread(buffer, 1, sizeof(buffer), in)) {
        if (std::fwrite(buffer, 1, n, out) != n) {
            ok = false;
            break;
        }
        digest.update(buffer, n);
    }
    if (std::ferror(in) || std::fflush(out) != 0) ok = false;
    std::fclose(in);
    if (std::fclose(out) != 0) ok = false;
    return ok && Md5Hasher::hashFileHex(dest) == digest.finalizeHex();
}

struct StagedPspSave {
    std::string dir;
    std::string zip;
    std::vector<std::string> files;

    explicit StagedPspSave(const StorageManager& storage)
        : dir(storage.tmpDir() + "/psp-restore"), zip(dir + "/cloud.zip") {}

    ~StagedPspSave() { StorageManager::removeDirectoryRecursive(dir); }

    bool fetch(RommApiClient& api, const ServerSaveInfo& save, const std::string& deviceId,
               int64_t sessionId, const std::string& discId, SaveSyncOutcome& outcome) {
        if (!StorageManager::removeDirectoryRecursive(dir) || !StorageManager::mkdirRecursive(dir)) {
            outcome.message = "Cannot prepare PSP save staging directory";
            return false;
        }
        // Large RetroArch exports often contain only emulator assets. A
        // range-capable server can answer that with just the ZIP directory.
        int64_t offset = save.fileSizeBytes > 131072 ? save.fileSizeBytes - 65557 : 0;
        for (;;) {
            auto dl = api.downloadSaveToFile(save.saveId, deviceId, sessionId, zip, offset);
            if (offset && dl.statusCode == 416) {
                offset = 0;
                continue;
            }
            if (!dl.ok()) {
                if (dl.statusCode == 401) outcome.status = SaveSyncOutcomeStatus::AuthExpired;
                outcome.message = dl.errorMessage.empty() ? "Failed downloading PSP save" : dl.errorMessage;
                return false;
            }
            if (dl.statusCode != 206) offset = 0;
            auto result = extractPspSaveZip(zip, offset, dir, discId, files, outcome.message);
            if (result == PspSaveZipResult::NeedFullArchive) {
                offset = 0;
                continue;
            }
            if (result == PspSaveZipResult::NoMatch) outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            return result == PspSaveZipResult::Extracted;
        }
    }

    SaveSyncOutcome install(StorageManager& storage, int64_t romId, const std::string& slot,
                            const std::string& emulator, const ServerSaveInfo& save,
                            const std::string& root, const std::string& discId) const {
        SaveSyncOutcome outcome;
        outcome.localSavePath = root;
        SaveReplicaRecord rec;
        rec.romId = romId;
        rec.slot = slot.empty() ? kDefaultSaveSlot : slot;
        rec.emulator = emulator;
        rec.localPath = root;
        rec.fileName = save.fileName;
        rec.updatedAtIso = save.updatedAtIso.empty() ? StorageManager::currentIso8601Utc() : save.updatedAtIso;
        rec.serverSaveId = save.saveId;
        rec.serverContentHash = save.contentHash.empty() ? Md5Hasher::hashFileHex(zip) : save.contentHash;

        const auto folders = findPspSavedataFolders(dir, discId);
        for (const auto& folder : folders) {
            const std::string path = dir + "/" + folder + "/PARAM.SFO";
            std::vector<uint8_t> sfo;
            if (StorageManager::fileSize(path) > 256 * 1024 || !StorageManager::readFileBytes(path, sfo) ||
                !parseParamSfo(sfo.data(), sfo.size()).valid) {
                outcome.message = "Missing or invalid PSP save PARAM.SFO";
                return outcome;
            }
        }
        if (folders.empty() || files.empty()) {
            outcome.message = "No staged PSP save files";
            return outcome;
        }
        const auto backup = storage.backupDir(romId) + "/" +
            StorageManager::sanitizeFileName(StorageManager::currentIso8601Utc()) + "_before_pull";
        std::vector<bool> replaced;
        for (const auto& rel : files) {
            const auto folder = rel.substr(0, rel.find('/'));
            const auto dest = root + "/" + rel;
            if (!StorageManager::mkdirRecursive(root + "/" + folder)) {
                outcome.message = "Cannot create SAVEDATA/" + folder;
                return outcome;
            }
            replaced.push_back(StorageManager::fileExists(dest));
            if (replaced.back() && (!StorageManager::mkdirRecursive(backup + "/" + folder) ||
                                    StorageManager::fileExists(backup + "/" + rel) ||
                                    !copySaveFile(dest, backup + "/" + rel))) {
                outcome.message = "Cannot back up " + rel;
                return outcome;
            }
        }
        for (size_t i = 0; i < files.size(); ++i) {
            if (copySaveFile(dir + "/" + files[i], root + "/" + files[i])) continue;
            outcome.message = "Cannot write or verify " + files[i];
            for (size_t n = 0; n <= i; ++n) {
                const auto dest = root + "/" + files[n];
                bool restored = replaced[n] ? copySaveFile(backup + "/" + files[n], dest)
                                            : StorageManager::removeFile(dest);
                if (!restored) outcome.message = "PSP save rollback failed. Check backups.";
            }
            return outcome;
        }
        std::string mtime;
        if (!computePspSavedataDigest(root, discId, rec.contentMd5, rec.fileSizeBytes, mtime) ||
            !storage.upsertSaveReplica(rec)) {
            outcome.message = "Failed verifying or recording PSP save";
            return outcome;
        }
        outcome.status = SaveSyncOutcomeStatus::DownloadedFromServer;
        outcome.message = "Restored PSP cloud save";
        return outcome;
    }
};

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
    bool hasLocal = false;
    if (emulatorTag == "mupen64plus") {
        hasLocal = n64PackDaedalusToSrm(localFilePath, localBytes) && !localBytes.empty();
    } else {
        hasLocal = StorageManager::readFileBytes(localFilePath, localBytes) && !localBytes.empty();
    }
    const bool pops = isPopsVmpPath(localFilePath);
    auto existingReplica = storage_.findSaveReplica(romId, targetSlot);
    // Legacy clients stored the whole VMP on RomM. Advertise that representation
    // only while its contents still match, then switch to raw on the next edit.
    const bool legacyVmp = pops && hasLocal && existingReplica && !existingReplica->pendingUpload &&
        (existingReplica->fileSizeBytes == static_cast<int64_t>(localBytes.size()) ||
         existingReplica->serverContentHash != existingReplica->contentMd5) &&
        existingReplica->serverContentHash == Md5Hasher::hashHex(localBytes.data(), localBytes.size());
    const auto storedSize = static_cast<int64_t>(localBytes.size());
    if (hasLocal && pops && !unpackPopsVmp(localBytes)) {
        outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
        outcome.message = "Local PS1 save is not a PSP VMP. Sync stopped.";
        return outcome;
    }
    // POPS creates an empty card at first boot. It must not win over actual cloud progress.
    if (pops && isBlankPsxCard(localBytes)) hasLocal = false;
    std::string localMd5 = hasLocal ? Md5Hasher::hashHex(localBytes.data(), localBytes.size()) : "";
    const std::string& syncHash = legacyVmp ? existingReplica->serverContentHash : localMd5;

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
        st.contentHash = syncHash;
        if (existingReplica && (legacyVmp || existingReplica->contentMd5 == localMd5) && !existingReplica->updatedAtIso.empty()) {
            st.updatedAtIso = existingReplica->updatedAtIso;
        } else if (!localUpdatedAtOverride.empty()) {
            st.updatedAtIso = localUpdatedAtOverride;
        } else {
            std::string mtime = StorageManager::fileMtimeIso8601Utc(localFilePath);
            st.updatedAtIso = mtime.empty() ? "1970-01-01T00:00:00Z" : mtime;
        }
        localUpdatedAtIso = st.updatedAtIso;
        st.fileSizeBytes = legacyVmp ? storedSize : static_cast<int64_t>(localBytes.size());
        clientSaves.push_back(std::move(st));
    }

    auto neg = api_.negotiateSaveSync(deviceId, clientSaves);
    if (!neg.success) {
        if (neg.authExpired) {
            outcome.status = SaveSyncOutcomeStatus::AuthExpired;
            outcome.message = "Session expired";
            return outcome;
        }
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
            if (!match->contentHash.empty() && match->contentHash == syncHash) {
                outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
                outcome.message = "Save is up to date";
                return outcome;
            }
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
    const SyncOperation* chosenOp = exactOp;
    if (!chosenOp && (isUnslotted || targetSlot == kDefaultSaveSlot)) chosenOp = unslottedOp;

    int completed = 0;
    int failed = 0;
    if (chosenOp) {
        const auto& op = *chosenOp;
        if (op.action == SyncAction::Conflict) {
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
        if (op.action == SyncAction::Download && op.saveId > 0) {
            bool localModifiedOrUntracked =
                hasLocal && !legacyVmp &&
                (op.serverContentHash.empty() || op.serverContentHash != localMd5) &&
                (!existingReplica || existingReplica->serverSaveId <= 0 ||
                 existingReplica->pendingUpload || existingReplica->contentMd5 != localMd5);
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
            else if (pulled.status != SaveSyncOutcomeStatus::NeedsPopsSetup) ++failed;
            api_.completeSyncSession(neg.value.sessionId, completed, failed);
            return pulled;
        }
        if (op.action == SyncAction::Upload && hasLocal) {
            auto pushed = pushSaveFile(
                deviceId, romId, targetSlot, emulatorTag, localFilePath, uploadFileName, neg.value.sessionId
            );
            if (pushed.status == SaveSyncOutcomeStatus::UploadedToServer) ++completed;
            else ++failed;
            api_.completeSyncSession(neg.value.sessionId, completed, failed);
            return pushed;
        }
        if (op.action == SyncAction::Noop && op.saveId > 0 && hasLocal) {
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
            synced.serverContentHash = op.serverContentHash.empty() ? syncHash : op.serverContentHash;
            synced.pendingUpload = false;
            storage_.upsertSaveReplica(synced);
            ++completed;
        }
    } else if (!hasLocal) {
        auto savesRes = api_.fetchSavesForRom(romId);
        if (savesRes.success && !savesRes.value.empty()) {
            const ServerSaveInfo* match = selectNewestMatchingSave(savesRes.value, apiSlot);
            if (match && match->saveId > 0) {
                auto pulled = pullServerSave(
                    deviceId, romId, targetSlot, emulatorTag, match->saveId, localFilePath,
                    neg.value.sessionId, match->updatedAtIso, match->fileName
                );
                if (pulled.status == SaveSyncOutcomeStatus::DownloadedFromServer) ++completed;
                else if (pulled.status != SaveSyncOutcomeStatus::NeedsPopsSetup) ++failed;
                api_.completeSyncSession(neg.value.sessionId, completed, failed);
                return pulled;
            }
        }
    }

    api_.completeSyncSession(neg.value.sessionId, completed, failed);
    outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
    outcome.message = hasLocal ? "Save is up to date" : "No save data yet";
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::syncPspSavedataFolder(
    const std::string& deviceId,
    int64_t romId,
    const std::string& romTitle,
    const std::string& slot,
    const std::string& emulatorTag,
    const std::string& savedataRoot,
    const std::string& discId,
    const std::string& uploadFileName
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = savedataRoot;
    if (normalizeSonyDiscId(discId).size() != 9) {
        outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
        outcome.message = "Missing PSP disc ID. Cannot sync save.";
        return outcome;
    }
    if (deviceId.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Device not registered with RomM";
        return outcome;
    }

    const std::string targetSlot = slot.empty() ? kDefaultSaveSlot : slot;
    const bool isUnslotted = (targetSlot == kUnslottedSaveSlot);
    const std::string apiSlot = isUnslotted ? std::string() : targetSlot;

    std::string localDigest;
    int64_t localBytes = 0;
    std::string localMtime;
    bool hasLocal = computePspSavedataDigest(savedataRoot, discId, localDigest, localBytes, localMtime);
    auto existingReplica = storage_.findSaveReplica(romId, targetSlot);

    auto savesRes = api_.fetchSavesForRom(romId);
    if (!savesRes.success) {
        if (savesRes.authExpired) {
            outcome.status = SaveSyncOutcomeStatus::AuthExpired;
            outcome.message = "Session expired";
            return outcome;
        }
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Unable to check PSP cloud saves";
        return outcome;
    }

    while (const auto* match = selectNewestMatchingSave(savesRes.value, apiSlot)) {
        bool replicaMatchesLocal = hasLocal && existingReplica && existingReplica->contentMd5 == localDigest;
        bool replicaMatchesServer = hasLocal && existingReplica && existingReplica->serverSaveId == match->saveId &&
            (match->contentHash.empty() || existingReplica->serverContentHash == match->contentHash);

        if (replicaMatchesLocal && replicaMatchesServer) {
            outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
            outcome.message = "PSP save is up to date";
            return outcome;
        }
        if (replicaMatchesServer && !replicaMatchesLocal) {
            return pushPspSavedataFolder(deviceId, romId, targetSlot, emulatorTag, savedataRoot, discId, uploadFileName);
        }
        StagedPspSave staged(storage_);
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        if (!staged.fetch(api_, *match, deviceId, 0, discId, outcome)) {
            // A transport failure or damaged ZIP is not evidence that an
            // older save is preferable. Only skip proven unrelated archives.
            if (outcome.status != SaveSyncOutcomeStatus::IncompatibleSave) return outcome;
            savesRes.value.erase(savesRes.value.begin() + (match - savesRes.value.data()));
            continue;
        }
        if (!hasLocal || replicaMatchesLocal) {
            return staged.install(storage_, romId, targetSlot, emulatorTag, *match, savedataRoot, discId);
        }
        // Both sides changed or untracked — ask user
        outcome.status = SaveSyncOutcomeStatus::ConflictNeedsChoice;
        outcome.message = "Local and cloud PSP saves differ";
        outcome.conflict.romId = romId;
        outcome.conflict.romTitle = romTitle;
        outcome.conflict.slot = targetSlot;
        outcome.conflict.localMd5 = localDigest;
        outcome.conflict.localUpdatedAt = localMtime.empty() ? "1970-01-01T00:00:00Z" : localMtime;
        outcome.conflict.localSizeBytes = localBytes;
        outcome.conflict.serverSaveId = match->saveId;
        outcome.conflict.serverUpdatedAt = match->updatedAtIso;
        outcome.conflict.serverContentHash = match->contentHash;
        outcome.conflict.serverFileName = match->fileName;
        outcome.conflict.reason = "PSP SAVEDATA differs from cloud archive";
        outcome.conflict.isDirectorySave = true;
        outcome.conflict.discId = discId;
        return outcome;
    }

    if (outcome.status == SaveSyncOutcomeStatus::IncompatibleSave) return outcome;
    if (hasLocal) {
        return pushPspSavedataFolder(deviceId, romId, targetSlot, emulatorTag, savedataRoot, discId, uploadFileName);
    }
    outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
    outcome.message = "No PSP save data yet";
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
    const std::string apiSlot = (targetSlot == kUnslottedSaveSlot) ? std::string() : targetSlot;

    std::vector<uint8_t> bytes;
    bool loaded = (emulatorTag == "mupen64plus")
        ? n64PackDaedalusToSrm(localFilePath, bytes)
        : StorageManager::readFileBytes(localFilePath, bytes);
    if (!loaded || bytes.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Local save missing or empty";
        return outcome;
    }
    const bool pops = isPopsVmpPath(localFilePath);
    if (pops && !unpackPopsVmp(bytes)) {
        outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
        outcome.message = "Local PS1 save is not a PSP VMP. Sync stopped.";
        return outcome;
    }
    std::string md5 = Md5Hasher::hashHex(bytes.data(), bytes.size());

    auto existing = storage_.findSaveReplica(romId, targetSlot);
    if (skipIfUnchanged && existing && !existing->pendingUpload && existing->contentMd5 == md5) {
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "Save unchanged";
        return outcome;
    }

    std::string fileName = uploadFileName;
    if (pops && isPopsVmpPath(fileName)) fileName.replace(fileName.size() - 4, 4, ".srm");
    auto up = api_.uploadSave(romId, apiSlot, emulatorTag, deviceId, fileName, bytes, sessionId, true, md5);
    if (!up.success) {
        SaveReplicaRecord pending;
        pending.romId = romId;
        pending.slot = targetSlot;
        pending.emulator = emulatorTag;
        pending.localPath = localFilePath;
        pending.fileName = fileName;
        pending.contentMd5 = md5;
        pending.fileSizeBytes = static_cast<int64_t>(bytes.size());
        pending.updatedAtIso = StorageManager::currentIso8601Utc();
        if (existing) {
            pending.serverSaveId = existing->serverSaveId;
            pending.serverContentHash = existing->serverContentHash;
        }
        pending.pendingUpload = true;
        storage_.upsertSaveReplica(pending);

        outcome.status = up.authExpired ? SaveSyncOutcomeStatus::AuthExpired : SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = up.errorMessage.empty() ? "Upload failed — queued offline" : up.errorMessage;
        return outcome;
    }

    SaveReplicaRecord rec;
    rec.romId = romId;
    rec.slot = targetSlot;
    rec.emulator = emulatorTag;
    rec.localPath = localFilePath;
    rec.fileName = up.value.fileName.empty() ? fileName : up.value.fileName;
    rec.contentMd5 = md5;
    rec.fileSizeBytes = static_cast<int64_t>(bytes.size());
    rec.updatedAtIso = up.value.updatedAtIso.empty() ? StorageManager::currentIso8601Utc() : up.value.updatedAtIso;
    rec.serverSaveId = up.value.saveId;
    rec.serverContentHash = up.value.contentHash.empty() ? md5 : up.value.contentHash;
    rec.pendingUpload = false;
    storage_.upsertSaveReplica(rec);

    outcome.status = SaveSyncOutcomeStatus::UploadedToServer;
    outcome.message = "Uploaded save to RomM";
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::pushPspSavedataFolder(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& emulatorTag,
    const std::string& savedataRoot,
    const std::string& discId,
    const std::string& uploadFileName,
    int64_t sessionId,
    bool skipIfUnchanged
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = savedataRoot;
    const std::string targetSlot = slot.empty() ? kDefaultSaveSlot : slot;
    const std::string apiSlot = (targetSlot == kUnslottedSaveSlot) ? std::string() : targetSlot;

    std::string digest;
    int64_t totalBytes = 0;
    std::string newestMtime;
    if (!computePspSavedataDigest(savedataRoot, discId, digest, totalBytes, newestMtime)) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "No PSP SAVEDATA found for " + discId;
        return outcome;
    }

    auto existing = storage_.findSaveReplica(romId, targetSlot);
    if (skipIfUnchanged && existing && !existing->pendingUpload && existing->contentMd5 == digest) {
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "PSP save unchanged";
        return outcome;
    }

    std::vector<uint8_t> zipBytes;
    std::string err;
    if (!packPspSavedataToZip(savedataRoot, discId, zipBytes, err)) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = err;
        return outcome;
    }

    std::string zipMd5 = Md5Hasher::hashHex(zipBytes.data(), zipBytes.size());
    auto up = api_.uploadSave(romId, apiSlot, emulatorTag, deviceId, uploadFileName, zipBytes, sessionId, true, zipMd5);
    if (!up.success) {
        SaveReplicaRecord pending;
        pending.romId = romId;
        pending.slot = targetSlot;
        pending.emulator = emulatorTag;
        pending.localPath = savedataRoot;
        pending.fileName = uploadFileName;
        pending.contentMd5 = digest;
        pending.fileSizeBytes = totalBytes;
        pending.updatedAtIso = StorageManager::currentIso8601Utc();
        if (existing) {
            pending.serverSaveId = existing->serverSaveId;
            pending.serverContentHash = existing->serverContentHash;
        }
        pending.pendingUpload = true;
        storage_.upsertSaveReplica(pending);

        outcome.status = up.authExpired ? SaveSyncOutcomeStatus::AuthExpired : SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = up.errorMessage.empty() ? "Upload failed" : up.errorMessage;
        return outcome;
    }

    SaveReplicaRecord rec;
    rec.romId = romId;
    rec.slot = targetSlot;
    rec.emulator = emulatorTag;
    rec.localPath = savedataRoot;
    rec.fileName = up.value.fileName.empty() ? uploadFileName : up.value.fileName;
    rec.contentMd5 = digest;
    rec.fileSizeBytes = totalBytes;
    rec.updatedAtIso = up.value.updatedAtIso.empty() ? StorageManager::currentIso8601Utc() : up.value.updatedAtIso;
    rec.serverSaveId = up.value.saveId;
    rec.serverContentHash = up.value.contentHash.empty() ? Md5Hasher::hashHex(zipBytes.data(), zipBytes.size()) : up.value.contentHash;
    rec.pendingUpload = false;
    storage_.upsertSaveReplica(rec);

    outcome.status = SaveSyncOutcomeStatus::UploadedToServer;
    outcome.message = "Uploaded PSP save ZIP to RomM";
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

    const bool pops = isPopsVmpPath(localFilePath);
    if (pops && !popsSaveInitialized(localFilePath)) {
        // Pre-seeding just SCEVMC0.VMP can power off a PSP before the PS1 logo.
        if (StorageManager::fileExists(localFilePath)) {
            outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            outcome.message = "Incomplete POPS folder. Back up and move it before booting.";
        } else {
            outcome.status = SaveSyncOutcomeStatus::NeedsPopsSetup;
            outcome.deferredPopsSaveId = serverSaveId;
            outcome.message = "Launch once to initialize the PS1 memory cards.";
        }
        return outcome;
    }

    auto dl = api_.downloadSaveContent(serverSaveId, deviceId, sessionId);
    if (!dl.success || dl.value.empty()) {
        outcome.status = dl.authExpired ? SaveSyncOutcomeStatus::AuthExpired : SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = dl.errorMessage.empty() ? "Failed downloading save" : dl.errorMessage;
        return outcome;
    }

    const std::string serverMd5 = Md5Hasher::hashHex(dl.value.data(), dl.value.size());
    std::string md5 = serverMd5;
    std::vector<uint8_t> vmp;
    if (pops) {
        if (hasPopsVmpLayout(dl.value)) {
            vmp = dl.value;
            unpackPopsVmp(dl.value);
            md5 = Md5Hasher::hashHex(dl.value.data(), dl.value.size());
        } else if (!isRawPsxCard(dl.value)) {
            outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            outcome.message = "Expected a PS1 memory card or PSP VMP. Try Start Fresh.";
            return outcome;
        } else if (!exportPopsVmp(dl.value, storage_.tmpDir(), vmp)) {
            outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            outcome.message = "Failed creating PSP memory card. Check free space.";
            return outcome;
        }
    }
    if (!backupExistingFile(romId, localFilePath, "before_pull")) {
        outcome.message = "Cannot back up local save. Download not applied.";
        return outcome;
    }
    bool wroteOk = false;
    if (pops) {
        wroteOk = StorageManager::writeFileAtomic(localFilePath, vmp.data(), vmp.size());
    } else if (emulatorTag == "mupen64plus" && dl.value.size() == kN64RetroArchSrmSize) {
        wroteOk = n64UnpackSrmToDaedalus(dl.value.data(), dl.value.size(), localFilePath);
    } else {
        wroteOk = StorageManager::writeFileAtomic(localFilePath, dl.value.data(), dl.value.size());
    }
    if (!wroteOk) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Failed writing save to SD";
        return outcome;
    }

    SaveReplicaRecord rec;
    rec.romId = romId;
    rec.slot = targetSlot;
    rec.emulator = emulatorTag;
    rec.localPath = localFilePath;
    rec.fileName = serverFileName;
    rec.contentMd5 = md5;
    rec.fileSizeBytes = static_cast<int64_t>(dl.value.size());
    rec.updatedAtIso = serverUpdatedAtIso.empty() ? StorageManager::currentIso8601Utc() : serverUpdatedAtIso;
    rec.serverSaveId = serverSaveId;
    rec.serverContentHash = serverMd5;
    rec.pendingUpload = false;
    storage_.upsertSaveReplica(rec);

    outcome.downloadedBytes = std::move(dl.value);
    outcome.status = SaveSyncOutcomeStatus::DownloadedFromServer;
    outcome.message = "Downloaded cloud save";
    return outcome;
}

SaveSyncOutcome SaveSyncCoordinator::pullServerPspSavedata(
    const std::string& deviceId,
    int64_t romId,
    const std::string& slot,
    const std::string& emulatorTag,
    int64_t serverSaveId,
    const std::string& savedataRoot,
    const std::string& discId,
    int64_t sessionId,
    const std::string& serverUpdatedAtIso,
    const std::string& serverFileName
) {
    SaveSyncOutcome outcome;
    outcome.localSavePath = savedataRoot;
    ServerSaveInfo save;
    save.saveId = serverSaveId;
    save.updatedAtIso = serverUpdatedAtIso;
    save.fileName = serverFileName;
    StagedPspSave staged(storage_);
    if (!staged.fetch(api_, save, deviceId, sessionId, discId, outcome)) return outcome;
    return staged.install(storage_, romId, slot, emulatorTag, save, savedataRoot, discId);
}

SaveSyncOutcome SaveSyncCoordinator::resolveConflict(
    const std::string& deviceId,
    const SaveConflictInfo& conflict,
    const std::string& emulatorTag,
    const std::string& localFilePath,
    const std::string& uploadFileName,
    ConflictChoice choice
) {
    if (conflict.isDirectorySave) {
        if (choice == ConflictChoice::KeepLocal) {
            return pushPspSavedataFolder(
                deviceId, conflict.romId, conflict.slot, emulatorTag,
                localFilePath, conflict.discId, uploadFileName
            );
        }
        return pullServerPspSavedata(
            deviceId, conflict.romId, conflict.slot, emulatorTag,
            conflict.serverSaveId, localFilePath, conflict.discId,
            0, conflict.serverUpdatedAt, conflict.serverFileName
        );
    }

    if (choice == ConflictChoice::KeepLocal) {
        return pushSaveFile(deviceId, conflict.romId, conflict.slot, emulatorTag, localFilePath, uploadFileName);
    }
    return pullServerSave(
        deviceId, conflict.romId, conflict.slot, emulatorTag,
        conflict.serverSaveId, localFilePath, 0, conflict.serverUpdatedAt, conflict.serverFileName
    );
}

SaveSyncOutcome SaveSyncCoordinator::processPendingReturnSync(const std::string& deviceId) {
    SaveSyncOutcome outcome;
    auto pending = storage_.loadPendingReturnSync();
    if (!pending.has_value()) {
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        return outcome;
    }

    if (pending->deferredPopsSaveId > 0) {
        std::vector<uint8_t> card;
        if (!isPopsVmpPath(pending->savePath) || !popsSaveInitialized(pending->savePath) ||
            !StorageManager::readFileBytes(pending->savePath, card) || !unpackPopsVmp(card)) {
            outcome.message = "PS1 setup not finished. Launch the game again.";
            return outcome;
        }
        if (!isBlankPsxCard(card)) {
            outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            outcome.message = "New PS1 progress found. Sync manually to choose a save.";
        } else {
            outcome = pullServerSave(deviceId, pending->romId, pending->slot, pending->emulatorTag,
                                     pending->deferredPopsSaveId, pending->savePath);
            if (outcome.status != SaveSyncOutcomeStatus::DownloadedFromServer) return outcome;
        }
        if (!storage_.clearPendingReturnSync()) {
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = "Could not clear PS1 setup request.";
        }
        return outcome;
    }

    if (pending->isDirectorySave) {
        std::string curDigest;
        int64_t curBytes = 0;
        std::string curMtime;
        bool hasNow = computePspSavedataDigest(pending->savePath, pending->discId, curDigest, curBytes, curMtime);
        if (!hasNow || curDigest == pending->preLaunchMd5) {
            storage_.clearPendingReturnSync();
            outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
            outcome.message = "No save changes after last session";
            return outcome;
        }
        if (deviceId.empty()) {
            outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
            outcome.message = "Offline — PSP save queued for sync";
            return outcome;
        }
        auto pushed = pushPspSavedataFolder(
            deviceId, pending->romId, pending->slot, pending->emulatorTag,
            pending->savePath, pending->discId, pending->uploadFileName
        );
        if (pushed.status == SaveSyncOutcomeStatus::UploadedToServer ||
            pushed.status == SaveSyncOutcomeStatus::SyncedUpToDate) {
            storage_.clearPendingReturnSync();
            api_.reportPlaySession(
                deviceId, pending->romId, pending->slot, pending->launchedAtIso,
                StorageManager::currentIso8601Utc(), 60000
            );
        }
        return pushed;
    }

    std::vector<uint8_t> curBytes;
    bool hasNow = (pending->emulatorTag == "mupen64plus")
        ? (n64PackDaedalusToSrm(pending->savePath, curBytes) && !curBytes.empty())
        : (StorageManager::readFileBytes(pending->savePath, curBytes) && !curBytes.empty());
    if (hasNow && isPopsVmpPath(pending->savePath)) {
        const bool unchangedLegacyCard = pending->preLaunchSizeBytes == static_cast<int64_t>(curBytes.size()) &&
            pending->preLaunchMd5 == Md5Hasher::hashHex(curBytes.data(), curBytes.size());
        if (!unpackPopsVmp(curBytes)) {
            outcome.status = SaveSyncOutcomeStatus::IncompatibleSave;
            outcome.message = "Invalid PSP memory card. Upload stopped.";
            return outcome;
        }
        if (unchangedLegacyCard || isBlankPsxCard(curBytes)) {
            storage_.clearPendingReturnSync();
            outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
            outcome.message = unchangedLegacyCard ? "No save changes after last session" : "Blank PS1 memory card not uploaded";
            return outcome;
        }
    }
    std::string curMd5 = hasNow ? Md5Hasher::hashHex(curBytes.data(), curBytes.size()) : "";
    if (!hasNow || curMd5 == pending->preLaunchMd5) {
        storage_.clearPendingReturnSync();
        outcome.status = SaveSyncOutcomeStatus::SyncedUpToDate;
        outcome.message = "No save changes after last session";
        return outcome;
    }

    if (deviceId.empty()) {
        outcome.status = SaveSyncOutcomeStatus::OfflineOrFailed;
        outcome.message = "Offline — save queued for sync";
        return outcome;
    }

    auto pushed = pushSaveFile(
        deviceId, pending->romId, pending->slot, pending->emulatorTag,
        pending->savePath, pending->uploadFileName
    );
    if (pushed.status == SaveSyncOutcomeStatus::UploadedToServer ||
        pushed.status == SaveSyncOutcomeStatus::SyncedUpToDate) {
        storage_.clearPendingReturnSync();
        api_.reportPlaySession(
            deviceId, pending->romId, pending->slot, pending->launchedAtIso,
            StorageManager::currentIso8601Utc(), 60000
        );
    }
    return pushed;
}

} // namespace rommpsp
