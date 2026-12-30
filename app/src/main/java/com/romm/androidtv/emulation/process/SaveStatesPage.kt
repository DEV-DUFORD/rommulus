package com.romm.androidtv.emulation.process

import com.romm.androidtv.emulation.model.SaveStates
import com.romm.androidtv.emulation.model.SavedStates
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update

/** How the last thing the player asked for on the save states page is going. */
sealed interface SaveStatesNotice {
    data object Saving : SaveStatesNotice
    data class Saved(val slot: Int) : SaveStatesNotice
    data object SaveFailed : SaveStatesNotice
    data object Loading : SaveStatesNotice
    data object LoadFailed : SaveStatesNotice
}

data class SaveStatesUiState(
    val states: SavedStates = SavedStates(slots = List(SaveStates.SLOT_COUNT) { null }, beforeLoad = null),
    val notice: SaveStatesNotice? = null,
) {
    val isBusy: Boolean get() = notice == SaveStatesNotice.Saving || notice == SaveStatesNotice.Loading
}

/**
 * The save states page of the pause menu.
 *
 * @param runInBackground runs one job after another, off the main thread.
 * @param onLoaded a state was loaded and the game can go on. Called from the background.
 */
class SaveStatesPage(
    private val saveStates: SaveStates,
    private val runInBackground: (() -> Unit) -> Unit,
    private val onLoaded: () -> Unit,
) {
    private val _uiState = MutableStateFlow(SaveStatesUiState())
    val uiState: StateFlow<SaveStatesUiState> = _uiState.asStateFlow()

    /** Call when the page opens. */
    fun refresh() {
        _uiState.update { if (it.isBusy) it else it.copy(notice = null) }
        runInBackground { showStates() }
    }

    fun save(slot: Int) = start(SaveStatesNotice.Saving) {
        if (saveStates.save(slot)) SaveStatesNotice.Saved(slot) else SaveStatesNotice.SaveFailed
    }

    fun load(slot: Int) = load { saveStates.load(slot) }

    fun undoLoad() = load { saveStates.undoLoad() }

    private fun load(load: () -> Boolean) = start(SaveStatesNotice.Loading) {
        if (load()) {
            onLoaded()
            null
        } else {
            SaveStatesNotice.LoadFailed
        }
    }

    /** Presses that come while something is under way are ignored. */
    private fun start(progress: SaveStatesNotice, job: () -> SaveStatesNotice?) {
        if (_uiState.value.isBusy) return
        _uiState.update { it.copy(notice = progress) }
        runInBackground {
            val result = job()
            showStates()
            _uiState.update { it.copy(notice = result) }
        }
    }

    private fun showStates() {
        val states = saveStates.list()
        _uiState.update { it.copy(states = states) }
    }
}
