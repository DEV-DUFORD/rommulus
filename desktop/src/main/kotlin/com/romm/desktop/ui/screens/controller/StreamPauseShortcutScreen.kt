package com.romm.desktop.ui.screens.controller

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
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
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.romm.androidtv.controller.capture.CaptureTarget
import com.romm.androidtv.controller.config.BindingSlot
import com.romm.androidtv.controller.config.CoreControlId
import com.romm.androidtv.controller.config.CoreControllerConfig
import com.romm.androidtv.controller.config.CoreControllerProfiles
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.desktop.DesktopAppCoordinator
import com.romm.desktop.controller.DesktopCaptureCoordinator
import com.romm.desktop.controller.DesktopCapturePump
import com.romm.desktop.controller.DesktopCaptureState
import com.romm.desktop.controller.DesktopControllerRouter
import com.romm.desktop.ui.components.LocalRommulusColors
import com.romm.desktop.ui.components.TvOutlinedButton
import com.romm.desktop.ui.navigation.LocalFocusNavigator
import com.romm.desktop.ui.navigation.focusableItem
import com.romm.desktop.ui.navigation.keyboardShortcuts
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Focused desktop controller-settings screen for configuring the global remote-streaming
 * Pause Menu shortcut (default `L3 + R3`).
 */
@Composable
fun StreamPauseShortcutScreen(
    coordinator: DesktopAppCoordinator,
    controllerRouter: DesktopControllerRouter,
    onCaptureActiveChanged: (Boolean) -> Unit = {},
) {
    val colors = LocalRommulusColors.current
    val focusNavigator = LocalFocusNavigator.current
    val scope = rememberCoroutineScope()
    val repository = coordinator.controllerConfigRepository

    val config by repository
        .observeCore(CoreControllerProfiles.STREAMING_CORE_ID)
        .collectAsState(
            initial = CoreControllerConfig(
                CoreControllerProfiles.STREAMING_CORE_ID,
                CoreControllerProfiles.streamingProfile.defaults,
            ),
        )
    val shortcut = remember(config) { StreamPauseShortcut.fromConfig(config) }

    val captureCoordinator = remember { DesktopCaptureCoordinator(scope) }
    val capturePump = remember {
        DesktopCapturePump(coordinator.controllerInputSource, captureCoordinator, scope)
    }
    val captureState by captureCoordinator.state.collectAsState()
    val connectedControllers by controllerRouter.connectedControllers.collectAsState()

    var pendingSlot by remember { mutableStateOf<BindingSlot?>(null) }
    var lastEditedSlot by remember { mutableStateOf(BindingSlot.PRIMARY) }
    var feedback by remember { mutableStateOf<String?>(null) }

    DisposableEffect(capturePump) {
        capturePump.start()
        onDispose {
            onCaptureActiveChanged(false)
            captureCoordinator.cancel()
            capturePump.stop()
        }
    }

    LaunchedEffect(feedback) {
        if (feedback != null) {
            delay(2_500)
            feedback = null
        }
    }

    LaunchedEffect(Unit) {
        repeat(10) {
            if (focusNavigator.focusItem("stream-shortcut-primary")) return@LaunchedEffect
            delay(16)
        }
    }

    fun restoreSlotFocus(slot: BindingSlot) {
        val key = if (slot == BindingSlot.PRIMARY) "stream-shortcut-primary" else "stream-shortcut-secondary"
        scope.launch {
            delay(80)
            focusNavigator.focusItem(key)
        }
    }

    fun finishCapture(message: String? = null) {
        val slot = pendingSlot
        pendingSlot = null
        onCaptureActiveChanged(false)
        if (message != null) feedback = message
        if (slot != null) restoreSlotFocus(slot)
    }

    LaunchedEffect(captureState) {
        val slot = pendingSlot ?: return@LaunchedEffect
        when (val state = captureState) {
            is DesktopCaptureState.Result -> {
                repository.setBinding(
                    coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                    playerIndex = 0,
                    controlId = CoreControlId.PAUSE_MENU,
                    binding = state.binding,
                    bindingSlot = slot,
                )
                finishCapture("${slot.displayName} button set to ${desktopBindingLabel(state.binding)}")
            }
            DesktopCaptureState.Cancelled -> finishCapture()
            DesktopCaptureState.TimedOut -> finishCapture("Capture timed out")
            DesktopCaptureState.NoDeviceAssigned -> finishCapture("No controller connected")
            DesktopCaptureState.Idle,
            DesktopCaptureState.AwaitingNeutral,
            DesktopCaptureState.Capturing -> Unit
        }
    }

    fun beginCapture(slot: BindingSlot) {
        if (pendingSlot != null) return
        val deviceIds = connectedControllers.mapTo(mutableSetOf()) { it.id }
        lastEditedSlot = slot
        pendingSlot = slot
        onCaptureActiveChanged(true)
        captureCoordinator.beginCapture(
            slotIndex = 0,
            deviceIds = deviceIds,
            target = CaptureTarget.Digital,
        )
    }

    val resetDefaultAction: () -> Unit = {
        scope.launch {
            repository.resetCore(CoreControllerProfiles.STREAMING_CORE_ID)
            feedback = "Reset to default (L3 + R3)"
        }
    }
    val disableAction: () -> Unit = {
        scope.launch {
            repository.clearPlayerMappings(CoreControllerProfiles.STREAMING_CORE_ID, 0)
            feedback = "Controller shortcut disabled (use F9)"
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(colors.nightHi)
            .keyboardShortcuts(
                onBack = {
                    if (pendingSlot != null) {
                        captureCoordinator.cancel()
                        finishCapture()
                    } else {
                        coordinator.onBack()
                    }
                },
                onSearch = {},
                onQuit = {},
            ),
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 32.dp, vertical = 24.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                TextButton(
                    onClick = { coordinator.onBack() },
                    modifier = Modifier.focusableItem("stream-shortcut-back", focusNavigator) {
                        coordinator.onBack()
                    },
                ) {
                    Text("Back")
                }
                Text(
                    text = "Streamed Games",
                    style = MaterialTheme.typography.headlineMedium,
                    color = colors.textPrimary,
                    modifier = Modifier.padding(start = 12.dp),
                )
            }

            Spacer(modifier = Modifier.height(20.dp))

            Column(
                modifier = Modifier
                    .widthIn(max = 680.dp)
                    .fillMaxWidth(),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(
                    text = "Pause Menu Shortcut",
                    style = MaterialTheme.typography.titleLarge,
                    color = colors.romm300,
                )
                Text(
                    text = "Choose which controller button(s) open the Pause Menu during streamed games. " +
                        "Set both slots to require holding two buttons, clear one slot for a single button, " +
                        "or disable the controller shortcut (F9 always remains available).",
                    style = MaterialTheme.typography.bodyMedium,
                    color = colors.textSecondary,
                )

                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(10.dp))
                        .background(colors.nightLo)
                        .padding(horizontal = 20.dp, vertical = 14.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = "Active Shortcut",
                        style = MaterialTheme.typography.labelLarge,
                        color = colors.textSecondary,
                    )
                    Text(
                        text = shortcut.actionDescription(::desktopBindingLabel),
                        style = MaterialTheme.typography.titleMedium,
                        color = colors.romm300,
                    )
                }

                Spacer(modifier = Modifier.height(4.dp))

                StreamShortcutSlotCard(
                    label = "Primary Button",
                    valueLabel = desktopBindingLabel(shortcut.primary),
                    focusKey = "stream-shortcut-primary",
                    onClick = { beginCapture(BindingSlot.PRIMARY) },
                )

                StreamShortcutSlotCard(
                    label = "Secondary Button",
                    valueLabel = desktopBindingLabel(shortcut.secondary),
                    focusKey = "stream-shortcut-secondary",
                    onClick = { beginCapture(BindingSlot.SECONDARY) },
                )

                Spacer(modifier = Modifier.height(8.dp))

                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    TvOutlinedButton(
                        onClick = resetDefaultAction,
                        modifier = Modifier.focusableItem(
                            "stream-shortcut-reset",
                            focusNavigator,
                            resetDefaultAction,
                        ),
                    ) {
                        Text("Reset to Default (L3 + R3)")
                    }
                    TvOutlinedButton(
                        onClick = disableAction,
                        modifier = Modifier.focusableItem(
                            "stream-shortcut-disable",
                            focusNavigator,
                            disableAction,
                        ),
                    ) {
                        Text("Disable Shortcut")
                    }
                }
            }
        }

        feedback?.let { message ->
            Box(
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .padding(bottom = 32.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(colors.romm500)
                    .padding(horizontal = 16.dp, vertical = 10.dp),
            ) {
                Text(
                    text = message,
                    color = colors.textPrimary,
                    style = MaterialTheme.typography.bodyMedium,
                )
            }
        }

        pendingSlot?.let { slot ->
            val phase = when (captureState) {
                DesktopCaptureState.AwaitingNeutral -> "Release all controls"
                DesktopCaptureState.Capturing -> "Press a button or move an axis"
                DesktopCaptureState.NoDeviceAssigned -> "No controller connected"
                DesktopCaptureState.TimedOut -> "Capture timed out"
                else -> "Preparing capture"
            }
            AlertDialog(
                onDismissRequest = {
                    captureCoordinator.cancel()
                    finishCapture()
                },
                title = { Text("Map Pause Menu (${slot.displayName})") },
                text = {
                    Column {
                        connectedControllers.firstOrNull()?.name?.let { name ->
                            Text(name, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                        Spacer(Modifier.height(20.dp))
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            if (captureState is DesktopCaptureState.AwaitingNeutral ||
                                captureState is DesktopCaptureState.Capturing
                            ) {
                                CircularProgressIndicator(
                                    modifier = Modifier.size(24.dp),
                                    strokeWidth = 3.dp,
                                )
                                Spacer(Modifier.width(14.dp))
                            }
                            Text(phase, style = MaterialTheme.typography.titleMedium)
                        }
                        Spacer(Modifier.height(8.dp))
                        Text(
                            text = "First valid input wins. Capture times out after 15 seconds.",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                },
                confirmButton = {
                    OutlinedButton(
                        onClick = {
                            captureCoordinator.cancel()
                            finishCapture()
                        },
                    ) {
                        Text("Cancel")
                    }
                },
                dismissButton = {
                    TextButton(
                        onClick = {
                            captureCoordinator.cancel()
                            scope.launch {
                                repository.clearBinding(
                                    coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                                    playerIndex = 0,
                                    controlId = CoreControlId.PAUSE_MENU,
                                    bindingSlot = slot,
                                )
                                finishCapture("${slot.displayName} button cleared")
                            }
                        },
                    ) {
                        Text("Clear mapping")
                    }
                },
            )
        }
    }
}

@Composable
private fun StreamShortcutSlotCard(
    label: String,
    valueLabel: String,
    focusKey: String,
    onClick: () -> Unit,
) {
    val colors = LocalRommulusColors.current
    val focusNavigator = LocalFocusNavigator.current
    var focused by remember { mutableStateOf(false) }

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .focusableItem(focusKey, focusNavigator, onClick)
            .onFocusChanged { focused = it.isFocused }
            .clip(RoundedCornerShape(10.dp))
            .clickable(onClick = onClick),
        shape = RoundedCornerShape(10.dp),
        color = if (focused) colors.romm600.copy(alpha = 0.3f) else colors.nightLo,
        border = BorderStroke(
            if (focused) 2.dp else 1.dp,
            if (focused) colors.romm400 else colors.textSecondary.copy(alpha = 0.25f),
        ),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 20.dp, vertical = 16.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                text = label,
                style = MaterialTheme.typography.bodyLarge,
                color = if (focused) colors.romm300 else colors.textPrimary,
                fontWeight = if (focused) FontWeight.SemiBold else FontWeight.Normal,
            )
            Text(
                text = valueLabel,
                style = MaterialTheme.typography.bodyLarge,
                color = if (valueLabel == "Unmapped") colors.textSecondary else colors.romm300,
                fontWeight = if (focused) FontWeight.SemiBold else FontWeight.Normal,
            )
        }
    }
}
