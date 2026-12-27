package com.romm.androidtv.controller.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.romm.androidtv.R
import com.romm.androidtv.controller.capture.StickMeasurement
import com.romm.androidtv.controller.capture.StickReading
import com.romm.androidtv.controller.config.Stick
import com.romm.androidtv.controller.config.StickDeadzones
import com.romm.androidtv.library.ui.RommTvColors

/**
 * The stick calibration, shown over the controller settings while it is open.
 *
 * Each stick is drawn live with its deadzone. The deadzone is a square because the two axes are
 * held against it one by one. Controller keys never reach this screen: the calibrator reads them,
 * and what can be tapped here is for touch.
 */
@Composable
fun StickCalibrationScreen(viewModel: ControllerSettingsViewModel) {
    val calibration by viewModel.stickCalibration.collectAsState()
    val uiState by viewModel.uiState.collectAsState()
    DisposableEffect(viewModel) { onDispose { viewModel.closeStickCalibration() } }
    val open = calibration ?: return
    BackHandler { viewModel.closeStickCalibration() }

    val deadzones = uiState.stickDeadzones[open.controllerKey] ?: StickDeadzones()
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(RommTvColors.NightHi)
            .pointerInput(Unit) { detectTapGestures { } }
            .safeDrawingPadding()
            .padding(horizontal = 40.dp, vertical = 20.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(
            text = stringResource(R.string.stick_deadzone),
            style = MaterialTheme.typography.headlineSmall,
            color = RommTvColors.TextPrimary,
        )
        Text(
            text = open.controllerName,
            style = MaterialTheme.typography.bodyMedium,
            color = RommTvColors.TextSecondary,
        )
        for ((stick, reading) in open.sticks) {
            StickCard(
                stick = stick,
                reading = reading,
                percent = deadzones[stick].coerceAtLeast(StickDeadzones.minimumPercent(reading.flat)),
                selected = stick == open.selected,
                onStep = { viewModel.stepStickDeadzone(stick, it) },
                modifier = Modifier.weight(1f),
            )
        }
        Text(
            text = stringResource(open.measurement.message()),
            style = MaterialTheme.typography.bodyLarge,
            color = RommTvColors.TextPrimary,
            textAlign = TextAlign.Center,
            modifier = Modifier
                .clip(RoundedCornerShape(8.dp))
                .clickable(onClick = viewModel::measureSticks)
                .padding(horizontal = 16.dp, vertical = 6.dp),
        )
        Text(
            text = stringResource(R.string.stick_calibration_keys),
            style = MaterialTheme.typography.labelSmall,
            color = RommTvColors.TextSecondary,
        )
    }
}

private fun StickMeasurement.message(): Int = when (this) {
    StickMeasurement.IDLE -> R.string.stick_calibration_idle
    StickMeasurement.LETTING_GO -> R.string.stick_calibration_letting_go
    StickMeasurement.MEASURING -> R.string.stick_calibration_measuring
    StickMeasurement.DONE -> R.string.stick_calibration_done
    StickMeasurement.HELD -> R.string.stick_calibration_held
    StickMeasurement.NOT_MOVED_YET -> R.string.stick_calibration_not_moved
}

@Composable
private fun StickCard(
    stick: Stick,
    reading: StickReading,
    percent: Int,
    selected: Boolean,
    onStep: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val registers = reading.offset >= percent / 100f
    Row(
        modifier = modifier
            .fillMaxWidth(0.7f)
            .clip(RoundedCornerShape(12.dp))
            .background(RommTvColors.NightLo)
            .then(
                if (selected) Modifier.border(3.dp, RommTvColors.Romm500, RoundedCornerShape(12.dp)) else Modifier,
            )
            .padding(16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        StickPlot(reading, percent, registers, Modifier.fillMaxHeight().aspectRatio(1f))
        Column(modifier = Modifier.weight(1f).padding(horizontal = 24.dp)) {
            Text(
                text = stringResource(
                    if (stick == Stick.LEFT) R.string.stick_calibration_left else R.string.stick_calibration_right,
                ),
                style = MaterialTheme.typography.titleMedium,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(
                    if (registers) R.string.stick_calibration_registers else R.string.stick_calibration_ignored,
                ),
                style = MaterialTheme.typography.bodyMedium,
                color = if (registers) RommTvColors.Romm300 else RommTvColors.TextSecondary,
            )
        }
        StepButton("\u2212", stringResource(R.string.stick_calibration_less)) { onStep(-1) }
        Text(
            text = stringResource(R.string.stick_calibration_percent, percent),
            style = MaterialTheme.typography.titleLarge,
            color = if (selected) RommTvColors.Romm300 else RommTvColors.TextSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.width(80.dp),
        )
        StepButton("+", stringResource(R.string.stick_calibration_more)) { onStep(1) }
    }
}

@Composable
private fun StepButton(text: String, description: String, onClick: () -> Unit) {
    Text(
        text = text,
        style = MaterialTheme.typography.titleLarge,
        color = RommTvColors.TextSecondary,
        modifier = Modifier
            .clip(RoundedCornerShape(6.dp))
            .clickable(onClick = onClick)
            .padding(horizontal = 16.dp, vertical = 6.dp)
            .semantics { contentDescription = description },
    )
}

@Composable
private fun StickPlot(reading: StickReading, percent: Int, registers: Boolean, modifier: Modifier) {
    Canvas(modifier) {
        val dot = 7.dp.toPx()
        val radius = size.minDimension / 2 - dot
        val half = radius * percent / 100f
        val corner = Offset(center.x - half, center.y - half)
        val square = Size(half * 2, half * 2)
        drawCircle(RommTvColors.TextSecondary, radius, style = Stroke(1.dp.toPx()))
        drawRect(RommTvColors.Romm500.copy(alpha = 0.25f), corner, square)
        drawRect(RommTvColors.Romm500, corner, square, style = Stroke(2.dp.toPx()))
        drawCircle(
            color = if (registers) RommTvColors.Romm300 else RommTvColors.TextPrimary,
            radius = dot,
            center = Offset(center.x + reading.x * radius, center.y + reading.y * radius),
        )
    }
}
