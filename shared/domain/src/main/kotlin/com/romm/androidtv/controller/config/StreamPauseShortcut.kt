package com.romm.androidtv.controller.config

import com.romm.androidtv.controller.model.NeutralKey
import com.romm.androidtv.controller.model.PhysicalControl

/**
 * Effective controller shortcut for opening the in-stream Pause Menu.
 *
 * - Both [primary] and [secondary] set (and distinct): hold both simultaneously (default: `L3 + R3`).
 * - Only one slot set (or both equal): pressing that single input opens the Pause Menu.
 * - Both slots cleared (`null`): controller shortcut is disabled (touch menu icon / remote Back /
 *   keyboard shortcut still work).
 */
data class StreamPauseShortcut(
    val primary: PhysicalBinding?,
    val secondary: PhysicalBinding?,
) {
    val isDisabled: Boolean
        get() = primary == null && secondary == null

    val distinctBindings: List<PhysicalBinding>
        get() = listOfNotNull(primary, secondary).distinct()

    val requiredControls: List<PhysicalControl>
        get() = listOfNotNull(primary?.toPhysicalControl(), secondary?.toPhysicalControl()).distinct()

    fun isPressed(
        pressedKeys: Set<Int>,
        axisValues: Map<Int, Float>,
        axisThreshold: Float = DEFAULT_AXIS_THRESHOLD,
    ): Boolean {
        val controls = requiredControls
        if (controls.isEmpty()) return false
        return controls.all { control ->
            when (control) {
                is PhysicalControl.Key -> control.keyCode in pressedKeys
                is PhysicalControl.AxisDirection -> {
                    val value = axisValues[control.axis] ?: 0f
                    if (control.polarity > 0) value >= axisThreshold else value <= -axisThreshold
                }
            }
        }
    }

    fun summaryLabel(
        labelFormatter: (PhysicalBinding) -> String,
        disabledLabel: String = "Disabled",
    ): String {
        val bindings = distinctBindings
        return when (bindings.size) {
            0 -> disabledLabel
            1 -> labelFormatter(bindings[0])
            else -> "${labelFormatter(bindings[0])} + ${labelFormatter(bindings[1])}"
        }
    }

    fun actionDescription(
        labelFormatter: (PhysicalBinding) -> String,
    ): String {
        val bindings = distinctBindings
        return when (bindings.size) {
            0 -> "Disabled"
            1 -> "Press ${labelFormatter(bindings[0])}"
            else -> "Hold ${labelFormatter(bindings[0])} + ${labelFormatter(bindings[1])}"
        }
    }

    companion object {
        const val DEFAULT_AXIS_THRESHOLD = 0.5f

        val DEFAULT = StreamPauseShortcut(
            primary = PhysicalBinding.Key(NeutralKey.BUTTON_THUMBL.platformCode),
            secondary = PhysicalBinding.Key(NeutralKey.BUTTON_THUMBR.platformCode),
        )

        fun fromConfig(config: CoreControllerConfig): StreamPauseShortcut {
            val player = config.players[0] ?: return DEFAULT
            val bindings = player.bindings[CoreControlId.PAUSE_MENU] ?: return DEFAULT
            return StreamPauseShortcut(
                primary = bindings.primary,
                secondary = bindings.secondary,
            )
        }
    }
}

private fun PhysicalBinding.toPhysicalControl(): PhysicalControl = when (this) {
    is PhysicalBinding.Key -> PhysicalControl.Key(keyCode)
    is PhysicalBinding.Axis -> PhysicalControl.AxisDirection(axis, 1)
    is PhysicalBinding.AxisDirection -> PhysicalControl.AxisDirection(axis, polarity)
}
