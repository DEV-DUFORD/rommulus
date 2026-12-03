package com.romm.androidtv.library.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp

/**
 * Native save-picker screen (game-detail "Choose Save" flow, Session 15/16 follow-up):
 * lists every server save for one ROM (all cores/devices — SRAM saves are cross-core
 * compatible for the same platform, so no core filter is applied), each row showing
 * filename, core badge, size, and relative timestamp, with the newest autosave for the
 * current game file checked as the default. Picking a row downloads and adopts that specific save via
 * [com.romm.androidtv.romm.save.SaveSyncCoordinator.adoptChosenSave] before launch —
 * this screen itself only reports the user's choice via [onSelect].
 */
sealed interface SavePickerState {
    data object Loading : SavePickerState
    data class Loaded(val model: SavePickerUiModel) : SavePickerState
    data class Error(val message: String) : SavePickerState
}

@Composable
fun SavePickerScreen(
    modifier: Modifier = Modifier,
    state: SavePickerState,
    onSelect: (SavePickerEntryUiModel) -> Unit,
    onPlayInSlot: (String) -> Unit = {},
    onBack: () -> Unit,
    onRetry: () -> Unit = {},
) {
    Box(
        modifier = modifier
            .fillMaxSize()
            .background(RommTvColors.NightHi)
            .safeDrawingPadding(),
    ) {
        when (state) {
            is SavePickerState.Loading -> Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                CircularProgressIndicator(color = RommTvColors.Romm500)
            }
            is SavePickerState.Error -> Column(
                modifier = Modifier.fillMaxSize().padding(24.dp),
                verticalArrangement = Arrangement.Center,
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Text(text = "Couldn't load saves (${state.message})", color = RommTvColors.TextSecondary)
                Spacer(modifier = Modifier.height(8.dp))
                Row {
                    TextButton(onClick = onRetry, modifier = Modifier.tvButtonFocus()) {
                        Text("Retry", color = RommTvColors.Romm300)
                    }
                    TextButton(onClick = onBack, modifier = Modifier.tvButtonFocus()) {
                        Text("Back", color = RommTvColors.TextSecondary)
                    }
                }
            }
            is SavePickerState.Loaded -> SavePickerContent(
                model = state.model,
                onSelect = onSelect,
                onPlayInSlot = onPlayInSlot,
                onBack = onBack,
            )
        }
    }
}

@Composable
private fun SavePickerContent(
    model: SavePickerUiModel,
    onSelect: (SavePickerEntryUiModel) -> Unit,
    onPlayInSlot: (String) -> Unit,
    onBack: () -> Unit,
) {
    var selectedSlotFilter by remember(model) { mutableStateOf<String?>(null) }
    val slotTabs = remember(model) {
        val discovered = model.entries.mapNotNull { it.slot?.takeIf(String::isNotBlank) }
        (listOf("autosave") + model.availableSlots + discovered + listOf("slot-1", "slot-2", "slot-3"))
            .distinct()
    }
    val visibleEntries = remember(model.entries, selectedSlotFilter) {
        if (selectedSlotFilter == null) model.entries
        else model.entries.filter { it.slot == selectedSlotFilter }
    }
    val firstEntryFocusRequester = remember(visibleEntries) { FocusRequester() }
    val firstChipFocusRequester = remember(model) { FocusRequester() }
    var firstEntryReady by remember(visibleEntries) { mutableStateOf(false) }
    var firstChipReady by remember(model) { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 32.dp, vertical = 24.dp),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column {
                Text(
                    text = "Choose Save / Slot",
                    style = MaterialTheme.typography.headlineSmall,
                    color = RommTvColors.TextPrimary,
                )
                Text(
                    text = model.romTitle,
                    style = MaterialTheme.typography.titleSmall,
                    color = RommTvColors.Romm300,
                    modifier = Modifier.padding(top = 4.dp),
                )
            }
            TextButton(onClick = onBack, modifier = Modifier.tvButtonFocus()) {
                Text("Back", color = RommTvColors.TextSecondary)
            }
        }

        Spacer(modifier = Modifier.height(16.dp))

        // Slot filter chips (RomM 5.4+ save slots)
        LazyRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            item {
                SlotFilterChip(
                    label = "All (${model.entries.size})",
                    selected = selectedSlotFilter == null,
                    onClick = { selectedSlotFilter = null },
                    modifier = Modifier
                        .focusRequester(firstChipFocusRequester)
                        .onGloballyPositioned { firstChipReady = true },
                )
            }
            items(slotTabs) { slotName ->
                val count = model.entries.count { it.slot == slotName }
                val label = if (count > 0) "$slotName ($count)" else slotName
                SlotFilterChip(
                    label = label,
                    selected = selectedSlotFilter == slotName,
                    onClick = { selectedSlotFilter = slotName },
                )
            }
        }

        if (selectedSlotFilter != null) {
            Spacer(modifier = Modifier.height(12.dp))
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                TvButton(onClick = { onPlayInSlot(selectedSlotFilter!!) }) {
                    Text(
                        text = if (visibleEntries.isEmpty()) {
                            "Start New Save in \"$selectedSlotFilter\""
                        } else {
                            "Play Latest in \"$selectedSlotFilter\""
                        },
                    )
                }
            }
        }

        Spacer(modifier = Modifier.height(16.dp))

        if (visibleEntries.isEmpty()) {
            Text(
                text = if (selectedSlotFilter != null) {
                    "No saves in slot \"$selectedSlotFilter\" yet. Use the button above to start playing in this slot."
                } else {
                    "No saves found for this game yet."
                },
                style = MaterialTheme.typography.bodyMedium,
                color = RommTvColors.TextSecondary,
            )
        } else {
            LazyColumn(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                items(visibleEntries.size) { index ->
                    val entry = visibleEntries[index]
                    SaveEntryRow(
                        entry = entry,
                        onClick = { onSelect(entry) },
                        modifier = if (index == 0) {
                            Modifier
                                .focusRequester(firstEntryFocusRequester)
                                .onGloballyPositioned { firstEntryReady = true }
                        } else {
                            Modifier
                        },
                    )
                }
            }
        }
    }

    LaunchedEffect(firstEntryReady, firstChipReady, visibleEntries.isEmpty()) {
        if (visibleEntries.isNotEmpty() && firstEntryReady) {
            runCatching { firstEntryFocusRequester.requestFocus() }
        } else if (visibleEntries.isEmpty() && firstChipReady) {
            runCatching { firstChipFocusRequester.requestFocus() }
        }
    }
}

@Composable
private fun SlotFilterChip(
    label: String,
    selected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(8.dp))
            .background(
                when {
                    isFocused -> RommTvColors.Romm500
                    selected -> RommTvColors.Romm600.copy(alpha = 0.55f)
                    else -> RommTvColors.NightLo
                },
            )
            .tvFocusRing(isFocused)
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            )
            .padding(horizontal = 14.dp, vertical = 8.dp),
    ) {
        Text(
            text = label,
            style = MaterialTheme.typography.labelLarge,
            color = if (isFocused || selected) RommTvColors.TextPrimary else RommTvColors.TextSecondary,
        )
    }
}

@Composable
private fun SaveEntryRow(
    entry: SavePickerEntryUiModel,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()

    Box(
        modifier = modifier
            .fillMaxWidth()
            .testTag("save_picker_entry_${entry.saveId}")
            .clip(RoundedCornerShape(8.dp))
            .background(if (isFocused) RommTvColors.Romm600.copy(alpha = 0.3f) else RommTvColors.NightLo)
            .tvFocusRing(isFocused)
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            )
            .padding(horizontal = 16.dp, vertical = 12.dp),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(modifier = Modifier.width(28.dp)) {
                if (entry.isDefaultSelection) {
                    Text(text = "✓", color = RommTvColors.Romm300, style = MaterialTheme.typography.titleMedium)
                }
            }
            Column(modifier = Modifier.weight(1f)) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    if (entry.isFavorite) {
                        Text(
                            text = "★",
                            color = RommTvColors.Romm300,
                            style = MaterialTheme.typography.bodyMedium,
                        )
                    }
                    Text(
                        text = entry.fileName,
                        style = MaterialTheme.typography.bodyMedium,
                        color = RommTvColors.TextPrimary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    val slotLabel = entry.slot?.takeIf { it.isNotBlank() } ?: "manual"
                    Text(
                        text = slotLabel,
                        style = MaterialTheme.typography.labelSmall,
                        color = RommTvColors.Romm300,
                        modifier = Modifier
                            .clip(RoundedCornerShape(4.dp))
                            .background(RommTvColors.Romm600.copy(alpha = 0.35f))
                            .padding(horizontal = 6.dp, vertical = 2.dp),
                    )
                }
                if (entry.sourceFileLabel != null) {
                    Text(
                        text = "From ${entry.sourceFileLabel}",
                        style = MaterialTheme.typography.labelMedium,
                        color = RommTvColors.Romm300,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(top = 2.dp),
                    )
                }
                Row(modifier = Modifier.padding(top = 2.dp)) {
                    val labelPart = entry.labels.takeIf { it.isNotEmpty() }?.joinToString(", ")
                    val meta = listOfNotNull(entry.coreId, entry.sizeText, entry.updatedAtText, labelPart)
                    Text(
                        text = meta.joinToString("  •  "),
                        style = MaterialTheme.typography.labelSmall,
                        color = RommTvColors.TextSecondary,
                    )
                }
            }
        }
    }
}
