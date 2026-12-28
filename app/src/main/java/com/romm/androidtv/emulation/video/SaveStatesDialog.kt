package com.romm.androidtv.emulation.video

import android.text.format.DateUtils
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.romm.androidtv.R
import com.romm.androidtv.emulation.model.SavedState
import com.romm.androidtv.emulation.process.SaveStatesNotice
import com.romm.androidtv.emulation.process.SaveStatesUiState
import com.romm.androidtv.library.ui.RommTvColors
import com.romm.androidtv.library.ui.TvOutlinedButton
import com.romm.androidtv.library.ui.tvButtonFocus

/**
 * The save states of the running game: a row for each slot, and the way back from the last load. A slot
 * that holds a state is replaced only after the player confirms it.
 */
@Composable
internal fun SaveStatesDialog(
    uiState: SaveStatesUiState,
    onSave: (slot: Int) -> Unit,
    onLoad: (slot: Int) -> Unit,
    onUndoLoad: () -> Unit,
    onDismiss: () -> Unit,
) {
    val firstFocusRequester = remember { FocusRequester() }
    var firstReady by remember { mutableStateOf(false) }
    var replacing by remember { mutableStateOf<Int?>(null) }
    val maxHeight = LocalConfiguration.current.screenHeightDp.dp * 0.92f

    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(
            dismissOnBackPress = false,
            dismissOnClickOutside = false,
            usePlatformDefaultWidth = false,
        ),
    ) {
        BackHandler(onBack = onDismiss)

        Box(
            modifier = Modifier
                .widthIn(max = 560.dp)
                .heightIn(max = maxHeight)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightLo)
                .border(
                    BorderStroke(1.dp, RommTvColors.TextSecondary.copy(alpha = 0.25f)),
                    RoundedCornerShape(16.dp),
                )
                .padding(horizontal = 28.dp, vertical = 20.dp),
        ) {
            Column(modifier = Modifier.fillMaxWidth().verticalScroll(rememberScrollState())) {
                Text(
                    text = stringResource(R.string.pause_menu_save_states),
                    style = MaterialTheme.typography.headlineSmall,
                    color = Color.White,
                    modifier = Modifier
                        .fillMaxWidth()
                        .semantics { heading() },
                    textAlign = TextAlign.Center,
                )
                // Always there, so that the rows stay where they are when a notice comes.
                Text(
                    text = uiState.notice?.text().orEmpty(),
                    style = MaterialTheme.typography.bodyMedium,
                    color = RommTvColors.Romm300,
                    modifier = Modifier.fillMaxWidth().padding(vertical = 6.dp),
                    textAlign = TextAlign.Center,
                )

                uiState.states.slots.forEachIndexed { index, state ->
                    val slot = index + 1
                    SlotRow(
                        slot = slot,
                        state = state,
                        onSave = { if (state == null) onSave(slot) else replacing = slot },
                        onLoad = { onLoad(slot) },
                        saveModifier = if (index == 0) {
                            Modifier
                                .onGloballyPositioned { firstReady = true }
                                .focusRequester(firstFocusRequester)
                        } else {
                            Modifier
                        },
                    )
                    Spacer(modifier = Modifier.height(6.dp))
                }

                Spacer(modifier = Modifier.height(6.dp))
                uiState.states.beforeLoad?.takeIf(SavedState::loadable)?.let { state ->
                    TvOutlinedButton(onClick = onUndoLoad, modifier = Modifier.fillMaxWidth()) {
                        Text(stringResource(R.string.save_states_undo_load, state.savedAt()))
                    }
                    Spacer(modifier = Modifier.height(6.dp))
                }
                TvOutlinedButton(
                    onClick = onDismiss,
                    modifier = Modifier.fillMaxWidth(),
                ) { Text(stringResource(R.string.video_options_return)) }
            }
        }

        replacing?.let { slot ->
            ReplaceSlotDialog(
                slot = slot,
                state = uiState.states.slots[slot - 1],
                onReplace = {
                    replacing = null
                    onSave(slot)
                },
                onDismiss = { replacing = null },
            )
        }
    }

    LaunchedEffect(firstReady) {
        if (firstReady) firstFocusRequester.requestFocus()
    }
}

@Composable
private fun SlotRow(
    slot: Int,
    state: SavedState?,
    onSave: () -> Unit,
    onLoad: () -> Unit,
    saveModifier: Modifier,
) {
    val name = stringResource(R.string.save_states_slot, slot)
    val save = stringResource(R.string.save_states_save)
    val load = stringResource(R.string.save_states_load)
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(text = name, style = MaterialTheme.typography.titleMedium, color = RommTvColors.TextPrimary)
            Text(
                text = when {
                    state == null -> stringResource(R.string.save_states_empty)
                    state.loadable -> state.savedAt()
                    else -> stringResource(R.string.save_states_other_version, state.savedAt())
                },
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
            )
        }
        TvOutlinedButton(
            onClick = onSave,
            modifier = saveModifier.semantics { contentDescription = "$save, $name" },
        ) { Text(save) }
        TvOutlinedButton(
            onClick = onLoad,
            enabled = state?.loadable == true,
            modifier = Modifier.semantics { contentDescription = "$load, $name" },
        ) { Text(load) }
    }
}

@Composable
private fun ReplaceSlotDialog(slot: Int, state: SavedState?, onReplace: () -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.save_states_replace_title, slot)) },
        text = { Text(stringResource(R.string.save_states_replace_text, state?.savedAt().orEmpty())) },
        confirmButton = {
            TextButton(onClick = onReplace, modifier = Modifier.tvButtonFocus()) {
                Text(stringResource(R.string.save_states_replace))
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss, modifier = Modifier.tvButtonFocus()) {
                Text(stringResource(R.string.save_states_keep))
            }
        },
    )
}

@Composable
private fun SavedState.savedAt(): String = DateUtils.formatDateTime(
    LocalContext.current,
    savedAtMillis,
    DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME or DateUtils.FORMAT_ABBREV_MONTH,
)

@Composable
private fun SaveStatesNotice.text(): String = when (this) {
    SaveStatesNotice.Saving -> stringResource(R.string.save_states_saving)
    is SaveStatesNotice.Saved -> stringResource(R.string.save_states_saved, slot)
    SaveStatesNotice.SaveFailed -> stringResource(R.string.save_states_save_failed)
    SaveStatesNotice.Loading -> stringResource(R.string.save_states_loading)
    SaveStatesNotice.LoadFailed -> stringResource(R.string.save_states_load_failed)
}
