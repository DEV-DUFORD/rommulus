package com.romm.desktop.streaming

import androidx.compose.foundation.background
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
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.romm.desktop.ui.components.LocalRommulusColors
import com.romm.desktop.ui.components.TvButton
import com.romm.desktop.ui.components.TvOutlinedButton

/**
 * Full-window overlay rendered inside [com.romm.desktop.RommulusDesktopApp] whenever a
 * RomM remote container streaming session is claiming, prompting for memory-card import,
 * active, or surfacing an error. Mirrors Android's `StreamingActivity` UX.
 */
@Composable
fun DesktopStreamOverlay(
    manager: DesktopStreamSessionManager,
    modifier: Modifier = Modifier,
) {
    val state by manager.uiState.collectAsState()
    if (state is DesktopStreamSessionManager.UiState.Idle) return

    val colors = LocalRommulusColors.current
    var showSaveStates by remember(state) { mutableStateOf(false) }
    var showDisconnectConfirm by remember(state) { mutableStateOf(false) }

    Box(
        modifier = modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.80f)),
        contentAlignment = Alignment.Center,
    ) {
        when (val current = state) {
            DesktopStreamSessionManager.UiState.Idle -> Unit

            is DesktopStreamSessionManager.UiState.Claiming -> {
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
                    TvOutlinedButton(onClick = manager::dismiss) {
                        Text("Cancel")
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.MemoryCardPrompt -> {
                val adoptFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { adoptFocus.requestFocus() } }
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
                            onClick = {
                                manager.startStream(
                                    romId = current.romId,
                                    romTitle = current.romTitle,
                                    container = current.container,
                                    multiplayer = current.multiplayer,
                                    cardImport = "adopt",
                                )
                            },
                            modifier = Modifier.focusRequester(adoptFocus),
                        ) {
                            Text("Adopt Memory Card")
                        }
                        TvOutlinedButton(
                            onClick = {
                                manager.startStream(
                                    romId = current.romId,
                                    romTitle = current.romTitle,
                                    container = current.container,
                                    multiplayer = current.multiplayer,
                                    cardImport = "discard",
                                )
                            },
                        ) {
                            Text("Discard & Start Fresh")
                        }
                        TvOutlinedButton(onClick = manager::dismiss) {
                            Text("Cancel")
                        }
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.Error -> {
                val primaryFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { primaryFocus.requestFocus() } }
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
                                onClick = {
                                    manager.startStream(
                                        romId = current.romId,
                                        romTitle = current.romTitle,
                                        container = current.container,
                                        multiplayer = current.multiplayer,
                                    )
                                },
                                modifier = Modifier.focusRequester(primaryFocus),
                            ) {
                                Text("Retry")
                            }
                            TvOutlinedButton(onClick = manager::dismiss) {
                                Text("Back")
                            }
                        } else {
                            TvButton(
                                onClick = manager::dismiss,
                                modifier = Modifier.focusRequester(primaryFocus),
                            ) {
                                Text("Back")
                            }
                        }
                    }
                }
            }

            is DesktopStreamSessionManager.UiState.Active -> {
                val primaryFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { primaryFocus.requestFocus() } }
                val label = current.container.label.ifBlank { current.container.platform.uppercase() }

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
                        text = if (current.multiplayer) {
                            "Streaming via $label • Multiplayer"
                        } else {
                            "Streaming via $label"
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
                    } else if (showSaveStates && current.container.supportsLiveStates) {
                        val maxSlots = current.container.capabilities.maxSlots
                        val slots = if (maxSlots > 0) (1..maxSlots.coerceAtMost(5)).toList() else listOf(1)
                        Text(
                            text = "Live Save States",
                            style = MaterialTheme.typography.titleMedium,
                            color = colors.textPrimary,
                        )
                        Spacer(modifier = Modifier.height(12.dp))
                        slots.forEach { slot ->
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                TvOutlinedButton(
                                    onClick = { manager.performSlotControl(isSave = true, slot = slot) },
                                    modifier = Modifier.weight(1f),
                                ) {
                                    Text("Save #$slot")
                                }
                                TvOutlinedButton(
                                    onClick = { manager.performSlotControl(isSave = false, slot = slot) },
                                    modifier = Modifier.weight(1f),
                                ) {
                                    Text("Load #$slot")
                                }
                            }
                            Spacer(modifier = Modifier.height(8.dp))
                        }
                        TvOutlinedButton(
                            onClick = { showSaveStates = false },
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text("Back")
                        }
                    } else {
                        TvButton(
                            onClick = manager::reopenStreamWindow,
                            modifier = Modifier.fillMaxWidth().focusRequester(primaryFocus),
                        ) {
                            Text("Re-open Stream Window")
                        }
                        Spacer(modifier = Modifier.height(8.dp))

                        if (current.container.supportsLiveStates) {
                            TvOutlinedButton(
                                onClick = { showSaveStates = true },
                                modifier = Modifier.fillMaxWidth(),
                            ) {
                                Text("Save States")
                            }
                            Spacer(modifier = Modifier.height(8.dp))
                        }

                        TvOutlinedButton(
                            onClick = { manager.endStream(save = true) },
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text("Save & Exit")
                        }
                        Spacer(modifier = Modifier.height(8.dp))

                        TvOutlinedButton(
                            onClick = { showDisconnectConfirm = true },
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text("Disconnect (No Save)")
                        }
                    }
                }

                if (showDisconnectConfirm) {
                    AlertDialog(
                        onDismissRequest = { showDisconnectConfirm = false },
                        title = { Text("Disconnect without saving?") },
                        text = { Text("Unsaved progress in this streaming session may be lost.") },
                        confirmButton = {
                            TextButton(
                                onClick = {
                                    showDisconnectConfirm = false
                                    manager.endStream(save = false)
                                },
                            ) { Text("Disconnect") }
                        },
                        dismissButton = {
                            TextButton(onClick = { showDisconnectConfirm = false }) {
                                Text("Cancel")
                            }
                        },
                    )
                }
            }
        }
    }
}
