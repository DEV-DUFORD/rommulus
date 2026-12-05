package com.romm.androidtv.streaming

import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test

class SelkiesPatchTest {

    @Test
    fun `guards non-standard dpad axis fallback behind buttons length check`() {
        val sample =
            """class AudioFrameProcessor{constructor(){this.MAX_BUFFER_PACKETS=1;}}""" +
                """if(n.mapping!==`standard`&&n.axes.length>=6){let r=.5,i={up:n.axes[5]<-.5,down:n.axes[5]>r,left:n.axes[4]<-.5,right:n.axes[4]>r};}"""

        val patched = patchSelkiesAudioBufferForAndroidTv(sample)

        assertTrue(
            patched.contains("if(n.mapping!==`standard`&&n.axes.length>=6&&n.buttons.length<16){"),
            "Expected dpad axis fallback to require buttons.length < 16",
        )
    }

    @Test
    fun `handles alternative minified variable names and quotes`() {
        val sample =
            """AudioFrameProcessor MAX_BUFFER_PACKETS if(gp.mapping!=="standard"&&gp.axes.length>=6){"""

        val patched = patchSelkiesAudioBufferForAndroidTv(sample)

        assertTrue(
            patched.contains("""if(gp.mapping!=="standard"&&gp.axes.length>=6&&gp.buttons.length<16){"""),
        )
    }

    @Test
    fun `leaves non-selkies scripts untouched`() {
        val other = """if(n.mapping!==`standard`&&n.axes.length>=6){}"""
        assertEquals(other, patchSelkiesAudioBufferForAndroidTv(other))
    }
}
