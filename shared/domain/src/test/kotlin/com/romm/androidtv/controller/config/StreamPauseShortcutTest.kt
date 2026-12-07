package com.romm.androidtv.controller.config

import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

@DisplayName("StreamPauseShortcut — global streaming Pause Menu shortcut")
class StreamPauseShortcutTest {

    private fun labelOf(binding: PhysicalBinding): String = when (binding) {
        is PhysicalBinding.Key -> NeutralKey.fromPlatform(binding.keyCode)?.name ?: "Key ${binding.keyCode}"
        is PhysicalBinding.Axis -> NeutralAxis.fromPlatform(binding.axis)?.name ?: "Axis ${binding.axis}"
        is PhysicalBinding.AxisDirection ->
            "${NeutralAxis.fromPlatform(binding.axis)?.name ?: binding.axis}:${if (binding.polarity > 0) "+" else "-"}"
    }

    @Test
    fun `streaming profile is resolvable byCoreId without polluting emulator core catalog`() {
        val streaming = CoreControllerProfiles.byCoreId(CoreControllerProfiles.STREAMING_CORE_ID)
        assertThat(streaming).isSameAs(CoreControllerProfiles.streamingProfile)
        assertThat(CoreControllerProfiles.all.map { it.coreId })
            .doesNotContain(CoreControllerProfiles.STREAMING_CORE_ID)
        assertThat(CoreControllerProfiles.forApprovedCores().map { it.coreId })
            .doesNotContain(CoreControllerProfiles.STREAMING_CORE_ID)

        val defaultConfig = CoreControllerConfig(
            CoreControllerProfiles.STREAMING_CORE_ID,
            CoreControllerProfiles.streamingProfile.defaults,
        )
        assertThat(StreamPauseShortcut.fromConfig(defaultConfig))
            .isEqualTo(StreamPauseShortcut.DEFAULT)
    }

    @Test
    fun `two-button shortcut requires both inputs to be held simultaneously`() {
        val shortcut = StreamPauseShortcut(
            primary = PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode),
            secondary = PhysicalBinding.Key(NeutralKey.BUTTON_START.platformCode),
        )

        assertThat(shortcut.isDisabled).isFalse()
        assertThat(shortcut.isPressed(setOf(NeutralKey.BUTTON_SELECT.platformCode), emptyMap())).isFalse()
        assertThat(shortcut.isPressed(setOf(NeutralKey.BUTTON_START.platformCode), emptyMap())).isFalse()
        assertThat(
            shortcut.isPressed(
                setOf(NeutralKey.BUTTON_SELECT.platformCode, NeutralKey.BUTTON_START.platformCode),
                emptyMap(),
            ),
        ).isTrue()
        assertThat(shortcut.summaryLabel(::labelOf)).isEqualTo("BUTTON_SELECT + BUTTON_START")
        assertThat(shortcut.actionDescription(::labelOf)).isEqualTo("Hold BUTTON_SELECT + BUTTON_START")
    }

    @Test
    fun `single-button shortcut triggers when only one slot is mapped`() {
        val shortcut = StreamPauseShortcut(
            primary = PhysicalBinding.Key(NeutralKey.BUTTON_SELECT.platformCode),
            secondary = null,
        )

        assertThat(shortcut.isDisabled).isFalse()
        assertThat(shortcut.isPressed(emptySet(), emptyMap())).isFalse()
        assertThat(shortcut.isPressed(setOf(NeutralKey.BUTTON_SELECT.platformCode), emptyMap())).isTrue()
        assertThat(shortcut.summaryLabel(::labelOf)).isEqualTo("BUTTON_SELECT")
        assertThat(shortcut.actionDescription(::labelOf)).isEqualTo("Press BUTTON_SELECT")
    }

    @Test
    fun `disabled shortcut never triggers`() {
        val shortcut = StreamPauseShortcut(primary = null, secondary = null)

        assertThat(shortcut.isDisabled).isTrue()
        assertThat(
            shortcut.isPressed(
                setOf(NeutralKey.BUTTON_THUMBL.platformCode, NeutralKey.BUTTON_THUMBR.platformCode),
                mapOf(NeutralAxis.LTRIGGER.platformCode to 1f),
            ),
        ).isFalse()
        assertThat(shortcut.summaryLabel(::labelOf)).isEqualTo("Disabled")
        assertThat(shortcut.actionDescription(::labelOf)).isEqualTo("Disabled")
    }

    @Test
    fun `supports axis and trigger bindings with polarity`() {
        val shortcut = StreamPauseShortcut(
            primary = PhysicalBinding.Axis(NeutralAxis.LTRIGGER.platformCode),
            secondary = PhysicalBinding.AxisDirection(NeutralAxis.X.platformCode, -1),
        )

        assertThat(
            shortcut.isPressed(
                emptySet(),
                mapOf(
                    NeutralAxis.LTRIGGER.platformCode to 0.8f,
                    NeutralAxis.X.platformCode to 0.8f, // wrong polarity
                ),
            ),
        ).isFalse()

        assertThat(
            shortcut.isPressed(
                emptySet(),
                mapOf(
                    NeutralAxis.LTRIGGER.platformCode to 0.8f,
                    NeutralAxis.X.platformCode to -0.8f,
                ),
            ),
        ).isTrue()
    }
}
