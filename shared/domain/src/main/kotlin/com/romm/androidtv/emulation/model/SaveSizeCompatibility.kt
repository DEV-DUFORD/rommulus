package com.romm.androidtv.emulation.model

const val MGBA_STABLE_SAVE_SIZE_BYTES = 128L * 1024L
const val MUPEN64PLUS_NEXT_SAVE_RAM_SIZE_BYTES = 296_960L

private val MGBA_LEGACY_SAVE_SIZES = setOf(
    512L,
    8L * 1024L,
    32L * 1024L,
    64L * 1024L,
    MGBA_STABLE_SAVE_SIZE_BYTES,
)

/** Common GBA RTC trailer (16 bytes) appended by VBA-M / EmulatorJS / RetroArch. */
private val MGBA_RTC_TRAILER_SAVE_SIZES = setOf(
    64L * 1024L + 16L,
    MGBA_STABLE_SAVE_SIZE_BYTES + 16L,
)

/** Common GB/GBC RTC trailers (44 or 48 bytes) appended by SameBoy / BGB / mGBA / VBA / EmulatorJS. */
private val GB_RTC_TRAILER_BYTES = setOf(44L, 48L)

/** Common SNES RTC trailers (20-byte S-RTC/SPC7110RTC, or 44/48-byte RetroArch/bsnes RTC). */
private val SNES_RTC_TRAILER_BYTES = setOf(20L, 44L, 48L)

/** Standalone N64 save file sizes (.eep 4Kbit/16Kbit, .sra/.mpk 32KiB, .fla 128KiB). */
private val MUPEN64PLUS_NEXT_STANDALONE_SAVE_SIZES = setOf(
    512L,
    2L * 1024L,
    32L * 1024L,
    128L * 1024L,
)

/**
 * Validates save sizes without weakening the exact-size contract globally.
 *
 * - mGBA historically reports the detected GBA save type (512 B through 128 KiB),
 *   while the frontend persists its stable 128 KiB backing buffer; VBA-M / EmulatorJS
 *   may also append a 16-byte RTC trailer.
 * - Gambatte (GB/GBC) and Snes9x (SNES) accept exact cartridge SRAM sizes as well as
 *   cross-emulator saves carrying documented RTC trailers.
 * - Mupen64Plus-Next (N64) exposes a combined 296,960-byte save_memory_data struct
 *   (EEPROM + 4x Mempak + SRAM + FlashRAM) and also accepts standalone .eep/.sra/.mpk/.fla
 *   save images mapped into their corresponding sub-region on restore.
 * - Genesis Plus GX retains its existing variable-length cartridge-save contract.
 */
fun isCompatibleSaveSize(
    coreId: String,
    expectedSizeBytes: Long,
    actualSizeBytes: Long,
): Boolean {
    if (expectedSizeBytes == actualSizeBytes) return true
    if (expectedSizeBytes <= 0L || actualSizeBytes <= 0L) return false

    return when (coreId) {
        "mgba" -> (expectedSizeBytes in MGBA_LEGACY_SAVE_SIZES || expectedSizeBytes in MGBA_RTC_TRAILER_SAVE_SIZES) &&
            (actualSizeBytes in MGBA_LEGACY_SAVE_SIZES || actualSizeBytes in MGBA_RTC_TRAILER_SAVE_SIZES)

        "gambatte" -> (actualSizeBytes - expectedSizeBytes) in GB_RTC_TRAILER_BYTES

        "snes9x" -> (actualSizeBytes - expectedSizeBytes) in SNES_RTC_TRAILER_BYTES

        "mupen64plus_next" -> expectedSizeBytes == MUPEN64PLUS_NEXT_SAVE_RAM_SIZE_BYTES &&
            actualSizeBytes in MUPEN64PLUS_NEXT_STANDALONE_SAVE_SIZES

        "genesis_plus_gx" -> expectedSizeBytes == GENESIS_PLUS_GX_SRAM_SIZE_BYTES &&
            actualSizeBytes in 1..expectedSizeBytes

        else -> false
    }
}

/** New mGBA observations are recorded against the engine's stable persistence contract. */
fun normalizeExpectedSaveSize(coreId: String, observedSizeBytes: Long?): Long? =
    if (coreId == "mgba" &&
        observedSizeBytes != null &&
        (observedSizeBytes in MGBA_LEGACY_SAVE_SIZES || observedSizeBytes in MGBA_RTC_TRAILER_SAVE_SIZES)
    ) {
        MGBA_STABLE_SAVE_SIZE_BYTES
    } else {
        observedSizeBytes
    }

private const val GENESIS_PLUS_GX_SRAM_SIZE_BYTES = 64L * 1024L
