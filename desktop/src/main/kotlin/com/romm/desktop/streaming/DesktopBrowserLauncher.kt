package com.romm.desktop.streaming

import java.awt.Desktop
import java.io.File
import java.net.URI
import java.util.logging.Level
import java.util.logging.Logger

/**
 * Opens URLs on Linux / macOS / Windows desktop environments.
 *
 * For remote container streaming and gameplay video previews, prefers launching a
 * dedicated chromeless `--app=` Chromium-family window when available on PATH so the
 * game feels full-screen and native (especially on Steam Deck / Linux HTPC), and
 * falls back cleanly to `xdg-open` / [Desktop.browse].
 */
object DesktopBrowserLauncher {

    private val log: Logger = Logger.getLogger(DesktopBrowserLauncher::class.java.name)

    private val CHROMIUM_CANDIDATES = listOf(
        "chromium",
        "chromium-browser",
        "google-chrome",
        "google-chrome-stable",
        "brave-browser",
        "microsoft-edge",
        "microsoft-edge-stable",
        "vivaldi",
    )

    /**
     * Launches [url] in a chromeless app window (optionally fullscreen) when a Chromium-based
     * browser is installed, returning the spawned [Process] if directly trackable or `null`
     * when handed off to the OS default browser.
     */
    fun openAppWindow(url: String, fullscreen: Boolean = true): Result<Process?> = runCatching {
        val safeUri = validateHttpUri(url)
        val chromium = findOnPath(CHROMIUM_CANDIDATES)
        if (chromium != null) {
            val cmd = buildList {
                add(chromium)
                add("--app=$safeUri")
                if (fullscreen) add("--start-fullscreen")
                add("--autoplay-policy=no-user-gesture-required")
            }
            return@runCatching ProcessBuilder(cmd)
                .redirectErrorStream(true)
                .start()
        }
        openInDefaultBrowser(safeUri.toString()).getOrThrow()
        null
    }

    /** Opens [url] in the user's standard system web browser (used for OIDC pairing / links). */
    fun openInDefaultBrowser(url: String): Result<Unit> = runCatching {
        val safeUri = validateHttpUri(url)
        val os = System.getProperty("os.name").orEmpty().lowercase()
        if (os.contains("linux")) {
            val xdgOpen = findOnPath(listOf("xdg-open"))
            if (xdgOpen != null) {
                ProcessBuilder(xdgOpen, safeUri.toString()).start()
                return@runCatching
            }
        }
        if (Desktop.isDesktopSupported() && Desktop.getDesktop().isSupported(Desktop.Action.BROWSE)) {
            Desktop.getDesktop().browse(safeUri)
            return@runCatching
        }
        val opener = when {
            os.contains("mac") -> "open"
            os.contains("win") -> "cmd"
            else -> "xdg-open"
        }
        val cmd = if (opener == "cmd") listOf("cmd", "/c", "start", "", safeUri.toString())
        else listOf(opener, safeUri.toString())
        ProcessBuilder(cmd).start()
    }.onFailure { e ->
        log.log(Level.WARNING, "Failed to open browser URL", e)
    }

    internal fun validateHttpUri(rawUrl: String): URI {
        val uri = URI(rawUrl.trim())
        val scheme = uri.scheme?.lowercase()
        require(scheme == "http" || scheme == "https") {
            "Refusing to open non-HTTP(S) URL scheme: $scheme"
        }
        return uri
    }

    private fun findOnPath(candidates: List<String>): String? {
        val pathDirs = System.getenv("PATH")
            ?.split(File.pathSeparatorChar)
            ?.filter(String::isNotBlank)
            .orEmpty()
        for (name in candidates) {
            for (dir in pathDirs) {
                val file = File(dir, name)
                if (file.isFile && file.canExecute()) return file.absolutePath
            }
        }
        return null
    }
}
