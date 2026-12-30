package com.romm.androidtv.controller.config

import com.romm.androidtv.controller.model.AxisConfig
import com.romm.androidtv.controller.model.ControllerMapping
import com.romm.androidtv.controller.model.GamepadSnapshot
import com.romm.androidtv.controller.model.LogicalControl
import com.romm.androidtv.controller.model.NeutralAxis
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

@DisplayName("StickDeadzones — what is suggested, and which controls it reaches")
class StickDeadzonesTest {

    private fun mappingFor(coreId: String, deadzones: StickDeadzones) =
        CoreControllerProfiles.byCoreId(coreId)!!.let { profile ->
            ControllerConfigMerger.merge(profile, emptyMap()).toRouterMappings(profile).getValue(0)
        }.withStickDeadzones(deadzones)

    @Test
    fun `measured drift suggests the next step above it, and never less than the default`() {
        assertThat(StickDeadzones.forDrift(0f)).isEqualTo(15)
        assertThat(StickDeadzones.forDrift(0.10f)).isEqualTo(15)
        assertThat(StickDeadzones.forDrift(0.11f)).isEqualTo(20)
        assertThat(StickDeadzones.forDrift(0.27f)).isEqualTo(35)
        assertThat(StickDeadzones.forDrift(0.5f)).isEqualTo(55)
    }

    @Test
    fun `a stick that was held suggests nothing`() {
        assertThat(StickDeadzones.forDrift(0.8f)).isNull()
    }

    @Test
    fun `the lowest percent is the first step past what the device ignores`() {
        assertThat(StickDeadzones.minimumPercent(0f)).isEqualTo(5)
        assertThat(StickDeadzones.minimumPercent(0.125f)).isEqualTo(15)
        assertThat(StickDeadzones.minimumPercent(0.30f)).isEqualTo(30)
    }

    @Test
    fun `a stick used as a d-pad presses it only past its deadzone`() {
        fun left(x: Float, deadzones: StickDeadzones) = GamepadSnapshot.fromPhysicalInput(
            emptySet(),
            mapOf(NeutralAxis.X to x, NeutralAxis.Y to 0f),
            mappingFor("snes9x", deadzones),
        ).buttons[LogicalControl.DPAD_LEFT.index]

        assertThat(left(-0.3f, StickDeadzones())).isEqualTo(1f)
        assertThat(left(-0.3f, StickDeadzones(left = 40))).isEqualTo(0f)
        assertThat(left(-0.5f, StickDeadzones(left = 40))).isEqualTo(1f)
        assertThat(left(-0.3f, StickDeadzones(right = 40))).isEqualTo(1f)
    }

    @Test
    fun `each analog stick uses its own deadzone, and triggers keep the default`() {
        val mapping = ControllerMapping()
            .withStickDeadzones(StickDeadzones(left = 40, right = 25))

        assertThat(mapping.getAxisConfig(LogicalControl.AXIS_LX).deadzone).isEqualTo(0.4f)
        assertThat(mapping.getAxisConfig(LogicalControl.AXIS_LY).deadzone).isEqualTo(0.4f)
        assertThat(mapping.getAxisConfig(LogicalControl.AXIS_RX).deadzone).isEqualTo(0.25f)
        assertThat(mapping.getAxisConfig(LogicalControl.AXIS_RY).deadzone).isEqualTo(0.25f)
        assertThat(mapping.getAxisConfig(LogicalControl.TRIGGER_LEFT)).isEqualTo(AxisConfig.DEFAULT)
    }
}
