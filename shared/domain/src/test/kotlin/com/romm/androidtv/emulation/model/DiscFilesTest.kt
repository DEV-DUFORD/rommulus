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

    private fun discSet(vararg files: String) = discSetOf(files.toList()) { it }

    @Test
    fun `the discs of a game are its CHDs, in the order of their names`() {
        val set = discSet(
            "Game (Disc 2).cue", "Game (Disc 2).chd", "Game.m3u", "Game (Disc 1).chd", "Game (Disc 1).cue",
        )

        assertThat(set).isEqualTo(DiscSet(listOf("Game (Disc 1).chd", "Game (Disc 2).chd"), emptyList()))
    }

    @Test
    fun `a disc of raw tracks is its cue sheet, and the tracks come with it`() {
        val set = discSet(
            "Game (Disc 1).cue", "Game (Disc 1) (Track 2).bin", "Game (Disc 1) (Track 1).bin", "Game (Disc 2).CUE",
            "Game (Disc 2).BIN",
        )

        assertThat(set!!.discs).containsExactly("Game (Disc 1).cue", "Game (Disc 2).CUE")
        assertThat(set.tracks)
            .containsExactly("Game (Disc 1) (Track 1).bin", "Game (Disc 1) (Track 2).bin", "Game (Disc 2).BIN")
    }

    @Test
    fun `a CHD and a disc of raw tracks can be discs of the same game`() {
        val set = discSet("Game (Disc 1).cue", "Game (Disc 1).bin", "Game (Disc 2).cue", "Game (Disc 2).chd")

        assertThat(set).isEqualTo(DiscSet(listOf("Game (Disc 1).cue", "Game (Disc 2).chd"), listOf("Game (Disc 1).bin")))
    }

    @Test
    fun `files that aren't the discs of one game are no disc set`() {
        val sets = listOf(
            listOf("Game (USA).z64", "Game (Europe).z64"),
            listOf("Track 1.bin", "Track 2.bin"),
            listOf("Game (Disc 1).chd", "Track 1.bin"),
            listOf("Game (Disc 1).chd", "Game (Disc 2).chd", "readme.txt"),
            listOf("Game.cue", "Game.m3u"),
            emptyList(),
        )
        for (files in sets) {
            assertThat(discSet(*files.toTypedArray())).describedAs("%s", files).isNull()
        }
    }

    @Test
    fun `a name that could leave the game's folder or break its playlist is refused`() {
        for (name in listOf("../Disc 1.chd", "..\\Disc 1.chd", "#Disc 1.chd", "Disc\n1.chd", "disc 2.CHD")) {
            assertThat(discSet(name, "Disc 2.chd")).describedAs(name).isNull()
        }
    }
}
