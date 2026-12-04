package com.romm.androidtv.library.ui

import com.romm.androidtv.romm.StreamResumeChoice

/**
 * Pure-UI row model for one entry in the native save picker (game-detail "Choose Save" flow).
 * Carries only what the screen needs to render; never reaches Room or the network directly —
 * the caller (MainActivity) maps [com.romm.androidtv.romm.ServerSaveInfo] rows into this.
 */
data class SavePickerEntryUiModel(
    val saveId: Long,
    /** Display file name, e.g. "autosave [2026-07-31_00-55-06].srm". */
    val fileName: String,
    /** Core/emulator badge, e.g. "sameboy". Null when unknown. */
    val coreId: String?,
    /** File size in human-readable form ("12 KB"), or null if unavailable. */
    val sizeText: String?,
    /** Relative or absolute timestamp text for display, or null if unavailable. */
    val updatedAtText: String?,
    /** True when this is the picker default: the newest autosave for the current game file. */
    val isDefaultSelection: Boolean,
    /**
     * Server content hash, carried through (not displayed) so the caller can pass it to
     * [com.romm.androidtv.romm.save.SaveSyncCoordinator.adoptChosenSave] on selection without
     * a second network round-trip. Null when the server didn't report one.
     */
    val contentHash: String? = null,
    /**
     * When non-null, this save belongs to a different game file of the same multi-disc game
     * (a sibling ROM). Shows a "From <file>" tag so the user knows loading it carries a save
     * over from another disc. Null for saves of the currently-launched game file.
     */
    val sourceFileLabel: String? = null,
    /** RomM save slot name (e.g. "autosave", "slot-1"), or null for archival/manual saves. */
    val slot: String? = null,
    /** Whether the save is starred/favorited on RomM 5.4+. */
    val isFavorite: Boolean = false,
    /** Optional RomM 5.4+ labels attached to this save. */
    val labels: List<String> = emptyList(),
)

/** Pure-UI row model for one pickable RomM streaming save state. */
data class StreamStatePickerEntryUiModel(
    val stateId: Long,
    val fileName: String,
    val emulator: String?,
    val sizeText: String?,
    val updatedAtText: String?,
    val isDefaultSelection: Boolean,
    val isFavorite: Boolean = false,
    val labels: List<String> = emptyList(),
)

/** Pure-UI model for the save-picker screen's full state. */
data class SavePickerUiModel(
    val romTitle: String,
    val entries: List<SavePickerEntryUiModel>,
    /** Available RomM save slots (autosave, server slots, and quick named slots). */
    val availableSlots: List<String> = emptyList(),
    /** Pickable RomM streaming save states for this ROM. */
    val streamStates: List<StreamStatePickerEntryUiModel> = emptyList(),
    val canStream: Boolean = false,
    val isStreamOnly: Boolean = false,
    val streamSupportsSavePicker: Boolean = false,
    val currentStreamChoice: StreamResumeChoice = StreamResumeChoice.Latest,
)
