package com.romm.androidtv.controller.ui

import com.romm.androidtv.library.ui.localizedMessage
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.romm.androidtv.R
import com.romm.androidtv.controller.capture.CaptureTarget
import com.romm.androidtv.controller.capture.ControllerBindingCaptureCoordinator
import com.romm.androidtv.controller.capture.ControllerBindingCaptureState
import com.romm.androidtv.controller.config.BindingLabelFormatter
import com.romm.androidtv.controller.config.BindingSlot
import com.romm.androidtv.controller.config.ControllerConfigRepository
import com.romm.androidtv.controller.config.CoreControlId
import com.romm.androidtv.controller.config.CoreControllerConfig
import com.romm.androidtv.controller.config.CoreControllerProfiles
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.library.ui.RommTvColors
import com.romm.androidtv.library.ui.TvOutlinedButton
import com.romm.androidtv.library.ui.tvButtonFocus
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Focused controller settings screen for configuring the remote-streaming Pause Menu shortcut.
 *
 * Streamed games handle gameplay button mapping remotely in the container, so the only local
 * controller shortcut to configure is the Pause Menu trigger (default `L3 + R3`).
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun StreamPauseShortcutScreen(
    repository: ControllerConfigRepository,
    captureCoordinator: ControllerBindingCaptureCoordinator,
    connectedDevicesProvider: () -> List<ConnectedControllerInfo>,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val scope = rememberCoroutineScope()
    val focusManager = LocalFocusManager.current

    val config by repository
        .observeCore(CoreControllerProfiles.STREAMING_CORE_ID)
        .collectAsState(
            initial = CoreControllerConfig(
                CoreControllerProfiles.STREAMING_CORE_ID,
                CoreControllerProfiles.streamingProfile.defaults,
            ),
        )
    val shortcut = remember(config) { StreamPauseShortcut.fromConfig(config) }
    val captureState by captureCoordinator.state.collectAsState()

    var capturingSlot by remember { mutableStateOf<BindingSlot?>(null) }
    var lastCapturedSlot by remember { mutableStateOf(BindingSlot.PRIMARY) }
    var connectedDeviceName by remember { mutableStateOf<String?>(null) }
    var statusMessage by remember { mutableStateOf<String?>(null) }
    var statusJob by remember { mutableStateOf<Job?>(null) }

    val primaryFocus = remember { FocusRequester() }
    val secondaryFocus = remember { FocusRequester() }

    fun showStatus(msg: String) {
        statusJob?.cancel()
        statusMessage = msg
        statusJob = scope.launch {
            delay(2_500L)
            statusMessage = null
        }
    }

    LaunchedEffect(Unit) {
        focusManager.clearFocus()
        runCatching { primaryFocus.requestFocus() }
    }

    DisposableEffect(captureCoordinator) {
        onDispose {
            captureCoordinator.cancel()
        }
    }

    // Handle terminal capture states.
    LaunchedEffect(captureState) {
        val activeSlot = capturingSlot ?: return@LaunchedEffect
        when (val state = captureState) {
            is ControllerBindingCaptureState.Result -> {
                capturingSlot = null
                repository.setBinding(
                    coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                    playerIndex = 0,
                    controlId = CoreControlId.PAUSE_MENU,
                    binding = state.binding,
                    bindingSlot = activeSlot,
                )
                showStatus(
                    "${activeSlot.displayName} button set to ${BindingLabelFormatter.label(state.binding)}",
                )
            }
            ControllerBindingCaptureState.Cancelled -> {
                capturingSlot = null
            }
            ControllerBindingCaptureState.Idle,
            ControllerBindingCaptureState.AwaitingNeutral,
            ControllerBindingCaptureState.Capturing,
            ControllerBindingCaptureState.TimedOut,
            ControllerBindingCaptureState.NoDeviceAssigned -> Unit
        }
    }

    // Restore focus to the slot that was just edited once the capture dialog closes.
    var wasCapturing by remember { mutableStateOf(false) }
    LaunchedEffect(capturingSlot) {
        if (capturingSlot == null && wasCapturing) {
            val target = if (lastCapturedSlot == BindingSlot.PRIMARY) primaryFocus else secondaryFocus
            focusManager.clearFocus()
            runCatching { target.requestFocus() }
        }
        wasCapturing = capturingSlot != null
    }

    fun startCapture(slot: BindingSlot) {
        if (capturingSlot != null) return
        val devices = connectedDevicesProvider()
        val deviceIds = devices.mapTo(mutableSetOf()) { it.deviceId }
        connectedDeviceName = devices.firstOrNull()?.name
        lastCapturedSlot = slot
        capturingSlot = slot
        captureCoordinator.beginCapture(
            slotIndex = 0,
            deviceIds = deviceIds,
            target = CaptureTarget.Digital,
        )
    }

    Box(
        modifier = modifier
            .fillMaxSize()
            .background(RommTvColors.NightHi)
            .safeDrawingPadding()
            .onPreviewKeyEvent { keyEvent ->
                if (keyEvent.key == Key.Back && capturingSlot != null) {
                    return@onPreviewKeyEvent false
                }
                if (keyEvent.key == Key.Back) {
                    if (keyEvent.nativeKeyEvent.action == android.view.KeyEvent.ACTION_UP) {
                        onBack()
                    }
                    true
                } else {
                    false
                }
            },
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 32.dp, vertical = 20.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                TextButton(onClick = onBack, modifier = Modifier.tvButtonFocus()) {
                    Text(
                        text = stringResource(R.string.controller_config_back),
                        color = RommTvColors.TextSecondary,
                    )
                }
                Text(
                    text = stringResource(R.string.ui_streamed_games),
                    style = MaterialTheme.typography.headlineSmall,
                    color = RommTvColors.TextPrimary,
                    modifier = Modifier.padding(start = 12.dp),
                )
            }

            Spacer(modifier = Modifier.height(16.dp))

            Column(
                modifier = Modifier
                    .widthIn(max = 680.dp)
                    .fillMaxWidth(),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(
                    text = stringResource(R.string.ui_pause_menu_shortcut),
                    style = MaterialTheme.typography.titleLarge,
                    color = RommTvColors.Romm300,
                )
                Text(
                    text = stringResource(R.string.ui_choose_which_controller_button_s_open_the),
                    style = MaterialTheme.typography.bodyMedium,
                    color = RommTvColors.TextSecondary,
                )

                // Active shortcut summary pill
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(10.dp))
                        .background(RommTvColors.NightLo)
                        .padding(horizontal = 20.dp, vertical = 14.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = stringResource(R.string.ui_active_shortcut),
                        style = MaterialTheme.typography.labelLarge,
                        color = RommTvColors.TextSecondary,
                    )
                    Text(
                        text = localizedMessage(shortcut.actionDescription(BindingLabelFormatter::label)),
                        style = MaterialTheme.typography.titleMedium,
                        color = RommTvColors.Romm300,
                    )
                }

                Spacer(modifier = Modifier.height(4.dp))

                ShortcutSlotRow(
                    label = stringResource(R.string.ui_primary_button),
                    valueLabel = shortcut.primary?.let { localizedMessage(BindingLabelFormatter.label(it)) } ?: stringResource(R.string.ui_unmapped),
                    focusRequester = primaryFocus,
                    onClick = { startCapture(BindingSlot.PRIMARY) },
                )

                ShortcutSlotRow(
                    label = stringResource(R.string.ui_secondary_button),
                    valueLabel = shortcut.secondary?.let { localizedMessage(BindingLabelFormatter.label(it)) } ?: stringResource(R.string.ui_unmapped),
                    focusRequester = secondaryFocus,
                    onClick = { startCapture(BindingSlot.SECONDARY) },
                )

                Spacer(modifier = Modifier.height(8.dp))

                FlowRow(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    TvOutlinedButton(
                        onClick = {
                            scope.launch {
                                repository.resetCore(CoreControllerProfiles.STREAMING_CORE_ID)
                                showStatus("Reset to default (L3 + R3)")
                            }
                        },
                    ) {
                        Text(stringResource(R.string.ui_reset_to_default_l3_r3))
                    }
                    TvOutlinedButton(
                        onClick = {
                            scope.launch {
                                repository.clearPlayerMappings(CoreControllerProfiles.STREAMING_CORE_ID, 0)
                                showStatus("Controller shortcut disabled")
                            }
                        },
                    ) {
                        Text(stringResource(R.string.ui_disable_shortcut))
                    }
                }

                Spacer(modifier = Modifier.height(8.dp))

                Text(
                    text = stringResource(R.string.ui_select_a_slot_and_press_any_controller),
                    style = MaterialTheme.typography.labelSmall,
                    color = RommTvColors.TextSecondary,
                )
            }
        }

        statusMessage?.let { message ->
            Box(
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .padding(bottom = 32.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(RommTvColors.Romm500)
                    .padding(horizontal = 16.dp, vertical = 10.dp),
            ) {
                Text(
                    text = localizedMessage(message),
                    color = RommTvColors.TextPrimary,
                    style = MaterialTheme.typography.bodyMedium,
                    textAlign = TextAlign.Center,
                )
            }
        }

        capturingSlot?.let { slot ->
            ControllerCaptureDialog(
                controlLabel = stringResource(R.string.ui_pause_menu, localizedMessage(slot.displayName)),
                playerLabel = stringResource(R.string.ui_any_controller),
                captureState = captureState,
                connectedDeviceName = connectedDeviceName,
                onDismiss = {
                    captureCoordinator.cancel()
                    capturingSlot = null
                },
                onClear = {
                    captureCoordinator.cancel()
                    capturingSlot = null
                    scope.launch {
                        repository.clearBinding(
                            coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                            playerIndex = 0,
                            controlId = CoreControlId.PAUSE_MENU,
                            bindingSlot = slot,
                        )
                        showStatus("${slot.displayName} button cleared")
                    }
                },
            )
        }
    }
}

@Composable
private fun ShortcutSlotRow(
    label: String,
    valueLabel: String,
    focusRequester: FocusRequester,
    onClick: () -> Unit,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(8.dp))
            .background(
                if (isFocused) RommTvColors.Romm500.copy(alpha = 0.15f)
                else RommTvColors.NightLo,
            )
            .then(
                if (isFocused) {
                    Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(8.dp))
                } else {
                    Modifier
                }
            )
            .focusRequester(focusRequester)
            .clickable(
                interactionSource = interactionSource,
                indication = null,
                onClick = onClick,
            )
            .padding(horizontal = 20.dp, vertical = 16.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            text = label,
            style = MaterialTheme.typography.bodyLarge,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextPrimary,
        )
        Text(
            text = valueLabel,
            style = MaterialTheme.typography.bodyLarge,
            color = if (isFocused) RommTvColors.Romm300 else RommTvColors.TextSecondary,
        )
    }
}
