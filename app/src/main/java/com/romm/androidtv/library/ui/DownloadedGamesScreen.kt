package com.romm.androidtv.library.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.LibraryRom
import com.romm.androidtv.library.RomDownloadItem
import com.romm.androidtv.library.RomDownloadQueueSnapshot
import com.romm.androidtv.library.RomDownloadRequest
import com.romm.androidtv.library.RomDownloadStatus
import java.util.Locale

@Composable
fun DownloadedGamesScreen(
    roms: List<LibraryRom>,
    onOpenGame: (Long) -> Unit,
    cacheSizeBytes: Long = 0L,
    clearingCache: Boolean = false,
    onClearCache: () -> Unit = {},
    downloadQueue: RomDownloadQueueSnapshot = RomDownloadQueueSnapshot(),
    onCancelDownload: (Long) -> Unit = {},
    onCancelAllDownloads: () -> Unit = {},
    onRetryDownload: (RomDownloadRequest) -> Unit = {},
    modifier: Modifier = Modifier,
) {
    var showClearConfirm by remember { mutableStateOf(false) }
    val hasCachedData = roms.isNotEmpty() || cacheSizeBytes > 0L

    Column(modifier = modifier.fillMaxSize().padding(24.dp)) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(bottom = 16.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f).padding(end = 16.dp)) {
                Text(
                    text = "Downloaded Games",
                    style = MaterialTheme.typography.headlineSmall,
                    color = RommTvColors.TextPrimary,
                )
                val countText = if (roms.size == 1) "1 game" else "${roms.size} games"
                val sizeSegment = if (cacheSizeBytes > 0L) {
                    " • ${formatCachedBytes(cacheSizeBytes)} cached"
                } else {
                    ""
                }
                Text(
                    text = "$countText$sizeSegment — ready for offline play",
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                )
            }

            if (hasCachedData) {
                TvOutlinedButton(
                    onClick = { showClearConfirm = true },
                    enabled = !clearingCache,
                ) {
                    Text(if (clearingCache) "Clearing…" else "Clear Cache")
                }
            }
        }

        if (downloadQueue.items.isNotEmpty()) {
            ActiveDownloadQueuePanel(
                queue = downloadQueue,
                onCancel = onCancelDownload,
                onCancelAll = onCancelAllDownloads,
                onRetry = onRetryDownload,
                modifier = Modifier.padding(bottom = 16.dp),
            )
        }

        if (roms.isEmpty() && downloadQueue.items.isEmpty()) {
            Text(
                text = "Games you download or play will appear here for offline play.",
                color = RommTvColors.TextSecondary,
            )
        } else if (roms.isNotEmpty()) {
            BoxWithConstraints(modifier = Modifier.fillMaxSize()) {
                val placedCovers = rememberPlacedCovers(
                    coverUrls = roms.map { it.coverUrl },
                    gridWidth = constraints.maxWidth,
                    spacing = 16.dp,
                    posterWidth = 136.dp,
                )
                LazyVerticalGrid(
                    // A column for every pixel, of which each cover spans as many as it needs.
                    columns = GridCells.Fixed(constraints.maxWidth),
                    contentPadding = PaddingValues(top = 12.dp, bottom = 24.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                    modifier = Modifier.fillMaxSize(),
                ) {
                    itemsIndexed(
                        roms,
                        key = { _, rom -> rom.id },
                        span = { index, _ -> GridItemSpan(placedCovers[index].span) },
                    ) { index, rom ->
                        GameCard(
                            title = rom.title,
                            subtitle = rom.platformDisplayName,
                            coverUrl = rom.coverUrl,
                            placedCover = placedCovers[index],
                            isDownloaded = true,
                            onClick = { onOpenGame(rom.id) },
                        )
                    }
                }
            }
        }
    }

    if (showClearConfirm) {
        val sizeText = if (cacheSizeBytes > 0L) " (${formatCachedBytes(cacheSizeBytes)})" else ""
        AlertDialog(
            onDismissRequest = { showClearConfirm = false },
            title = { Text("Clear downloaded games?") },
            text = {
                Text(
                    "This removes all cached ROM files$sizeText from this device. " +
                        "Your game saves and BIOS files are kept safe, and games can be re-downloaded anytime.",
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        showClearConfirm = false
                        onClearCache()
                    },
                    modifier = Modifier.tvButtonFocus(),
                ) { Text("Clear Cache") }
            },
            dismissButton = {
                TextButton(
                    onClick = { showClearConfirm = false },
                    modifier = Modifier.tvButtonFocus(),
                ) { Text("Cancel") }
            },
        )
    }
}

@Composable
private fun ActiveDownloadQueuePanel(
    queue: RomDownloadQueueSnapshot,
    onCancel: (Long) -> Unit,
    onCancelAll: () -> Unit,
    onRetry: (RomDownloadRequest) -> Unit,
    modifier: Modifier = Modifier,
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .background(RommTvColors.NightLo)
            .border(1.dp, RommTvColors.Romm500.copy(alpha = 0.5f), RoundedCornerShape(12.dp))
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
                color = RommTvColors.Romm200,
            )
            if (activeCount > 0) {
                TextButton(onClick = onCancelAll, modifier = Modifier.tvButtonFocus()) {
                    Text("Cancel All", color = Color(0xFFFFAB91))
                }
            }
        }

        queue.items.forEach { item ->
            DownloadQueueRow(
                item = item,
                onCancel = { onCancel(item.request.romId) },
                onRetry = { onRetry(item.request) },
            )
        }
    }
}

@Composable
private fun DownloadQueueRow(
    item: RomDownloadItem,
    onCancel: () -> Unit,
    onRetry: () -> Unit,
) {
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
                    color = RommTvColors.TextPrimary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                val statusText = when (val st = item.status) {
                    RomDownloadStatus.Queued -> "${item.request.platformDisplayName} • Queued"
                    is RomDownloadStatus.Downloading -> buildString {
                        append(item.request.platformDisplayName)
                        append(" • ")
                        append(formatCachedBytes(st.bytesDownloaded))
                        st.totalBytes?.let { total ->
                            append(" / ")
                            append(formatCachedBytes(total))
                        }
                        st.percent?.let { pct -> append(" ($pct%)") }
                    }
                    is RomDownloadStatus.Failed -> "Failed: ${st.message}"
                }
                Text(
                    text = statusText,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (item.status is RomDownloadStatus.Failed) Color(0xFFEF9A9A) else RommTvColors.TextSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                if (item.status is RomDownloadStatus.Failed) {
                    TextButton(onClick = onRetry, modifier = Modifier.tvButtonFocus()) {
                        Text("Retry", color = RommTvColors.Romm300)
                    }
                }
                TextButton(onClick = onCancel, modifier = Modifier.tvButtonFocus()) {
                    Text(
                        text = when (item.status) {
                            is RomDownloadStatus.Downloading -> "Cancel"
                            RomDownloadStatus.Queued -> "Remove"
                            is RomDownloadStatus.Failed -> "Dismiss"
                        },
                        color = RommTvColors.TextSecondary,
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
                    color = RommTvColors.Romm500,
                    trackColor = RommTvColors.NightHi,
                )
            } else {
                LinearProgressIndicator(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(5.dp)
                        .clip(RoundedCornerShape(999.dp)),
                    color = RommTvColors.Romm500,
                    trackColor = RommTvColors.NightHi,
                )
            }
        }
    }
}

internal fun formatCachedBytes(bytes: Long): String {
    if (bytes < 1024L) return "$bytes B"
    val kb = bytes / 1024.0
    if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb)
    val mb = kb / 1024.0
    if (mb < 1024.0) return String.format(Locale.US, "%.1f MB", mb)
    val gb = mb / 1024.0
    return String.format(Locale.US, "%.2f GB", gb)
}
