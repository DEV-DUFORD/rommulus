package com.romm.androidtv.library.ui

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import coil.request.ImageRequest
import coil.size.Dimension
import coil.size.Size
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.first

// A shape here is a width divided by a height.

/** The shape of a card as long as nothing is known about its cover. */
internal const val POSTER_SHAPE = 2f / 3f

/** Limits for a card. A cover beyond them is still shown whole, with bars. */
private const val NARROWEST_CARD = 1f / 2f
private const val WIDEST_CARD = 3f / 2f

/** Enough for the tallest card, focused or stretched by a grid. */
private val LoadedCoverHeight = 240.dp

/** More than the time between two presses of someone who goes through a list. */
private const val FULL_COVER_DELAY_MS = 400L

/** Shapes of the covers seen so far, so that a screen shown again has its final layout at once. */
private val coverShapes = mutableStateMapOf<String, Float>()

/** The shape of the card for the cover at [coverUrl], or null until [CoverImage] has loaded it. */
internal fun coverShape(coverUrl: String?): Float? = coverUrl?.let { coverShapes[it] }

/** [coverShape] for a single card, which is composed again only when its own cover becomes known. */
@Composable
internal fun rememberCoverShape(coverUrl: String?): Float? =
    remember(coverUrl) { derivedStateOf { coverShape(coverUrl) } }.value

/** The shape of the card for a cover of this size, or null if the size isn't known. */
internal fun coverShape(width: Int, height: Int): Float? =
    if (width <= 0 || height <= 0) null else (width.toFloat() / height).coerceIn(NARROWEST_CARD, WIDEST_CARD)

/**
 * A whole cover. Makes its shape known to [coverShape].
 *
 * Full covers can take a megabyte each, too much to load for every game that the user scrolls
 * past. The one at [smallCoverUrl] is shown until the full one is loaded, which starts once the
 * card has been there for [FULL_COVER_DELAY_MS] and its grid is [atRest].
 */
@Composable
internal fun CoverImage(
    coverUrl: String,
    contentDescription: String?,
    smallCoverUrl: String? = null,
    atRest: State<Boolean>? = null,
) {
    var loadsFullCover by remember(coverUrl) { mutableStateOf(smallCoverUrl == null) }
    var showsFullCover by remember(coverUrl) { mutableStateOf(false) }
    LaunchedEffect(coverUrl, atRest) {
        delay(FULL_COVER_DELAY_MS)
        if (atRest != null) snapshotFlow { atRest.value }.first { it }
        loadsFullCover = true
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .semantics {
                contentDescription?.let { this.contentDescription = it }
                role = Role.Image
            },
    ) {
        if (smallCoverUrl != null && !showsFullCover) {
            LoadedImage(smallCoverUrl) { width, height -> addCoverShape(coverUrl, width, height) }
        }
        if (loadsFullCover) {
            LoadedImage(coverUrl) { width, height ->
                addCoverShape(coverUrl, width, height)
                showsFullCover = true
            }
        }
    }
}

/** Whether [gridState] hasn't been scrolled for [FULL_COVER_DELAY_MS]. */
@Composable
internal fun rememberAtRest(gridState: LazyGridState): State<Boolean> = produceState(false, gridState) {
    snapshotFlow { gridState.firstVisibleItemIndex to gridState.firstVisibleItemScrollOffset }.collectLatest {
        value = false
        delay(FULL_COVER_DELAY_MS)
        value = true
    }
}

/** Keeps the first shape: the two versions of a cover can differ by a pixel, which must not move the cards. */
private fun addCoverShape(coverUrl: String, width: Int, height: Int) {
    if (coverUrl !in coverShapes) coverShape(width, height)?.let { coverShapes[coverUrl] = it }
}

@Composable
private fun LoadedImage(url: String, onLoaded: (width: Int, height: Int) -> Unit) {
    val context = LocalContext.current
    val heightPx = with(LocalDensity.current) { LoadedCoverHeight.roundToPx() }
    // Not left to the size of the card: that changes once the cover's shape is known, and a
    // cover loaded for a narrower card would be blurry then.
    val request = remember(context, url, heightPx) {
        ImageRequest.Builder(context)
            .data(url)
            .size(Size(Dimension.Undefined, Dimension(heightPx)))
            .build()
    }
    AsyncImage(
        model = request,
        contentDescription = null,
        modifier = Modifier.fillMaxSize(),
        contentScale = ContentScale.Fit,
        onSuccess = { state ->
            val image = state.result.drawable
            onLoaded(image.intrinsicWidth, image.intrinsicHeight)
        },
    )
}
