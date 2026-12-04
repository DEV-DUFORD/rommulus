package com.romm.desktop.ui.screens.library

import androidx.compose.foundation.background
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
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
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
import androidx.compose.ui.unit.dp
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

    val roms = remember(cacheVersion) { coordinator.downloadedGames() }
    val cacheSizeBytes = remember(cacheVersion) { coordinator.downloadedGamesCacheSizeBytes() }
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
                    text = "$countText$sizeSegment — most recently played first",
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
        if (roms.isEmpty()) {
            Text(
                text = "Games you play will appear here after they are downloaded.",
                color = colors.textSecondary,
            )
        } else {
            PositionalRomGrid(
                navigator = navigator,
                gridState = gridState,
                roms = roms,
                cardKeyPrefix = "downloads:",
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

internal fun formatDesktopCachedBytes(bytes: Long): String {
    if (bytes < 1024L) return "$bytes B"
    val kb = bytes / 1024.0
    if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb)
    val mb = kb / 1024.0
    if (mb < 1024.0) return String.format(Locale.US, "%.1f MB", mb)
    val gb = mb / 1024.0
    return String.format(Locale.US, "%.2f GB", gb)
}
