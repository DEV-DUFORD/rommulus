package com.romm.androidtv.library.ui

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

/** A grid of one column with ten cards, in which a move takes 100 ms. */
@OptIn(ExperimentalCoroutinesApi::class)
class GridMoverTest {
    private val moves = mutableListOf<Pair<Int, Int>>()

    private fun GridMover.down(from: Int, isRepeat: Boolean = false) = move(
        from = from,
        isRepeat = isRepeat,
        neighbor = { (it + 1).takeIf { next -> next < 10 } },
        moveTo = { start, end ->
            delay(100)
            moves += start to end
        },
    )

    private fun TestScope.wait(milliseconds: Long) = advanceTimeBy(milliseconds)

    @Test
    fun `a press moves to the neighbor`() = runTest {
        assertThat(GridMover(this).down(from = 3)).isTrue()
        advanceUntilIdle()
        assertThat(moves).containsExactly(3 to 4)
    }

    @Test
    fun `repeats of a held button don't pile up`() = runTest {
        val mover = GridMover(this)
        mover.down(from = 3)
        repeat(3) {
            wait(20)
            assertThat(mover.down(from = 3, isRepeat = true)).isTrue()
        }
        advanceUntilIdle()
        assertThat(moves).containsExactly(3 to 4)

        mover.down(from = 4, isRepeat = true)
        advanceUntilIdle()
        assertThat(moves).containsExactly(3 to 4, 4 to 5)
    }

    @Test
    fun `quick presses during a move are all carried out`() = runTest {
        val mover = GridMover(this)
        mover.down(from = 3)
        wait(20)
        mover.down(from = 3)
        mover.down(from = 3)
        advanceUntilIdle()
        assertThat(moves.first()).isEqualTo(3 to 4)
        assertThat(moves.last().second).isEqualTo(6)
    }

    @Test
    fun `without a neighbor the press is left to Compose`() = runTest {
        assertThat(GridMover(this).down(from = 9)).isFalse()
        advanceUntilIdle()
        assertThat(moves).isEmpty()
    }

    @Test
    fun `a press at the last row during a move stays there`() = runTest {
        val mover = GridMover(this)
        mover.down(from = 8)
        wait(20)
        assertThat(mover.down(from = 8)).isTrue()
        advanceUntilIdle()
        assertThat(moves).containsExactly(8 to 9)
    }

    @Test
    fun `a move that was interrupted doesn't block the next one`() = runTest {
        val mover = GridMover(this)
        mover.move(from = 1, isRepeat = false, neighbor = { it + 1 }) { _, _ -> throw CancellationException() }
        advanceUntilIdle()
        mover.down(from = 1)
        advanceUntilIdle()
        assertThat(moves).containsExactly(1 to 2)
    }
}
