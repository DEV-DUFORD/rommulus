package com.romm.desktop.ui.screens.library

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Download
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.LibraryRom
import com.romm.androidtv.library.RomQuery
import com.romm.androidtv.library.SectionState
import com.romm.desktop.DesktopAppCoordinator
import com.romm.desktop.Screen
import com.romm.desktop.ui.components.LocalRommulusColors
import com.romm.desktop.ui.components.LoadingIndicator
import com.romm.desktop.ui.components.TvButton
import com.romm.desktop.ui.components.TvOutlinedButton
import com.romm.desktop.ui.navigation.FocusNavigator
import com.romm.desktop.ui.navigation.LocalFocusNavigator
import com.romm.desktop.ui.navigation.focusableItem
import com.romm.desktop.ui.navigation.keyboardShortcuts

/**
 * Desktop paginated ROM grid (Phase 6), used for both platform detail and
 * collection detail. Supports hold-to-select batch download (and a header
 * Select toggle for keyboard/controller/Steam Deck users).
 */
@Composable
fun RomGridScreen(
    coordinator: DesktopAppCoordinator,
    title: String,
    query: RomQuery,
    modifier: Modifier = Modifier,
) {
    val presenter = remember(query) { coordinator.romGridPresenter(query) }
    val uiState by presenter.uiState.collectAsState()
    val downloadQueueState by coordinator.downloadQueue.state.collectAsState()
    val downloadedRomIds = remember(downloadQueueState.completedVersion) { coordinator.downloadedRomIds() }
    val scrollKey = remember(query) { "grid:$query" }
    val initialScroll = remember(scrollKey) { coordinator.libraryScrollPosition(scrollKey) }
    val gridState = rememberLazyGridState(
        initialFirstVisibleItemIndex = initialScroll.index,
        initialFirstVisibleItemScrollOffset = initialScroll.offset,
    )
    val colors = LocalRommulusColors.current
    val parent = gridParentScreen(query)
    val navigator = LocalFocusNavigator.current
    var selectionMode by remember(query) { mutableStateOf(false) }
    var selectedIds by remember(query) { mutableStateOf<Set<Long>>(emptySet()) }

    val loadedRoms = (uiState.section as? SectionState.Loaded)?.data.orEmpty()
    fun isRomSelectable(rom: LibraryRom): Boolean =
        coordinator.serverReachable &&
            coordinator.isPlatformPlayable(rom.platformSlug) &&
            rom.id !in downloadedRomIds &&
            !downloadQueueState.isQueuedOrDownloading(rom.id)

    fun toggleSelection(rom: LibraryRom) {
        if (!isRomSelectable(rom)) return
        selectedIds = if (rom.id in selectedIds) selectedIds - rom.id else selectedIds + rom.id
    }

    val canBatchDownload = loadedRoms.any(::isRomSelectable)

    DisposableEffect(scrollKey, gridState) {
        onDispose {
            coordinator.rememberLibraryScrollPosition(
                scrollKey,
                gridState.firstVisibleItemIndex,
                gridState.firstVisibleItemScrollOffset,
            )
        }
    }

    Column(
        modifier = modifier
            .fillMaxSize()
            .background(colors.nightHi)
            .keyboardShortcuts(
                onBack = {
                    if (selectionMode) {
                        selectionMode = false
                        selectedIds = emptySet()
                    } else {
                        coordinator.onBack()
                    }
                },
                onSearch = { coordinator.navigate(Screen.SEARCH) },
                onQuit = { /* window close is owned by the desktop shell */ },
            )
            .padding(24.dp),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f).padding(end = 16.dp)) {
                Text(text = title, style = MaterialTheme.typography.headlineSmall, color = colors.textPrimary)
                if (uiState.total > 0) {
                    Text(
                        text = "${uiState.total} games",
                        style = MaterialTheme.typography.bodySmall,
                        color = colors.textSecondary,
                    )
                }
            }
            if (canBatchDownload && !selectionMode) {
                TvOutlinedButton(
                    onClick = {
                        selectionMode = true
                        selectedIds = emptySet()
                    },
                    modifier = Modifier.focusableItem("grid:select", navigator) {
                        selectionMode = true
                        selectedIds = emptySet()
                    },
                ) {
                    Text("Select")
                }
            }
        }

        if (selectionMode) {
            Spacer(modifier = Modifier.height(12.dp))
            DesktopBatchDownloadSelectionBar(
                navigator = navigator,
                selectedCount = selectedIds.size,
                onDownload = {
                    val toDownload = loadedRoms.filter { it.id in selectedIds && isRomSelectable(it) }
                    if (toDownload.isNotEmpty()) {
                        coordinator.enqueueDownloads(toDownload)
                    }
                    selectionMode = false
                    selectedIds = emptySet()
                },
                onCancel = {
                    selectionMode = false
                    selectedIds = emptySet()
                },
            )
        }
        Spacer(modifier = Modifier.height(16.dp))

        when (val section = uiState.section) {
            is SectionState.Loading -> Box(
                modifier = Modifier.fillMaxSize(),
                contentAlignment = Alignment.Center,
            ) {
                LoadingIndicator()
            }

            is SectionState.Error -> Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text(
                    text = "Couldn't load $title (${errorMessage(section.error)})",
                    color = colors.textSecondary,
                )
                RetryButton(onRetry = presenter::refresh)
            }

            is SectionState.Loaded -> {
                if (section.data.isEmpty()) {
                    Text(text = "Nothing here yet.", color = colors.textSecondary)
                } else {
                    LoadMoreOnScrollEnd(
                        gridState = gridState,
                        itemCount = section.data.size,
                        onLoadMore = presenter::loadMore,
                    )
                    PositionalRomGrid(
                        navigator = navigator,
                        gridState = gridState,
                        roms = section.data,
                        cardKeyPrefix = "grid:",
                        downloadedRomIds = downloadedRomIds,
                        downloadQueue = downloadQueueState,
                        selectionMode = selectionMode,
                        selectedIds = selectedIds,
                        isRomSelectable = ::isRomSelectable,
                        onLongClickRom = { rom ->
                            if (isRomSelectable(rom)) {
                                selectionMode = true
                                toggleSelection(rom)
                            }
                        },
                        onOpen = { id ->
                            if (selectionMode) {
                                section.data.firstOrNull { it.id == id }?.let(::toggleSelection)
                            } else {
                                coordinator.openGameDetail(id, parent)
                            }
                        },
                        modifier = Modifier.weight(1f),
                        isLoadingMore = uiState.isLoadingMore,
                    )
                }
            }
        }
    }
}

@Composable
internal fun DesktopBatchDownloadSelectionBar(
    navigator: FocusNavigator,
    selectedCount: Int,
    onDownload: () -> Unit,
    onCancel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = LocalRommulusColors.current
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(colors.stageLo)
            .border(1.dp, colors.romm500, RoundedCornerShape(10.dp))
            .padding(horizontal = 14.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
            Text(
                text = when (selectedCount) {
                    0 -> "Select games to download"
                    1 -> "1 game selected"
                    else -> "$selectedCount games selected"
                },
                style = MaterialTheme.typography.titleSmall,
                color = colors.textPrimary,
            )
            Text(
                text = "Click or press A on cards to toggle • Esc / B to cancel",
                style = MaterialTheme.typography.bodySmall,
                color = colors.romm200,
            )
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            TvButton(
                onClick = onDownload,
                enabled = selectedCount > 0,
                modifier = Modifier.focusableItem("batch:download", navigator) {
                    if (selectedCount > 0) onDownload()
                },
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Icon(
                        imageVector = Icons.Filled.Download,
                        contentDescription = null,
                        modifier = Modifier.size(18.dp),
                    )
                    Text(if (selectedCount > 0) "Download ($selectedCount)" else "Download")
                }
            }
            TvOutlinedButton(
                onClick = onCancel,
                modifier = Modifier.focusableItem("batch:cancel", navigator) { onCancel() },
            ) {
                Text("Cancel")
            }
        }
    }
}

/**
 * Fires [onLoadMore] once the user has scrolled within a few rows of the end
 * of the grid. The threshold decision is delegated to the pure, unit-tested
 * [shouldLoadMoreOnScrollEnd] predicate. `internal` so the Search screen
 * (same package) can reuse it.
 */
@Composable
internal fun LoadMoreOnScrollEnd(
    gridState: LazyGridState,
    itemCount: Int,
    onLoadMore: () -> Unit,
) {
    val shouldLoad by remember(itemCount) {
        derivedStateOf {
            val lastVisible = gridState.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0
            shouldLoadMoreOnScrollEnd(lastVisible, itemCount)
        }
    }
    LaunchedEffect(gridState, itemCount) {
        snapshotFlow { shouldLoad }.collect { if (it) onLoadMore() }
    }
}
