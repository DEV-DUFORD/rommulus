package com.romm.androidtv.library.ui

import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch

/**
 * Moves the selection of a grid one move at a time. A held button repeats faster than the grid
 * can show new rows, and moves that overlap would scroll it back and forth.
 *
 * To be used from the main thread only.
 */
internal class GridMover(private val scope: CoroutineScope) {
    /** Where the move that is going on ends, or null if there is none. */
    private var target: Int? = null

    /**
     * Moves from the card at [from] to its [neighbor], or on from there if a move is going on.
     * A repeat of a held button is dropped then, as another one follows; a new press never is.
     *
     * @param moveTo shows and selects the card at the second index, coming from the first
     * @return false if there is no neighbor, which leaves the press to Compose
     */
    fun move(
        from: Int,
        isRepeat: Boolean,
        neighbor: (Int) -> Int?,
        moveTo: suspend (from: Int, to: Int) -> Unit,
    ): Boolean {
        val current = target
        if (current != null) {
            if (!isRepeat) target = neighbor(current) ?: current
            return true
        }
        target = neighbor(from) ?: return false
        scope.launch {
            try {
                var reached = from
                while (true) {
                    val next = target
                    if (next == null || next == reached) break
                    moveTo(reached, next)
                    reached = next
                }
            } finally {
                target = null
            }
        }
        return true
    }
}

/** Lets Up and Down on a D-pad move from the card at [index] to the nearest one of the next row. */
internal fun Modifier.moveInGrid(
    mover: GridMover,
    index: Int,
    placed: List<PlacedCover>,
    gridState: LazyGridState,
    focusRequesterAt: (Int) -> FocusRequester?,
): Modifier = onPreviewKeyEvent { event ->
    val moveDown = event.key == Key.DirectionDown
    val moveUp = event.key == Key.DirectionUp
    if (event.type != KeyEventType.KeyDown || (!moveDown && !moveUp)) return@onPreviewKeyEvent false
    mover.move(
        from = index,
        isRepeat = event.nativeKeyEvent.repeatCount > 0,
        neighbor = { positionalGridNeighbor(it, placed, moveDown) },
        moveTo = { from, to -> gridState.select(to, from, focusRequesterAt) },
    )
}

/**
 * Selects the card at [index]. If it isn't on screen, the grid first scrolls to show it where the
 * card at [from] is, so that the selection stays in place while the rows move.
 */
private suspend fun LazyGridState.select(index: Int, from: Int, focusRequesterAt: (Int) -> FocusRequester?) {
    val visible = layoutInfo.visibleItemsInfo
    if (visible.none { it.index == index }) {
        val top = visible.firstOrNull { it.index == from }?.offset?.y ?: 0
        scrollToItem(index, scrollOffset = -maxOf(top, 0))
        // The card is created by the scroll. Wait for it to attach before asking for focus.
        withFrameNanos { }
        withFrameNanos { }
    }
    try {
        focusRequesterAt(index)?.requestFocus()
    } catch (_: IllegalStateException) {
        // Not attached yet on this frame; retry once after layout.
        withFrameNanos { }
        runCatching { focusRequesterAt(index)?.requestFocus() }
    }
}
