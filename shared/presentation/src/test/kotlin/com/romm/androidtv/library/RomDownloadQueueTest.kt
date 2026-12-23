package com.romm.androidtv.library

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

@OptIn(ExperimentalCoroutinesApi::class)
class RomDownloadQueueTest {

    private fun req(id: Long) = RomDownloadRequest(
        romId = id,
        title = "Game $id",
        platformDisplayName = "SNES",
        platformSlug = "snes",
    )

    @Test
    fun `downloads queued ROMs sequentially and deduplicates active requests`() = runTest {
        val started = mutableListOf<Long>()
        val gates = mapOf(
            1L to CompletableDeferred<RomDownloadOutcome>(),
            2L to CompletableDeferred<RomDownloadOutcome>(),
        )
        val completed = mutableListOf<Long>()

        val queue = RomDownloadQueue(
            scope = this,
            downloader = { romId, onProgress ->
                started += romId
                onProgress(500L, 1000L)
                gates.getValue(romId).await()
            },
            onRomDownloaded = { completed += it },
        )

        assertThat(queue.enqueueAll(listOf(req(1), req(2), req(1)))).isEqualTo(2)
        advanceUntilIdle()

        assertThat(started).containsExactly(1L)
        val snap1 = queue.state.value
        assertThat(snap1.activeCount).isEqualTo(2)
        assertThat(snap1.statusFor(1L)).isEqualTo(RomDownloadStatus.Downloading(500L, 1000L))
        assertThat((snap1.statusFor(1L) as RomDownloadStatus.Downloading).percent).isEqualTo(50)
        assertThat(snap1.statusFor(2L)).isEqualTo(RomDownloadStatus.Queued)

        // Duplicate enqueue while downloading/queued is ignored.
        assertThat(queue.enqueue(req(1))).isFalse()
        assertThat(queue.enqueue(req(2))).isFalse()

        gates.getValue(1L).complete(RomDownloadOutcome.Downloaded)
        advanceUntilIdle()

        assertThat(started).containsExactly(1L, 2L)
        assertThat(completed).containsExactly(1L)
        assertThat(queue.state.value.completedVersion).isEqualTo(1)
        assertThat(queue.state.value.statusFor(2L)).isEqualTo(RomDownloadStatus.Downloading(500L, 1000L))

        gates.getValue(2L).complete(RomDownloadOutcome.Downloaded)
        advanceUntilIdle()

        assertThat(completed).containsExactly(1L, 2L)
        assertThat(queue.state.value.items).isEmpty()
        assertThat(queue.state.value.completedVersion).isEqualTo(2)
    }

    @Test
    fun `cancelling active download lets next queued item proceed`() = runTest {
        val gate1 = CompletableDeferred<RomDownloadOutcome>()
        val gate2 = CompletableDeferred<RomDownloadOutcome>()
        val completed = mutableListOf<Long>()

        val queue = RomDownloadQueue(
            scope = this,
            downloader = { romId, _ ->
                if (romId == 1L) gate1.await() else gate2.await()
            },
            onRomDownloaded = { completed += it },
        )

        queue.enqueueAll(listOf(req(1), req(2)))
        advanceUntilIdle()

        queue.cancel(1L)
        advanceUntilIdle()

        assertThat(queue.state.value.statusFor(1L)).isNull()
        assertThat(queue.state.value.statusFor(2L)).isInstanceOf(RomDownloadStatus.Downloading::class.java)

        gate2.complete(RomDownloadOutcome.Downloaded)
        advanceUntilIdle()

        assertThat(completed).containsExactly(2L)
        assertThat(queue.state.value.items).isEmpty()
    }

    @Test
    fun `failed download stays visible until retried or dismissed`() = runTest {
        var attempt = 0
        val queue = RomDownloadQueue(
            scope = this,
            downloader = { _, _ ->
                attempt++
                if (attempt == 1) RomDownloadOutcome.Failed("Not enough storage")
                else RomDownloadOutcome.Downloaded
            },
        )

        queue.enqueue(req(10))
        advanceUntilIdle()

        assertThat(queue.state.value.statusFor(10L))
            .isEqualTo(RomDownloadStatus.Failed("Not enough storage"))
        assertThat(queue.state.value.activeCount).isEqualTo(0)

        // Retrying replaces the failed item and downloads cleanly.
        assertThat(queue.enqueue(req(10))).isTrue()
        advanceUntilIdle()

        assertThat(queue.state.value.items).isEmpty()
        assertThat(queue.state.value.completedVersion).isEqualTo(1)
    }

    @Test
    fun `awaitIfDownloadingOrCancelQueued awaits active download and removes queued item`() = runTest {
        val gate1 = CompletableDeferred<RomDownloadOutcome>()
        val started = mutableListOf<Long>()

        val queue = RomDownloadQueue(
            scope = this,
            downloader = { romId, _ ->
                started += romId
                gate1.await()
            },
        )

        queue.enqueueAll(listOf(req(1), req(2)))
        advanceUntilIdle()

        // ROM 2 is still queued — should be removed immediately so Play can stage it directly.
        queue.awaitIfDownloadingOrCancelQueued(2L)
        assertThat(queue.state.value.statusFor(2L)).isNull()

        // ROM 1 is downloading — should wait until ROM 1 finishes.
        var resumed = false
        val waiter = launch {
            queue.awaitIfDownloadingOrCancelQueued(1L)
            resumed = true
        }
        advanceUntilIdle()
        assertThat(resumed).isFalse()

        gate1.complete(RomDownloadOutcome.Downloaded)
        advanceUntilIdle()
        waiter.join()

        assertThat(resumed).isTrue()
        assertThat(started).containsExactly(1L)
    }

    @Test
    fun `cancelAll stops active download and clears queued entries`() = runTest {
        val gate = CompletableDeferred<RomDownloadOutcome>()
        val queue = RomDownloadQueue(
            scope = this,
            downloader = { _, _ -> gate.await() },
        )

        queue.enqueueAll(listOf(req(1), req(2), req(3)))
        advanceUntilIdle()
        assertThat(queue.state.value.activeCount).isEqualTo(3)

        queue.cancelAll()
        advanceUntilIdle()
        assertThat(queue.state.value.items).isEmpty()
    }
}
