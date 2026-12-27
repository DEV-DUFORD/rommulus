package com.romm.androidtv.emulation.model

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class DiscFilesTest {

    private fun kept(vararg files: String) = withoutCueSheetsOfChd(files.toList()) { it }

    @Test
    fun `a CHD is kept without its cue sheet, whatever the case of their extensions`() {
        assertThat(kept("Game.chd", "Game.cue")).containsExactly("Game.chd")
        assertThat(kept("GAME.CUE", "GAME.CHD")).containsExactly("GAME.CHD")
        assertThat(kept("Game.chd")).containsExactly("Game.chd")
    }

    @Test
    fun `any other set of files is unchanged`() {
        val sets = listOf(
            listOf("Game.cue", "Game.bin"),
            listOf("Game.cue"),
            listOf("Game (Disc 1).chd", "Game (Disc 1).cue", "Game (Disc 2).chd", "Game (Disc 2).cue"),
            listOf("Game (Disc 1).cue", "Game (Disc 1).bin", "Game (Disc 2).cue", "Game (Disc 2).chd"),
            listOf("Game.chd", "Game.cue", "Game.m3u"),
            emptyList(),
        )
        for (files in sets) {
            assertThat(kept(*files.toTypedArray())).isEqualTo(files)
        }
    }
}
