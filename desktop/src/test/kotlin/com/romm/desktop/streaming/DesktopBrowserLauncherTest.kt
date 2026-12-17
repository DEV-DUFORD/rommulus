package com.romm.desktop.streaming

import org.assertj.core.api.Assertions.assertThat
import org.assertj.core.api.Assertions.assertThatThrownBy
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir
import java.io.File
import java.net.URI
import java.nio.file.Path

class DesktopBrowserLauncherTest {

    @TempDir
    lateinit var tempDir: Path

    private fun createExecutable(dir: File, name: String): File {
        dir.mkdirs()
        return File(dir, name).apply {
            writeText("#!/bin/sh\nexit 0\n")
            setExecutable(true)
        }
    }

    @Test
    fun `prefers Flatpak Chromium on Steam Deck gamescope when no native Chromium is on PATH`() {
        val binDir = tempDir.resolve("bin").toFile()
        val flatpakExports = tempDir.resolve("flatpak-exports-bin").toFile()
        val homeDir = tempDir.resolve("home").toFile().apply { mkdirs() }

        val flatpak = createExecutable(binDir, "flatpak")
        createExecutable(flatpakExports, "com.google.Chrome")
        createExecutable(flatpakExports, "org.mozilla.firefox")

        val env = mapOf(
            "HOME" to homeDir.absolutePath,
            "XDG_CURRENT_DESKTOP" to "gamescope",
            "SteamGamepadUI" to "1",
        )
        val uri = URI("http://127.0.0.1:41234/streaming-1/?token=abc")

        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = uri,
            fullscreen = true,
            env = env,
            screenSize = 1280 to 800,
            pathDirs = listOf(binDir),
            flatpakBinDirs = listOf(flatpakExports),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.FLATPAK_CHROMIUM)
        assertThat(plan.target).isEqualTo("com.google.Chrome")
        assertThat(plan.isChromiumProfile).isTrue()
        val expectedProfile = File(homeDir, ".var/app/com.google.Chrome/config/rommulus-stream")
        assertThat(plan.profileDir).isEqualTo(expectedProfile)
        assertThat(plan.command).containsExactly(
            flatpak.absolutePath,
            "run",
            "--die-with-parent",
            "--device=all",
            "--filesystem=/run/udev:ro",
            "com.google.Chrome",
            "--user-data-dir=${expectedProfile.absolutePath}",
            "--app=$uri",
            "--no-first-run",
            "--no-default-browser-check",
            "--disable-features=Translate",
            "--autoplay-policy=no-user-gesture-required",
            "--start-fullscreen",
            "--start-maximized",
            "--window-position=0,0",
            "--window-size=1280,800",
        )
    }

    @Test
    fun `prefers native Chromium on standard desktop without gamescope sizing flags`() {
        val binDir = tempDir.resolve("bin").toFile()
        val flatpakExports = tempDir.resolve("flatpak-exports-bin").toFile()
        val chrome = createExecutable(binDir, "google-chrome")
        createExecutable(binDir, "flatpak")
        createExecutable(flatpakExports, "com.google.Chrome")

        val uri = URI("http://127.0.0.1:50000/room")
        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = uri,
            fullscreen = true,
            env = mapOf("XDG_CURRENT_DESKTOP" to "ubuntu:GNOME"),
            pathDirs = listOf(binDir),
            flatpakBinDirs = listOf(flatpakExports),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.NATIVE_CHROMIUM)
        assertThat(plan.profileDir).isNull()
        assertThat(plan.command).containsExactly(
            chrome.absolutePath,
            "--app=$uri",
            "--no-first-run",
            "--no-default-browser-check",
            "--disable-features=Translate",
            "--autoplay-policy=no-user-gesture-required",
            "--start-fullscreen",
        )
    }

    @Test
    fun `uses Flatpak Chrome Dev over Flatpak Firefox when stable Chrome is not installed`() {
        val binDir = tempDir.resolve("bin").toFile()
        val flatpakExports = tempDir.resolve("flatpak-exports-bin").toFile()
        val homeDir = tempDir.resolve("home").toFile().apply { mkdirs() }

        createExecutable(binDir, "flatpak")
        createExecutable(flatpakExports, "com.google.ChromeDev")
        createExecutable(flatpakExports, "org.mozilla.firefox")

        val uri = URI("http://127.0.0.1:41234/streaming-1/?token=abc")
        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = uri,
            fullscreen = true,
            env = mapOf("HOME" to homeDir.absolutePath, "XDG_CURRENT_DESKTOP" to "gamescope"),
            screenSize = 1280 to 800,
            pathDirs = listOf(binDir),
            flatpakBinDirs = listOf(flatpakExports),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.FLATPAK_CHROMIUM)
        assertThat(plan.target).isEqualTo("com.google.ChromeDev")
        assertThat(plan.isChromiumProfile).isTrue()
        assertThat(plan.profileDir).isEqualTo(File(homeDir, ".var/app/com.google.ChromeDev/config/rommulus-stream"))
    }

    @Test
    fun `prefers stable Flatpak Chrome over Chrome Dev when both are installed`() {
        val binDir = tempDir.resolve("bin").toFile()
        val flatpakExports = tempDir.resolve("flatpak-exports-bin").toFile()
        val homeDir = tempDir.resolve("home").toFile().apply { mkdirs() }

        createExecutable(binDir, "flatpak")
        createExecutable(flatpakExports, "com.google.Chrome")
        createExecutable(flatpakExports, "com.google.ChromeDev")

        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = URI("http://127.0.0.1:41234/streaming-1/"),
            fullscreen = true,
            env = mapOf("HOME" to homeDir.absolutePath, "XDG_CURRENT_DESKTOP" to "gamescope"),
            pathDirs = listOf(binDir),
            flatpakBinDirs = listOf(flatpakExports),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.FLATPAK_CHROMIUM)
        assertThat(plan.target).isEqualTo("com.google.Chrome")
    }

    @Test
    fun `detects unstable native Chrome channel over native Firefox`() {
        val binDir = tempDir.resolve("bin").toFile()
        val chromeUnstable = createExecutable(binDir, "google-chrome-unstable")
        createExecutable(binDir, "firefox")

        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = URI("http://127.0.0.1:50000/room"),
            fullscreen = true,
            env = mapOf("XDG_CURRENT_DESKTOP" to "ubuntu:GNOME"),
            pathDirs = listOf(binDir),
            flatpakBinDirs = emptyList(),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.NATIVE_CHROMIUM)
        assertThat(plan.target).isEqualTo(chromeUnstable.absolutePath)
    }

    @Test
    fun `falls back to Flatpak Firefox kiosk mode when no Chromium browser is installed`() {
        val binDir = tempDir.resolve("bin").toFile()
        val flatpakExports = tempDir.resolve("flatpak-exports-bin").toFile()
        val homeDir = tempDir.resolve("home").toFile().apply { mkdirs() }

        val flatpak = createExecutable(binDir, "flatpak")
        createExecutable(flatpakExports, "org.mozilla.firefox")

        val uri = URI("http://127.0.0.1:41234/streaming-1/")
        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = uri,
            fullscreen = true,
            env = mapOf("HOME" to homeDir.absolutePath, "XDG_CURRENT_DESKTOP" to "gamescope"),
            pathDirs = listOf(binDir),
            flatpakBinDirs = listOf(flatpakExports),
            osName = "Linux",
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.FLATPAK_FIREFOX)
        assertThat(plan.isChromiumProfile).isFalse()
        val expectedProfile = File(homeDir, ".var/app/org.mozilla.firefox/config/rommulus-stream")
        assertThat(plan.command).containsExactly(
            flatpak.absolutePath,
            "run",
            "--die-with-parent",
            "--device=all",
            "--filesystem=/run/udev:ro",
            "org.mozilla.firefox",
            "-no-remote",
            "-profile",
            expectedProfile.absolutePath,
            "--kiosk",
            uri.toString(),
        )
    }

    @Test
    fun `returns null when no supported native or Flatpak browser is installed`() {
        val emptyBin = tempDir.resolve("empty-bin").toFile().apply { mkdirs() }
        val emptyFlatpak = tempDir.resolve("empty-flatpak").toFile().apply { mkdirs() }

        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = URI("http://127.0.0.1:41234/"),
            fullscreen = true,
            env = emptyMap(),
            pathDirs = listOf(emptyBin),
            flatpakBinDirs = listOf(emptyFlatpak),
            windowsInstallRoots = emptyList(),
            macOsAppRoots = emptyList(),
        )

        assertThat(plan).isNull()
    }

    @Test
    fun `sanitizeBrowserEnvironment removes LD_PRELOAD and LD_LIBRARY_PATH while preserving display vars`() {
        val env = mutableMapOf(
            "DISPLAY" to ":1",
            "XDG_CURRENT_DESKTOP" to "gamescope",
            "LD_PRELOAD" to "/home/deck/.local/share/Steam/steamrt64/gameoverlayrenderer.so",
            "LD_LIBRARY_PATH" to "/tmp/.mount_RomMul/lib/rommulus",
        )

        DesktopBrowserLauncher.sanitizeBrowserEnvironment(env)

        assertThat(env).containsOnlyKeys("DISPLAY", "XDG_CURRENT_DESKTOP")
    }

    @Test
    fun `prepareProfileDir creates First Run marker for Chromium and autoplay prefs for Firefox`() {
        val chromiumProfile = tempDir.resolve("chromium-profile").toFile()
        DesktopBrowserLauncher.prepareProfileDir(chromiumProfile, isChromium = true)
        assertThat(File(chromiumProfile, "First Run")).exists()

        val firefoxProfile = tempDir.resolve("firefox-profile").toFile()
        DesktopBrowserLauncher.prepareProfileDir(firefoxProfile, isChromium = false)
        assertThat(File(firefoxProfile, "user.js").readText())
            .contains("media.autoplay.default")
            .contains("browser.shell.checkDefaultBrowser")
    }

    @Test
    fun `validateHttpUri rejects non-HTTP schemes`() {
        assertThatThrownBy { DesktopBrowserLauncher.validateHttpUri("file:///etc/passwd") }
            .isInstanceOf(IllegalArgumentException::class.java)
    }

    @Test
    fun `hasActiveAppWindow tracks live browser processes and clears after exit`() {
        val isWin = System.getProperty("os.name").orEmpty().lowercase().contains("win")
        val cmd = if (isWin) listOf("cmd", "/c", "ping", "-n", "6", "127.0.0.1") else listOf("/bin/sh", "-c", "sleep 5")
        val proc = ProcessBuilder(cmd).start()
        try {
            DesktopBrowserLauncher.trackAppWindow(proc)
            assertThat(DesktopBrowserLauncher.hasActiveAppWindow()).isTrue()
        } finally {
            proc.destroyForcibly()
            proc.waitFor()
        }
        assertThat(DesktopBrowserLauncher.hasActiveAppWindow()).isFalse()
    }

    @Test
    fun `remoteDebuggingPort attaches isolated profile and CDP flag to native Chromium`() {
        val binDir = tempDir.resolve("bin").toFile()
        val homeDir = tempDir.resolve("home").toFile().apply { mkdirs() }
        createExecutable(binDir, "google-chrome")

        val uri = URI("http://127.0.0.1:50000/room")
        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = uri,
            fullscreen = true,
            env = mapOf("HOME" to homeDir.absolutePath, "XDG_CURRENT_DESKTOP" to "ubuntu:GNOME"),
            pathDirs = listOf(binDir),
            flatpakBinDirs = emptyList(),
            osName = "Linux",
            remoteDebuggingPort = 43210,
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.remoteDebuggingPort).isEqualTo(43210)
        assertThat(plan.profileDir).isEqualTo(File(homeDir, ".cache/rommulus/stream-browser-profile"))
        assertThat(plan.command).contains("--remote-debugging-port=43210")
        assertThat(plan.command).anyMatch { it.startsWith("--user-data-dir=") }
    }

    @Test
    fun `CDP JSON helpers parse debugger URL, page target id, windowId, and windowState`() {
        val versionJson = """{"Browser":"Chrome/158.0","webSocketDebuggerUrl":"ws://127.0.0.1:9222/devtools/browser/abc"}"""
        assertThat(DesktopBrowserWindowController.parseWebSocketDebuggerUrl(versionJson))
            .isEqualTo("ws://127.0.0.1:9222/devtools/browser/abc")

        val listJson = """[{"id":"w1","type":"worker"},{"id":"PAGE42","type":"page","title":"Stream"}]"""
        assertThat(DesktopBrowserWindowController.parseFirstPageTargetId(listJson))
            .isEqualTo("PAGE42")

        val winJson = """{"id":1,"result":{"windowId":777,"bounds":{"windowState":"fullscreen"}}}"""
        assertThat(DesktopBrowserWindowController.parseWindowId(winJson)).isEqualTo(777L)
        assertThat(DesktopBrowserWindowController.parseWindowState(winJson)).isEqualTo("fullscreen")
    }
}
