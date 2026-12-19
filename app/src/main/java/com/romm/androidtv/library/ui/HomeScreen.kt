package com.romm.androidtv.library.ui

import com.romm.androidtv.R
import androidx.compose.ui.res.stringResource
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Apps
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import com.romm.androidtv.library.CollectionSummary
import com.romm.androidtv.library.HomeViewModel
import com.romm.androidtv.library.LibraryRom
import com.romm.androidtv.library.PlatformSummary
import com.romm.androidtv.library.SectionState
import com.romm.androidtv.platform.currentDeviceProfile
import com.romm.androidtv.romm.JoinableStreamSession

/** Identifies the Home shelf that opened a game-detail screen. */
enum class HomeShelf {
    CONTINUE_PLAYING,
    RECENTLY_ADDED,
    FAVORITES,
}

/** Horizontal viewport to restore after leaving a game-detail screen. */
data class HomeShelfViewport(
    val firstVisibleItemIndex: Int,
    val firstVisibleItemScrollOffset: Int,
)

/**
 * Top-level Home content: a vertically scrollable stack of horizontally
 * scrollable shelves. A shelf is omitted entirely when it has no items (e.g.
 * no favorites configured on the server) rather than rendered empty. Meant
 * to be hosted inside [LibraryScaffold]'s content slot, which owns the
 * sidebar (UI_REFACTOR.md section 7.1 — this screen previously built its own
 * Row+NavRail, which meant Platforms/Collections/Search had no sidebar at
 * all; fixed by extracting that into a shared scaffold).
 */
@Composable
fun NativeHomeScreen(
    viewModel: HomeViewModel,
    onOpenGameDetail: (Long, HomeShelf, HomeShelfViewport) -> Unit,
    joinableSessions: List<JoinableStreamSession> = emptyList(),
    onJoinStream: (JoinableStreamSession) -> Unit = {},
    restoreFocusRomId: Long? = null,
    restoreFocusShelf: HomeShelf? = null,
    restoreShelfViewport: HomeShelfViewport? = null,
    onFocusRestored: () -> Unit = {},
    modifier: Modifier = Modifier,
) {
    val uiState by viewModel.uiState.collectAsState()
    val portraitTouchLayout = currentDeviceProfile().usePortraitTouchLayout
    val homeListState = rememberLazyListState()
    val hasLiveMultiplayer = joinableSessions.isNotEmpty()

    LaunchedEffect(restoreFocusRomId, restoreFocusShelf, hasLiveMultiplayer) {
        if (restoreFocusRomId != null && restoreFocusShelf != null) {
            val indexOffset = if (hasLiveMultiplayer) 1 else 0
            homeListState.scrollToItem(restoreFocusShelf.ordinal + indexOffset)
        }
    }

    LazyColumn(
        state = homeListState,
        modifier = modifier
            .fillMaxSize()
            .background(
                Brush.verticalGradient(
                    colors = listOf(RommTvColors.StageLo.copy(alpha = 0.35f), RommTvColors.NightHi),
                    endY = 600f,
                ),
            )
            .padding(
                top = if (portraitTouchLayout) 16.dp else 32.dp,
                start = if (portraitTouchLayout) 0.dp else 8.dp,
            ),
        // Bottom breathing room so the last shelf's title/subtitle isn't flush against
        // the screen edge once scrolled all the way down (matches the Platforms/Collections
        // grid fix — TV displays leave little/no margin for content sitting right at the edge).
        contentPadding = PaddingValues(bottom = 24.dp),
    ) {
        if (hasLiveMultiplayer) {
            item(key = "live-multiplayer-shelf") {
                LiveMultiplayerShelf(
                    sessions = joinableSessions,
                    onJoin = onJoinStream,
                )
            }
        }
        item {
            RomShelf(
                title = stringResource(R.string.ui_continue_playing),
                state = uiState.continuePlaying,
                onRetry = viewModel::retryContinuePlaying,
                restoreFocusRomId = restoreFocusRomId.takeIf { restoreFocusShelf == HomeShelf.CONTINUE_PLAYING },
                restoreViewport = restoreShelfViewport.takeIf { restoreFocusShelf == HomeShelf.CONTINUE_PLAYING },
                onFocusRestored = onFocusRestored,
                onCardClick = { rom, viewport -> onOpenGameDetail(rom.id, HomeShelf.CONTINUE_PLAYING, viewport) },
            )
        }
        item {
            RomShelf(
                title = stringResource(R.string.ui_recently_added),
                state = uiState.recentlyAdded,
                onRetry = viewModel::retryRecentlyAdded,
                restoreFocusRomId = restoreFocusRomId.takeIf { restoreFocusShelf == HomeShelf.RECENTLY_ADDED },
                restoreViewport = restoreShelfViewport.takeIf { restoreFocusShelf == HomeShelf.RECENTLY_ADDED },
                onFocusRestored = onFocusRestored,
                onCardClick = { rom, viewport -> onOpenGameDetail(rom.id, HomeShelf.RECENTLY_ADDED, viewport) },
            )
        }
        item {
            RomShelf(
                title = stringResource(R.string.ui_favorites),
                state = uiState.favorites,
                onRetry = viewModel::retryFavorites,
                restoreFocusRomId = restoreFocusRomId.takeIf { restoreFocusShelf == HomeShelf.FAVORITES },
                restoreViewport = restoreShelfViewport.takeIf { restoreFocusShelf == HomeShelf.FAVORITES },
                onFocusRestored = onFocusRestored,
                onCardClick = { rom, viewport -> onOpenGameDetail(rom.id, HomeShelf.FAVORITES, viewport) },
            )
        }
    }
}

private val LiveMultiplayerRed = Color(0xFFEF4444)

@Composable
private fun LiveMultiplayerShelf(
    sessions: List<JoinableStreamSession>,
    onJoin: (JoinableStreamSession) -> Unit,
) {
    val portraitTouchLayout = currentDeviceProfile().usePortraitTouchLayout
    val cardWidth = if (portraitTouchLayout) 112.dp else 136.dp

    Column(modifier = Modifier.padding(bottom = 28.dp)) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.padding(start = 16.dp, bottom = 12.dp),
        ) {
            Box(
                modifier = Modifier
                    .size(10.dp)
                    .clip(CircleShape)
                    .background(LiveMultiplayerRed),
            )
            Text(
                text = stringResource(R.string.ui_live_multiplayer),
                style = MaterialTheme.typography.titleMedium,
                color = RommTvColors.TextPrimary,
            )
        }

        LazyRow(
            contentPadding = PaddingValues(horizontal = if (portraitTouchLayout) 12.dp else 16.dp),
            horizontalArrangement = Arrangement.spacedBy(if (portraitTouchLayout) 12.dp else 16.dp),
        ) {
            items(sessions, key = { "${it.platform}:${it.container}:${it.claimedAt ?: ""}" }) { session ->
                LiveMultiplayerCard(
                    session = session,
                    cardWidth = cardWidth,
                    onClick = { onJoin(session) },
                )
            }
        }
    }
}

@Composable
private fun LiveMultiplayerCard(
    session: JoinableStreamSession,
    cardWidth: Dp,
    onClick: () -> Unit,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    val title = session.romName ?: session.platformDisplayName ?: session.platform.uppercase()
    val platformLabel = session.platformDisplayName ?: session.label ?: session.platform.uppercase()
    val subtitle = if (!session.hostUsername.isNullOrBlank()) {
        stringResource(R.string.ui_join, session.hostUsername.orEmpty(), platformLabel)
    } else {
        stringResource(R.string.ui_join_2, platformLabel)
    }

    Column(
        modifier = Modifier
            .width(cardWidth)
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            ),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(2f / 3f)
                .clip(RoundedCornerShape(10.dp))
                .background(RommTvColors.NightLo)
                .border(
                    width = if (isFocused) 4.dp else 2.5.dp,
                    color = if (isFocused) Color(0xFFF87171) else LiveMultiplayerRed,
                    shape = RoundedCornerShape(10.dp),
                ),
        ) {
            if (session.coverUrl != null) {
                AsyncImage(
                    model = session.coverUrl,
                    contentDescription = title,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier.fillMaxSize(),
                )
            } else {
                Box(
                    modifier = Modifier.fillMaxSize().padding(8.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = title,
                        style = MaterialTheme.typography.bodySmall,
                        color = RommTvColors.TextSecondary,
                        maxLines = 3,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(6.dp)
                    .clip(RoundedCornerShape(4.dp))
                    .background(LiveMultiplayerRed)
                    .padding(horizontal = 6.dp, vertical = 2.dp),
            ) {
                Text(
                    text = stringResource(R.string.ui_live),
                    style = MaterialTheme.typography.labelSmall,
                    fontWeight = FontWeight.Bold,
                    color = Color.White,
                )
            }
        }
        Spacer(modifier = Modifier.height(6.dp))
        Text(
            text = title,
            style = MaterialTheme.typography.bodySmall,
            color = if (isFocused) Color(0xFFFCA5A5) else RommTvColors.TextPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
        Text(
            text = subtitle,
            style = MaterialTheme.typography.labelSmall,
            color = RommTvColors.TextSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
private fun RomShelf(
    title: String,
    state: SectionState<List<LibraryRom>>,
    onRetry: () -> Unit,
    restoreFocusRomId: Long?,
    restoreViewport: HomeShelfViewport?,
    onFocusRestored: () -> Unit,
    onCardClick: (LibraryRom, HomeShelfViewport) -> Unit,
) {
    val portraitTouchLayout = currentDeviceProfile().usePortraitTouchLayout
    val rowState = rememberLazyListState()
    val cardFocusRequesters = remember { mutableMapOf<Long, FocusRequester>() }

    // Omit the shelf entirely once we know it's empty — never render an empty row.
    if (state is SectionState.Loaded && state.data.isEmpty()) return

    Column(modifier = Modifier.padding(bottom = 28.dp)) {
        Text(
            text = title,
            style = MaterialTheme.typography.titleMedium,
            color = RommTvColors.TextPrimary,
            modifier = Modifier.padding(start = 16.dp, bottom = 12.dp),
        )

        when (state) {
            is SectionState.Loading -> ShelfPlaceholder {
                CircularProgressIndicator(color = RommTvColors.Romm500)
            }

            is SectionState.Error -> ShelfPlaceholder {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    Text(
                        text = stringResource(R.string.ui_couldnt_load, title, localizedMessage(state.error.name.lowercase().replace('_', ' '))),
                        color = RommTvColors.TextSecondary,
                        style = MaterialTheme.typography.bodySmall,
                    )
                    TextButton(onClick = onRetry, modifier = Modifier.tvButtonFocus()) {
                        Text(stringResource(R.string.ui_retry), color = RommTvColors.Romm300)
                    }
                }
            }

            is SectionState.Loaded -> {
                LaunchedEffect(restoreFocusRomId, restoreViewport, state.data) {
                    val restoreIndex = restoreFocusRomId?.let { id ->
                        state.data.indexOfFirst { it.id == id }.takeIf { it >= 0 }
                    } ?: return@LaunchedEffect
                    val viewport = restoreViewport
                    rowState.scrollToItem(
                        index = viewport?.firstVisibleItemIndex?.coerceIn(0, state.data.lastIndex) ?: restoreIndex,
                        scrollOffset = viewport?.firstVisibleItemScrollOffset ?: 0,
                    )
                    withFrameNanos { }
                    withFrameNanos { }
                    if (rowState.layoutInfo.visibleItemsInfo.none { it.index == restoreIndex }) {
                        rowState.scrollToItem(restoreIndex)
                        withFrameNanos { }
                    }
                    val requester = cardFocusRequesters[state.data[restoreIndex].id]
                        ?: return@LaunchedEffect
                    requester.requestFocus()
                    onFocusRestored()
                }
                LazyRow(
                    state = rowState,
                    contentPadding = PaddingValues(horizontal = if (portraitTouchLayout) 12.dp else 16.dp),
                    horizontalArrangement = Arrangement.spacedBy(if (portraitTouchLayout) 12.dp else 16.dp),
                ) {
                    items(state.data, key = { it.id }) { rom ->
                        val focusRequester = cardFocusRequesters.getOrPut(rom.id) { FocusRequester() }
                        DisposableEffect(rom.id, focusRequester) {
                            onDispose {
                                if (cardFocusRequesters[rom.id] === focusRequester) {
                                    cardFocusRequesters.remove(rom.id)
                                }
                            }
                        }
                        GameCard(
                            title = rom.title,
                            subtitle = rom.platformDisplayName,
                            coverUrl = rom.coverUrl,
                            modifier = Modifier.focusRequester(focusRequester),
                            onClick = {
                                onCardClick(
                                    rom,
                                    HomeShelfViewport(
                                        firstVisibleItemIndex = rowState.firstVisibleItemIndex,
                                        firstVisibleItemScrollOffset = rowState.firstVisibleItemScrollOffset,
                                    ),
                                )
                            },
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun ShelfPlaceholder(content: @Composable () -> Unit) {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .height(150.dp)
            .padding(horizontal = 16.dp),
        contentAlignment = Alignment.CenterStart,
    ) {
        content()
    }
}

/** Grid screen for platforms — tapping a tile opens [PlatformDetailScreen] (UI_REFACTOR.md section 7). */
@Composable
fun PlatformsScreen(
    state: SectionState<List<PlatformSummary>>,
    onRetry: () -> Unit,
    onOpenPlatform: (Long) -> Unit,
    modifier: Modifier = Modifier,
) {
    TileGridScreen(
        title = stringResource(R.string.ui_platforms),
        state = state,
        onRetry = onRetry,
        modifier = modifier,
        key = { it.id },
        tileContent = { platform ->
            TileCard(
                title = platform.displayName,
                subtitle = stringResource(R.string.ui_games, platform.romCount),
                // Prefer RomM's own bundled platform glyphs (matches the webapp's
                // Platforms grid), trying SVG then ICO since not every platform has
                // both on file; fall back to the metadata-provider logo (e.g. an
                // IGDB photo/wordmark) only if the server has neither.
                imageUrls = platform.iconUrlCandidates + listOfNotNull(platform.logoUrl),
                imagePadding = 20.dp,
                onClick = { onOpenPlatform(platform.id) },
            )
        },
    )
}

/** Grid screen for collections — tapping a tile opens [CollectionDetailScreen] (UI_REFACTOR.md section 7). */
@Composable
fun CollectionsScreen(
    state: SectionState<List<CollectionSummary>>,
    onRetry: () -> Unit,
    onOpenCollection: (Long) -> Unit,
    modifier: Modifier = Modifier,
) {
    TileGridScreen(
        title = stringResource(R.string.ui_collections),
        state = state,
        onRetry = onRetry,
        modifier = modifier,
        key = { it.id },
        tileContent = { collection ->
            TileCard(
                title = collection.name,
                subtitle = stringResource(R.string.ui_games, collection.romCount),
                imageUrls = listOfNotNull(collection.coverUrl),
                onClick = { onOpenCollection(collection.id) },
            )
        },
    )
}

@Composable
private fun <T> TileGridScreen(
    title: String,
    state: SectionState<List<T>>,
    onRetry: () -> Unit,
    key: (T) -> Any,
    modifier: Modifier = Modifier,
    tileContent: @Composable (T) -> Unit,
) {
    val portraitTouchLayout = currentDeviceProfile().usePortraitTouchLayout

    Column(
        modifier = modifier
            .fillMaxSize()
            .background(RommTvColors.NightHi)
            .padding(if (portraitTouchLayout) 16.dp else 24.dp),
    ) {
        Text(text = title, style = MaterialTheme.typography.headlineSmall, color = RommTvColors.TextPrimary)
        Spacer(modifier = Modifier.height(16.dp))
        when (state) {
            is SectionState.Loading -> CircularProgressIndicator(color = RommTvColors.Romm500)
            is SectionState.Error -> Column {
                Text(
                    text = stringResource(R.string.ui_couldnt_load_2, title, localizedMessage(state.error.name.lowercase().replace('_', ' '))),
                    color = RommTvColors.TextSecondary,
                )
                TextButton(onClick = onRetry, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.ui_retry), color = RommTvColors.Romm300)
                }
            }
            is SectionState.Loaded -> {
                if (state.data.isEmpty()) {
                    Text(text = stringResource(R.string.ui_nothing_here_yet), color = RommTvColors.TextSecondary)
                } else {
                    // Fixed-size cells (not chunked Rows) so a single item never stretches to
                    // claim the whole row's width (UI_REFACTOR.md section 7.1, bug 1).
                    // Bounded to the remaining Column height via weight(1f) so the grid owns
                    // its own internal scrolling — without it, the grid wasn't constrained and
                    // the last row could render partially or fully off-screen with no way to
                    // scroll it into view.
                    LazyVerticalGrid(
                        columns = GridCells.Adaptive(minSize = if (portraitTouchLayout) 128.dp else 160.dp),
                        horizontalArrangement = Arrangement.spacedBy(if (portraitTouchLayout) 12.dp else 16.dp),
                        verticalArrangement = Arrangement.spacedBy(if (portraitTouchLayout) 12.dp else 16.dp),
                        contentPadding = PaddingValues(bottom = 24.dp),
                        modifier = Modifier.fillMaxWidth().weight(1f),
                    ) {
                        items(state.data, key = key) { item -> tileContent(item) }
                    }
                }
            }
        }
    }
}

@Composable
private fun TileCard(title: String, subtitle: String, imageUrls: List<String>, imagePadding: Dp = 0.dp, onClick: () -> Unit = {}) {
    val portraitTouchLayout = currentDeviceProfile().usePortraitTouchLayout
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    // Cascades through [imageUrls] on load failure (e.g. RomM's platform icon set
    // only has a `.ico` on file for some systems, not `.svg`; see LibraryApi.platformIconUrls),
    // falling back to the generic glyph once every candidate has failed.
    var candidateIndex by remember(imageUrls) { mutableStateOf(0) }
    val currentUrl = imageUrls.getOrNull(candidateIndex)

    // `clickable` (and thus the focus target used by Compose's "scroll focused item into
    // view" behavior) lives on the whole Column, not just the image Box below — otherwise
    // bring-into-view only guarantees the image is on-screen, leaving the title/subtitle
    // Text (a sibling outside that Box) clipped at the bottom edge for the last grid row.
    Column(
        modifier = Modifier
            .padding(4.dp)
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            ),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(16f / 10f)
                .clip(RoundedCornerShape(8.dp))
                .background(RommTvColors.NightLo)
                .border(
                    width = if (isFocused) 3.dp else 0.dp,
                    color = if (isFocused) RommTvColors.Romm500 else Color.Transparent,
                    shape = RoundedCornerShape(8.dp),
                ),
            contentAlignment = Alignment.Center,
        ) {
            if (currentUrl != null) {
                AsyncImage(
                    model = currentUrl,
                    contentDescription = title,
                    contentScale = ContentScale.Fit,
                    onError = { candidateIndex++ },
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(
                            if (portraitTouchLayout && imagePadding > 0.dp) 12.dp else imagePadding,
                        ),
                )
            } else {
                androidx.compose.material3.Icon(
                    imageVector = Icons.Filled.Apps,
                    contentDescription = null,
                    tint = RommTvColors.TextSecondary,
                )
            }
        }
        Text(
            text = title,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextPrimary,
            style = MaterialTheme.typography.bodyMedium,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
        )
        Text(
            text = subtitle,
            color = RommTvColors.TextSecondary,
            style = MaterialTheme.typography.labelSmall,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.fillMaxWidth(),
        )
    }
}
