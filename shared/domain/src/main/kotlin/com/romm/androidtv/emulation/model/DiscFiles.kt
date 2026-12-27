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
