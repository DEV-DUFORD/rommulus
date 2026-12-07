package com.romm.desktop.streaming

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
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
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
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.romm.desktop.ui.components.LocalRommulusColors
import com.romm.desktop.ui.components.TvButton
import com.romm.desktop.ui.components.TvOutlinedButton
import com.romm.desktop.ui.navigation.LocalFocusNavigator
import com.romm.desktop.ui.navigation.focusableItem

/**
 * Full-window overlay rendered inside [com.romm.desktop.RommulusDesktopApp] whenever a
 * RomM remote container streaming session is claiming, prompting for memory-card import,
 * active, or surfacing an error. Mirrors Android's `StreamingActivity` UX.
 */
@Composable
@OptIn(ExperimentalComposeUiApi::class)
fun DesktopStreamOverlay(
    manager: DesktopStreamSessionManager,
    modifier: Modifier = Modifier,
) {
    val state by manager.uiState.collectAsState()
    if (state is DesktopStreamSessionManager.UiState.Idle) return

    val colors = LocalRommulusColors.current
    val navigator = LocalFocusNavigator.current
    val focusManager = LocalFocusManager.current
    val focusOverrideOwner = remember { Any() }
    val overlayFocusRequester = remember { FocusRequester() }

    // Key sub-menu / confirm state on the active session claim identity (not `state`),
    // so statusNotice updates during Save/Load State do not dismiss the Save States view.
    val activeSessionKey = (state as? DesktopStreamSessionManager.UiState.Active)?.claim
    var showSaveStates by remember(activeSessionKey) { mutableStateOf(false) }
    var showDisconnectConfirm by remember(activeSessionKey) { mutableStateOf(false) }

    val handleOverlayBack = {
        when {
            showDisconnectConfirm -> showDisconnectConfirm = false
            showSaveStates -> showSaveStates = false
            manager.uiState.value is DesktopStreamSessionManager.UiState.Active -> Unit
            else -> manager.dismiss()
        }
    }

    DisposableEffect(navigator, focusManager, focusOverrideOwner) {
        navigator.installSpatialFocusOverride(
            owner = focusOverrideOwner,
            moveFocus = focusManager::moveFocus,
            onBack = { handleOverlayBack() },
        )
        onDispose { navigator.removeSpatialFocusOverride(focusOverrideOwner) }
    }
    LaunchedEffect(Unit) { runCatching { overlayFocusRequester.requestFocus() } }

    Box(
        modifier = modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.80f))
            .focusProperties { exit = { FocusRequester.Cancel } }
            .focusGroup()
            .focusRequester(overlayFocusRequester)
            .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {},
        contentAlignment = Alignment.Center,
    ) {
        when (val current = state) {
            DesktopStreamSessionManager.UiState.Idle -> Unit

            is DesktopStreamSessionManager.UiState.Claiming -> {
                val cancelFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { cancelFocus.requestFocus() } }
                Column(
                    modifier = Modifier
                        .widthIn(max = 500.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(colors.nightHi)
                        .padding(28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    CircularProgressIndicator(color = colors.romm500)
                    Spacer(modifier = Modifier.height(20.dp))
                    Text(
                        text = current.romTitle,
                        style = MaterialTheme.typography.headlineSmall,
                        color = colors.textPrimary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(8.dp))
                    Text(
                        text = current.message,
                        style = MaterialTheme.typography.bodyMedium,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(20.dp))
                    TvOutlinedButton(
                        onClick = manager::dismiss,
                        modifier = Modifier
                            .focusRequester(cancelFocus)
                            .focusableItem("stream:cancel-claim", navigator, manager::dismiss),
                    ) {
                        Text("Cancel")
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.MemoryCardPrompt -> {
                val adoptFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { adoptFocus.requestFocus() } }
                val adoptAction = {
                    manager.startStream(
                        romId = current.romId,
                        romTitle = current.romTitle,
                        container = current.container,
                        multiplayer = current.multiplayer,
                        cardImport = "adopt",
                        resumeChoice = current.resumeChoice,
                    )
                }
                val discardAction = {
                    manager.startStream(
                        romId = current.romId,
                        romTitle = current.romTitle,
                        container = current.container,
                        multiplayer = current.multiplayer,
                        cardImport = "discard",
                        resumeChoice = current.resumeChoice,
                    )
                }
                Column(
                    modifier = Modifier
                        .widthIn(max = 560.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(colors.nightHi)
                        .padding(28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Text(
                        text = "Existing Memory Card Found",
                        style = MaterialTheme.typography.headlineSmall,
                        color = colors.textPrimary,
                    )
                    Spacer(modifier = Modifier.height(12.dp))
                    Text(
                        text = current.summary
                            ?: current.reason
                            ?: "The streaming container holds an unadopted memory card. Would you like to adopt it or start fresh?",
                        style = MaterialTheme.typography.bodyMedium,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(20.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        TvButton(
                            onClick = adoptAction,
                            modifier = Modifier
                                .focusRequester(adoptFocus)
                                .focusableItem("stream:card-adopt", navigator, adoptAction),
                        ) {
                            Text("Adopt Memory Card")
                        }
                        TvOutlinedButton(
                            onClick = discardAction,
                            modifier = Modifier.focusableItem("stream:card-discard", navigator, discardAction),
                        ) {
                            Text("Discard & Start Fresh")
                        }
                        TvOutlinedButton(
                            onClick = manager::dismiss,
                            modifier = Modifier.focusableItem("stream:card-cancel", navigator, manager::dismiss),
                        ) {
                            Text("Cancel")
                        }
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.Error -> {
                val primaryFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { primaryFocus.requestFocus() } }
                val retryAction = {
                    val joinTarget = current.joinSession
                    if (joinTarget != null) {
                        manager.joinSession(joinTarget)
                    } else {
                        manager.startStream(
                            romId = current.romId,
                            romTitle = current.romTitle,
                            container = current.container,
                            multiplayer = current.multiplayer,
                            resumeChoice = current.resumeChoice,
                        )
                    }
                }
                Column(
                    modifier = Modifier
                        .widthIn(max = 540.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(colors.nightHi)
                        .padding(28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Text(
                        text = "Streaming Unavailable",
                        style = MaterialTheme.typography.headlineSmall,
                        color = colors.textPrimary,
                    )
                    Spacer(modifier = Modifier.height(10.dp))
                    Text(
                        text = current.message,
                        style = MaterialTheme.typography.bodyMedium,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(20.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        if (current.retryable) {
                            TvButton(
                                onClick = retryAction,
                                modifier = Modifier
                                    .focusRequester(primaryFocus)
                                    .focusableItem("stream:error-retry", navigator, retryAction),
                            ) {
                                Text("Retry")
                            }
                            TvOutlinedButton(
                                onClick = manager::dismiss,
                                modifier = Modifier.focusableItem("stream:error-back", navigator, manager::dismiss),
                            ) {
                                Text("Back")
                            }
                        } else {
                            TvButton(
                                onClick = manager::dismiss,
                                modifier = Modifier
                                    .focusRequester(primaryFocus)
                                    .focusableItem("stream:error-back", navigator, manager::dismiss),
                            ) {
                                Text("Back")
                            }
                        }
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.Active -> {
                val primaryFocus = remember { FocusRequester() }
                LaunchedEffect(activeSessionKey, showSaveStates, showDisconnectConfirm) {
                    if (!showSaveStates && !showDisconnectConfirm) runCatching { primaryFocus.requestFocus() }
                }
                val label = current.container.label.ifBlank { current.container.platform.uppercase() }
                val hasManualStateSlots = !current.isJoiner &&
                    current.container.supportsLiveStates &&
                    current.container.capabilities.maxSlots > 0

                Column(
                    modifier = Modifier
                        .width(440.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(colors.nightHi)
                        .padding(24.dp)
                        .verticalScroll(rememberScrollState()),
                ) {
                    Text(
                        text = current.romTitle,
                        style = MaterialTheme.typography.headlineSmall,
                        color = colors.textPrimary,
                    )
                    Text(
                        text = when {
                            current.isJoiner && !current.hostUsername.isNullOrBlank() ->
                                "Joined ${current.hostUsername}'s stream ($label)"
                            current.isJoiner -> "Multiplayer stream ($label)"
                            current.multiplayer -> "Streaming via $label • Multiplayer"
                            else -> "Streaming via $label"
                        },
                        style = MaterialTheme.typography.labelMedium,
                        color = colors.romm300,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                    current.statusNotice?.let { notice ->
                        Spacer(modifier = Modifier.height(10.dp))
                        Text(
                            text = notice,
                            style = MaterialTheme.typography.bodySmall,
                            color = colors.romm300,
                        )
                    }

                    Spacer(modifier = Modifier.height(20.dp))

                    if (current.exiting) {
                        Box(
                            modifier = Modifier.fillMaxWidth().padding(vertical = 12.dp),
                            contentAlignment = Alignment.Center,
                        ) {
                            CircularProgressIndicator(color = colors.romm500)
                        }
                    } else if (showSaveStates && hasManualStateSlots) {
                        val slots = (1..current.container.capabilities.maxSlots.coerceAtMost(5)).toList()
                        Text(
                            text = "Live Save States",
                            style = MaterialTheme.typography.titleMedium,
                            color = colors.textPrimary,
                        )
                        Spacer(modifier = Modifier.height(12.dp))
                        slots.forEach { slot ->
                            val saveAction = { manager.performSlotControl(isSave = true, slot = slot) }
                            val loadAction = { manager.performSlotControl(isSave = false, slot = slot) }
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                TvOutlinedButton(
                                    onClick = saveAction,
                                    modifier = Modifier
                                        .weight(1f)
                                        .focusableItem("stream:save-slot-$slot", navigator, saveAction),
                                ) {
                                    Text("Save #$slot")
                                }
                                TvOutlinedButton(
                                    onClick = loadAction,
                                    modifier = Modifier
                                        .weight(1f)
                                        .focusableItem("stream:load-slot-$slot", navigator, loadAction),
                                ) {
                                    Text("Load #$slot")
                                }
                            }
                            Spacer(modifier = Modifier.height(8.dp))
                        }
                        val backFromStatesAction = { showSaveStates = false }
                        TvOutlinedButton(
                            onClick = backFromStatesAction,
                            modifier = Modifier
                                .fillMaxWidth()
                                .focusableItem("stream:states-back", navigator, backFromStatesAction),
                        ) {
                            Text("Back")
                        }
                    } else {
                        TvButton(
                            onClick = manager::reopenStreamWindow,
                            modifier = Modifier
                                .fillMaxWidth()
                                .focusRequester(primaryFocus)
                                .focusableItem("stream:reopen", navigator, manager::reopenStreamWindow),
                        ) {
                            Text("Re-open Stream Window")
                        }
                        Spacer(modifier = Modifier.height(8.dp))

                        if (current.isJoiner) {
                            val leaveAction = { manager.endStream(save = false) }
                            TvOutlinedButton(
                                onClick = leaveAction,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .focusableItem("stream:leave", navigator, leaveAction),
                            ) {
                                Text("Leave Stream")
                            }
                        } else {
                            if (hasManualStateSlots) {
                                val openStatesAction = { showSaveStates = true }
                                TvOutlinedButton(
                                    onClick = openStatesAction,
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .focusableItem("stream:save-states", navigator, openStatesAction),
                                ) {
                                    Text("Save States")
                                }
                                Spacer(modifier = Modifier.height(8.dp))
                            }

                            val saveExitAction = { manager.endStream(save = true) }
                            TvOutlinedButton(
                                onClick = saveExitAction,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .focusableItem("stream:save-exit", navigator, saveExitAction),
                            ) {
                                Text("Save & Exit")
                            }
                            Spacer(modifier = Modifier.height(8.dp))

                            val openDisconnectAction = { showDisconnectConfirm = true }
                            TvOutlinedButton(
                                onClick = openDisconnectAction,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .focusableItem("stream:disconnect", navigator, openDisconnectAction),
                            ) {
                                Text("Exit Without Save State")
                            }
                        }
                        Spacer(modifier = Modifier.height(12.dp))
                        val shortcutHint = if (current.pauseShortcutLabel == "Disabled") {
                            "Press F9 inside the game window for the in-stream Pause Menu"
                        } else {
                            "Press ${current.pauseShortcutLabel} (or F9) inside the game window for the in-stream Pause Menu"
                        }
                        Text(
                            text = shortcutHint,
                            style = MaterialTheme.typography.bodySmall,
                            color = colors.textSecondary,
                            textAlign = TextAlign.Center,
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }
                }

                if (showDisconnectConfirm) {
                    val cancelFocus = remember { FocusRequester() }
                    val disconnectFocus = remember { FocusRequester() }
                    LaunchedEffect(Unit) { runCatching { cancelFocus.requestFocus() } }
                    val cancelAction = { showDisconnectConfirm = false }
                    val confirmAction = {
                        showDisconnectConfirm = false
                        manager.endStream(save = false)
                    }
                    Box(
                        modifier = Modifier
                            .fillMaxSize()
                            .background(Color.Black.copy(alpha = 0.65f))
                            .focusProperties { exit = { FocusRequester.Cancel } }
                            .focusGroup()
                            .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {},
                        contentAlignment = Alignment.Center,
                    ) {
                        Column(
                            modifier = Modifier
                                .widthIn(max = 440.dp)
                                .clip(RoundedCornerShape(16.dp))
                                .background(colors.nightLo)
                                .padding(24.dp),
                        ) {
                            Text(
                                text = "Exit without saving state?",
                                style = MaterialTheme.typography.headlineSmall,
                                color = colors.textPrimary,
                            )
                            Spacer(modifier = Modifier.height(10.dp))
                            Text(
                                text = "No exit save state will be created. Any in-game saves written during this session will still sync to RomM.",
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
                                        .focusProperties { right = disconnectFocus }
                                        .focusableItem("stream:disconnect-cancel", navigator, cancelAction),
                                ) {
                                    Text("Cancel")
                                }
                                TvButton(
                                    onClick = confirmAction,
                                    modifier = Modifier
                                        .weight(1f)
                                        .focusRequester(disconnectFocus)
                                        .focusProperties { left = cancelFocus }
                                        .focusableItem("stream:disconnect-confirm", navigator, confirmAction),
                                ) {
                                    Text("Exit Stream")
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
