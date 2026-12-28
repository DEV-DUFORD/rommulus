package com.romm.androidtv.emulation.model

import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.util.zip.Deflater
import java.util.zip.GZIPInputStream
import java.util.zip.GZIPOutputStream

/** The running game, as far as [SaveStates] needs it. */
interface StatefulGame {
    /** The emulator and its version. Only the one that saved a state can load it. */
    val emulator: String

    /** The disc that is in, counted from 0. */
    val disc: Int

    /** The exact state of the game, or null if it can't be taken now. */
    fun saveState(): ByteArray?

    /** Goes on from [state], with the disc in that it was saved with. */
    fun loadState(state: ByteArray, disc: Int): Boolean
}

/** A saved state. It isn't [loadable] when another version of the emulator saved it. */
data class SavedState(val savedAtMillis: Long, val loadable: Boolean)

/** What the player can load: the state in each slot, and the one from before the last load. */
data class SavedStates(val slots: List<SavedState?>, val beforeLoad: SavedState?)

/**
 * The save states of one game, kept in [directory].
 *
 * Loading a state first keeps the one the game is in, so that [undoLoad] can go back to it, also after
 * the game was quit. Undoing is a load as well, so it can be undone in turn and nothing is ever lost.
 *
 * Reading and writing take a moment, so call this off the main thread, and from one thread only.
 */
class SaveStates(
    private val directory: File,
    private val game: StatefulGame,
    private val now: () -> Long = System::currentTimeMillis,
) {
    private class Header(val emulator: String, val savedAtMillis: Long, val disc: Int)

    fun list() = SavedStates(
        slots = (1..SLOT_COUNT).map { describe(slotFile(it)) },
        beforeLoad = describe(beforeLoadFile),
    )

    /** Saves the game to [slot], from 1 to [SLOT_COUNT], in place of the state that is in it. */
    fun save(slot: Int): Boolean {
        val state = game.saveState() ?: return false
        return write(slotFile(slot), Header(game.emulator, now(), game.disc), state)
    }

    fun load(slot: Int): Boolean = load(slotFile(slot))

    fun undoLoad(): Boolean = load(beforeLoadFile)

    private fun load(file: File): Boolean {
        val (header, state) = read(file) ?: return false
        if (header.emulator != game.emulator) return false

        val currentHeader = Header(game.emulator, now(), game.disc)
        val current = game.saveState() ?: return false
        val kept = File(directory, "current.state")
        if (!write(kept, currentHeader, current)) return false
        if (!game.loadState(state, header.disc)) {
            // An emulator that refuses a state may have taken over part of it.
            game.loadState(current, currentHeader.disc)
            kept.delete()
            return false
        }
        kept.replace(beforeLoadFile)
        return true
    }

    private fun describe(file: File): SavedState? {
        if (!file.isFile) return null
        val header = try {
            read(file, ::readHeader)
        } catch (_: IOException) {
            return SavedState(file.lastModified(), loadable = false)
        }
        return SavedState(header.savedAtMillis, loadable = header.emulator == game.emulator)
    }

    private fun read(file: File): Pair<Header, ByteArray>? = try {
        read(file) { input ->
            val header = readHeader(input)
            val size = input.readInt()
            if (size !in 0..MAX_STATE_BYTES) throw IOException("Not the size of a state: $size")
            val state = ByteArray(size).also(input::readFully)
            // The checksum is verified at the end.
            if (input.read() != -1) throw IOException("More than one state")
            header to state
        }
    } catch (_: IOException) {
        null
    }

    private fun <T> read(file: File, block: (DataInputStream) -> T): T = file.inputStream().use {
        block(DataInputStream(GZIPInputStream(it.buffered()).buffered()))
    }

    private fun readHeader(input: DataInputStream): Header {
        if (input.readInt() != FORMAT_VERSION) throw IOException("Not a save state of this format")
        return Header(emulator = input.readUTF(), savedAtMillis = input.readLong(), disc = input.readInt())
    }

    /** Writes the whole file under another name first, so that [file] is never left half written. */
    private fun write(file: File, header: Header, state: ByteArray): Boolean {
        val partial = File(directory, "${file.name}.partial")
        return try {
            directory.mkdirs()
            val output = partial.outputStream()
            FastGzip(output).use { zip ->
                DataOutputStream(zip.buffered()).apply {
                    writeInt(FORMAT_VERSION)
                    writeUTF(header.emulator)
                    writeLong(header.savedAtMillis)
                    writeInt(header.disc)
                    writeInt(state.size)
                    write(state)
                    flush()
                }
                zip.finish()
                output.fd.sync()
            }
            partial.replace(file)
        } catch (_: IOException) {
            partial.delete()
            false
        }
    }

    private fun File.replace(target: File): Boolean {
        // Some platforms don't rename over a file that exists.
        return renameTo(target) || (target.delete() && renameTo(target))
    }

    private fun slotFile(slot: Int): File {
        require(slot in 1..SLOT_COUNT) { "No slot $slot" }
        return File(directory, "slot-$slot.state")
    }

    private val beforeLoadFile = File(directory, "before-load.state")

    /** An N64 state is 16 MB, most of it empty, so even the quickest compression makes it small. */
    private class FastGzip(output: OutputStream) : GZIPOutputStream(output, 64 * 1024) {
        init {
            def.setLevel(Deflater.BEST_SPEED)
        }
    }

    companion object {
        const val SLOT_COUNT = 5
        private const val FORMAT_VERSION = 1

        /** Several times the largest there is. Keeps a damaged file from asking for all the memory. */
        private const val MAX_STATE_BYTES = 64 * 1024 * 1024
    }
}
