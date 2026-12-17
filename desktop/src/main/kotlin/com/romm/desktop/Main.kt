package com.romm.desktop

import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.graphics.toAwtImage
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.WindowPlacement
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import com.romm.desktop.log.DesktopLogger
import com.romm.desktop.storage.FileLockAppInstanceLock
import com.romm.desktop.storage.settings.JsonSettingsStore
import com.romm.androidtv.storage.ports.SettingsKeys
import com.romm.androidtv.storage.settingsFile
import com.romm.desktop.streaming.DesktopBrowserLauncher
import com.romm.desktop.ui.image.loadBundledImage
import java.awt.Image
import java.util.logging.Level
import java.nio.file.Files
import java.nio.file.Path

/**
 * Desktop entry point: builds the OS-appropriate [com.romm.androidtv.storage.AppPaths]
 * (XDG on Linux/macOS, Known Folders on Windows), the platform secret backend (freedesktop
 * Secret Service on Linux, DPAPI on Windows), and the [DesktopAppCoordinator], then hosts
 * the Compose shell in a Window.
 *
 * Single-instance enforcement (plans/LINUX_X64.md §10.4): if the advisory file lock cannot
 * be acquired, another instance is already running — print an explanatory message and exit.
 */
fun main() {
    setWindowsAppUserModelId()
    configureMacOsDesktopEnvironment()
    val desktopEnvironment = System.getenv()
    val displayPolicy = desktopDisplayPolicy(desktopEnvironment)

    application {
        val defaultPaths = defaultDesktopAppPaths()
        val configuredCacheDir = runCatching {
            JsonSettingsStore(defaultPaths.settingsFile())
                .snapshot()
                .get(SettingsKeys.ROM_CACHE_DIRECTORY)
                ?.takeIf(String::isNotBlank)
                ?.let(Path::of)
                ?.toAbsolutePath()
                ?.normalize()
                ?.also {
                    Files.createDirectories(it)
                    require(Files.isDirectory(it) && Files.isWritable(it))
                }
        }.getOrElse {
            DesktopLogger.get().log(
                Level.WARNING,
                "Configured ROM cache directory is unavailable; using the default cache.",
                it,
            )
            null
        }
        val paths = defaultDesktopAppPaths(cacheDirOverride = configuredCacheDir)
        val lock = FileLockAppInstanceLock(null, paths.stateDir)
        if (!lock.acquire()) {
            println("RomMulus is already running. Only one instance may run at a time; exiting.")
            return@application
        }

        val coordinator = DesktopAppCoordinator(
            paths = paths,
            secretBackend = defaultDesktopSecretBackend(paths),
            appVersion = APP_VERSION,
            buildDefaultOrigin = BUILD_DEFAULT_ORIGIN,
            desktopEnvironment = desktopEnvironment,
        )
        DisposableEffect(Unit) {
            onDispose {
                coordinator.close()
                lock.release()
            }
        }
        // Phase 8 Wave 2: crash-recovery scan over incomplete player launch journals
        // (plans/LINUX_X64.md §12.5). Runs before the first composition; diagnostics are logged now
        // and will be surfaced in the launch screen UI (Phase 8 Wave 3+).
        coordinator.scanPlayerJournals().forEach { diagnostic ->
            // The format-specifier path: without "%s" this binds to log(Level, String, Object) and
            // `diagnostic.summary` is silently dropped (the tag becomes the whole message).
            DesktopLogger.get().log(Level.WARNING, "PlayerJournal: %s", diagnostic.summary)
        }

        // Select the root AppMode synchronously before the first composition so onboarding never
        // flashes Home (mirrors MainActivity).
        coordinator.appMode = coordinator.computeStartupAppMode()

        // Window icon: the bundled RomMulus mark (desktop port of Android's ic_launcher.xml),
        // rasterized at multiple standard sizes so Windows taskbar (ICON_BIG) and titlebar
        // (ICON_SMALL) both pick sharp native resolutions instead of falling back to javaw.exe.
        val windowIconImages: List<Image> = remember {
            listOf(16, 24, 32, 48, 64, 128, 256).mapNotNull { px ->
                loadBundledImage("/icons/rommulus_icon.svg", size = px)?.toAwtImage()
            }
        }
        val windowIcon: Painter? = remember {
            loadBundledImage("/icons/rommulus_icon.svg", size = 256)?.let(::BitmapPainter)
        }
        val windowState = rememberWindowState(
            placement = if (displayPolicy.fullscreen) {
                WindowPlacement.Fullscreen
            } else {
                WindowPlacement.Floating
            },
            width = 1280.dp,
            height = 720.dp,
        )

        Window(
            onCloseRequest = ::exitApplication,
            title = "RomMulus",
            state = windowState,
            icon = windowIcon,
            undecorated = displayPolicy.undecorated,
        ) {
            LaunchedEffect(window, windowIconImages) {
                if (windowIconImages.isNotEmpty()) {
                    window.iconImages = windowIconImages
                    if (isMacOsHost()) {
                        runCatching {
                            if (java.awt.Taskbar.isTaskbarSupported()) {
                                val taskbar = java.awt.Taskbar.getTaskbar()
                                if (taskbar.isSupported(java.awt.Taskbar.Feature.ICON_IMAGE)) {
                                    taskbar.iconImage = windowIconImages.last()
                                }
                            }
                        }
                    }
                }
            }
            RommulusDesktopApp(
                coordinator = coordinator,
                onCloseRequest = ::exitApplication,
                onRequestForeground = {
                    if (window.extendedState and java.awt.Frame.ICONIFIED != 0) {
                        window.extendedState = java.awt.Frame.NORMAL
                    }
                    window.toFront()
                    window.requestFocus()
                    window.requestFocusInWindow()
                },
                // In gamescope (Steam Deck Game Mode), closing a child X11 window (such as the
                // streaming browser) switches display back to RomMulus without always delivering
                // an X11 FocusIn event to AWT until the user taps the screen. While no child
                // browser window is alive, treat the fullscreen gamescope window as focused.
                isWindowFocused = {
                    window.isFocused || (displayPolicy.fullscreen && !DesktopBrowserLauncher.hasActiveAppWindow())
                },
            )
        }
    }
}

private const val APP_VERSION = "0.5.0"
private const val BUILD_DEFAULT_ORIGIN = "https://demo.romm.app"
