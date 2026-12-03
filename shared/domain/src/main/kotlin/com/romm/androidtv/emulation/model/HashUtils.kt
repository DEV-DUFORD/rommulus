package com.romm.androidtv.emulation.model

import java.security.MessageDigest

/**
 * SHA-256 hex digest of [bytes]. Pure utility, no Android dependency.
 * Canonical implementation shared across all modules.
 */
fun sha256Hex(bytes: ByteArray): String =
    MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }

/**
 * MD5 hex digest of [bytes], matching RomM's backend `content_hash` format for raw save files.
 */
fun md5Hex(bytes: ByteArray): String =
    MessageDigest.getInstance("MD5").digest(bytes).joinToString("") { "%02x".format(it) }

/**
 * Derives the server save filename from a ROM filename by replacing the ROM extension
 * with `.srm` (or appending `.srm` when the ROM filename has no extension).
 * Prevents ROM extensions like `.chd`/`.z64` from being uploaded as save filenames (issue #13).
 */
fun toSaveFileName(romFileName: String, saveExtension: String = "srm"): String {
    val trimmed = romFileName.trim()
    if (trimmed.isEmpty()) return "save.$saveExtension"
    val lastDot = trimmed.lastIndexOf('.')
    val stem = if (lastDot > 0) trimmed.substring(0, lastDot) else trimmed
    return "$stem.$saveExtension"
}
