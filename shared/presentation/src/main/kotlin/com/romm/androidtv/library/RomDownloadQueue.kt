package com.romm.androidtv.library

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

/** Metadata describing a ROM queued for background offline download. */
data class RomDownloadRequest(
    val romId: Long,
    val title: String,
    val platformDisplayName: String,
    val platformSlug: String,
    val coverUrl: String? = null,
)

/** Per-item lifecycle state inside [RomDownloadQueue]. */
sealed interface RomDownloadStatus {
    data object Queued : RomDownloadStatus

    data class Downloading(
        val bytesDownloaded: Long = 0L,
        val totalBytes: Long? = null,
    ) : RomDownloadStatus {
        val fraction: Float?
            get() = totalBytes?.takeIf { it > 0L }?.let { total ->
                (bytesDownloaded.toFloat() / total.toFloat()).coerceIn(0f, 1f)
            }

        val percent: Int?
            get() = fraction?.let { (it * 100f).toInt().coerceIn(0, 100) }
    }

    data class Failed(val message: String) : RomDownloadStatus
}

/** One visible entry in the download queue (active, queued, or failed). */
data class RomDownloadItem(
    val request: RomDownloadRequest,
    val status: RomDownloadStatus,
)

/** Immutable UI snapshot emitted by [RomDownloadQueue.state]. */
data class RomDownloadQueueSnapshot(
    val items: List<RomDownloadItem> = emptyList(),
    val completedVersion: Int = 0,
) {
    /** Count of items currently downloading or waiting in the queue. */
    val activeCount: Int
        get() = items.count {
            it.status is RomDownloadStatus.Queued || it.status is RomDownloadStatus.Downloading
        }

    fun itemFor(romId: Long): RomDownloadItem? =
        items.firstOrNull { it.request.romId == romId }

    fun statusFor(romId: Long): RomDownloadStatus? =
        itemFor(romId)?.status

    fun isQueuedOrDownloading(romId: Long): Boolean =
        when (statusFor(romId)) {
            is RomDownloadStatus.Queued, is RomDownloadStatus.Downloading -> true
            else -> false
        }
}

/** Result returned by the platform downloader seam for one ROM. */
sealed interface RomDownloadOutcome {
    data object Downloaded : RomDownloadOutcome
    data class Failed(val message: String) : RomDownloadOutcome
    data object Cancelled : RomDownloadOutcome
}

/**
 * Platform-neutral sequential ROM download queue shared by Android and Desktop.
 *
 * Downloads run one at a time so bandwidth and disk-space checks stay deterministic.
 * Duplicate enqueues for an already queued/downloading ROM are ignored; retrying a
 * failed ROM replaces the failed entry and re-queues it. Cooperative cancellation
 * cancels the active download job and lets subsequent queued items proceed.
 */
class RomDownloadQueue(
    private val scope: CoroutineScope,
    private val downloader: suspend (
        romId: Long,
        onProgress: (bytesDownloaded: Long, totalBytes: Long?) -> Unit,
    ) -> RomDownloadOutcome,
    private val onRomDownloaded: (Long) -> Unit = {},
) {
    private val lock = Any()
    private val items = mutableListOf<RomDownloadItem>()
    private var completedVersion: Int = 0
    private var workerJob: Job? = null
    private var activeRomId: Long? = null
    private var activeItemJob: Job? = null
    private var activeCompletion: CompletableDeferred<Unit>? = null

    private val _state = MutableStateFlow(RomDownloadQueueSnapshot())
    val state: StateFlow<RomDownloadQueueSnapshot> = _state.asStateFlow()

    /**
     * Adds [request] to the download queue. Returns `true` if newly queued (or retried from
     * [RomDownloadStatus.Failed]), or `false` if already queued/downloading.
     */
    fun enqueue(request: RomDownloadRequest): Boolean = enqueueAll(listOf(request)) > 0

    /**
     * Enqueues [requests] in order, skipping any ROM already queued or downloading.
     * Returns the number of items newly added to the queue.
     */
    fun enqueueAll(requests: Collection<RomDownloadRequest>): Int {
        var added = 0
        var shouldStartWorker = false
        synchronized(lock) {
            for (request in requests) {
                val existingIndex = items.indexOfFirst { it.request.romId == request.romId }
                if (existingIndex >= 0) {
                    val existing = items[existingIndex]
                    if (existing.status is RomDownloadStatus.Failed) {
                        items.removeAt(existingIndex)
                        items.add(RomDownloadItem(request, RomDownloadStatus.Queued))
                        added++
                    }
                } else {
                    items.add(RomDownloadItem(request, RomDownloadStatus.Queued))
                    added++
                }
            }
            if (added > 0) {
                publishLocked()
                if (workerJob?.isActive != true) {
                    shouldStartWorker = true
                }
            }
        }
        if (shouldStartWorker) {
            startWorker()
        }
        return added
    }

    /**
     * Cancels a queued/downloading ROM, or dismisses a failed ROM entry from the queue.
     */
    fun cancel(romId: Long) {
        val jobToCancel: Job?
        synchronized(lock) {
            val idx = items.indexOfFirst { it.request.romId == romId }
            if (idx < 0) return
            val isRunning = activeRomId == romId
            items.removeAt(idx)
            jobToCancel = if (isRunning) activeItemJob else null
            publishLocked()
        }
        jobToCancel?.cancel()
    }

    /**
     * Cancels the currently downloading item and removes all queued items.
     */
    fun cancelAll() {
        val jobToCancel: Job?
        synchronized(lock) {
            items.removeAll {
                it.status is RomDownloadStatus.Queued || it.status is RomDownloadStatus.Downloading
            }
            jobToCancel = activeItemJob
            publishLocked()
        }
        jobToCancel?.cancel()
    }

    /** Clears all failed entries without disturbing active or queued downloads. */
    fun clearFailed() {
        synchronized(lock) {
            if (items.removeAll { it.status is RomDownloadStatus.Failed }) {
                publishLocked()
            }
        }
    }

    /**
     * Called before launching a game via Play so we never download the same ROM twice:
     * - If [romId] is currently downloading, waits for the active download to finish/cancel.
     * - If [romId] is waiting in the queue (not yet started), removes it from the queue
     *   immediately so the Play flow can stage it right away.
     */
    suspend fun awaitIfDownloadingOrCancelQueued(romId: Long) {
        val deferredToAwait: CompletableDeferred<Unit>?
        synchronized(lock) {
            if (activeRomId == romId) {
                deferredToAwait = activeCompletion
            } else {
                deferredToAwait = null
                val idx = items.indexOfFirst {
                    it.request.romId == romId && it.status is RomDownloadStatus.Queued
                }
                if (idx >= 0) {
                    items.removeAt(idx)
                    publishLocked()
                }
            }
        }
        deferredToAwait?.await()
    }

    private fun startWorker() {
        synchronized(lock) {
            if (workerJob?.isActive == true) return
            workerJob = scope.launch { drainLoop() }
        }
    }

    private suspend fun drainLoop() {
        while (true) {
            val next: RomDownloadItem
            val completion = CompletableDeferred<Unit>()
            synchronized(lock) {
                val idx = items.indexOfFirst { it.status is RomDownloadStatus.Queued }
                if (idx < 0) {
                    activeRomId = null
                    activeItemJob = null
                    activeCompletion = null
                    workerJob = null
                    return
                }
                next = items[idx]
                items[idx] = next.copy(status = RomDownloadStatus.Downloading())
                activeRomId = next.request.romId
                activeCompletion = completion
                publishLocked()
            }

            val romId = next.request.romId
            var outcome: RomDownloadOutcome = RomDownloadOutcome.Cancelled
            var lastReportedBytes = -1L
            var lastReportedPercent = -1
            var lastReportedTotal: Long? = null

            val itemJob = scope.launch {
                outcome = try {
                    downloader(romId) { bytes, total ->
                        val nextPercent = total?.takeIf { it > 0L }
                            ?.let { ((bytes.toFloat() / it.toFloat()) * 100f).toInt().coerceIn(0, 100) }
                        val significantChange = lastReportedBytes < 0L ||
                            total != lastReportedTotal ||
                            (nextPercent != null && nextPercent != lastReportedPercent) ||
                            (bytes - lastReportedBytes) >= PROGRESS_BYTE_STEP
                        if (significantChange) {
                            lastReportedBytes = bytes
                            lastReportedTotal = total
                            if (nextPercent != null) lastReportedPercent = nextPercent
                            updateProgress(romId, bytes, total)
                        }
                    }
                } catch (_: CancellationException) {
                    RomDownloadOutcome.Cancelled
                } catch (t: Throwable) {
                    RomDownloadOutcome.Failed(t.message ?: "Download failed.")
                }
            }

            var cancelledBeforeAssign = false
            synchronized(lock) {
                if (items.none { it.request.romId == romId && it.status is RomDownloadStatus.Downloading }) {
                    cancelledBeforeAssign = true
                } else {
                    activeItemJob = itemJob
                }
            }
            if (cancelledBeforeAssign) {
                itemJob.cancel()
            }

            itemJob.join()

            var downloaded = false
            synchronized(lock) {
                activeRomId = null
                activeItemJob = null
                activeCompletion = null
                val idx = items.indexOfFirst { it.request.romId == romId }
                if (idx >= 0) {
                    when (val result = outcome) {
                        RomDownloadOutcome.Downloaded -> {
                            items.removeAt(idx)
                            completedVersion++
                            downloaded = true
                        }
                        RomDownloadOutcome.Cancelled -> {
                            items.removeAt(idx)
                        }
                        is RomDownloadOutcome.Failed -> {
                            items[idx] = items[idx].copy(status = RomDownloadStatus.Failed(result.message))
                        }
                    }
                    publishLocked()
                }
            }
            completion.complete(Unit)
            if (downloaded) {
                onRomDownloaded(romId)
            }
        }
    }

    private fun updateProgress(romId: Long, bytesDownloaded: Long, totalBytes: Long?) {
        synchronized(lock) {
            val idx = items.indexOfFirst {
                it.request.romId == romId && it.status is RomDownloadStatus.Downloading
            }
            if (idx >= 0) {
                items[idx] = items[idx].copy(
                    status = RomDownloadStatus.Downloading(
                        bytesDownloaded = bytesDownloaded.coerceAtLeast(0L),
                        totalBytes = totalBytes?.takeIf { it > 0L },
                    ),
                )
                publishLocked()
            }
        }
    }

    private fun publishLocked() {
        _state.value = RomDownloadQueueSnapshot(
            items = items.toList(),
            completedVersion = completedVersion,
        )
    }

    companion object {
        private const val PROGRESS_BYTE_STEP = 256L * 1024L
    }
}
