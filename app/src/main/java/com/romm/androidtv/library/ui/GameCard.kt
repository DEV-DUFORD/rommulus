package com.romm.androidtv.library.ui

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentWidth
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
import androidx.compose.runtime.State
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import com.romm.androidtv.library.RomDownloadStatus
import com.romm.androidtv.platform.currentDeviceProfile

private val GameCardShape = RoundedCornerShape(8.dp)

/**
 * A poster-style cover-art card for a Home shelf or library grid, styled after
 * standard Android TV / Leanback card conventions. Supports subtle offline/download
 * status badges, progress overlay, and hold-to-select batch mode.
 *
 * The cover is always shown whole, on a card of its shape. A grid gives the size of the card
 * with [placedCover]; on a shelf all cards have the same height.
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
    placedCover: PlacedCover? = null,
    smallCoverUrl: String? = null,
    atRest: State<Boolean>? = null,
    onLongClick: (() -> Unit)? = null,
    onClick: () -> Unit = {},
) {
    val profile = currentDeviceProfile()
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
        isFocused -> RommTvColors.Romm500
        selectionMode && isSelected -> RommTvColors.Romm400
        else -> Color.Transparent
    }
    val cardAlpha = if (selectionMode && !isSelectable) 0.45f else 1f
    val coverSize = if (placedCover != null) {
        with(LocalDensity.current) { DpSize(placedCover.width.toDp(), placedCover.height.toDp()) }
    } else {
        val height = (if (profile.usePortraitTouchLayout) 112.dp else 136.dp) / POSTER_SHAPE
        DpSize(height * (rememberCoverShape(coverUrl) ?: POSTER_SHAPE), height)
    }

    Column(
        modifier = modifier
            // In a grid the space up to the next card is part of the cell.
            .wrapContentWidth(Alignment.Start)
            .width(coverSize.width)
            .alpha(cardAlpha)
            .then(clickModifier),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(coverSize.height)
                .graphicsLayer {
                    val focusedScale = if (isFocused) 1.1f else 1f
                    scaleX = focusedScale
                    scaleY = focusedScale
                    shadowElevation = if (isFocused) 12.dp.toPx() else 0f
                    shape = GameCardShape
                    clip = true
                }
                .background(RommTvColors.NightLo)
                .border(
                    width = borderWidth,
                    color = borderColor,
                    shape = GameCardShape,
                ),
            contentAlignment = Alignment.Center,
        ) {
            if (coverUrl != null) {
                CoverImage(
                    coverUrl = coverUrl,
                    contentDescription = title,
                    smallCoverUrl = smallCoverUrl,
                    atRest = atRest,
                )
            } else {
                Icon(
                    imageVector = Icons.Filled.SportsEsports,
                    contentDescription = null,
                    tint = RommTvColors.TextSecondary,
                )
            }

            // Top-left selection checkbox when Selection Mode is active.
            if (selectionMode && isSelectable) {
                Box(
                    modifier = Modifier
                        .align(Alignment.TopStart)
                        .padding(6.dp)
                        .size(22.dp)
                        .clip(RoundedCornerShape(6.dp))
                        .background(
                            if (isSelected) RommTvColors.Romm500 else Color(0xCC0A1719),
                        )
                        .border(
                            width = 1.5.dp,
                            color = if (isSelected) RommTvColors.Romm200 else Color.White.copy(alpha = 0.7f),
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

            // Top-right download status badge (downloading %, queued, or cached ✓).
            when (downloadStatus) {
                is RomDownloadStatus.Downloading -> {
                    val label = downloadStatus.percent?.let { "$it%" } ?: "…"
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .padding(6.dp)
                            .clip(RoundedCornerShape(6.dp))
                            .background(RommTvColors.Romm600.copy(alpha = 0.94f))
                            .border(1.dp, RommTvColors.Romm400, RoundedCornerShape(6.dp))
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
                            .border(1.dp, RommTvColors.Romm400.copy(alpha = 0.7f), RoundedCornerShape(6.dp))
                            .padding(horizontal = 6.dp, vertical = 2.dp),
                    ) {
                        Text(
                            text = "Queued",
                            style = MaterialTheme.typography.labelSmall,
                            fontWeight = FontWeight.SemiBold,
                            color = RommTvColors.Romm200,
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
                            .background(RommTvColors.Romm500.copy(alpha = 0.92f)),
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

            // Bottom progress strip while actively downloading.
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
                            color = RommTvColors.Romm400,
                            trackColor = Color.White.copy(alpha = 0.2f),
                        )
                    } else {
                        LinearProgressIndicator(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(4.dp)
                                .clip(RoundedCornerShape(999.dp)),
                            color = RommTvColors.Romm400,
                            trackColor = Color.White.copy(alpha = 0.2f),
                        )
                    }
                }
            }
        }
        Text(
            text = title,
            style = MaterialTheme.typography.bodySmall,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier
                .fillMaxWidth()
                .padding(top = if (isFocused) 14.dp else 6.dp),
        )
        if (subtitle != null) {
            Text(
                text = subtitle,
                style = MaterialTheme.typography.labelSmall,
                color = RommTvColors.TextSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}
