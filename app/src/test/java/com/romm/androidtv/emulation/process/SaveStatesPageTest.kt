package com.romm.androidtv.emulation.process

import com.romm.androidtv.emulation.model.SaveStates
import com.romm.androidtv.emulation.model.SavedState
import com.romm.androidtv.emulation.model.StatefulGame
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir
import java.io.File

class SaveStatesPageTest {

    @TempDir
    lateinit var folder: File

    private var progress: String? = "level 1"
    private var loaded = 0
    private val background = ArrayDeque<() -> Unit>()

    private val page by lazy {
        val game = object : StatefulGame {
            override val emulator = "Core"
            override val disc = 0
            override fun saveState() = progress?.toByteArray()
            override fun loadState(state: ByteArray, disc: Int): Boolean {
                progress = String(state)
                return true
            }
        }
        SaveStatesPage(SaveStates(folder, game) { 1_000 }, background::addLast, onLoaded = { loaded++ })
    }

    private val shown get() = page.uiState.value

    private fun runBackground() {
        while (true) (background.removeFirstOrNull() ?: return)()
    }

    @Test
    fun `a saved state shows up in its slot`() {
        page.save(2)
        assertThat(shown.notice).isEqualTo(SaveStatesNotice.Saving)
        runBackground()

        assertThat(shown.notice).isEqualTo(SaveStatesNotice.Saved(2))
        assertThat(shown.states.slots[1]).isEqualTo(SavedState(1_000, loadable = true))
        assertThat(loaded).isZero()
    }

    @Test
    fun `the game goes on after a load, and after undoing it`() {
        page.save(1)
        runBackground()
        progress = "level 7"

        page.load(1)
        assertThat(shown.notice).isEqualTo(SaveStatesNotice.Loading)
        runBackground()
        assertThat(progress).isEqualTo("level 1")
        assertThat(loaded).isEqualTo(1)
        assertThat(shown.notice).isNull()
        assertThat(shown.states.beforeLoad).isNotNull()

        page.undoLoad()
        runBackground()
        assertThat(progress).isEqualTo("level 7")
        assertThat(loaded).isEqualTo(2)
    }

    @Test
    fun `the game stays paused when a load fails`() {
        page.load(3)
        runBackground()

        assertThat(shown.notice).isEqualTo(SaveStatesNotice.LoadFailed)
        assertThat(loaded).isZero()
    }

    @Test
    fun `a failed save is told, and forgotten when the page opens again`() {
        progress = null
        page.save(1)
        runBackground()
        assertThat(shown.notice).isEqualTo(SaveStatesNotice.SaveFailed)

        page.refresh()
        runBackground()
        assertThat(shown.notice).isNull()
    }

    @Test
    fun `presses during a save are ignored`() {
        page.save(1)
        page.save(2)
        page.load(1)
        page.refresh()
        assertThat(shown.notice).isEqualTo(SaveStatesNotice.Saving)
        runBackground()

        assertThat(shown.notice).isEqualTo(SaveStatesNotice.Saved(1))
        assertThat(shown.states.slots.filterNotNull()).hasSize(1)
        assertThat(loaded).isZero()
    }
}
