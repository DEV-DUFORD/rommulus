package com.romm.androidtv.controller.config

import com.romm.androidtv.controller.model.AxisConfig
import com.romm.androidtv.controller.model.ControllerMapping
import com.romm.androidtv.controller.model.LogicalControl
import com.romm.androidtv.controller.model.NeutralAxis
import kotlin.math.ceil
import kotlin.math.roundToInt

/** One of a controller's two sticks. */
enum class Stick(internal val axes: Set<NeutralAxis>) {
    LEFT(setOf(NeutralAxis.X, NeutralAxis.Y)),
    RIGHT(setOf(NeutralAxis.Z, NeutralAxis.RZ, NeutralAxis.RX, NeutralAxis.RY)),
}

/** The deadzone of each stick of one controller, in percent of the stick's travel. */
data class StickDeadzones(
    val left: Int = DEFAULT_PERCENT,
    val right: Int = DEFAULT_PERCENT,
) {
    operator fun get(stick: Stick): Int = when (stick) {
        Stick.LEFT -> left
        Stick.RIGHT -> right
    }

    fun with(stick: Stick, percent: Int): StickDeadzones = when (stick) {
        Stick.LEFT -> copy(left = percent)
        Stick.RIGHT -> copy(right = percent)
    }

    companion object {
        val DEFAULT_PERCENT = (AxisConfig.DEFAULT.deadzone * 100).roundToInt()
        const val MIN_PERCENT = 5
        const val MAX_PERCENT = 60
        const val STEP_PERCENT = 5

        /** Room left above the measured drift, as a fraction of the stick's travel. */
        private const val DRIFT_MARGIN = 0.05f

        /** A stick resting further out than this was being held. */
        private const val MAX_DRIFT = 0.5f

        /**
         * The lowest percent that does anything on a stick whose first [flat] of travel is already
         * ignored, as Android reports it for the controller.
         */
        fun minimumPercent(flat: Float): Int =
            roundUpToStep(flat).coerceIn(MIN_PERCENT, MAX_PERCENT)

        /**
         * The percent for a stick that rests up to [drift] from its center, or null when it was
         * held. Never below the default: how light a push should count is the player's choice, and
         * a stick at rest does not tell.
         */
        fun forDrift(drift: Float): Int? =
            if (drift > MAX_DRIFT) null
            else roundUpToStep(drift + DRIFT_MARGIN).coerceIn(DEFAULT_PERCENT, MAX_PERCENT)

        private fun roundUpToStep(fraction: Float): Int =
            ceil((fraction * 100 / STEP_PERCENT).toDouble() - 1e-4).toInt() * STEP_PERCENT
    }
}

/**
 * A copy in which every control bound to a stick uses that stick's deadzone from [deadzones],
 * whether the console reads it as an analog axis or as a button such as a d-pad direction.
 * Triggers and hats keep theirs.
 */
fun ControllerMapping.withStickDeadzones(deadzones: StickDeadzones): ControllerMapping {
    val configs = axisConfigs.toMutableMap()
    // The left stick goes last, because a d-pad bound to both sticks is read from the left one.
    for (stick in listOf(Stick.RIGHT, Stick.LEFT)) {
        val targets = axes.filterKeys { it in stick.axes }.values +
            axisDirections.filterKeys { it.axis in stick.axes }.values
        for (target: LogicalControl in targets) {
            configs[target] = (configs[target] ?: AxisConfig.DEFAULT).copy(deadzone = deadzones[stick] / 100f)
        }
    }
    return copy(axisConfigs = configs)
}
