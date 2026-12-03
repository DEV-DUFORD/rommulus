package com.romm.androidtv.library.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material3.AlertDialog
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
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.LibraryRom
import java.util.Locale

@Composable
fun DownloadedGamesScreen(
    roms: List<LibraryRom>,
    onOpenGame: (Long) -> Unit,
    cacheSizeBytes: Long = 0L,
    clearingCache: Boolean = false,
    onClearCache: () -> Unit = {},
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
                    text = "$countText$sizeSegment — most recently played first",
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

        if (roms.isEmpty()) {
            Text(
                text = "Games you play will appear here after they are downloaded.",
                color = RommTvColors.TextSecondary,
            )
        } else {
            LazyVerticalGrid(
                columns = GridCells.Adaptive(136.dp),
                contentPadding = PaddingValues(top = 12.dp, bottom = 24.dp),
                horizontalArrangement = Arrangement.spacedBy(16.dp),
                verticalArrangement = Arrangement.spacedBy(16.dp),
                modifier = Modifier.fillMaxSize(),
            ) {
                items(roms, key = { it.id }) { rom ->
                    GameCard(
                        title = rom.title,
                        subtitle = rom.platformDisplayName,
                        coverUrl = rom.coverUrl,
                        onClick = { onOpenGame(rom.id) },
                    )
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

internal fun formatCachedBytes(bytes: Long): String {
    if (bytes < 1024L) return "$bytes B"
    val kb = bytes / 1024.0
    if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb)
    val mb = kb / 1024.0
    if (mb < 1024.0) return String.format(Locale.US, "%.1f MB", mb)
    val gb = mb / 1024.0
    return String.format(Locale.US, "%.2f GB", gb)
}
