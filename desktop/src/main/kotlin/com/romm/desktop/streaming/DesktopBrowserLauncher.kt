package com.romm.desktop.streaming

import java.awt.Desktop
import java.awt.GraphicsEnvironment
import java.io.File
import java.net.URI
import java.util.Collections
import java.util.concurrent.ConcurrentHashMap
import java.util.logging.Level
import java.util.logging.Logger

/**
 * Opens URLs on Linux / macOS / Windows desktop environments.
 *
 * For remote container streaming and gameplay video previews, prefers launching a
 * dedicated chromeless `--app=` Chromium-family window (native on `PATH` or Flatpak on
 * SteamOS / immutable Linux distros), falls back to an isolated Firefox window (`--kiosk`
 * when fullscreen), and only falls back to `xdg-open` / [Desktop.browse] if no supported
 * browser is installed.
 */
object DesktopBrowserLauncher {

    private val log: Logger = Logger.getLogger(DesktopBrowserLauncher::class.java.name)

    private val activeAppWindows: MutableSet<Process> =
        Collections.newSetFromMap(ConcurrentHashMap())

    private const val DEFAULT_GAMESCOPE_WIDTH = 1280
    private const val DEFAULT_GAMESCOPE_HEIGHT = 800

    private val CHROMIUM_CANDIDATES = listOf(
        "chromium",
        "chromium-browser",
        "google-chrome",
        "google-chrome-stable",
        "google-chrome-beta",
        "google-chrome-unstable",
        "brave-browser",
        "microsoft-edge",
        "microsoft-edge-stable",
        "microsoft-edge-beta",
        "microsoft-edge-dev",
        "vivaldi",
    )

    private val WINDOWS_CHROMIUM_PATH_CANDIDATES = listOf(
        "chrome.exe",
        "msedge.exe",
        "brave.exe",
        "vivaldi.exe",
        "chromium.exe",
    )

    private val WINDOWS_CHROMIUM_RELATIVE_PATHS = listOf(
        "Google/Chrome/Application/chrome.exe",
        "Google/Chrome Beta/Application/chrome.exe",
        "Google/Chrome Dev/Application/chrome.exe",
        "Microsoft/Edge/Application/msedge.exe",
        "Microsoft/Edge Beta/Application/msedge.exe",
        "Microsoft/Edge Dev/Application/msedge.exe",
        "BraveSoftware/Brave-Browser/Application/brave.exe",
        "Vivaldi/Application/vivaldi.exe",
        "Chromium/Application/chrome.exe",
    )

    private val WINDOWS_FIREFOX_RELATIVE_PATHS = listOf(
        "Mozilla Firefox/firefox.exe",
        "Firefox Developer Edition/firefox.exe",
        "Firefox Nightly/firefox.exe",
    )

    private val MACOS_CHROMIUM_RELATIVE_PATHS = listOf(
        "Google Chrome.app/Contents/MacOS/Google Chrome",
        "Google Chrome Beta.app/Contents/MacOS/Google Chrome Beta",
        "Google Chrome Dev.app/Contents/MacOS/Google Chrome Dev",
        "Google Chrome Canary.app/Contents/MacOS/Google Chrome Canary",
        "Chromium.app/Contents/MacOS/Chromium",
        "Brave Browser.app/Contents/MacOS/Brave Browser",
        "Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
        "Microsoft Edge Beta.app/Contents/MacOS/Microsoft Edge Beta",
        "Microsoft Edge Dev.app/Contents/MacOS/Microsoft Edge Dev",
        "Vivaldi.app/Contents/MacOS/Vivaldi",
    )

    private val MACOS_FIREFOX_RELATIVE_PATHS = listOf(
        "Firefox.app/Contents/MacOS/firefox",
        "Firefox Developer Edition.app/Contents/MacOS/firefox",
        "Firefox Nightly.app/Contents/MacOS/firefox",
    )

    private val FLATPAK_CHROMIUM_CANDIDATES = listOf(
        "com.google.Chrome",
        "com.google.ChromeDev",
        "org.chromium.Chromium",
        "com.brave.Browser",
        "com.microsoft.Edge",
        "com.microsoft.EdgeDev",
        "com.vivaldi.Vivaldi",
        "io.github.ungoogled_software.ungoogled_chromium",
        "com.opera.Opera",
    )

    private val FLATPAK_FIREFOX_CANDIDATES = listOf(
        "org.mozilla.firefox",
    )

    private val FIREFOX_CANDIDATES = listOf(
        "firefox",
        "firefox.exe",
    )

    internal enum class BrowserLaunchKind {
        NATIVE_CHROMIUM,
        FLATPAK_CHROMIUM,
        FLATPAK_FIREFOX,
        NATIVE_FIREFOX,
    }

    internal data class AppWindowLaunchPlan(
        val kind: BrowserLaunchKind,
        val target: String,
        val command: List<String>,
        val profileDir: File? = null,
        val isChromiumProfile: Boolean = false,
        val remoteDebuggingPort: Int? = null,
    )

    /** Handle returned by [openManagedAppWindow]: the tracked process plus optional loopback CDP port. */
    data class ManagedAppWindow(
        val process: Process?,
        val cdpPort: Int? = null,
    )

    /**
     * Launches [url] in a chromeless app window (optionally fullscreen) when a Chromium-based
     * browser (native or Flatpak) or Firefox is installed, returning the spawned [Process] if
     * directly trackable or `null` when handed off to the OS default browser.
     */
    fun openAppWindow(url: String, fullscreen: Boolean = true): Result<Process?> =
        openManagedAppWindow(url = url, fullscreen = fullscreen, enableWindowControl = false)
            .map { it.process }

    /**
     * Launches [url] in a chromeless app window and, when [enableWindowControl] is `true` and a
     * Chromium-family browser is used, binds a loopback-only `--remote-debugging-port` so
     * [DesktopBrowserWindowController] can toggle fullscreen/windowed in-place without reloading.
     */
    fun openManagedAppWindow(
        url: String,
        fullscreen: Boolean = true,
        enableWindowControl: Boolean = true,
    ): Result<ManagedAppWindow> = runCatching {
        val safeUri = validateHttpUri(url)
        val env = System.getenv()
        val cdpPort = if (enableWindowControl) allocateLoopbackPort() else null
        val plan = resolveAppWindowLaunchPlan(
            safeUri = safeUri,
            fullscreen = fullscreen,
            env = env,
            screenSize = if (isGamescopeSession(env)) detectScreenSize() else null,
            remoteDebuggingPort = cdpPort,
        )
        if (plan != null) {
            plan.profileDir?.let { prepareProfileDir(it, isChromium = plan.isChromiumProfile) }
            log.info("Launching browser app window via ${plan.kind} (${plan.target})")
            val pb = ProcessBuilder(plan.command)
                .redirectOutput(ProcessBuilder.Redirect.DISCARD)
                .redirectError(ProcessBuilder.Redirect.DISCARD)
            sanitizeBrowserEnvironment(pb.environment())
            val proc = pb.start()
            trackAppWindow(proc)
            return@runCatching ManagedAppWindow(process = proc, cdpPort = plan.remoteDebuggingPort)
        }
        log.info("No native or Flatpak Chromium/Firefox browser found; falling back to default browser")
        openInDefaultBrowser(safeUri.toString()).getOrThrow()
        ManagedAppWindow(process = null, cdpPort = null)
    }

    private fun allocateLoopbackPort(): Int? = runCatching {
        java.net.ServerSocket(0, 1, java.net.InetAddress.getLoopbackAddress()).use { it.localPort }
    }.getOrNull()

    /** Returns `true` while any browser app window launched by [openAppWindow] is still running. */
    fun hasActiveAppWindow(): Boolean {
        activeAppWindows.removeIf { !it.isAlive }
        return activeAppWindows.isNotEmpty()
    }

    internal fun trackAppWindow(proc: Process) {
        activeAppWindows.add(proc)
        runCatching {
            proc.onExit().thenRun { activeAppWindows.remove(proc) }
        }
    }

    /** Opens [url] in the user's standard system web browser (used for OIDC pairing / links). */
    fun openInDefaultBrowser(url: String): Result<Unit> = runCatching {
        val safeUri = validateHttpUri(url)
        val os = System.getProperty("os.name").orEmpty().lowercase()
        if (os.contains("linux")) {
            val xdgOpen = findOnPath(listOf("xdg-open"))
            if (xdgOpen != null) {
                val pb = ProcessBuilder(xdgOpen, safeUri.toString())
                    .redirectOutput(ProcessBuilder.Redirect.DISCARD)
                    .redirectError(ProcessBuilder.Redirect.DISCARD)
                sanitizeBrowserEnvironment(pb.environment())
                pb.start()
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
        val pb = ProcessBuilder(cmd)
            .redirectOutput(ProcessBuilder.Redirect.DISCARD)
            .redirectError(ProcessBuilder.Redirect.DISCARD)
        sanitizeBrowserEnvironment(pb.environment())
        pb.start()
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

    internal fun isGamescopeSession(env: Map<String, String>): Boolean {
        if (env["XDG_CURRENT_DESKTOP"]?.contains("gamescope", ignoreCase = true) == true) return true
        if (env["XDG_SESSION_DESKTOP"]?.contains("gamescope", ignoreCase = true) == true) return true
        if (!env["GAMESCOPE_WAYLAND_DISPLAY"].isNullOrBlank()) return true
        if (env["SteamGamepadUI"] == "1") return true
        return false
    }

    internal fun sanitizeBrowserEnvironment(env: MutableMap<String, String>) {
        // Strip AppImage/bundle libs and Steam's gameoverlayrenderer preloader so
        // `flatpak` and spawned browsers run against their own system/runtime libraries.
        env.remove("LD_PRELOAD")
        env.remove("LD_LIBRARY_PATH")
        env.remove("DYLD_INSERT_LIBRARIES")
        env.remove("DYLD_LIBRARY_PATH")
        env.remove("DYLD_FRAMEWORK_PATH")
    }

    internal fun flatpakExportBinDirs(env: Map<String, String>): List<File> {
        val dirs = LinkedHashSet<File>()
        val xdgDataHome = env["XDG_DATA_HOME"]?.takeIf(String::isNotBlank)
        val home = env["HOME"]?.takeIf(String::isNotBlank) ?: System.getProperty("user.home").orEmpty()
        if (xdgDataHome != null) {
            dirs += File(xdgDataHome, "flatpak/exports/bin")
        }
        if (home.isNotBlank()) {
            dirs += File(home, ".local/share/flatpak/exports/bin")
        }
        env["XDG_DATA_DIRS"]
            ?.split(File.pathSeparatorChar)
            ?.filter(String::isNotBlank)
            ?.forEach { entry ->
                val normalized = entry.trimEnd(File.separatorChar)
                if (normalized.endsWith("${File.separator}flatpak${File.separator}exports${File.separator}share")) {
                    dirs += File(normalized.removeSuffix("share") + "bin")
                }
            }
        dirs += File("/var/lib/flatpak/exports/bin")
        return dirs.toList()
    }

    internal fun resolveAppWindowLaunchPlan(
        safeUri: URI,
        fullscreen: Boolean,
        env: Map<String, String>,
        screenSize: Pair<Int, Int>? = null,
        pathDirs: List<File>? = null,
        flatpakBinDirs: List<File>? = null,
        osName: String = System.getProperty("os.name").orEmpty(),
        windowsInstallRoots: List<File>? = null,
        macOsAppRoots: List<File>? = null,
        remoteDebuggingPort: Int? = null,
    ): AppWindowLaunchPlan? {
        val osLower = osName.lowercase()
        val isWindows = osLower.contains("win")
        val isMacOs = osLower.contains("mac")
        val resolvedPathDirs = pathDirs ?: pathDirectories(env)
        val gamescope = !isWindows && !isMacOs && isGamescopeSession(env)
        val effectiveSize = screenSize ?: (DEFAULT_GAMESCOPE_WIDTH to DEFAULT_GAMESCOPE_HEIGHT)

        val nativeChromium = when {
            isWindows ->
                findExecutableInDirs(WINDOWS_CHROMIUM_PATH_CANDIDATES, resolvedPathDirs)
                    ?: findBrowserExecutableInRoots(
                        WINDOWS_CHROMIUM_RELATIVE_PATHS,
                        windowsInstallRoots ?: windowsProgramRoots(env),
                    )
            isMacOs ->
                findBrowserExecutableInRoots(
                    MACOS_CHROMIUM_RELATIVE_PATHS,
                    macOsAppRoots ?: macOsApplicationRoots(env),
                ) ?: findExecutableInDirs(CHROMIUM_CANDIDATES, resolvedPathDirs)
            else ->
                findExecutableInDirs(CHROMIUM_CANDIDATES, resolvedPathDirs)
        }
        if (nativeChromium != null) {
            // On Windows and macOS, Edge/Chrome often keep a background instance running; passing
            // a dedicated --user-data-dir ensures the spawned browser stays as its own trackable
            // process instead of delegating to an existing process and exiting immediately.
            // Chromium 136+ also requires a non-default --user-data-dir for --remote-debugging-port.
            val profileDir = if (gamescope || isWindows || isMacOs || remoteDebuggingPort != null) {
                nativeProfileDir(env, "stream-browser-profile", isWindows = isWindows, isMacOs = isMacOs)
            } else {
                null
            }
            val effectiveCdpPort = if (profileDir != null) remoteDebuggingPort else null
            val macAppBundle = if (isMacOs) macOsAppBundlePath(nativeChromium) else null
            val cmd = buildList {
                if (macAppBundle != null) {
                    // Launch via macOS LaunchServices (`open -W -n -a`) so the browser is its
                    // own TCC responsible process (preventing macOS App Management from
                    // attributing Chrome's updater/bundle activity to RomMulus), while `-W`
                    // still tracks exit and `-n` opens an isolated instance.
                    add("/usr/bin/open")
                    add("-W")
                    add("-n")
                    add("-a")
                    add(macAppBundle)
                    add("--args")
                } else {
                    add(nativeChromium)
                }
                if (profileDir != null) add("--user-data-dir=${profileDir.absolutePath}")
                if (effectiveCdpPort != null) add("--remote-debugging-port=$effectiveCdpPort")
                if (isMacOs) {
                    add("--disable-component-update")
                    add("--disable-background-networking")
                }
                if (isWindows && File(nativeChromium).name.equals("msedge.exe", ignoreCase = true)) {
                    // Prevent Windows Edge from spawning a detached child and exiting the initial
                    // stub PID immediately, so DesktopStreamSessionManager can track window close.
                    add("--edge-skip-compat-layer-relaunch")
                }
                appendChromiumFlags(
                    safeUri = safeUri,
                    fullscreen = fullscreen,
                    gamescope = gamescope,
                    screenSize = effectiveSize,
                )
            }
            return AppWindowLaunchPlan(
                kind = BrowserLaunchKind.NATIVE_CHROMIUM,
                target = nativeChromium,
                command = cmd,
                profileDir = profileDir,
                isChromiumProfile = profileDir != null,
                remoteDebuggingPort = effectiveCdpPort,
            )
        }

        if (!isWindows && !isMacOs) {
            val flatpak = findExecutableInDirs(listOf("flatpak"), resolvedPathDirs)
            val resolvedFlatpakBinDirs = flatpakBinDirs ?: flatpakExportBinDirs(env)
            if (flatpak != null) {
                val flatpakChromium = findFlatpakApp(FLATPAK_CHROMIUM_CANDIDATES, resolvedFlatpakBinDirs)
                if (flatpakChromium != null) {
                    val profileDir = flatpakProfileDir(env, flatpakChromium)
                    val effectiveCdpPort = if (profileDir != null) remoteDebuggingPort else null
                    val cmd = buildList {
                        add(flatpak)
                        add("run")
                        add("--die-with-parent")
                        add("--device=all")
                        add("--filesystem=/run/udev:ro")
                        add(flatpakChromium)
                        if (profileDir != null) add("--user-data-dir=${profileDir.absolutePath}")
                        if (effectiveCdpPort != null) add("--remote-debugging-port=$effectiveCdpPort")
                        appendChromiumFlags(
                            safeUri = safeUri,
                            fullscreen = fullscreen,
                            gamescope = gamescope,
                            screenSize = effectiveSize,
                        )
                    }
                    return AppWindowLaunchPlan(
                        kind = BrowserLaunchKind.FLATPAK_CHROMIUM,
                        target = flatpakChromium,
                        command = cmd,
                        profileDir = profileDir,
                        isChromiumProfile = true,
                        remoteDebuggingPort = effectiveCdpPort,
                    )
                }

                val flatpakFirefox = findFlatpakApp(FLATPAK_FIREFOX_CANDIDATES, resolvedFlatpakBinDirs)
                if (flatpakFirefox != null) {
                    val profileDir = flatpakProfileDir(env, flatpakFirefox)
                    val cmd = buildList {
                        add(flatpak)
                        add("run")
                        add("--die-with-parent")
                        add("--device=all")
                        add("--filesystem=/run/udev:ro")
                        add(flatpakFirefox)
                        appendFirefoxFlags(safeUri = safeUri, fullscreen = fullscreen, profileDir = profileDir)
                    }
                    return AppWindowLaunchPlan(
                        kind = BrowserLaunchKind.FLATPAK_FIREFOX,
                        target = flatpakFirefox,
                        command = cmd,
                        profileDir = profileDir,
                        isChromiumProfile = false,
                    )
                }
            }
        }

        val nativeFirefox = when {
            isMacOs ->
                findBrowserExecutableInRoots(
                    MACOS_FIREFOX_RELATIVE_PATHS,
                    macOsAppRoots ?: macOsApplicationRoots(env),
                ) ?: findExecutableInDirs(FIREFOX_CANDIDATES, resolvedPathDirs)
            isWindows ->
                findExecutableInDirs(FIREFOX_CANDIDATES, resolvedPathDirs)
                    ?: findBrowserExecutableInRoots(
                        WINDOWS_FIREFOX_RELATIVE_PATHS,
                        windowsInstallRoots ?: windowsProgramRoots(env),
                    )
            else ->
                findExecutableInDirs(FIREFOX_CANDIDATES, resolvedPathDirs)
        }
        if (nativeFirefox != null) {
            val profileDir = nativeProfileDir(env, "stream-firefox-profile", isWindows = isWindows, isMacOs = isMacOs)
            val cmd = buildList {
                add(nativeFirefox)
                appendFirefoxFlags(safeUri = safeUri, fullscreen = fullscreen, profileDir = profileDir)
            }
            return AppWindowLaunchPlan(
                kind = BrowserLaunchKind.NATIVE_FIREFOX,
                target = nativeFirefox,
                command = cmd,
                profileDir = profileDir,
                isChromiumProfile = false,
            )
        }

        return null
    }

    private fun MutableList<String>.appendChromiumFlags(
        safeUri: URI,
        fullscreen: Boolean,
        gamescope: Boolean,
        screenSize: Pair<Int, Int>,
    ) {
        add("--app=$safeUri")
        add("--no-first-run")
        add("--no-default-browser-check")
        add("--disable-features=Translate")
        add("--autoplay-policy=no-user-gesture-required")
        if (fullscreen) add("--start-fullscreen")
        if (gamescope) {
            add("--start-maximized")
            add("--window-position=0,0")
            add("--window-size=${screenSize.first},${screenSize.second}")
        }
    }

    private fun MutableList<String>.appendFirefoxFlags(
        safeUri: URI,
        fullscreen: Boolean,
        profileDir: File?,
    ) {
        if (profileDir != null) {
            add("-no-remote")
            add("-profile")
            add(profileDir.absolutePath)
        }
        if (fullscreen) {
            add("--kiosk")
            add(safeUri.toString())
        } else {
            add("--new-window")
            add(safeUri.toString())
        }
    }

    internal fun prepareProfileDir(profileDir: File, isChromium: Boolean) {
        runCatching {
            profileDir.mkdirs()
            if (isChromium) {
                File(profileDir, "First Run").createNewFile()
            } else {
                val userJs = File(profileDir, "user.js")
                if (!userJs.exists()) {
                    userJs.writeText(
                        """
                        user_pref("media.autoplay.default", 0);
                        user_pref("browser.shell.checkDefaultBrowser", false);
                        """.trimIndent() + "\n",
                    )
                }
            }
            Unit
        }.onFailure { e ->
            log.log(Level.FINE, "Could not pre-initialize browser profile directory $profileDir", e)
        }
    }

    private fun flatpakProfileDir(env: Map<String, String>, appId: String): File? {
        val home = env["HOME"]?.takeIf(String::isNotBlank) ?: System.getProperty("user.home").orEmpty()
        if (home.isBlank()) return null
        return File(home, ".var/app/$appId/config/rommulus-stream")
    }

    private fun nativeProfileDir(
        env: Map<String, String>,
        name: String,
        isWindows: Boolean = false,
        isMacOs: Boolean = false,
    ): File? {
        if (isWindows) {
            val localAppData = env["LOCALAPPDATA"]?.takeIf(String::isNotBlank)
            if (localAppData != null) return File(localAppData, "RomMulus/cache/$name")
            val home = env["USERPROFILE"]?.takeIf(String::isNotBlank)
                ?: System.getProperty("user.home").orEmpty()
            if (home.isBlank()) return null
            return File(home, "AppData/Local/RomMulus/cache/$name")
        }
        if (isMacOs) {
            val home = env["HOME"]?.takeIf(String::isNotBlank) ?: System.getProperty("user.home").orEmpty()
            if (home.isBlank()) return null
            return File(home, "Library/Caches/RomMulus/$name")
        }
        val cacheHome = env["XDG_CACHE_HOME"]?.takeIf(String::isNotBlank)
        if (cacheHome != null) return File(cacheHome, "rommulus/$name")
        val home = env["HOME"]?.takeIf(String::isNotBlank) ?: System.getProperty("user.home").orEmpty()
        if (home.isBlank()) return null
        return File(home, ".cache/rommulus/$name")
    }

    internal fun macOsAppBundlePath(executablePath: String): String? {
        val normalized = executablePath.replace('\\', '/')
        val marker = ".app/Contents/MacOS/"
        val idx = normalized.indexOf(marker)
        if (idx <= 0) return null
        return executablePath.substring(0, idx + 4)
    }

    internal fun macOsApplicationRoots(env: Map<String, String>): List<File> {
        val roots = LinkedHashSet<File>()
        roots += File("/Applications")
        val home = env["HOME"]?.takeIf(String::isNotBlank) ?: System.getProperty("user.home").orEmpty()
        if (home.isNotBlank()) {
            roots += File(home, "Applications")
        }
        return roots.toList()
    }

    internal fun windowsProgramRoots(env: Map<String, String>): List<File> {
        val roots = LinkedHashSet<File>()
        listOf("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA").forEach { key ->
            val value = env.entries.firstOrNull { it.key.equals(key, ignoreCase = true) }?.value
            if (!value.isNullOrBlank()) roots += File(value)
        }
        return roots.toList()
    }

    private fun findBrowserExecutableInRoots(relativePaths: List<String>, roots: List<File>): String? {
        for (rel in relativePaths) {
            for (root in roots) {
                val candidate = File(root, rel)
                if (candidate.isFile && candidate.canExecute()) return candidate.absolutePath
            }
        }
        return null
    }

    private fun detectScreenSize(): Pair<Int, Int>? = runCatching {
        if (GraphicsEnvironment.isHeadless()) return@runCatching null
        val mode = GraphicsEnvironment.getLocalGraphicsEnvironment()
            .defaultScreenDevice
            .displayMode
        if (mode.width > 0 && mode.height > 0) mode.width to mode.height else null
    }.getOrNull()

    internal fun findFlatpakApp(candidates: List<String>, exportBinDirs: List<File>): String? {
        for (appId in candidates) {
            for (dir in exportBinDirs) {
                val exported = File(dir, appId)
                if (exported.isFile && exported.canExecute()) return appId
            }
        }
        return null
    }

    private fun findOnPath(candidates: List<String>, env: Map<String, String> = System.getenv()): String? =
        findExecutableInDirs(candidates, pathDirectories(env))

    private fun pathDirectories(env: Map<String, String>): List<File> =
        env["PATH"]
            ?.split(File.pathSeparatorChar)
            ?.filter(String::isNotBlank)
            ?.map(::File)
            .orEmpty()

    private fun findExecutableInDirs(candidates: List<String>, dirs: List<File>): String? {
        for (name in candidates) {
            for (dir in dirs) {
                val file = File(dir, name)
                if (file.isFile && file.canExecute()) return file.absolutePath
            }
        }
        return null
    }
}
