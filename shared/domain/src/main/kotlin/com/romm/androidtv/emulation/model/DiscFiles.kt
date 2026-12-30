package com.romm.androidtv.emulation.model

/**
 * Leaves the cue sheets out of a game's files when the only other file is a CHD. The CHD holds the
 * disc's track layout itself, and the BIN files such a sheet names are inside it, so the CHD is the
 * one file to load. Any other set of files, such as a sheet with its BIN files or several discs, is
 * returned as it is.
 */
fun <T> withoutCueSheetsOfChd(files: List<T>, name: (T) -> String): List<T> {
    val others = files.filterNot { name(it).endsWith(".cue", ignoreCase = true) }
    val onlyOther = others.singleOrNull() ?: return files
    return if (name(onlyOther).endsWith(".chd", ignoreCase = true)) others else files
}

/**
 * The files of a game on disc: the [discs], each a CHD or a cue sheet, in order, and the [tracks] the
 * sheets name.
 */
data class DiscSet<T>(val discs: List<T>, val tracks: List<T>) {
    val files: List<T> get() = discs + tracks
}

/**
 * Reads the files of one game as its discs, or returns null when they aren't that, such as two
 * cartridge images or track files without a sheet.
 *
 * Playlists are left out, and so is the cue sheet of a CHD. The discs are in the order of their names,
 * so "(Disc 1)" comes before "(Disc 2)".
 *
 * The files have to be stored under their own names, because a sheet refers to its tracks by name, so a
 * name that isn't a plain file name is refused too.
 */
fun <T> discSetOf(files: List<T>, name: (T) -> String): DiscSet<T>? {
    fun extension(file: T) = name(file).substringAfterLast('.', "").lowercase()
    fun stem(file: T) = name(file).substringBeforeLast('.').lowercase()

    val byType = files.groupBy(::extension)
    val tracks = files.filter { extension(it) in TRACK_EXTENSIONS }
    val chds = byType["chd"].orEmpty()
    val sheets = byType["cue"].orEmpty()
    if (tracks.size + chds.size + sheets.size + byType["m3u"].orEmpty().size != files.size) return null

    // Without any tracks there is nothing the sheets could name that isn't in a CHD.
    val stemsOfChds = chds.mapTo(mutableSetOf(), ::stem)
    val discSheets = if (tracks.isEmpty()) emptyList() else sheets.filter { stem(it) !in stemsOfChds }
    if (tracks.isNotEmpty() && discSheets.isEmpty()) return null

    val discs = (chds + discSheets).sortedBy(name)
    val set = DiscSet(discs, tracks.sortedBy(name))
    val names = set.files.map { name(it).lowercase() }
    return set.takeIf { discs.isNotEmpty() && names.distinct().size == names.size && names.all(::isPlainFileName) }
}

/** The kinds of track file the supported cores read through a cue sheet. */
private val TRACK_EXTENSIONS = setOf("bin", "img", "iso", "wav", "ogg")

/** Whether [name] stays in its folder, and is a line of a playlist rather than a comment. */
private fun isPlainFileName(name: String): Boolean =
    !name.startsWith("#") && name.none { it == '/' || it == '\\' || it.isISOControl() }
