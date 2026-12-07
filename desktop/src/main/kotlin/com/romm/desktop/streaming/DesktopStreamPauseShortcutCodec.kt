package com.romm.desktop.streaming

import com.romm.androidtv.controller.config.PhysicalBinding
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey

/**
 * Translates between the shared [StreamPauseShortcut] ([PhysicalBinding]) model and the
 * W3C Standard Gamepad API button/axis indices consumed by [DesktopStreamOverlayScript]
 * in Chromium.
 *
 * Only standard W3C gamepad buttons (`0..15`) and stick axes (`0..3`) are accepted so every
 * binding captured in-stream round-trips losslessly through `DesktopControllerBindingCodec`.
 */
internal object DesktopStreamPauseShortcutCodec {

    sealed interface W3cGamepadInput {
        val label: String

        data class Button(
            val index: Int,
            override val label: String,
        ) : W3cGamepadInput

        data class Axis(
            val index: Int,
            val polarity: Int,
            override val label: String,
        ) : W3cGamepadInput
    }

    private val KEY_TO_W3C: Map<NeutralKey, W3cGamepadInput.Button> = mapOf(
        NeutralKey.BUTTON_A to W3cGamepadInput.Button(0, "Button A"),
        NeutralKey.BUTTON_B to W3cGamepadInput.Button(1, "Button B"),
        NeutralKey.BUTTON_X to W3cGamepadInput.Button(2, "Button X"),
        NeutralKey.BUTTON_Y to W3cGamepadInput.Button(3, "Button Y"),
        NeutralKey.BUTTON_L1 to W3cGamepadInput.Button(4, "L1"),
        NeutralKey.BUTTON_R1 to W3cGamepadInput.Button(5, "R1"),
        NeutralKey.BUTTON_L2 to W3cGamepadInput.Button(6, "L2"),
        NeutralKey.BUTTON_R2 to W3cGamepadInput.Button(7, "R2"),
        NeutralKey.BUTTON_SELECT to W3cGamepadInput.Button(8, "Select"),
        NeutralKey.BUTTON_START to W3cGamepadInput.Button(9, "Start"),
        NeutralKey.BUTTON_THUMBL to W3cGamepadInput.Button(10, "L3"),
        NeutralKey.BUTTON_THUMBR to W3cGamepadInput.Button(11, "R3"),
        NeutralKey.DPAD_UP to W3cGamepadInput.Button(12, "D-Pad Up"),
        NeutralKey.DPAD_DOWN to W3cGamepadInput.Button(13, "D-Pad Down"),
        NeutralKey.DPAD_LEFT to W3cGamepadInput.Button(14, "D-Pad Left"),
        NeutralKey.DPAD_RIGHT to W3cGamepadInput.Button(15, "D-Pad Right"),
    )

    private val W3C_BUTTON_TO_KEY: Map<Int, NeutralKey> =
        KEY_TO_W3C.entries.associate { (k, v) -> v.index to k }

    fun toW3cInput(binding: PhysicalBinding?): W3cGamepadInput? = when (binding) {
        null -> null
        is PhysicalBinding.Key -> NeutralKey.fromPlatform(binding.keyCode)?.let(KEY_TO_W3C::get)
        is PhysicalBinding.Axis -> axisToW3c(binding.axis, polarity = 1)
        is PhysicalBinding.AxisDirection -> axisToW3c(binding.axis, polarity = binding.polarity)
    }

    private fun axisToW3c(axisCode: Int, polarity: Int): W3cGamepadInput? {
        val dir = if (polarity < 0) -1 else 1
        return when (NeutralAxis.fromPlatform(axisCode)) {
            NeutralAxis.LTRIGGER, NeutralAxis.BRAKE -> W3cGamepadInput.Button(6, "L2")
            NeutralAxis.RTRIGGER, NeutralAxis.GAS -> W3cGamepadInput.Button(7, "R2")
            NeutralAxis.X -> W3cGamepadInput.Axis(
                index = 0,
                polarity = dir,
                label = if (dir < 0) "Left Stick Left" else "Left Stick Right",
            )
            NeutralAxis.Y -> W3cGamepadInput.Axis(
                index = 1,
                polarity = dir,
                label = if (dir < 0) "Left Stick Up" else "Left Stick Down",
            )
            NeutralAxis.RX, NeutralAxis.Z -> W3cGamepadInput.Axis(
                index = 2,
                polarity = dir,
                label = if (dir < 0) "Right Stick Left" else "Right Stick Right",
            )
            NeutralAxis.RY, NeutralAxis.RZ -> W3cGamepadInput.Axis(
                index = 3,
                polarity = dir,
                label = if (dir < 0) "Right Stick Up" else "Right Stick Down",
            )
            else -> null
        }
    }

    fun fromW3cInput(kind: String, index: Int, polarity: Int?): PhysicalBinding? {
        return when (kind) {
            "button" -> {
                when (index) {
                    6 -> PhysicalBinding.AxisDirection(NeutralAxis.LTRIGGER.platformCode, 1)
                    7 -> PhysicalBinding.AxisDirection(NeutralAxis.RTRIGGER.platformCode, 1)
                    else -> W3C_BUTTON_TO_KEY[index]?.let { PhysicalBinding.Key(it.platformCode) }
                }
            }
            "axis" -> {
                val dir = when (polarity) {
                    -1 -> -1
                    1 -> 1
                    else -> return null
                }
                val neutralAxis = when (index) {
                    0 -> NeutralAxis.X
                    1 -> NeutralAxis.Y
                    2 -> NeutralAxis.RX
                    3 -> NeutralAxis.RY
                    else -> return null
                }
                PhysicalBinding.AxisDirection(neutralAxis.platformCode, dir)
            }
            else -> null
        }
    }

    fun toJsLiteral(input: W3cGamepadInput?): String = when (input) {
        null -> "null"
        is W3cGamepadInput.Button ->
            """{"kind":"button","index":${input.index},"label":${jsQuote(input.label)}}"""
        is W3cGamepadInput.Axis ->
            """{"kind":"axis","index":${input.index},"polarity":${input.polarity},"label":${jsQuote(input.label)}}"""
    }

    /**
     * Parses a JSON body posted to `/__rommulus/api/pause-shortcut`:
     * `{"primary": <null | {"kind":"button","index":N} | {"kind":"axis","index":N,"polarity":1|-1}>, "secondary": ...}`.
     */
    fun parseShortcutUpdateJson(body: String): StreamPauseShortcut? {
        if (!body.contains("\"primary\"") && !body.contains("\"secondary\"")) return null
        val primary = parseSlot(body, "primary")
        val secondary = parseSlot(body, "secondary")
        return StreamPauseShortcut(primary = primary, secondary = secondary)
    }

    private fun parseSlot(body: String, fieldName: String): PhysicalBinding? {
        val nullRegex = Regex(""""$fieldName"\s*:\s*null""")
        if (nullRegex.containsMatchIn(body)) return null
        val objRegex = Regex(""""$fieldName"\s*:\s*\{([^}]*)\}""")
        val inner = objRegex.find(body)?.groupValues?.get(1) ?: return null
        val kind = Regex(""""kind"\s*:\s*"(button|axis)"""").find(inner)?.groupValues?.get(1) ?: return null
        val index = Regex(""""index"\s*:\s*(\d+)""").find(inner)?.groupValues?.get(1)?.toIntOrNull() ?: return null
        val polarity = Regex(""""polarity"\s*:\s*(-?1)""").find(inner)?.groupValues?.get(1)?.toIntOrNull()
        return fromW3cInput(kind, index, polarity)
    }

    private fun jsQuote(value: String): String = buildString(value.length + 2) {
        append('"')
        for (ch in value) {
            when (ch) {
                '\\' -> append("\\\\")
                '"' -> append("\\\"")
                else -> append(ch)
            }
        }
        append('"')
    }
}
