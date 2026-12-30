package com.romm.androidtv.library.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Dp
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.math.sqrt
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.conflate

/** Covers at the start of a grid that stand for those not loaded yet. */
private const val TYPICAL_COVERS = 12

/** How much taller than a poster of the same area a row should be. Rows then come out at the size posters had. */
private const val ROW_STRETCH = 1.1f

private const val COVERS_UPDATE_MS = 150L

/** Where a cover is in a grid, in pixels. [span] is its [width] with the space up to the next cover. */
data class PlacedCover(val row: Int, val left: Int, val width: Int, val height: Int, val span: Int)

/**
 * Fills the rows of a grid with covers of these shapes. Those in a row share a height, near
 * [rowHeight], at which the row is exactly [gridWidth] wide. The last row may be shorter.
 */
internal fun placeCovers(shapes: List<Float>, gridWidth: Int, spacing: Int, rowHeight: Float): List<PlacedCover> {
    val placed = ArrayList<PlacedCover>(shapes.size)
    var row = 0
    var heightAbove = rowHeight
    while (placed.size < shapes.size) {
        val first = placed.size
        var end = first + 1
        var shapesInRow = shapes[first]
        var height = gridWidth / shapesInRow
        // One more cover makes the row lower. Stops where the height is nearest to the wanted one.
        while (height > rowHeight && end < shapes.size) {
            val nextHeight = (gridWidth - spacing * (end - first)) / (shapesInRow + shapes[end])
            if (nextHeight <= 0 || height / rowHeight < rowHeight / nextHeight) break
            shapesInRow += shapes[end]
            height = nextHeight
            end++
        }
        val isLastRow = end == shapes.size
        if (isLastRow) height = minOf(height, heightAbove)
        var left = 0f
        for (index in first until end) {
            val right = left + shapes[index] * height
            val next = if (index == end - 1 && !isLastRow) gridWidth.toFloat() else right + spacing
            val start = left.roundToInt()
            placed += PlacedCover(
                row = row,
                left = start,
                width = right.roundToInt() - start,
                height = height.roundToInt(),
                span = (next.roundToInt().coerceAtMost(gridWidth) - start).coerceAtLeast(1),
            )
            left = next
        }
        heightAbove = height
        row++
    }
    return placed
}

/**
 * [placeCovers] for a grid [gridWidth] pixels wide, updated as covers become known. A row takes
 * about as much of the screen as one of posters that are [posterWidth] wide.
 *
 * Every update composes the whole grid again. While the user scrolls, the covers of a row load
 * one after the other, so updates are [COVERS_UPDATE_MS] apart to take them together.
 */
@Composable
internal fun rememberPlacedCovers(
    coverUrls: List<String?>,
    gridWidth: Int,
    spacing: Dp,
    posterWidth: Dp,
): List<PlacedCover> {
    val density = LocalDensity.current
    fun place(shapes: List<Float?>): List<PlacedCover> {
        val typical = typicalShape(shapes.take(TYPICAL_COVERS).filterNotNull())
        return with(density) {
            placeCovers(
                shapes = shapes.map { it ?: typical },
                gridWidth = gridWidth,
                spacing = spacing.roundToPx(),
                rowHeight = ROW_STRETCH * posterWidth.toPx() / sqrt(POSTER_SHAPE * typical),
            )
        }
    }

    var placed by remember(coverUrls, gridWidth, spacing, posterWidth, density) {
        mutableStateOf(Snapshot.withoutReadObservation { place(coverUrls.map(::coverShape)) })
    }
    LaunchedEffect(coverUrls, gridWidth, spacing, posterWidth, density) {
        snapshotFlow { coverUrls.map(::coverShape) }.conflate().collect { shapes ->
            placed = place(shapes)
            delay(COVERS_UPDATE_MS)
        }
    }
    return placed
}

/** The shape in the middle, which is that of most covers of a platform. */
internal fun typicalShape(shapes: List<Float>): Float = shapes.sorted().getOrNull(shapes.size / 2) ?: POSTER_SHAPE

/**
 * Returns the item above or below [currentIndex] in a grid: the one whose middle is nearest.
 * Keeping this calculation independent of Compose makes vertical D-pad movement deterministic
 * when the destination row has not yet been composed.
 */
internal fun positionalGridNeighbor(currentIndex: Int, placed: List<PlacedCover>, moveDown: Boolean): Int? {
    val current = placed.getOrNull(currentIndex) ?: return null
    val step = if (moveDown) 1 else -1
    return generateSequence(currentIndex + step) { it + step }
        .takeWhile { it in placed.indices && abs(placed[it].row - current.row) <= 1 }
        .filter { placed[it].row != current.row }
        .minByOrNull { abs(placed[it].middle - current.middle) }
}

private val PlacedCover.middle: Float get() = left + width / 2f
