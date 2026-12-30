package com.romm.androidtv.emulation.video

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.romm.androidtv.R
import com.romm.androidtv.library.ui.RommTvColors
import com.romm.androidtv.library.ui.TvOutlinedButton

/** The discs of the running game, to change to another one. Opens with the focus on the one that is in. */
@Composable
internal fun DiscDialog(
    discCount: Int,
    currentIndex: Int,
    onSelect: (index: Int) -> Unit,
    onDismiss: () -> Unit,
) {
    val currentDiscFocusRequester = remember { FocusRequester() }
    var currentDiscReady by remember { mutableStateOf(false) }
    val maxHeight = LocalConfiguration.current.screenHeightDp.dp * 0.7f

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
                .width(420.dp)
                .heightIn(max = maxHeight)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightLo)
                .border(
                    BorderStroke(1.dp, RommTvColors.TextSecondary.copy(alpha = 0.25f)),
                    RoundedCornerShape(16.dp),
                )
                .padding(28.dp),
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState()),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Text(
                    text = stringResource(R.string.pause_menu_change_disc),
                    style = MaterialTheme.typography.headlineSmall,
                    color = Color.White,
                    modifier = Modifier
                        .fillMaxWidth()
                        .semantics { heading() },
                    textAlign = TextAlign.Center,
                )

                Spacer(modifier = Modifier.height(20.dp))

                for (index in 0 until discCount) {
                    val isCurrent = index == currentIndex
                    TvOutlinedButton(
                        onClick = { onSelect(index) },
                        modifier = Modifier
                            .fillMaxWidth()
                            .then(
                                if (isCurrent) {
                                    Modifier
                                        .onGloballyPositioned { currentDiscReady = true }
                                        .focusRequester(currentDiscFocusRequester)
                                } else {
                                    Modifier
                                },
                            ),
                    ) {
                        Text(
                            stringResource(
                                if (isCurrent) R.string.disc_dialog_current_disc else R.string.disc_dialog_disc,
                                index + 1,
                            ),
                        )
                    }
                    Spacer(modifier = Modifier.height(8.dp))
                }

                Spacer(modifier = Modifier.height(8.dp))

                TvOutlinedButton(
                    onClick = onDismiss,
                    modifier = Modifier.fillMaxWidth(),
                ) { Text(stringResource(R.string.video_options_return)) }
            }
        }
    }

    LaunchedEffect(currentDiscReady) {
        if (currentDiscReady) {
            currentDiscFocusRequester.requestFocus()
        }
    }
}
