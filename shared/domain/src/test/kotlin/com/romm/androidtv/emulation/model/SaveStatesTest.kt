package com.romm.androidtv.emulation.model

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.assertThrows
import org.junit.jupiter.api.io.TempDir
import java.io.File

class SaveStatesTest {

    @TempDir
    lateinit var folder: File

    private class FakeGame(override var emulator: String = "Core\n1.0") : StatefulGame {
        var progress = "start"
        override var disc = 0
        var canSave = true
        var refused: String? = null

        override fun saveState() = if (canSave) progress.toByteArray() else null

        override fun loadState(state: ByteArray, disc: Int): Boolean {
            progress = String(state)
            this.disc = disc
            return progress != refused
        }
    }

    private val game = FakeGame()
    private var time = 1_000L
    private val states by lazy { SaveStates(File(folder, "game"), game) { time } }

    private fun playTo(progress: String, at: Long) {
        game.progress = progress
        time = at
    }

    @Test
    fun `starts with every slot empty`() {
        assertThat(states.list()).isEqualTo(SavedStates(List(5) { null }, beforeLoad = null))
        assertThat(states.load(1)).isFalse()
        assertThat(states.undoLoad()).isFalse()
        assertThat(game.progress).isEqualTo("start")
    }

    @Test
    fun `each slot has a state of its own`() {
        playTo("level 1", at = 2_000)
        assertThat(states.save(1)).isTrue()
        playTo("level 2", at = 3_000)
        assertThat(states.save(4)).isTrue()

        assertThat(states.list().slots).containsExactly(
            SavedState(2_000, loadable = true),
            null,
            null,
            SavedState(3_000, loadable = true),
            null,
        )
        assertThat(states.load(1)).isTrue()
        assertThat(game.progress).isEqualTo("level 1")
        assertThat(states.load(4)).isTrue()
        assertThat(game.progress).isEqualTo("level 2")
    }

    @Test
    fun `saving again replaces the state in the slot`() {
        playTo("level 1", at = 2_000)
        states.save(2)
        playTo("level 2", at = 3_000)
        states.save(2)

        assertThat(states.list().slots[1]).isEqualTo(SavedState(3_000, loadable = true))
        states.load(2)
        assertThat(game.progress).isEqualTo("level 2")
    }

    @Test
    fun `a load can be undone, and the undoing as well`() {
        playTo("level 1", at = 2_000)
        states.save(1)
        playTo("level 7", at = 9_000)
        states.load(1)

        assertThat(states.list().beforeLoad).isEqualTo(SavedState(9_000, loadable = true))
        playTo("level 1 again", at = 9_500)
        assertThat(states.undoLoad()).isTrue()
        assertThat(game.progress).isEqualTo("level 7")

        assertThat(states.list().beforeLoad).isEqualTo(SavedState(9_500, loadable = true))
        assertThat(states.undoLoad()).isTrue()
        assertThat(game.progress).isEqualTo("level 1 again")
    }

    @Test
    fun `a load can be undone after the game was started anew`() {
        states.save(1)
        game.progress = "level 7"
        states.load(1)

        val nextGame = FakeGame()
        assertThat(SaveStates(File(folder, "game"), nextGame).undoLoad()).isTrue()
        assertThat(nextGame.progress).isEqualTo("level 7")
    }

    @Test
    fun `the disc comes back with the state`() {
        game.disc = 1
        states.save(1)
        game.disc = 2
        states.load(1)
        assertThat(game.disc).isEqualTo(1)
        states.undoLoad()
        assertThat(game.disc).isEqualTo(2)
    }

    @Test
    fun `a state of another version of the emulator is shown but not loaded`() {
        states.save(1)
        game.emulator = "Core\n1.1"
        game.progress = "level 7"

        assertThat(states.list().slots.first()).isEqualTo(SavedState(1_000, loadable = false))
        assertThat(states.load(1)).isFalse()
        assertThat(game.progress).isEqualTo("level 7")
        assertThat(states.list().beforeLoad).isNull()
    }

    @Test
    fun `the game goes on when the emulator refuses a state`() {
        states.save(1)
        playTo("level 7", at = 2_000)
        states.save(2)
        playTo("level 8", at = 3_000)
        states.load(2)
        playTo("level 9", at = 4_000)

        game.refused = "start"
        assertThat(states.load(1)).isFalse()

        assertThat(game.progress).isEqualTo("level 9")
        assertThat(states.list().beforeLoad).isEqualTo(SavedState(3_000, loadable = true))
        assertThat(folder.walk().filter(File::isFile).map(File::getName).toList())
            .containsExactlyInAnyOrder("slot-1.state", "slot-2.state", "before-load.state")
    }

    @Test
    fun `nothing is loaded when the current state can't be kept`() {
        states.save(1)
        playTo("level 7", at = 2_000)
        game.canSave = false

        assertThat(states.load(1)).isFalse()
        assertThat(states.save(1)).isFalse()
        assertThat(game.progress).isEqualTo("level 7")
        assertThat(states.list().slots.first()).isEqualTo(SavedState(1_000, loadable = true))
    }

    @Test
    fun `a damaged state is not loaded`() {
        states.save(1)
        states.save(2)
        val (first, second) = listOf("slot-1.state", "slot-2.state").map { File(folder, "game/$it") }
        first.writeBytes(first.readBytes().dropLast(6).toByteArray())
        second.writeText("something else")
        game.progress = "level 7"

        assertThat(states.load(1)).isFalse()
        assertThat(states.load(2)).isFalse()
        assertThat(game.progress).isEqualTo("level 7")
        assertThat(states.list().slots[1]?.loadable).isFalse()
    }

    @Test
    fun `there are five slots`() {
        assertThrows<IllegalArgumentException> { states.save(0) }
        assertThrows<IllegalArgumentException> { states.load(6) }
    }
}
