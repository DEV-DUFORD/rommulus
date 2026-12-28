package com.romm.androidtv.library.ui

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import coil.request.ImageRequest
import coil.size.Dimension
import coil.size.Size

// A shape here is a width divided by a height.

/** The shape of a card as long as nothing is known about its cover. */
internal const val POSTER_SHAPE = 2f / 3f

/** Limits for a card. A cover beyond them is still shown whole, with bars. */
private const val NARROWEST_CARD = 1f / 2f
private const val WIDEST_CARD = 3f / 2f

/** Enough for the tallest card, focused or stretched by a grid. */
private val LoadedCoverHeight = 240.dp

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

/** A whole cover. Makes its shape known to [coverShape]. */
@Composable
internal fun CoverImage(coverUrl: String, contentDescription: String?) {
    val context = LocalContext.current
    val heightPx = with(LocalDensity.current) { LoadedCoverHeight.roundToPx() }
    // Not left to the size of the card: that changes once the cover's shape is known, and a
    // cover loaded for a narrower card would be blurry then.
    val request = remember(context, coverUrl, heightPx) {
        ImageRequest.Builder(context)
            .data(coverUrl)
            .size(Size(Dimension.Undefined, Dimension(heightPx)))
            .build()
    }
    AsyncImage(
        model = request,
        contentDescription = contentDescription,
        modifier = Modifier.fillMaxSize(),
        contentScale = ContentScale.Fit,
        onSuccess = { state ->
            val cover = state.result.drawable
            coverShape(cover.intrinsicWidth, cover.intrinsicHeight)?.let { coverShapes[coverUrl] = it }
        },
    )
}
