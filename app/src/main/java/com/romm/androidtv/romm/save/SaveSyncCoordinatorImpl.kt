package com.romm.androidtv.romm.save

import com.romm.androidtv.auth.SessionStore
import com.romm.androidtv.emulation.model.sha256Hex
import com.romm.androidtv.emulation.model.isCompatibleSaveSize
import com.romm.androidtv.network.extractServerKey
import com.romm.androidtv.romm.ClientSaveState
import com.romm.androidtv.romm.DeviceRegistrationResult
import com.romm.androidtv.romm.DeviceRepository
import com.romm.androidtv.romm.RommApiError
import com.romm.androidtv.romm.RommSyncApi
import com.romm.androidtv.romm.SaveDownloadResult
import com.romm.androidtv.romm.SaveConfirmResult
import com.romm.androidtv.romm.SyncAction
import com.romm.androidtv.romm.SyncCompleteRequest
import com.romm.androidtv.romm.SyncNegotiateInfo
import com.romm.androidtv.romm.SyncNegotiateRequest
import com.romm.androidtv.romm.SyncNegotiateResult
import com.romm.androidtv.romm.SyncOperation
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import java.time.Instant

/**
 * Real [SaveSyncCoordinator] implementation (LIBRETRO_REFACTOR.md section
 * 11.3). One [syncBeforeLaunch] call performs exactly one
 * `POST /api/sync/negotiate` round trip for a single ROM/slot scope, applies
 * whichever of the four outcomes the server returned, and completes the
 * sync session accordingly:
 *
 * - `no_op`: just records the agreed-upon metadata.
 * - `download`: synchronously downloads, verifies (provenance + exact
 *   expected SRAM size), and atomically adopts the server's copy — this
 *   must finish before launch, so it is never deferred to a background
 *   queue.
 * - `upload`: never uploads inline. It durably queues a
 *   [PendingOperationEntity] (idempotent: an already-active queued
 *   operation for the exact same local generation is reused rather than
 *   duplicated; a stale one for an older generation is superseded first).
 *   The actual HTTP upload, with backoff, is Milestone 7's
 *   `CoroutineWorker`'s job.
 * - `conflict`: stops automatically, persists [SaveSyncStatus.CONFLICT],
 *   and returns the server's side of the conflict for a future explicit
 *   user choice (Milestone 8's conflict-resolution screen). Never guesses
 *   from wall-clock timestamps.
 */
class SaveSyncCoordinatorImpl(
    private val client: OkHttpClient,
    private val sessionStore: SessionStore,
    private val deviceRepository: DeviceRepository,
    private val saveReplicaDao: SaveReplicaDao,
    private val pendingOperationDao: PendingOperationDao,
    private val saveContentStore: SaveContentStore,
    private val clock: () -> Long = { System.currentTimeMillis() },
    /** Conflict resolver; defaults to production impl sharing the same DAOs. Tests inject a fake. */
    private val conflictResolver: ConflictResolver? = null,
    /**
     * Invoked when a pre-launch upload is durably queued, so the caller can schedule the
     * [com.romm.androidtv.sync.SaveUploadWorker] batch. Post-play operations use
     * [onPostPlayOperationQueued] instead.
     * Defaults to a no-op so plain-JVM unit tests never need an Android [android.content.Context].
     */
    private val onOperationQueued: () -> Unit = {},
    /**
     * Invoked specifically for post-play operations. Production uses this to attempt an
     * immediate, awaited drain before falling back to WorkManager, avoiding scheduler latency
     * between an in-app quit and another client launching the same game.
     */
    private val onPostPlayOperationQueued: suspend () -> Unit = { onOperationQueued() },
    /** Resolved per-upload: governs the server auto-clean of the autosave slot. Defaults to on. */
    private val shouldAutoclean: () -> Boolean = { true },
) : SaveSyncCoordinator, SaveSyncCoordinatorInternal {

    /** Lazy singleton: resolves once on first conflict, reuses across calls. */
    private val resolver: ConflictResolver by lazy {
        conflictResolver ?: ConflictResolverImpl(
            client, deviceRepository, saveReplicaDao, saveContentStore, clock, shouldAutoclean,
        )
    }

    override suspend fun syncBeforeLaunch(request: SaveSyncRequest): SaveSyncOutcome = withContext(Dispatchers.IO) {
        val session = sessionStore.current() ?: return@withContext SaveSyncOutcome.Failure(RommApiError.AUTH_EXPIRED)
        // Kiosk (anonymous read-only demo) sessions never sync saves — play locally only.
        if (session.kioskMode) return@withContext SaveSyncOutcome.NoOpSynced(0L)
        val username = session.username ?: return@withContext SaveSyncOutcome.Failure(RommApiError.AUTH_EXPIRED)
        val origin = session.origin
        val serverKey = extractServerKey(origin)
        val userKey = username

        // Read the durable local copy BEFORE any network work so a transient server outage can
        // fall back to it (see saveOutcomeForFailure), even though `ensureRegistered` needs no result from it.
        val existingReplica = saveReplicaDao.findByScope(serverKey, userKey, request.romId, request.romHash, request.slot)
        val localBytes = saveContentStore.readLocal(serverKey, userKey, request.romId, request.romHash, request.slot)

        // A valid offline fallback needs a real local baseline: a replica that records a write
        // event AND the durable bytes on disk (guards against a half-populated record path).
        fun saveOutcomeForFailure(error: RommApiError, httpCode: Int?): SaveSyncOutcome =
            if (isTransientServerOutage(error, httpCode) && existingReplica?.localWrittenAtEpochMs != null && localBytes != null) {
                Log.info("syncBeforeLaunch: $error — launching offline with a valid local save")
                SaveSyncOutcome.PlayOfflineLocal(error, httpCode)
            } else {
                SaveSyncOutcome.Failure(error, httpCode)
            }

        val registration = deviceRepository.ensureRegistered(origin, username)
        val deviceId = when (registration) {
            is DeviceRegistrationResult.Success -> registration.identity.rommDeviceId
            is DeviceRegistrationResult.Failure ->
                return@withContext saveOutcomeForFailure(registration.error, registration.httpCode)
        }

        val clientSaves = if (existingReplica?.localWrittenAtEpochMs != null && localBytes != null) {
            listOf(
                ClientSaveState(
                    romId = request.romId,
                    fileName = request.fileName,
                    slot = request.slot,
                    emulator = request.coreId,
                    contentHash = com.romm.androidtv.emulation.model.md5Hex(localBytes),
                    updatedAt = Instant.ofEpochMilli(existingReplica.localWrittenAtEpochMs),
                    fileSizeBytes = localBytes.size.toLong(),
                )
            )
        } else {
            emptyList()
        }

        val negotiation = when (
            val result = RommSyncApi.negotiateSync(client, origin, SyncNegotiateRequest(deviceId, clientSaves))
        ) {
            is SyncNegotiateResult.Success -> result.negotiation
            is SyncNegotiateResult.Failure -> {
                // Older RomM backends (< 4.9.0) do not implement /api/sync/negotiate (404/405).
                // Allow launching locally instead of blocking playback on legacy servers.
                if (result.error == RommApiError.NOT_FOUND || result.httpCode == 405) {
                    Log.info("syncBeforeLaunch: negotiate endpoint unsupported (${result.httpCode}) — continuing locally")
                    return@withContext SaveSyncOutcome.NoOpSynced(0L)
                }
                return@withContext saveOutcomeForFailure(result.error, result.httpCode)
            }
        }

        val operation = negotiation.operations.firstOrNull { op ->
            op.romId == request.romId && (op.slot == null || op.slot == request.slot)
        } ?: run {
            // A missing operation entry is NOT a parse failure: the server omits an operation
            // entirely when there is nothing to reconcile for this rom/slot (e.g. the very first
            // launch of a title with no local save and no save recorded on the server yet).
            // Nothing was assigned to complete, so report zero completed/failed to the server.
            completeSession(origin, negotiation.sessionId, completed = 0, failed = 0)
            return@withContext SaveSyncOutcome.NoOpSynced(negotiation.sessionId)
        }

        when (operation.action) {
            SyncAction.NO_OP,
            SyncAction.DELETE -> {
                // Treat RomM 5.4+ DELETE safely as non-destructive locally (never delete user's
                // local save without explicit confirmation); settle metadata and report complete.
                saveReplicaDao.upsert(
                    mergeAgreedMetadata(existingReplica, request, serverKey, userKey, operation, localBytes)
                )
                completeSession(origin, negotiation.sessionId, completed = 1, failed = 0)
                SaveSyncOutcome.NoOpSynced(negotiation.sessionId)
            }

            SyncAction.DOWNLOAD -> handleDownload(request, serverKey, userKey, origin, deviceId, negotiation, operation, existingReplica)

            SyncAction.UPLOAD -> handleUploadQueue(request, serverKey, userKey, origin, deviceId, negotiation, operation, existingReplica, localBytes)

            SyncAction.CONFLICT -> {
                saveReplicaDao.upsert(
                    (existingReplica ?: newReplica(request, serverKey, userKey)).copy(
                        syncStatus = SaveSyncStatus.CONFLICT,
                        lastError = operation.reason,
                    )
                )
                completeSession(origin, negotiation.sessionId, completed = 0, failed = 1)
                SaveSyncOutcome.ConflictRequiresResolution(negotiation.sessionId, operation)
            }
        }
    }

    override suspend fun adoptChosenSave(request: AdoptSaveRequest): SaveSyncOutcome = withContext(Dispatchers.IO) {
        val session = sessionStore.current() ?: return@withContext SaveSyncOutcome.Failure(RommApiError.AUTH_EXPIRED)
        // Kiosk demos never offer/adopt server saves — no-op to launch locally only.
        if (session.kioskMode) return@withContext SaveSyncOutcome.NoOpSynced(0L)
        val username = session.username ?: return@withContext SaveSyncOutcome.Failure(RommApiError.AUTH_EXPIRED)
        val origin = session.origin
        val serverKey = extractServerKey(origin)
        val userKey = username

        val registration = deviceRepository.ensureRegistered(origin, username)
        val deviceId = when (registration) {
            is DeviceRegistrationResult.Success -> registration.identity.rommDeviceId
            is DeviceRegistrationResult.Failure ->
                return@withContext SaveSyncOutcome.Failure(registration.error, registration.httpCode)
        }

        val existingReplica = saveReplicaDao.findByScope(serverKey, userKey, request.romId, request.romHash, request.slot)

        val syntheticRequest = SaveSyncRequest(
            romId = request.romId,
            romHash = request.romHash,
            slot = request.slot,
            coreId = request.coreId,
            coreBuildRevision = request.coreBuildRevision,
            expectedSramSizeBytes = request.expectedSramSizeBytes,
            // Unused for adoption — newReplica() never reads SaveSyncRequest.fileName.
            fileName = "",
        )
        val syntheticOperation = SyncOperation(
            action = SyncAction.DOWNLOAD,
            romId = request.romId,
            saveId = request.chosenSaveId,
            fileName = "",
            slot = request.slot,
            emulator = request.chosenSaveEmulator,
            reason = "",
            serverUpdatedAt = null,
            serverContentHash = request.chosenSaveContentHash,
        )

        // No negotiate session backs an explicit adoption (sessionId=0L; completeSession/
        // finalizeAdoption already treat that server-bookkeeping call as best-effort/non-fatal
        // on failure — local save-data safety never depends on it).
        val bytes = when (
            val result = RommSyncApi.downloadSaveContent(client, origin, request.chosenSaveId, deviceId, sessionId = null)
        ) {
            is SaveDownloadResult.Success -> result.bytes
            is SaveDownloadResult.Failure -> return@withContext SaveSyncOutcome.Failure(result.error, result.httpCode)
        }

        // Unlike the negotiate-driven auto-sync download path, this explicit "Choose Save"
        // adoption does NOT gate on emulator/core provenance: SRAM saves are cross-core
        // compatible for the same platform (e.g. a sameboy save loads fine on gambatte),
        // so a mismatched `emulator` field alone is not a sign of an incompatible or
        // untrustworthy save when the user explicitly picked it from this ROM's own save list.
        // The compatibility gate below remains exact for other cores while
        // allowing mGBA's documented legacy GBA save sizes.
        val expectedChosenSaveSize = request.expectedSramSizeBytes
        if (expectedChosenSaveSize != null) {
            if (!isCompatibleSaveSize(
                    request.coreId,
                    expectedChosenSaveSize,
                    bytes.size.toLong(),
                )
            ) {
                val quarantinedPath = saveContentStore.quarantine(
                    serverKey, userKey, request.romId, request.romHash, request.slot, bytes, "size-mismatch", clock(),
                )
                saveReplicaDao.upsert(
                    (existingReplica ?: newReplica(syntheticRequest, serverKey, userKey)).copy(
                        syncStatus = SaveSyncStatus.QUARANTINED,
                        lastError = "quarantined: size-mismatch",
                    )
                )
                return@withContext SaveSyncOutcome.Quarantined("size-mismatch", quarantinedPath)
            }
            return@withContext adoptDownload(
                serverKey, userKey, origin, deviceId, SyncNegotiateInfo(sessionId = 0L, operations = emptyList()),
                syntheticOperation, existingReplica, syntheticRequest, bytes, request.chosenSaveId,
            )
        }

        // Unknown size: provenance validated, download to durable quarantine, defer final
        // adoption to post-load JNI size validation — identical to the normal download path.
        val quarantinedPath = saveContentStore.quarantine(
            serverKey, userKey, request.romId, request.romHash, request.slot, bytes, "awaiting-core-validation", clock(),
        )
        saveReplicaDao.upsert(
            (existingReplica ?: newReplica(syntheticRequest, serverKey, userKey)).copy(
                rommSaveId = request.chosenSaveId,
                serverHash = request.chosenSaveContentHash,
                serverSizeBytes = bytes.size.toLong(),
                serverUpdatedAtEpochMs = null,
                syncStatus = SaveSyncStatus.AWAITING_CORE_VALIDATION,
                lastError = null,
            )
        )
        SaveSyncOutcome.AwaitingCoreValidation(
            sessionId = 0L,
            rommSaveId = request.chosenSaveId,
            quarantinedPath = quarantinedPath,
            downloadedSizeBytes = bytes.size.toLong(),
            serverContentHash = request.chosenSaveContentHash,
            emulator = request.chosenSaveEmulator,
        )
    }

    override suspend fun listSavesForRom(romId: Long): com.romm.androidtv.romm.SaveListResult = withContext(Dispatchers.IO) {
        val session = sessionStore.current()
            ?: return@withContext com.romm.androidtv.romm.SaveListResult.Failure(RommApiError.AUTH_EXPIRED)
        // Kiosk demos expose no server saves to adopt.
        if (session.kioskMode) return@withContext com.romm.androidtv.romm.SaveListResult.Success(emptyList())
        val username = session.username
            ?: return@withContext com.romm.androidtv.romm.SaveListResult.Failure(RommApiError.AUTH_EXPIRED)
        val origin = session.origin

        val registration = deviceRepository.ensureRegistered(origin, username)
        val deviceId = when (registration) {
            is DeviceRegistrationResult.Success -> registration.identity.rommDeviceId
            is DeviceRegistrationResult.Failure ->
                return@withContext com.romm.androidtv.romm.SaveListResult.Failure(registration.error, registration.httpCode)
        }

        RommSyncApi.listSaves(client, origin, romId, deviceId)
    }

    override suspend fun syncPostPlay(request: PostPlayCheckpointRequest): PostPlayCheckpointResult =
        withContext(Dispatchers.IO) {
            // Kiosk demos never enqueue uploads — drop the checkpoint without any sync work.
            if (sessionStore.current()?.kioskMode == true) {
                return@withContext PostPlayCheckpointResult.Unchanged
            }
            val existingReplica = saveReplicaDao.findByScope(
                request.serverKey, request.userKey, request.romId, request.romHash, request.slot,
            )

            val checkpointChanged = existingReplica?.localHash != request.checkpointedHash

            // A matching hash is only fully settled when the last server round trip succeeded.
            // Otherwise re-kick an existing operation (which may have lost its WorkManager
            // enqueue to an in-flight worker) or recreate the operation for this generation.
            if (!checkpointChanged && existingReplica?.syncStatus == SaveSyncStatus.SYNCED) {
                return@withContext PostPlayCheckpointResult.Unchanged
            }

            val now = if (checkpointChanged) {
                clock()
            } else {
                existingReplica?.localWrittenAtEpochMs ?: clock()
            }

            if (!checkpointChanged && existingReplica != null) {
                val active = listOf(
                    PendingOperationType.NEGOTIATE_AND_SYNC,
                    PendingOperationType.UPLOAD,
                ).flatMap { operationType ->
                    pendingOperationDao.findActiveByScope(
                        request.serverKey, request.userKey, request.romId, request.romHash,
                        request.slot, operationType,
                    )
                }
                val current = active.firstOrNull { it.localGenerationEpochMs == now }
                if (current != null) {
                    onPostPlayOperationQueued()
                    return@withContext PostPlayCheckpointResult.Queued(current.id)
                }

                // Conflict and quarantine states require explicit user action; an unchanged
                // checkpoint must not silently restart negotiation around that decision.
                if (existingReplica.syncStatus in setOf(
                        SaveSyncStatus.CONFLICT,
                        SaveSyncStatus.QUARANTINED,
                        SaveSyncStatus.AWAITING_CORE_VALIDATION,
                        SaveSyncStatus.PENDING_DOWNLOAD,
                    )
                ) {
                    return@withContext PostPlayCheckpointResult.Unchanged
                }
            }

            // Persist honest SaveReplicaEntity with new generation.
            val updatedReplica = (existingReplica ?: SaveReplicaEntity(
                serverKey = request.serverKey,
                userKey = request.userKey,
                romId = request.romId,
                romHash = request.romHash,
                slot = request.slot,
                coreId = request.coreId,
                coreBuildRevision = request.coreBuildRevision,
            )).let { replica ->
                if (checkpointChanged || replica.localWrittenAtEpochMs == null) {
                    replica.copy(
                        localHash = request.checkpointedHash,
                        localSizeBytes = request.checkpointedSizeBytes,
                        localWrittenAtEpochMs = now,
                        syncStatus = SaveSyncStatus.UNSYNCED,
                        lastError = null,
                    )
                } else {
                    replica
                }
            }
            saveReplicaDao.upsert(updatedReplica)

            // Durably enqueue NEGOTIATE_AND_SYNC operation (idempotent dedupe: drop stale, reuse current).
            pendingOperationDao.deleteStaleForScope(
                request.serverKey, request.userKey, request.romId, request.romHash, request.slot,
                PendingOperationType.NEGOTIATE_AND_SYNC, olderThanLocalGenerationEpochMs = now,
            )
            val active = pendingOperationDao.findActiveByScope(
                request.serverKey, request.userKey, request.romId, request.romHash, request.slot,
                PendingOperationType.NEGOTIATE_AND_SYNC,
            )
            val pendingId = active.firstOrNull { it.localGenerationEpochMs == now }?.id ?: run {
                pendingOperationDao.insert(
                    PendingOperationEntity(
                        serverKey = request.serverKey,
                        userKey = request.userKey,
                        romId = request.romId,
                        romHash = request.romHash,
                        slot = request.slot,
                        operationType = PendingOperationType.NEGOTIATE_AND_SYNC,
                        localGenerationEpochMs = now,
                        status = PendingOperationStatus.PENDING,
                        origin = null, // Resolved at executor time from session store.
                        negotiateFileName = request.fileName,
                        negotiateCoreId = request.coreId,
                        negotiateCoreBuildRevision = request.coreBuildRevision,
                        createdAtEpochMs = now,
                        updatedAtEpochMs = now,
                    )
                )
            }

            onPostPlayOperationQueued()
            PostPlayCheckpointResult.Queued(pendingId)
        }

    override suspend fun finalizeAdoption(request: FinalizeAdoptionRequest): FinalizeAdoptionResult =
        withContext(Dispatchers.IO) {
            val session = sessionStore.current() ?: return@withContext FinalizeAdoptionResult.Failure(RommApiError.AUTH_EXPIRED)
            // Kiosk demos never confirm downloads or complete sessions.
            if (session.kioskMode) return@withContext FinalizeAdoptionResult.Success(confirmed = false)
            val username = session.username ?: return@withContext FinalizeAdoptionResult.Failure(RommApiError.AUTH_EXPIRED)
            val origin = session.origin

            val registration = deviceRepository.ensureRegistered(origin, username)
            val deviceId = when (registration) {
                is DeviceRegistrationResult.Success -> registration.identity.rommDeviceId
                is DeviceRegistrationResult.Failure ->
                    return@withContext FinalizeAdoptionResult.Failure(registration.error, registration.httpCode)
            }

            // Idempotent confirm: re-confirming an already-confirmed download is a no-op on the server.
            val confirmed = RommSyncApi.confirmDownload(client, origin, request.rommSaveId, deviceId) is SaveConfirmResult.Success

            // Complete the sync session (idempotent: server ignores duplicate completions).
            completeSession(origin, request.sessionId, completed = 1, failed = 0)

            // Preserve the downloaded server generation as the comparison baseline. The
            // checkpoint may already include gameplay changes made after adoption; recording it
            // as SYNCED here would make the immediately-following syncPostPlay call incorrectly
            // skip the first upload.
            val existingReplica = saveReplicaDao.findByScope(
                request.serverKey, request.userKey, request.romId, request.romHash, request.slot,
            )
            val now = clock()
            val adoptedServerHash = request.serverContentHash ?: existingReplica?.serverHash
            saveReplicaDao.upsert(
                (existingReplica ?: SaveReplicaEntity(
                    serverKey = request.serverKey,
                    userKey = request.userKey,
                    romId = request.romId,
                    romHash = request.romHash,
                    slot = request.slot,
                    coreId = request.coreId,
                    coreBuildRevision = request.coreBuildRevision,
                )).copy(
                    localHash = adoptedServerHash,
                    localSizeBytes = request.checkpointedSizeBytes,
                    localWrittenAtEpochMs = now,
                    rommSaveId = request.rommSaveId,
                    serverHash = adoptedServerHash,
                    syncStatus = if (adoptedServerHash != null) {
                        SaveSyncStatus.SYNCED
                    } else {
                        SaveSyncStatus.UNSYNCED
                    },
                    lastError = null,
                    expectedSramSizeBytes = request.expectedSramSizeBytes ?: existingReplica?.expectedSramSizeBytes,
                )
            )

            FinalizeAdoptionResult.Success(confirmed)
        }

    override suspend fun recordPlaySession(request: PlaySessionRecordRequest): PlaySessionRecordResult =
        withContext(Dispatchers.IO) {
            // Backend requires end_time > start_time; a session with no measurable duration has
            // nothing to report and would otherwise fail server-side validation.
            if (request.endEpochMs <= request.startEpochMs) {
                return@withContext PlaySessionRecordResult.Success(createdCount = 0, skippedCount = 0)
            }

            val session = sessionStore.current() ?: return@withContext PlaySessionRecordResult.Failure(RommApiError.AUTH_EXPIRED)
            // Kiosk demos skip play-session telemetry (no writes).
            if (session.kioskMode) return@withContext PlaySessionRecordResult.Success(createdCount = 0, skippedCount = 0)
            val username = session.username ?: return@withContext PlaySessionRecordResult.Failure(RommApiError.AUTH_EXPIRED)
            val origin = session.origin

            val registration = deviceRepository.ensureRegistered(origin, username)
            val deviceId = when (registration) {
                is DeviceRegistrationResult.Success -> registration.identity.rommDeviceId
                is DeviceRegistrationResult.Failure ->
                    return@withContext PlaySessionRecordResult.Failure(registration.error, registration.httpCode)
            }

            when (
                val result = RommSyncApi.ingestPlaySessions(
                    client,
                    origin,
                    com.romm.androidtv.romm.PlaySessionIngestRequest(
                        deviceId = deviceId,
                        sessions = listOf(
                            com.romm.androidtv.romm.PlaySessionEntry(
                                romId = request.romId,
                                saveSlot = request.slot,
                                startTime = Instant.ofEpochMilli(request.startEpochMs),
                                endTime = Instant.ofEpochMilli(request.endEpochMs),
                                durationMs = request.endEpochMs - request.startEpochMs,
                            )
                        ),
                    ),
                )
            ) {
                is com.romm.androidtv.romm.PlaySessionIngestResult.Success ->
                    PlaySessionRecordResult.Success(result.createdCount, result.skippedCount)
                is com.romm.androidtv.romm.PlaySessionIngestResult.Failure ->
                    PlaySessionRecordResult.Failure(result.error, result.httpCode)
            }
        }

    private suspend fun handleDownload(
        request: SaveSyncRequest,
        serverKey: String,
        userKey: String,
        origin: String,
        deviceId: String,
        negotiation: SyncNegotiateInfo,
        operation: SyncOperation,
        existingReplica: SaveReplicaEntity?,
    ): SaveSyncOutcome {
        val saveId = operation.saveId ?: return SaveSyncOutcome.Failure(RommApiError.PARSE_ERROR)

        val bytes = when (val result = RommSyncApi.downloadSaveContent(client, origin, saveId, deviceId, negotiation.sessionId)) {
            is SaveDownloadResult.Success -> result.bytes
            is SaveDownloadResult.Failure -> return SaveSyncOutcome.Failure(result.error, result.httpCode)
        }

        // Section 11.1: verify ROM/core provenance before any adoption. Missing/mismatched emulator
        // metadata is always quarantined permanently, regardless of whether size is known.
        val provenanceKnown = operation.emulator != null && operation.emulator == request.coreId
        if (!provenanceKnown) {
            val quarantinedPath = saveContentStore.quarantine(
                serverKey, userKey, request.romId, request.romHash, request.slot, bytes, "unknown-provenance", clock(),
            )
            saveReplicaDao.upsert(
                (existingReplica ?: newReplica(request, serverKey, userKey)).copy(
                    syncStatus = SaveSyncStatus.QUARANTINED,
                    lastError = "quarantined: unknown-provenance",
                )
            )
            completeSession(origin, negotiation.sessionId, completed = 0, failed = 1)
            return SaveSyncOutcome.Quarantined("unknown-provenance", quarantinedPath)
        }

        // Known trusted size: strict compatibility gate before adoption.
        val expectedDownloadSize = request.expectedSramSizeBytes
        if (expectedDownloadSize != null) {
            if (!isCompatibleSaveSize(
                    request.coreId,
                    expectedDownloadSize,
                    bytes.size.toLong(),
                )
            ) {
                val quarantinedPath = saveContentStore.quarantine(
                    serverKey, userKey, request.romId, request.romHash, request.slot, bytes, "size-mismatch", clock(),
                )
                saveReplicaDao.upsert(
                    (existingReplica ?: newReplica(request, serverKey, userKey)).copy(
                        syncStatus = SaveSyncStatus.QUARANTINED,
                        lastError = "quarantined: size-mismatch",
                    )
                )
                completeSession(origin, negotiation.sessionId, completed = 0, failed = 1)
                return SaveSyncOutcome.Quarantined("size-mismatch", quarantinedPath)
            }
            // Trusted known size matches — adopt, confirm, complete.
            return adoptDownload(serverKey, userKey, origin, deviceId, negotiation, operation, existingReplica, request, bytes, saveId)
        }

        // Unknown size: provenance validated, download to durable quarantine, do NOT adopt or confirm.
        // Later orchestration (post-load JNI size query) will decide whether to adopt.
        val quarantinedPath = saveContentStore.quarantine(
            serverKey, userKey, request.romId, request.romHash, request.slot, bytes, "awaiting-core-validation", clock(),
        )
        saveReplicaDao.upsert(
            (existingReplica ?: newReplica(request, serverKey, userKey)).copy(
                rommSaveId = saveId,
                serverHash = operation.serverContentHash,
                serverSizeBytes = bytes.size.toLong(),
                serverUpdatedAtEpochMs = operation.serverUpdatedAt?.toEpochMilli(),
                syncStatus = SaveSyncStatus.AWAITING_CORE_VALIDATION,
                lastError = null,
            )
        )
        // Do NOT complete the session here — later orchestration completes it after core validation.
        return SaveSyncOutcome.AwaitingCoreValidation(
            sessionId = negotiation.sessionId,
            rommSaveId = saveId,
            quarantinedPath = quarantinedPath,
            downloadedSizeBytes = bytes.size.toLong(),
            serverContentHash = operation.serverContentHash,
            emulator = operation.emulator,
        )
    }

    private suspend fun adoptDownload(
        serverKey: String,
        userKey: String,
        origin: String,
        deviceId: String,
        negotiation: SyncNegotiateInfo,
        operation: SyncOperation,
        existingReplica: SaveReplicaEntity?,
        request: SaveSyncRequest,
        bytes: ByteArray,
        saveId: Long,
    ): SaveSyncOutcome {
        saveContentStore.writeLocalAtomically(serverKey, userKey, request.romId, request.romHash, request.slot, bytes)
        val now = clock()
        saveReplicaDao.upsert(
            (existingReplica ?: newReplica(request, serverKey, userKey)).copy(
                localHash = sha256Hex(bytes),
                localSizeBytes = bytes.size.toLong(),
                localWrittenAtEpochMs = now,
                rommSaveId = saveId,
                serverHash = operation.serverContentHash,
                serverSizeBytes = bytes.size.toLong(),
                serverUpdatedAtEpochMs = operation.serverUpdatedAt?.toEpochMilli(),
                syncStatus = SaveSyncStatus.SYNCED,
                lastError = null,
            )
        )

        val confirmed = RommSyncApi.confirmDownload(client, origin, saveId, deviceId) is SaveConfirmResult.Success
        completeSession(origin, negotiation.sessionId, completed = 1, failed = 0)
        return SaveSyncOutcome.Downloaded(negotiation.sessionId, saveId, bytes.size.toLong(), confirmed)
    }

    private suspend fun handleUploadQueue(
        request: SaveSyncRequest,
        serverKey: String,
        userKey: String,
        origin: String,
        deviceId: String,
        negotiation: SyncNegotiateInfo,
        operation: SyncOperation,
        existingReplica: SaveReplicaEntity?,
        localBytes: ByteArray?,
    ): SaveSyncOutcome {
        val generation = existingReplica?.localWrittenAtEpochMs
        if (localBytes == null || generation == null) {
            // The server negotiated "upload" but this device has no local save on record at all —
            // there is nothing durable to queue for upload. This is NOT necessarily an error: it is
            // exactly the "first sync" scenario (a cloud save already exists — e.g. uploaded from
            // another device or the web UI — but this device has never downloaded it). Rather than
            // failing outright on the bad assumption that a local baseline must already exist,
            // fall back to treating the server's copy as authoritative: if the server told us which
            // save this scope maps to (operation.saveId), download and adopt it exactly like a
            // negotiated DOWNLOAD action would (provenance + exact-size gates still apply).
            val saveId = operation.saveId
            if (saveId == null) {
                // Truly nothing anywhere for this scope (no local, no addressable server save) —
                // nothing to reconcile. Report zero completed/failed, matching the "no matching
                // operation" branch above.
                completeSession(origin, negotiation.sessionId, completed = 0, failed = 0)
                return SaveSyncOutcome.NoOpSynced(negotiation.sessionId)
            }
            val downloadOperation = operation.copy(action = SyncAction.DOWNLOAD)
            return handleDownload(request, serverKey, userKey, origin, deviceId, negotiation, downloadOperation, existingReplica)
        }

        // Skip redundant upload when local bytes already match the server's save hash (issue #13).
        val serverHash = operation.serverContentHash
        if (serverHash != null &&
            com.romm.androidtv.emulation.model.md5Hex(localBytes).equals(serverHash, ignoreCase = true)
        ) {
            saveReplicaDao.upsert(
                mergeAgreedMetadata(existingReplica, request, serverKey, userKey, operation, localBytes)
            )
            completeSession(origin, negotiation.sessionId, completed = 1, failed = 0)
            return SaveSyncOutcome.NoOpSynced(negotiation.sessionId)
        }

        // Idempotent resume (section 11.4 dedupe rule): drop any queued operation for an older
        // generation of this scope, then reuse an already-queued one for the current generation
        // rather than inserting a duplicate.
        pendingOperationDao.deleteStaleForScope(
            serverKey, userKey, request.romId, request.romHash, request.slot,
            PendingOperationType.UPLOAD, olderThanLocalGenerationEpochMs = generation,
        )
        val active = pendingOperationDao.findActiveByScope(
            serverKey, userKey, request.romId, request.romHash, request.slot, PendingOperationType.UPLOAD,
        )
        val pendingId = active.firstOrNull { it.localGenerationEpochMs == generation }?.id ?: run {
            val now = clock()
            pendingOperationDao.insert(
                PendingOperationEntity(
                    serverKey = serverKey,
                    userKey = userKey,
                    romId = request.romId,
                    romHash = request.romHash,
                    slot = request.slot,
                    operationType = PendingOperationType.UPLOAD,
                    localGenerationEpochMs = generation,
                    status = PendingOperationStatus.PENDING,
                    createdAtEpochMs = now,
                    updatedAtEpochMs = now,
                )
            )
        }

        saveReplicaDao.upsert(existingReplica.copy(syncStatus = SaveSyncStatus.PENDING_UPLOAD, lastError = null))
        completeSession(origin, negotiation.sessionId, completed = 1, failed = 0)
        onOperationQueued()
        return SaveSyncOutcome.UploadQueued(negotiation.sessionId, pendingId)
    }

    // ---- SaveSyncCoordinatorInternal implementation (DAO access facade) ----

    override suspend fun findReplicaByScope(
        serverKey: String,
        userKey: String,
        romId: Long,
        romHash: String,
        slot: String,
    ): SaveReplicaEntity? = saveReplicaDao.findByScope(serverKey, userKey, romId, romHash, slot)

    override suspend fun resolveConflict(request: ResolveConflictRequest): ConflictResolutionResult {
        // Kiosk demos never upload/download saves; resolve to a benign no-op.
        if (sessionStore.isKioskSession(request.serverOrigin)) {
            return ConflictResolutionResult.Success(request.choice, null, null, null)
        }
        // Use the original domain SyncOperation when available (preserves full serverContentHash
        // and serverUpdatedAt end-to-end). Fall back to reconstructed operation for backward compat.
        val operation = request.operation ?: SyncOperation(
            action = SyncAction.CONFLICT,
            romId = request.romId,
            saveId = request.serverSaveId,
            fileName = request.fileName ?: "autosave.srm",
            slot = request.serverSlot ?: request.slot,
            emulator = request.serverEmulator,
            reason = request.reason,
            serverUpdatedAt = null,
            serverContentHash = null,
        )

        val localEntity = saveReplicaDao.findByScope(
            extractServerKey(request.serverOrigin),
            request.username,
            request.romId,
            request.romHash,
            request.slot,
        ) ?: return ConflictResolutionResult.Failure(
            RommApiError.PARSE_ERROR,
            reason = "no-local-replica: cannot resolve conflict without local save replica",
        )

        return when (request.choice) {
            ConflictChoice.KEEP_LOCAL -> resolver.resolveKeepLocal(
                sessionId = request.sessionId,
                serverOrigin = request.serverOrigin,
                username = request.username,
                localEntity = localEntity,
                operation = operation,
                localFileName = request.fileName ?: "autosave.srm",
            )
            ConflictChoice.KEEP_SERVER -> resolver.resolveKeepServer(
                sessionId = request.sessionId,
                serverOrigin = request.serverOrigin,
                username = request.username,
                localEntity = localEntity,
                operation = operation,
            )
        }
    }

    // ---- Private helpers ----

    private fun mergeAgreedMetadata(
        existingReplica: SaveReplicaEntity?,
        request: SaveSyncRequest,
        serverKey: String,
        userKey: String,
        operation: SyncOperation,
        localBytes: ByteArray?,
    ): SaveReplicaEntity {
        val base = existingReplica ?: newReplica(request, serverKey, userKey)
        return base.copy(
            localHash = existingReplica?.localHash ?: localBytes?.let(::sha256Hex),
            localSizeBytes = existingReplica?.localSizeBytes ?: localBytes?.size?.toLong(),
            rommSaveId = operation.saveId ?: base.rommSaveId,
            serverHash = operation.serverContentHash ?: base.serverHash,
            serverUpdatedAtEpochMs = operation.serverUpdatedAt?.toEpochMilli() ?: base.serverUpdatedAtEpochMs,
            syncStatus = SaveSyncStatus.SYNCED,
            lastError = null,
        )
    }

    /**
     * True when the server is unreachable/unhealthy rather than the launch being blocked by a
     * definitive protocol/parse/auth outcome — i.e. the failure class that should fall back to
     * playing offline with a local save. Mirrors the upload executor's retry classification.
     */
    private fun isTransientServerOutage(error: RommApiError, httpCode: Int?): Boolean = when (error) {
        RommApiError.NETWORK_ERROR, RommApiError.TLS_ERROR -> true
        RommApiError.SERVER_ERROR -> httpCode == null || httpCode in 500..599
        else -> false
    }

    private fun newReplica(request: SaveSyncRequest, serverKey: String, userKey: String) = SaveReplicaEntity(
        serverKey = serverKey,
        userKey = userKey,
        romId = request.romId,
        romHash = request.romHash,
        slot = request.slot,
        coreId = request.coreId,
        coreBuildRevision = request.coreBuildRevision,
        expectedSramSizeBytes = request.expectedSramSizeBytes,
    )

    private suspend fun completeSession(origin: String, sessionId: Long, completed: Int, failed: Int) {
        // Best-effort: an already-applied local outcome (adopted download, queued upload, recorded
        // conflict/quarantine) is not rolled back if this call fails — it only affects the server's
        // own bookkeeping of the sync session, not local save-data safety. Log explicitly.
        when (val result = RommSyncApi.completeSyncSession(client, origin, sessionId, SyncCompleteRequest(completed, failed))) {
            is com.romm.androidtv.romm.SyncCompleteResult.Success -> Unit
            is com.romm.androidtv.romm.SyncCompleteResult.Failure ->
                Log.warning("completeSyncSession failed (non-fatal, local data safe): session=$sessionId error=${result.error} httpCode=${result.httpCode}")
        }
    }

    private companion object {
        // JVM-compatible logger: java.util.logging works in both Android and JVM unit tests.
        val Log = java.util.logging.Logger.getLogger("SaveSyncCoordinator")
    }
}
