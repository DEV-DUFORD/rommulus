package com.romm.androidtv.controller.ui

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.PrimaryTabRow
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.romm.androidtv.BuildConfig
import com.romm.androidtv.R
import com.romm.androidtv.controller.config.BindingSlot
import com.romm.androidtv.controller.config.ControllerHighlightRegion
import com.romm.androidtv.controller.config.CoreControlId
import com.romm.androidtv.controller.config.HighlightShape
import com.romm.androidtv.controller.config.StickDeadzones
import com.romm.androidtv.library.ui.RommTvColors
import com.romm.androidtv.library.ui.tvButtonFocus
import com.romm.androidtv.library.ui.tvFocusRing

/**
 * Shared, host-agnostic controller-configuration screen (CONTROLLER_SETTINGS.md §7).
 *
 * Receives state and callbacks only; it must not know whether it is hosted by
 * MainActivity or EmulationActivity. Handles player tabs, focus restoration,
 * the 40/60 artwork/binding split, capture/conflict/reset-all modals, and the
 * brief confirmation message.
 */
@Composable
@androidx.compose.material3.ExperimentalMaterial3Api
fun ControllerConfigScreen(
    state: ControllerConfigUiState,
    onBack: () -> Unit,
    onSelectTab: (playerIndex: Int) -> Unit,
    onAssignController: (playerIndex: Int, deviceId: Int?) -> Unit,
    onRowFocused: (controlId: CoreControlId) -> Unit,
    onRowSelected: (controlId: CoreControlId, bindingSlot: BindingSlot) -> Unit,
    onCalibrateSticks: () -> Unit,
    onCaptureDialogDismiss: () -> Unit,
    onCaptureClear: () -> Unit,
    onConflictResolution: (resolution: ConflictResolution) -> Unit,
    onResetPlayer: () -> Unit,
    onClearMappingsConfirm: () -> Unit,
    onClearMappingsRequest: () -> Unit,
    onClearMappingsCancel: () -> Unit,
    onResetAllConfirm: () -> Unit,
    onResetAllRequest: () -> Unit,
    onResetAllCancel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val currentPlayer = state.selectedPlayerIndex
    val currentOnRowSelected by rememberUpdatedState(onRowSelected)
    val currentOnSelectTab by rememberUpdatedState(onSelectTab)
    val currentOnBack by rememberUpdatedState(onBack)

    // Focus restoration: one FocusRequester per tab; track the last-focused row per tab.
    val tabFocusRequesters = remember(state.consoleName) { Array(4) { FocusRequester() } }
    val rowFocusRequesters =
        remember(state.consoleName) {
            mutableMapOf<Pair<Int, BindingSlot>, FocusRequester>()
        }
    val lastFocusedRowByPlayer = remember(state.consoleName) { IntArray(4) }
    val lastFocusedSlotByPlayer = remember(state.consoleName) {
        Array(4) { BindingSlot.PRIMARY }
    }
    val focusedTabIndex = remember(state.consoleName) { mutableStateOf<Int?>(null) }
    val focusedRowIndex = remember(state.consoleName) { mutableStateOf<Int?>(null) }
    val focusManager = LocalFocusManager.current
    val listState = remember(state.consoleName) { LazyListState() }
    var initialListPositioned by remember(state.consoleName) { mutableStateOf(false) }
    var listLaidOut by remember(state.consoleName) { mutableStateOf(false) }
    // Focus restoration can move the list before its first layout. Reset after layout and clear
    // that focus first so every newly opened console starts with its first mapping visible.
    LaunchedEffect(state.consoleName, listLaidOut) {
        if (!listLaidOut) return@LaunchedEffect
        focusManager.clearFocus(force = true)
        listState.scrollToItem(0)
        lastFocusedRowByPlayer[currentPlayer] = 0
        lastFocusedSlotByPlayer[currentPlayer] = BindingSlot.PRIMARY
        initialListPositioned = true
    }

    // Initial focus goes to the first binding row, but moving horizontally across
    // player tabs (e.g. Controller 1 -> Controller 2) must keep focus on the tab bar
    // rather than dropping back down to the mapping list (issue #11).
    LaunchedEffect(currentPlayer, initialListPositioned, listLaidOut) {
        if (!initialListPositioned || !listLaidOut) return@LaunchedEffect
        if (focusedTabIndex.value != null) return@LaunchedEffect
        val requester = rowFocusRequesters[
            lastFocusedRowByPlayer[currentPlayer] to lastFocusedSlotByPlayer[currentPlayer]
        ]
        if (requester != null) {
            focusManager.clearFocus()
            runCatching { requester.requestFocus() }
        }
    }

    // When the capture dialog closes after a successful mapping, restore focus to the
    // row/slot that was just remapped instead of letting Compose fall back to row 0.
    var wasCapturing by remember { mutableStateOf(false) }
    var controllerPickerPlayer by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(state.capture) {
        if (state.capture == null && wasCapturing) {
            val requester = rowFocusRequesters[
                lastFocusedRowByPlayer[currentPlayer] to lastFocusedSlotByPlayer[currentPlayer]
            ]
            if (requester != null) {
                focusManager.clearFocus()
                runCatching { requester.requestFocus() }
            }
        }
        wasCapturing = state.capture != null
    }

    Box(modifier = Modifier.fillMaxSize()) {
        Column(
            modifier = modifier
                .fillMaxSize()
                .background(RommTvColors.NightHi)
                .safeDrawingPadding()
                .onPreviewKeyEvent { keyEvent ->
                val action = keyEvent.nativeKeyEvent.action
                if (keyEvent.key == Key.Back && state.capture != null) {
                    return@onPreviewKeyEvent false
                }
                if (keyEvent.key == Key.Back) {
                    if (action == android.view.KeyEvent.ACTION_UP) currentOnBack()
                    true
                } else if (action != android.view.KeyEvent.ACTION_DOWN) {
                    return@onPreviewKeyEvent false
                } else when (keyEvent.key) {
                    Key.DirectionDown -> {
                        // Down from the selected tab returns to the last-focused row for that tab.
                        if (focusedTabIndex.value == currentPlayer) {
                            val idx = lastFocusedRowByPlayer[currentPlayer]
                            val slot = lastFocusedSlotByPlayer[currentPlayer]
                            rowFocusRequesters[idx to slot]?.requestFocus()
                            focusedTabIndex.value = null
                            true
                        } else false
                    }
                    Key.DirectionUp -> {
                        // Up from the first row enters the selected tab.
                        if (focusedRowIndex.value == 0) {
                            tabFocusRequesters[currentPlayer].requestFocus()
                            focusedRowIndex.value = null
                            true
                        } else false
                    }
                    else -> false
                }
            },
    ) {
        ControllerHeader(
            title = state.consoleName,
            onBack = currentOnBack,
            onResetPlayer = onResetPlayer,
            onClearMappingsRequest = onClearMappingsRequest,
        )

        PlayerTabRow(
            playerCount = state.playerCount,
            controllerLabels = state.playerControllerLabels,
            activePlayerIndex = state.activePlayerIndex,
            selectedIndex = currentPlayer,
            tabFocusRequesters = tabFocusRequesters,
            onFocused = { playerIndex ->
                focusedTabIndex.value = playerIndex
                currentOnSelectTab(playerIndex)
            },
            onSelectTab = { controllerPickerPlayer = it },
        )

        Row(
            modifier = Modifier
                .fillMaxWidth()
                .weight(1f)
                .padding(horizontal = 24.dp, vertical = 16.dp),
        ) {
            // Left 40%: artwork panel (base vector + focused highlight overlay).
            // Highlighting is opt-in via CONTROLLER_HIGHLIGHTING_ENABLED (defaults off).
            val focusedRegion = if (BuildConfig.CONTROLLER_HIGHLIGHTING_ENABLED) {
                state.rows.firstOrNull { it.controlId == state.focusedControlId }?.highlightRegion
            } else {
                null
            }
            ArtworkPlaceholder(
                consoleName = state.consoleName,
                artworkResourceId = state.artworkResourceId,
                focusedRegion = focusedRegion,
                modifier = Modifier.weight(0.4f).padding(end = 20.dp),
            )

            // Right 60%: scrollable binding rows + Reset All Controllers.
            BindingList(
                rows = state.rows,
                listState = listState,
                rowFocusRequesters = rowFocusRequesters,
                onFocusChanged = { index, slot, isFocused ->
                    if (isFocused) {
                        focusedRowIndex.value = index
                        lastFocusedRowByPlayer[currentPlayer] = index
                        lastFocusedSlotByPlayer[currentPlayer] = slot
                        if (BuildConfig.CONTROLLER_HIGHLIGHTING_ENABLED) {
                            state.rows.getOrNull(index)?.controlId?.let(onRowFocused)
                        }
                    } else if (focusedRowIndex.value == index) {
                        focusedRowIndex.value = null
                    }
                },
                onRowSelected = { controlId, slot -> currentOnRowSelected(controlId, slot) },
                stickDeadzones = state.selectedStickDeadzones,
                onCalibrateSticks = onCalibrateSticks,
                onResetAllRequest = onResetAllRequest,
                onListLaidOut = { listLaidOut = true },
                modifier = Modifier.weight(0.6f),
            )
        }

        // Persistent footer.
        Text(
            text = stringResource(R.string.controller_config_footer_hint),
            style = MaterialTheme.typography.labelSmall,
            color = RommTvColors.TextSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.fillMaxWidth().padding(bottom = 16.dp),
        )
    }

    // Brief non-blocking confirmation.
    state.lastAppliedMessage?.let { message ->
        Box(
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .padding(bottom = 48.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(RommTvColors.Romm500)
                .padding(horizontal = 16.dp, vertical = 10.dp),
        ) {
            Text(text = message, color = RommTvColors.TextPrimary, style = MaterialTheme.typography.bodyMedium)
        }
    }
    }

    // Capture dialog overlay (owned by the parallel worker).
    state.capture?.let { capture ->
        ControllerCaptureDialog(
            controlLabel = "${capture.controlLabel} (${capture.bindingSlotLabel})",
            playerLabel = capture.playerLabel,
            captureState = capture.captureState,
            connectedDeviceName = capture.connectedDeviceName,
            onDismiss = onCaptureDialogDismiss,
            onClear = onCaptureClear,
        )
    }

    // Conflict dialog.
    state.conflict?.let { conflict ->
        ConflictDialog(
            targetLabel = conflict.targetControlLabel,
            conflictingLabel = conflict.conflictingControlLabel,
            onSwap = { onConflictResolution(ConflictResolution.SWAP) },
            onReplace = { onConflictResolution(ConflictResolution.REPLACE) },
            onCancel = { onConflictResolution(ConflictResolution.CANCEL) },
        )
    }

    controllerPickerPlayer?.let { playerIndex ->
        ControllerSlotPickerDialog(
            playerIndex = playerIndex,
            controllers = state.connectedControllers,
            onSelect = { deviceId ->
                onAssignController(playerIndex, deviceId)
                controllerPickerPlayer = null
            },
            onDismiss = { controllerPickerPlayer = null },
        )
    }

    // Reset All Controllers confirmation.
    if (state.clearMappingsAwaitingConfirmation) {
        AlertDialog(
            onDismissRequest = onClearMappingsCancel,
            title = { Text(stringResource(R.string.controller_config_clear_mappings_title)) },
            text = { Text(stringResource(R.string.controller_config_clear_mappings_body)) },
            confirmButton = {
                TextButton(onClick = onClearMappingsConfirm, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_config_clear_mappings_confirm), color = RommTvColors.Romm300)
                }
            },
            dismissButton = {
                TextButton(onClick = onClearMappingsCancel, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_config_reset_all_cancel), color = RommTvColors.TextSecondary)
                }
            },
        )
    }

    if (state.resetAllAwaitingConfirmation) {
        AlertDialog(
            onDismissRequest = onResetAllCancel,
            title = { Text(stringResource(R.string.controller_config_reset_all_title)) },
            text = { Text(stringResource(R.string.controller_config_reset_all_body)) },
            confirmButton = {
                TextButton(onClick = onResetAllConfirm, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_config_reset_all_confirm), color = RommTvColors.Romm300)
                }
            },
            dismissButton = {
                TextButton(onClick = onResetAllCancel, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_config_reset_all_cancel), color = RommTvColors.TextSecondary)
                }
            },
        )
    }
}

@Composable
private fun ControllerHeader(
    title: String,
    onBack: () -> Unit,
    onResetPlayer: () -> Unit,
    onClearMappingsRequest: () -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        TextButton(onClick = onBack, modifier = Modifier.tvButtonFocus()) {
            Text(stringResource(R.string.controller_config_back), color = RommTvColors.TextSecondary)
        }
        Text(
            text = title,
            style = MaterialTheme.typography.headlineSmall,
            color = RommTvColors.TextPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).padding(horizontal = 12.dp),
        )
        val resetControllerLabel = stringResource(R.string.controller_config_reset_controller)
        TextButton(
            onClick = onResetPlayer,
            modifier = Modifier.tvButtonFocus().semantics { contentDescription = resetControllerLabel },
        ) { Text(resetControllerLabel, color = RommTvColors.TextSecondary) }
        val clearMappingsLabel = stringResource(R.string.controller_config_clear_mappings)
        TextButton(
            onClick = onClearMappingsRequest,
            modifier = Modifier.tvButtonFocus().semantics { contentDescription = clearMappingsLabel },
        ) { Text(clearMappingsLabel, color = RommTvColors.TextSecondary) }
    }
}

@Composable
@androidx.compose.material3.ExperimentalMaterial3Api
private fun PlayerTabRow(
    playerCount: Int,
    controllerLabels: List<String?>,
    activePlayerIndex: Int?,
    selectedIndex: Int,
    tabFocusRequesters: Array<FocusRequester>,
    onFocused: (playerIndex: Int) -> Unit,
    onSelectTab: (playerIndex: Int) -> Unit,
) {
    PrimaryTabRow(
        selectedTabIndex = selectedIndex,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
    ) {
        for (playerIndex in 0 until playerCount) {
            val interactionSource = remember { MutableInteractionSource() }
            val isFocused by interactionSource.collectIsFocusedAsState()
            val playerNumber = playerIndex + 1
            val tabContentDescription = stringResource(
                R.string.controller_config_player_tab_content_description,
                playerNumber,
            )
            Tab(
                selected = playerIndex == selectedIndex,
                onClick = { onSelectTab(playerIndex) },
                interactionSource = interactionSource,
                text = {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Text(
                            text = stringResource(R.string.controller_config_player_tab_label, playerNumber),
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextSecondary,
                        )
                        Text(
                            text = when {
                                activePlayerIndex == playerIndex ->
                                    stringResource(
                                        R.string.controller_config_player_device_active,
                                        controllerLabels.getOrNull(playerIndex)
                                            ?: stringResource(R.string.controller_config_player_device_disconnected),
                                    )
                                else -> controllerLabels.getOrNull(playerIndex)
                                    ?: stringResource(R.string.controller_config_player_device_disconnected)
                            },
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            style = MaterialTheme.typography.labelSmall,
                            color = if (activePlayerIndex == playerIndex) {
                                RommTvColors.Romm300
                            } else {
                                RommTvColors.TextSecondary
                            },
                        )
                    }
                },
                modifier = Modifier
                    .focusRequester(tabFocusRequesters[playerIndex])
                    .then(
                        if (isFocused) Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(8.dp))
                        else Modifier,
                    )
                    .onFocusChanged { if (it.isFocused) onFocused(playerIndex) }
                    .semantics { contentDescription = tabContentDescription },
            )
        }
    }
}

@Composable
private fun ControllerSlotPickerDialog(
    playerIndex: Int,
    controllers: List<ConnectedControllerInfo>,
    onSelect: (Int?) -> Unit,
    onDismiss: () -> Unit,
) {
    val options = listOf<ConnectedControllerInfo?>(null) + controllers
    AlertDialog(
        onDismissRequest = onDismiss,
        title = {
            Text(stringResource(R.string.controller_port_picker_title, playerIndex + 1))
        },
        text = {
            LazyColumn(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                items(options, key = { it?.deviceId ?: Int.MIN_VALUE }) { controller ->
                    TextButton(
                        onClick = { onSelect(controller?.deviceId) },
                        modifier = Modifier.fillMaxWidth().tvButtonFocus(),
                    ) {
                        Column(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalAlignment = Alignment.Start,
                        ) {
                            Text(
                                controller?.name?.takeIf(String::isNotBlank)
                                    ?: stringResource(R.string.controller_port_picker_none),
                            )
                            controller?.slotIndex?.let { currentSlot ->
                                Text(
                                    stringResource(
                                        R.string.controller_port_picker_current_port,
                                        currentSlot + 1,
                                    ),
                                    style = MaterialTheme.typography.labelSmall,
                                    color = RommTvColors.TextSecondary,
                                )
                            }
                        }
                    }
                }
            }
        },
        confirmButton = {},
        dismissButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.tvButtonFocus()) {
                Text(stringResource(R.string.controller_config_reset_all_cancel))
            }
        },
    )
}

@Composable
private fun BindingList(
    rows: List<ControllerBindingRow>,
    listState: androidx.compose.foundation.lazy.LazyListState,
    rowFocusRequesters: MutableMap<Pair<Int, BindingSlot>, FocusRequester>,
    onFocusChanged: (index: Int, slot: BindingSlot, isFocused: Boolean) -> Unit,
    onRowSelected: (CoreControlId, BindingSlot) -> Unit,
    stickDeadzones: StickDeadzones?,
    onCalibrateSticks: () -> Unit,
    onResetAllRequest: () -> Unit,
    onListLaidOut: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Column(modifier = modifier.fillMaxWidth()) {
        Row(modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp)) {
            Text(text = "", modifier = Modifier.weight(0.34f))
            Text(
                text = BindingSlot.PRIMARY.displayName,
                style = MaterialTheme.typography.labelMedium,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.weight(0.33f).padding(horizontal = 6.dp),
            )
            Text(
                text = BindingSlot.SECONDARY.displayName,
                style = MaterialTheme.typography.labelMedium,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.weight(0.33f).padding(horizontal = 6.dp),
            )
        }
        LazyColumn(
            state = listState,
            modifier = Modifier.fillMaxWidth().weight(1f).onGloballyPositioned { onListLaidOut() },
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            items(
                count = rows.size,
                key = { index -> rows[index].controlId.id },
            ) { index ->
                val row = rows[index]
                BindingRow(
                    row = row,
                    onFocusRequesterCreated = { slot, requester ->
                        rowFocusRequesters[index to slot] = requester
                    },
                    onFocusRequesterDisposed = { slot ->
                        rowFocusRequesters.remove(index to slot)
                    },
                    onFocusChanged = { slot, focused -> onFocusChanged(index, slot, focused) },
                    onMappingSelected = { slot -> onRowSelected(row.controlId, slot) },
                )
            }
            item(key = "stick_deadzone") {
                StickDeadzoneRow(deadzones = stickDeadzones, onClick = onCalibrateSticks)
            }
            item(key = "reset_all") {
                ResetAllRow(onClick = onResetAllRequest)
            }
        }
    }
}

@Composable
private fun BindingRow(
    row: ControllerBindingRow,
    onFocusRequesterCreated: (BindingSlot, FocusRequester) -> Unit,
    onFocusRequesterDisposed: (BindingSlot) -> Unit,
    onFocusChanged: (BindingSlot, Boolean) -> Unit,
    onMappingSelected: (BindingSlot) -> Unit,
    modifier: Modifier = Modifier,
) {
    val primaryFocusRequester = remember { FocusRequester() }
    val secondaryFocusRequester = remember { FocusRequester() }

    DisposableEffect(primaryFocusRequester, secondaryFocusRequester) {
        onFocusRequesterCreated(BindingSlot.PRIMARY, primaryFocusRequester)
        onFocusRequesterCreated(BindingSlot.SECONDARY, secondaryFocusRequester)
        onDispose {
            onFocusRequesterDisposed(BindingSlot.PRIMARY)
            onFocusRequesterDisposed(BindingSlot.SECONDARY)
        }
    }

    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(8.dp))
            .background(RommTvColors.NightLo)
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            text = row.label,
            style = MaterialTheme.typography.bodyLarge,
            color = RommTvColors.TextPrimary,
            maxLines = 1,
            modifier = Modifier.weight(0.34f).padding(horizontal = 6.dp),
        )
        BindingCell(
            controlLabel = row.label,
            slot = BindingSlot.PRIMARY,
            bindingLabel = row.primaryBindingLabel,
            focusRequester = primaryFocusRequester,
            onFocusChanged = { focused -> onFocusChanged(BindingSlot.PRIMARY, focused) },
            onClick = { onMappingSelected(BindingSlot.PRIMARY) },
            modifier = Modifier.weight(0.33f),
        )
        BindingCell(
            controlLabel = row.label,
            slot = BindingSlot.SECONDARY,
            bindingLabel = row.secondaryBindingLabel,
            focusRequester = secondaryFocusRequester,
            onFocusChanged = { focused -> onFocusChanged(BindingSlot.SECONDARY, focused) },
            onClick = { onMappingSelected(BindingSlot.SECONDARY) },
            modifier = Modifier.weight(0.33f),
        )
    }
}

@Composable
private fun BindingCell(
    controlLabel: String,
    slot: BindingSlot,
    bindingLabel: String,
    onFocusChanged: (Boolean) -> Unit,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    focusRequester: FocusRequester? = null,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()

    Text(
        text = bindingLabel,
        style = MaterialTheme.typography.bodyMedium,
        color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextSecondary,
        maxLines = 1,
        overflow = TextOverflow.Ellipsis,
        modifier = modifier
            .padding(horizontal = 4.dp)
            .clip(RoundedCornerShape(6.dp))
            .then(
                if (isFocused) Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(6.dp))
                else Modifier,
            )
            .then(if (focusRequester != null) Modifier.focusRequester(focusRequester) else Modifier)
            .onFocusChanged { onFocusChanged(it.isFocused) }
            .clickable(interactionSource = interactionSource, indication = null, onClick = onClick)
            .padding(horizontal = 10.dp, vertical = 10.dp)
            .semantics {
                contentDescription = "$controlLabel, ${slot.displayName}, $bindingLabel"
            },
    )
}

/** Shows the selected controller's stick deadzones, or that it has none connected, and opens the calibration. */
@Composable
private fun StickDeadzoneRow(deadzones: StickDeadzones?, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(8.dp))
            .background(RommTvColors.NightLo)
            .then(
                if (isFocused) Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(8.dp))
                else Modifier,
            )
            .clickable(interactionSource = interactionSource, indication = null, onClick = onClick)
            .padding(horizontal = 18.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = stringResource(R.string.stick_deadzone),
                style = MaterialTheme.typography.bodyLarge,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(R.string.stick_deadzone_scope),
                style = MaterialTheme.typography.labelSmall,
                color = RommTvColors.TextSecondary,
            )
        }
        Text(
            text = deadzones?.let { stringResource(R.string.stick_deadzone_values, it.left, it.right) }
                ?: stringResource(R.string.stick_deadzone_no_controller),
            style = MaterialTheme.typography.bodyMedium,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextSecondary,
        )
    }
}

@Composable
private fun ResetAllRow(onClick: () -> Unit, modifier: Modifier = Modifier) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    val resetAllLabel = stringResource(R.string.controller_config_reset_all)
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(8.dp))
            .background(if (isFocused) RommTvColors.Romm500.copy(alpha = 0.15f) else Color.Transparent)
            .then(
                if (isFocused) Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(8.dp))
                else Modifier,
            )
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            )
            .padding(horizontal = 16.dp, vertical = 14.dp)
            .semantics { contentDescription = resetAllLabel },
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.Center,
    ) {
        Text(
            text = resetAllLabel,
            style = MaterialTheme.typography.bodyLarge,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextSecondary,
        )
    }
}

/**
 * Artwork panel. The focused region clips a second, tinted rendering of the same vector,
 * so highlights can only appear on actual artwork pixels and never as detached geometry.
 */
@Composable
private fun ArtworkPlaceholder(
    consoleName: String,
    artworkResourceId: Int,
    focusedRegion: ControllerHighlightRegion?,
    modifier: Modifier = Modifier,
) {
    val artworkPainter = painterResource(id = artworkResourceId)
    Box(
        modifier = modifier
            .fillMaxSize()
            .clip(RoundedCornerShape(12.dp))
            .background(RommTvColors.NightLo),
    ) {
        Text(
            text = consoleName,
            style = MaterialTheme.typography.titleMedium,
            color = RommTvColors.TextPrimary,
            modifier = Modifier
                .align(Alignment.TopStart)
                .padding(20.dp),
        )
        Image(
            painter = artworkPainter,
            contentDescription = null,
            modifier = Modifier
                .fillMaxSize()
                .padding(36.dp)
                .alpha(if (focusedRegion == null) 0.72f else 0.45f),
        )
        androidx.compose.foundation.Canvas(
            modifier = Modifier
                .fillMaxSize()
                .padding(36.dp),
        ) {
            focusedRegion?.let { region ->
                val artworkSide = minOf(size.width, size.height)
                val artworkLeft = (size.width - artworkSide) / 2f
                val artworkTop = (size.height - artworkSide) / 2f
                val width = artworkSide * region.width
                val height = artworkSide * region.height
                val left = artworkLeft + artworkSide * region.x
                val top = artworkTop + artworkSide * region.y
                val bounds = Rect(left, top, left + width, top + height)
                val clip = Path().apply {
                    when (region.shape) {
                        HighlightShape.CIRCLE, HighlightShape.OVAL -> addOval(bounds)
                        HighlightShape.RECT -> addRect(bounds)
                    }
                }
                clipPath(clip) {
                    translate(left = artworkLeft, top = artworkTop) {
                        with(artworkPainter) {
                            draw(
                                size = Size(artworkSide, artworkSide),
                                colorFilter = ColorFilter.tint(RommTvColors.Romm300),
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun ConflictDialog(
    targetLabel: String,
    conflictingLabel: String,
    onSwap: () -> Unit,
    onReplace: () -> Unit,
    onCancel: () -> Unit,
) {
    AlertDialog(
        onDismissRequest = onCancel,
        title = { Text(stringResource(R.string.controller_conflict_title)) },
        text = {
            Text(
                stringResource(
                    R.string.controller_conflict_body,
                    conflictingLabel,
                    targetLabel,
                ),
            )
        },
        confirmButton = {
            TextButton(onClick = onSwap, modifier = Modifier.tvButtonFocus()) {
                Text(stringResource(R.string.controller_conflict_swap), color = RommTvColors.Romm300)
            }
        },
        dismissButton = {
            Row {
                TextButton(onClick = onReplace, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_conflict_replace), color = RommTvColors.Romm300)
                }
                TextButton(onClick = onCancel, modifier = Modifier.tvButtonFocus()) {
                    Text(stringResource(R.string.controller_config_reset_all_cancel), color = RommTvColors.TextSecondary)
                }
            }
        },
    )
}
