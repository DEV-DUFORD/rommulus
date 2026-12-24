package com.romm.desktop.ui.screens.library

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusGroup
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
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
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.RomDownloadItem
import com.romm.androidtv.library.RomDownloadQueueSnapshot
import com.romm.androidtv.library.RomDownloadRequest
import com.romm.androidtv.library.RomDownloadStatus
import com.romm.desktop.DesktopAppCoordinator
import com.romm.desktop.Screen
import com.romm.desktop.ui.components.LocalRommulusColors
import com.romm.desktop.ui.components.TvButton
import com.romm.desktop.ui.components.TvOutlinedButton
import com.romm.desktop.ui.navigation.LocalFocusNavigator
import com.romm.desktop.ui.navigation.focusableItem
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.Locale

@Composable
@OptIn(ExperimentalComposeUiApi::class)
fun DownloadedGamesScreen(coordinator: DesktopAppCoordinator) {
    val colors = LocalRommulusColors.current
    val navigator = LocalFocusNavigator.current
    val scope = rememberCoroutineScope()
    var cacheVersion by remember { mutableStateOf(0) }
    var clearingCache by remember { mutableStateOf(false) }
    var showClearConfirm by remember { mutableStateOf(false) }
    var clearError by remember { mutableStateOf<String?>(null) }

    val downloadQueueState by coordinator.downloadQueue.state.collectAsState()
    val roms = remember(cacheVersion, downloadQueueState.completedVersion) { coordinator.downloadedGames() }
    val cacheSizeBytes = remember(cacheVersion, downloadQueueState.completedVersion) {
        coordinator.downloadedGamesCacheSizeBytes()
    }
    val downloadedRomIds = remember(roms) { roms.mapTo(mutableSetOf()) { it.id } }
    val hasCachedData = roms.isNotEmpty() || cacheSizeBytes > 0L

    val initialScroll = remember { coordinator.libraryScrollPosition("downloads") }
    val gridState = rememberLazyGridState(
        initialFirstVisibleItemIndex = initialScroll.index,
        initialFirstVisibleItemScrollOffset = initialScroll.offset,
    )
    DisposableEffect(gridState) {
        onDispose {
            coordinator.rememberLibraryScrollPosition(
                "downloads",
                gridState.firstVisibleItemIndex,
                gridState.firstVisibleItemScrollOffset,
            )
        }
    }

    Box(modifier = Modifier.fillMaxSize()) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(colors.nightHi)
            .padding(24.dp),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f).padding(end = 16.dp)) {
                Text(
                    text = "Downloaded Games",
                    style = MaterialTheme.typography.headlineSmall,
                    color = colors.textPrimary,
                )
                val countText = if (roms.size == 1) "1 game" else "${roms.size} games"
                val sizeSegment = if (cacheSizeBytes > 0L) {
                    " • ${formatDesktopCachedBytes(cacheSizeBytes)} cached"
                } else {
                    ""
                }
                Text(
                    text = "$countText$sizeSegment — ready for offline play",
                    style = MaterialTheme.typography.bodySmall,
                    color = colors.textSecondary,
                )
            }
            if (hasCachedData) {
                TvOutlinedButton(
                    onClick = {
                        clearError = null
                        showClearConfirm = true
                    },
                    enabled = !clearingCache,
                    modifier = Modifier.focusableItem("downloads:clear-cache", navigator) {
                        if (!clearingCache) {
                            clearError = null
                            showClearConfirm = true
                        }
                    },
                ) {
                    Text(if (clearingCache) "Clearing…" else "Clear Cache")
                }
            }
        }
        clearError?.let { msg ->
            Text(
                text = msg,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.error,
                modifier = Modifier.padding(top = 8.dp),
            )
        }
        Spacer(modifier = Modifier.height(16.dp))
        if (downloadQueueState.items.isNotEmpty()) {
            DesktopActiveDownloadQueuePanel(
                queue = downloadQueueState,
                onCancel = { id -> coordinator.downloadQueue.cancel(id) },
                onCancelAll = { coordinator.downloadQueue.cancelAll() },
                onRetry = { req -> coordinator.downloadQueue.enqueue(req) },
                modifier = Modifier.padding(bottom = 16.dp),
            )
        }
        if (roms.isEmpty() && downloadQueueState.items.isEmpty()) {
            Text(
                text = "Games you download or play will appear here for offline play.",
                color = colors.textSecondary,
            )
        } else if (roms.isNotEmpty()) {
            PositionalRomGrid(
                navigator = navigator,
                gridState = gridState,
                roms = roms,
                cardKeyPrefix = "downloads:",
                downloadedRomIds = downloadedRomIds,
                downloadQueue = downloadQueueState,
                onOpen = { coordinator.openGameDetail(it, Screen.DOWNLOADED) },
                modifier = Modifier.fillMaxSize(),
                isLoadingMore = false,
                contentPaddingTop = 12.dp,
            )
        }
    }

    if (showClearConfirm) {
        val sizeText = if (cacheSizeBytes > 0L) " (${formatDesktopCachedBytes(cacheSizeBytes)})" else ""
        val focusManager = LocalFocusManager.current
        val focusOverrideOwner = remember { Any() }
        val overlayFocusRequester = remember { FocusRequester() }
        val cancelFocus = remember { FocusRequester() }
        val confirmFocus = remember { FocusRequester() }
        val cancelAction = { showClearConfirm = false }
        val confirmAction = {
            showClearConfirm = false
            clearingCache = true
            clearError = null
            scope.launch {
                val result = withContext(Dispatchers.IO) {
                    coordinator.clearDownloadedGamesCache()
                }
                clearingCache = false
                result.onSuccess {
                    cacheVersion++
                }.onFailure { err ->
                    clearError = err.message ?: "Could not clear downloaded games cache."
                }
            }
            Unit
        }
        DisposableEffect(navigator, focusManager, focusOverrideOwner) {
            navigator.installSpatialFocusOverride(
                owner = focusOverrideOwner,
                moveFocus = focusManager::moveFocus,
                onBack = cancelAction,
            )
            onDispose { navigator.removeSpatialFocusOverride(focusOverrideOwner) }
        }
        LaunchedEffect(Unit) {
            runCatching { overlayFocusRequester.requestFocus() }
            runCatching { cancelFocus.requestFocus() }
        }
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(Color.Black.copy(alpha = 0.65f))
                .focusProperties { exit = { FocusRequester.Cancel } }
                .focusGroup()
                .focusRequester(overlayFocusRequester)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {},
            contentAlignment = Alignment.Center,
        ) {
            Column(
                modifier = Modifier
                    .widthIn(max = 460.dp)
                    .clip(RoundedCornerShape(16.dp))
                    .background(colors.nightLo)
                    .padding(24.dp),
            ) {
                Text(
                    text = "Clear downloaded games?",
                    style = MaterialTheme.typography.headlineSmall,
                    color = colors.textPrimary,
                )
                Spacer(modifier = Modifier.height(10.dp))
                Text(
                    text = "This removes all cached ROM files$sizeText from this device. " +
                        "Your game saves and BIOS files are kept safe, and games can be re-downloaded anytime.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = colors.textSecondary,
                )
                Spacer(modifier = Modifier.height(20.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    TvOutlinedButton(
                        onClick = cancelAction,
                        modifier = Modifier
                            .weight(1f)
                            .focusRequester(cancelFocus)
                            .focusProperties { right = confirmFocus }
                            .focusableItem("downloads:clear-cancel", navigator, cancelAction),
                    ) { Text("Cancel") }
                    TvButton(
                        onClick = confirmAction,
                        modifier = Modifier
                            .weight(1f)
                            .focusRequester(confirmFocus)
                            .focusProperties { left = cancelFocus }
                            .focusableItem("downloads:clear-confirm", navigator, confirmAction),
                    ) { Text("Clear Cache") }
                }
            }
        }
    }
    }
}

@Composable
private fun DesktopActiveDownloadQueuePanel(
    queue: RomDownloadQueueSnapshot,
    onCancel: (Long) -> Unit,
    onCancelAll: () -> Unit,
    onRetry: (RomDownloadRequest) -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = LocalRommulusColors.current
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .background(colors.nightLo)
            .border(1.dp, colors.romm500.copy(alpha = 0.5f), RoundedCornerShape(12.dp))
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            val activeCount = queue.activeCount
            val heading = if (activeCount > 0) {
                "Active Downloads ($activeCount)"
            } else {
                "Download Issues (${queue.items.size})"
            }
            Text(
                text = heading,
                style = MaterialTheme.typography.titleSmall,
                fontWeight = FontWeight.SemiBold,
                color = colors.romm200,
            )
            if (activeCount > 0) {
                TextButton(onClick = onCancelAll) {
                    Text("Cancel All", color = MaterialTheme.colorScheme.error)
                }
            }
        }

        queue.items.forEach { item ->
            DesktopDownloadQueueRow(
                item = item,
                onCancel = { onCancel(item.request.romId) },
                onRetry = { onRetry(item.request) },
            )
        }
    }
}

@Composable
private fun DesktopDownloadQueueRow(
    item: RomDownloadItem,
    onCancel: () -> Unit,
    onRetry: () -> Unit,
) {
    val colors = LocalRommulusColors.current
    Column(modifier = Modifier.fillMaxWidth()) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
                Text(
                    text = item.request.title,
                    style = MaterialTheme.typography.bodyMedium,
                    fontWeight = FontWeight.Medium,
                    color = colors.textPrimary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                val statusText = when (val st = item.status) {
                    RomDownloadStatus.Queued -> "${item.request.platformDisplayName} • Queued"
                    is RomDownloadStatus.Downloading -> buildString {
                        append(item.request.platformDisplayName)
                        append(" • ")
                        append(formatDesktopCachedBytes(st.bytesDownloaded))
                        st.totalBytes?.let { total ->
                            append(" / ")
                            append(formatDesktopCachedBytes(total))
                        }
                        st.percent?.let { pct -> append(" ($pct%)") }
                    }
                    is RomDownloadStatus.Failed -> "Failed: ${st.message}"
                }
                Text(
                    text = statusText,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (item.status is RomDownloadStatus.Failed) MaterialTheme.colorScheme.error else colors.textSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                if (item.status is RomDownloadStatus.Failed) {
                    TextButton(onClick = onRetry) {
                        Text("Retry", color = colors.romm300)
                    }
                }
                TextButton(onClick = onCancel) {
                    Text(
                        text = when (item.status) {
                            is RomDownloadStatus.Downloading -> "Cancel"
                            RomDownloadStatus.Queued -> "Remove"
                            is RomDownloadStatus.Failed -> "Dismiss"
                        },
                        color = colors.textSecondary,
                    )
                }
            }
        }
        val downloading = item.status as? RomDownloadStatus.Downloading
        if (downloading != null) {
            Spacer(modifier = Modifier.height(6.dp))
            val fraction = downloading.fraction
            if (fraction != null) {
                LinearProgressIndicator(
                    progress = { fraction },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(5.dp)
                        .clip(RoundedCornerShape(999.dp)),
                    color = colors.romm500,
                    trackColor = colors.nightHi,
                )
            } else {
                LinearProgressIndicator(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(5.dp)
                        .clip(RoundedCornerShape(999.dp)),
                    color = colors.romm500,
                    trackColor = colors.nightHi,
                )
            }
        }
    }
}

internal fun formatDesktopCachedBytes(bytes: Long): String {
    if (bytes < 1024L) return "$bytes B"
    val kb = bytes / 1024.0
    if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb)
    val mb = kb / 1024.0
    if (mb < 1024.0) return String.format(Locale.US, "%.1f MB", mb)
    val gb = mb / 1024.0
    return String.format(Locale.US, "%.2f GB", gb)
}
