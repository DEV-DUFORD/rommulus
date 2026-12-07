package com.romm.desktop.streaming

import com.romm.androidtv.controller.config.PhysicalBinding
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class DesktopStreamPauseShortcutCodecTest {

    @Test
    fun `maps standard buttons and triggers to W3C gamepad inputs and back`() {
        val selectW3c = DesktopStreamPauseShortcutCodec.toW3cInput(
            PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode),
        )
        assertThat(selectW3c).isEqualTo(DesktopStreamPauseShortcutCodec.W3cGamepadInput.Button(8, "Select"))
        assertThat(DesktopStreamPauseShortcutCodec.fromW3cInput("button", 8, null))
            .isEqualTo(PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode))

        val lTriggerW3c = DesktopStreamPauseShortcutCodec.toW3cInput(
            PhysicalBinding.AxisDirection(NeutralAxis.LTRIGGER.platformCode, 1),
        )
        assertThat(lTriggerW3c).isEqualTo(DesktopStreamPauseShortcutCodec.W3cGamepadInput.Button(6, "L2"))
        assertThat(DesktopStreamPauseShortcutCodec.fromW3cInput("button", 6, null))
            .isEqualTo(PhysicalBinding.AxisDirection(NeutralAxis.LTRIGGER.platformCode, 1))
    }

    @Test
    fun `maps stick axis directions to W3C axes and back`() {
        val leftStickUp = PhysicalBinding.AxisDirection(NeutralAxis.Y.platformCode, -1)
        val w3c = DesktopStreamPauseShortcutCodec.toW3cInput(leftStickUp)
        assertThat(w3c).isEqualTo(DesktopStreamPauseShortcutCodec.W3cGamepadInput.Axis(1, -1, "Left Stick Up"))
        assertThat(DesktopStreamPauseShortcutCodec.fromW3cInput("axis", 1, -1))
            .isEqualTo(leftStickUp)
    }

    @Test
    fun `parses shortcut update JSON for combo, single button, disabled, and rejects invalid`() {
        val combo = DesktopStreamPauseShortcutCodec.parseShortcutUpdateJson(
            """{"primary":{"kind":"button","index":8},"secondary":{"kind":"button","index":9}}""",
        )
        assertThat(combo).isEqualTo(
            StreamPauseShortcut(
                primary = PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode),
                secondary = PhysicalBinding.Key(NeutralKey.BUTTON_START.platformCode),
            ),
        )

        val single = DesktopStreamPauseShortcutCodec.parseShortcutUpdateJson(
            """{"primary":{"kind":"button","index":4},"secondary":null}""",
        )
        assertThat(single).isEqualTo(
            StreamPauseShortcut(
                primary = PhysicalBinding.Key(NeutralKey.BUTTON_L1.platformCode),
                secondary = null,
            ),
        )

        val disabled = DesktopStreamPauseShortcutCodec.parseShortcutUpdateJson(
            """{"primary":null,"secondary":null}""",
        )
        assertThat(disabled).isEqualTo(StreamPauseShortcut(primary = null, secondary = null))

        assertThat(DesktopStreamPauseShortcutCodec.parseShortcutUpdateJson("""{}""")).isNull()
    }
}
