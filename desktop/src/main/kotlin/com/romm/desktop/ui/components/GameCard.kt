package com.romm.desktop.ui.components

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.DownloadDone
import androidx.compose.material.icons.filled.SportsEsports
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.LibraryRom
import com.romm.androidtv.library.RomDownloadStatus
import com.romm.desktop.ui.image.RommAsyncImage

private val GameCardShape = RoundedCornerShape(8.dp)

/** Fixed card width for desktop — matches the Android "wide" (non-portrait) width. */
private val DesktopGameCardWidth: Dp = 136.dp

/**
 * A poster-style cover-art card for a ROM entry, styled after standard
 * Android TV / Leanback card conventions: title is always visible below the
 * poster (not focus-only), and keyboard/mouse focus is communicated with a
 * scale-up + elevation shadow + accent border.
 *
 * Supports subtle offline/download status badges, progress overlay, and
 * hold-to-select batch mode.
 */
@Composable
fun GameCard(
    rom: LibraryRom,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    isDownloaded: Boolean = false,
    downloadStatus: RomDownloadStatus? = null,
    selectionMode: Boolean = false,
    isSelected: Boolean = false,
    isSelectable: Boolean = true,
    onLongClick: (() -> Unit)? = null,
) {
    GameCard(
        title = rom.title,
        coverUrl = rom.coverUrl,
        subtitle = rom.platformDisplayName,
        isDownloaded = isDownloaded,
        downloadStatus = downloadStatus,
        selectionMode = selectionMode,
        isSelected = isSelected,
        isSelectable = isSelectable,
        onLongClick = onLongClick,
        onClick = onClick,
        modifier = modifier,
    )
}

/**
 * Overload accepting raw fields so callers that don't have a [LibraryRom]
 * can still use the card (e.g. search results, custom adapters).
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun GameCard(
    title: String,
    coverUrl: String?,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    isDownloaded: Boolean = false,
    downloadStatus: RomDownloadStatus? = null,
    selectionMode: Boolean = false,
    isSelected: Boolean = false,
    isSelectable: Boolean = true,
    onLongClick: (() -> Unit)? = null,
    onClick: () -> Unit = {},
) {
    val colors = LocalRommulusColors.current
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()

    val clickModifier = if (onLongClick != null) {
        Modifier.combinedClickable(
            interactionSource = interactionSource,
            indication = null,
            onClick = onClick,
            onLongClick = onLongClick,
        )
    } else {
        Modifier.clickable(
            interactionSource = interactionSource,
            indication = null,
            onClick = onClick,
        )
    }

    val borderWidth = when {
        isFocused -> 3.dp
        selectionMode && isSelected -> 2.dp
        else -> 0.dp
    }
    val borderColor = when {
        isFocused -> colors.romm500
        selectionMode && isSelected -> colors.romm400
        else -> Color.Transparent
    }
    val cardAlpha = if (selectionMode && !isSelectable) 0.45f else 1f

    Column(
        modifier = modifier
            .width(DesktopGameCardWidth)
            .alpha(cardAlpha)
            .then(clickModifier),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(2f / 3f)
                .graphicsLayer {
                    val focusedScale = if (isFocused) 1.1f else 1f
                    scaleX = focusedScale
                    scaleY = focusedScale
                    shadowElevation = if (isFocused) 12.dp.toPx() else 0f
                    shape = GameCardShape
                    clip = true
                }
                .background(colors.nightLo)
                .border(
                    width = borderWidth,
                    color = borderColor,
                    shape = GameCardShape,
                ),
            contentAlignment = Alignment.Center,
        ) {
            if (coverUrl != null && coverUrl.isNotBlank()) {
                RommAsyncImage(
                    model = coverUrl,
                    contentDescription = title,
                    modifier = Modifier.fillMaxSize(),
                )
            } else {
                // No-cover placeholder: the same SportsEsports icon Android's GameCard shows.
                Icon(
                    imageVector = Icons.Filled.SportsEsports,
                    contentDescription = null,
                    tint = colors.textSecondary,
                )
            }

            if (selectionMode && isSelectable) {
                Box(
                    modifier = Modifier
                        .align(Alignment.TopStart)
                        .padding(6.dp)
                        .size(22.dp)
                        .clip(RoundedCornerShape(6.dp))
                        .background(if (isSelected) colors.romm500 else Color(0xCC0A1719))
                        .border(
                            width = 1.5.dp,
                            color = if (isSelected) colors.romm200 else Color.White.copy(alpha = 0.7f),
                            shape = RoundedCornerShape(6.dp),
                        ),
                    contentAlignment = Alignment.Center,
                ) {
                    if (isSelected) {
                        Icon(
                            imageVector = Icons.Filled.Check,
                            contentDescription = "Selected",
                            tint = Color.White,
                            modifier = Modifier.size(14.dp),
                        )
                    }
                }
            }

            when (downloadStatus) {
                is RomDownloadStatus.Downloading -> {
                    val label = downloadStatus.percent?.let { "$it%" } ?: "…"
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .padding(6.dp)
                            .clip(RoundedCornerShape(6.dp))
                            .background(colors.romm600.copy(alpha = 0.94f))
                            .border(1.dp, colors.romm400, RoundedCornerShape(6.dp))
                            .padding(horizontal = 6.dp, vertical = 2.dp),
                    ) {
                        Text(
                            text = label,
                            style = MaterialTheme.typography.labelSmall,
                            fontWeight = FontWeight.Bold,
                            color = Color.White,
                        )
                    }
                }
                RomDownloadStatus.Queued -> {
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .padding(6.dp)
                            .clip(RoundedCornerShape(6.dp))
                            .background(Color(0xDD0A1719))
                            .border(1.dp, colors.romm400.copy(alpha = 0.7f), RoundedCornerShape(6.dp))
                            .padding(horizontal = 6.dp, vertical = 2.dp),
                    ) {
                        Text(
                            text = "Queued",
                            style = MaterialTheme.typography.labelSmall,
                            fontWeight = FontWeight.SemiBold,
                            color = colors.romm200,
                        )
                    }
                }
                else -> if (isDownloaded) {
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .padding(6.dp)
                            .size(22.dp)
                            .clip(CircleShape)
                            .background(colors.romm500.copy(alpha = 0.92f)),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(
                            imageVector = Icons.Filled.DownloadDone,
                            contentDescription = "Downloaded",
                            tint = Color.White,
                            modifier = Modifier.size(14.dp),
                        )
                    }
                }
            }

            if (downloadStatus is RomDownloadStatus.Downloading) {
                Box(
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .background(
                            Brush.verticalGradient(
                                listOf(Color.Transparent, Color(0xEB0A1719)),
                            ),
                        )
                        .padding(horizontal = 6.dp, vertical = 6.dp),
                ) {
                    val fraction = downloadStatus.fraction
                    if (fraction != null) {
                        LinearProgressIndicator(
                            progress = { fraction },
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(4.dp)
                                .clip(RoundedCornerShape(999.dp)),
                            color = colors.romm400,
                            trackColor = Color.White.copy(alpha = 0.2f),
                        )
                    } else {
                        LinearProgressIndicator(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(4.dp)
                                .clip(RoundedCornerShape(999.dp)),
                            color = colors.romm400,
                            trackColor = Color.White.copy(alpha = 0.2f),
                        )
                    }
                }
            }
        }
        Text(
            text = title,
            style = MaterialTheme.typography.bodySmall,
            color = if (isFocused) colors.romm300 else colors.textPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier
                .fillMaxWidth()
                .padding(top = 6.dp),
        )
        if (subtitle != null) {
            Text(
                text = subtitle,
                style = MaterialTheme.typography.labelSmall,
                color = colors.textSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}
