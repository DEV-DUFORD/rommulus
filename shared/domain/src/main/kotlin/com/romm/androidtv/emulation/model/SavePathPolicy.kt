package com.romm.androidtv.emulation.model

import java.io.File

/**
 * Pure, testable implementation of the durable-save directory layout from
 * LIBRETRO_REFACTOR.md section 11.1:
 *
 * ```text
 * files/saves/<server-key>/<user-key>/<rom-id>/<rom-sha256>/autosave/<core-memory-id>.srm
 * ```
 *
 * Scoping the path by [romHash] (not just [romId]) is what makes "verify the
 * current ROM hash and exact post-`retro_load_game()` SRAM size" (section
 * 11.1) structurally true rather than merely a runtime check: a different
 * ROM hash for the same [romId] (a re-uploaded/replaced file, or a different
 * revision) naturally resolves to a completely different directory, so an
 * incompatible save can never even be looked up by accident, let alone
 * applied. This directory is entirely separate from [ContentCache][com.romm.androidtv.cache.ContentCache]'s
 * evictable tree — nothing here is ever a cache eviction candidate.
 */
object SavePathPolicy {

    /** Stable identifier for the only Libretro memory region this build persists. */
    const val SAVE_RAM_MEMORY_ID = "srm"

    /** Only slot name supported in the first release (LaunchSpec.saveSlot's default). */
    const val AUTOSAVE_SLOT = "autosave"

    /**
     * Returns the absolute path to the autosave SRAM file for one server +
     * user + ROM + verified-content-hash scope, under [filesDir] (an app's
     * `Context.filesDir`, passed in rather than a `Context` itself so this
     * stays a pure function testable without any Android framework
     * dependency).
     */
    fun autosaveSramPath(
        filesDir: File,
        serverKey: String,
        userKey: String,
        romId: Long,
        romHash: String,
        memoryId: String = SAVE_RAM_MEMORY_ID,
    ): String = slotSramPath(
        filesDir = filesDir,
        serverKey = serverKey,
        userKey = userKey,
        romId = romId,
        romHash = romHash,
        slot = AUTOSAVE_SLOT,
        memoryId = memoryId,
    )

    /**
     * Returns the absolute path to the SRAM file for a specific save [slot]
     * (e.g. `"autosave"`, `"slot-1"`, or a custom RomM save slot name).
     */
    fun slotSramPath(
        filesDir: File,
        serverKey: String,
        userKey: String,
        romId: Long,
        romHash: String,
        slot: String = AUTOSAVE_SLOT,
        memoryId: String = SAVE_RAM_MEMORY_ID,
    ): String {
        require(serverKey.isNotBlank()) { "serverKey must not be blank" }
        require(userKey.isNotBlank()) { "userKey must not be blank" }
        require(romId > 0) { "romId must be a positive RomM ROM ID" }
        require(romHash.isNotBlank()) { "romHash must not be blank" }
        val normalizedSlot = slot.trim().ifBlank { AUTOSAVE_SLOT }

        return File(
            filesDir,
            listOf(
                "saves",
                sanitizeSegment(serverKey),
                sanitizeSegment(userKey),
                romId.toString(),
                sanitizeSegment(romHash),
                sanitizeSegment(normalizedSlot),
                "$memoryId.srm",
            ).joinToString(File.separator)
        ).absolutePath
    }

    /**
     * Replaces path-separator and parent-traversal characters that could
     * otherwise let a malicious or malformed server-provided string (a
     * username, a hash) escape the intended directory structure. None of
     * [serverKey]/[userKey]/[romHash] are ever attacker-controlled in
     * practice (they come from an authenticated session and a locally
     * verified SHA-256), but this makes that escape structurally impossible
     * rather than merely unlikely.
     *
     * Also the canonical key derivation for save-scope keys: replicas are
     * PERSISTED under sanitized keys, so any caller that queries a store or
     * path by a raw origin/username (e.g. the desktop save-status lookup)
     * must apply this too — an unsanitized query can never match.
     */
    fun sanitizeSegment(segment: String): String {
        val windows = isWindowsHost()
        val replaced = segment.map { c ->
            if (c == '/' || c == '\\' || c == '\u0000' ||
                (windows && c in WINDOWS_ILLEGAL_CHARS)
            ) {
                '_'
            } else {
                c
            }
        }.joinToString("")
        val trimmed = if (windows) replaced.trimEnd('.', ' ').ifEmpty { "_" } else replaced
        return if (trimmed == "." || trimmed == "..") "_" else trimmed
    }

    private val WINDOWS_ILLEGAL_CHARS: Set<Char> = setOf(':', '*', '?', '"', '<', '>', '|')

    private fun isWindowsHost(): Boolean =
        System.getProperty("os.name").orEmpty().lowercase().contains("win")

    /**
     * Converts a ROM filename (e.g. `"Super Mario 64 (USA).z64"`) into a canonical
     * `.srm` save filename (`"Super Mario 64 (USA).srm"`), preserving existing `.srm`
     * / `.sav` extensions and defaulting blank inputs to `"autosave.srm"`.
     */
    fun toSaveFileName(romFileName: String): String {
        val trimmed = romFileName.trim().substringAfterLast('/').substringAfterLast('\\')
        if (trimmed.isBlank()) return "autosave.srm"
        val lower = trimmed.lowercase()
        if (lower.endsWith(".srm") || lower.endsWith(".sav")) return trimmed
        val base = trimmed.substringBeforeLast('.').ifBlank { trimmed }
        return "$base.srm"
    }

    /**
     * Returns the absolute path for a manual save-state slot (`slotIndex` in 1..5)
     * scoped identically to [slotSramPath], under `files/save_states/...`.
     */
    fun manualSaveStatePath(
        filesDir: File,
        serverKey: String,
        userKey: String,
        romId: Long,
        romHash: String,
        slotIndex: Int,
    ): String {
        require(serverKey.isNotBlank()) { "serverKey must not be blank" }
        require(userKey.isNotBlank()) { "userKey must not be blank" }
        require(romId > 0) { "romId must be a positive RomM ROM ID" }
        require(romHash.isNotBlank()) { "romHash must not be blank" }
        require(slotIndex in 1..9) { "slotIndex must be between 1 and 9" }

        return File(
            filesDir,
            listOf(
                "save_states",
                sanitizeSegment(serverKey),
                sanitizeSegment(userKey),
                romId.toString(),
                sanitizeSegment(romHash),
                "slot-$slotIndex.state",
            ).joinToString(File.separator),
        ).absolutePath
    }

    /**
     * Extracts the slot segment from a canonical save path structured as
     * `.../saves/<serverKey>/<userKey>/<romId>/<romHash>/<slot>/<filename>`,
     * falling back to [AUTOSAVE_SLOT] if the path doesn't match that layout.
     */
    fun extractSlotFromPath(path: String?): String {
        if (path.isNullOrBlank()) return AUTOSAVE_SLOT
        val parts = path.replace('\\', '/').split('/')
        val savesIndex = parts.indexOf("saves")
        if (savesIndex < 0 || parts.size <= savesIndex + 5) return AUTOSAVE_SLOT
        return parts[savesIndex + 5].takeIf { it.isNotBlank() } ?: AUTOSAVE_SLOT
    }
}
