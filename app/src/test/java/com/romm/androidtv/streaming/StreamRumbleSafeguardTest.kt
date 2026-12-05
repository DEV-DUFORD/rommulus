package com.romm.androidtv.streaming

import org.junit.jupiter.api.Assertions.assertFalse
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

class StreamRumbleSafeguardTest {

    @Test
    fun `defaults rumble off on Android 14 and on for other SDK levels`() {
        assertFalse(StreamRumbleSafeguard.defaultEnabledForSdk(34))
        assertTrue(StreamRumbleSafeguard.defaultEnabledForSdk(33))
        assertTrue(StreamRumbleSafeguard.defaultEnabledForSdk(35))
        assertTrue(StreamRumbleSafeguard.defaultEnabledForSdk(30))
    }

    @Test
    fun `document start script embeds initial state, rate limit, and haptic wrappers`() {
        val disabledScript = StreamRumbleSafeguard.buildDocumentStartScript(
            initialEnabled = false,
            minIntervalMs = 80,
        )
        assertTrue(disabledScript.contains("enabled: false"))
        assertTrue(disabledScript.contains("minIntervalMs: 80"))
        assertTrue(disabledScript.contains("GamepadHapticActuator"))
        assertTrue(disabledScript.contains("proto.playEffect"))
        assertTrue(disabledScript.contains("proto.reset"))
        assertTrue(disabledScript.contains("__rommSetRumbleConfig"))

        val enabledScript = StreamRumbleSafeguard.buildDocumentStartScript(
            initialEnabled = true,
            minIntervalMs = 120,
        )
        assertTrue(enabledScript.contains("enabled: true"))
        assertTrue(enabledScript.contains("minIntervalMs: 120"))
    }

    @Test
    fun `update config script broadcasts to outer window and child iframes`() {
        val script = StreamRumbleSafeguard.buildUpdateConfigScript(enabled = true)
        assertTrue(script.contains("__rommSetRumbleConfig"))
        assertTrue(script.contains("enabled: true"))
        assertTrue(script.contains("querySelectorAll('iframe')"))
    }
}
