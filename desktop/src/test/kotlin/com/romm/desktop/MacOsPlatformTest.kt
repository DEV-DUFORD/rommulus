package com.romm.desktop

import com.romm.desktop.player.LINUX_X86_64_ABI
import com.romm.desktop.player.MACOS_ARM64_ABI
import com.romm.desktop.player.WINDOWS_X86_64_ABI
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey
import com.romm.desktop.controller.MacOsControllerSource
import com.romm.desktop.player.coreLibraryFileNames
import com.romm.desktop.player.deriveAllowedCores
import com.romm.desktop.player.resolveCoreLibraryPath
import com.romm.desktop.player.scanInstalledCoreIds
import com.romm.desktop.storage.paths.MacOsAppPaths
import com.romm.desktop.storage.secret.KeychainReadResult
import com.romm.desktop.storage.secret.KeychainStore
import com.romm.desktop.storage.secret.KeyringState
import com.romm.desktop.storage.secret.MacOsKeychainSecretBackend
import com.romm.desktop.streaming.DesktopBrowserLauncher
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.condition.EnabledOnOs
import org.junit.jupiter.api.condition.OS
import org.junit.jupiter.api.io.TempDir
import java.io.File
import java.net.URI
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.attribute.PosixFilePermission
import java.util.UUID

@DisplayName("macOS desktop platform support")
class MacOsPlatformTest {

    @Test
    fun `host ABI and path factories dispatch macOS cleanly`(@TempDir dir: Path) {
        assertThat(currentDesktopAbi("Mac OS X")).isEqualTo(MACOS_ARM64_ABI)
        assertThat(currentDesktopAbi("Windows 11")).isEqualTo(WINDOWS_X86_64_ABI)
        assertThat(currentDesktopAbi("Linux")).isEqualTo(LINUX_X86_64_ABI)

        val macPaths = defaultDesktopAppPaths(
            env = emptyMap(),
            homeDir = dir,
            osName = "Mac OS X",
        )
        assertThat(macPaths).isInstanceOf(MacOsAppPaths::class.java)
        assertThat(macPaths.configDir)
            .isEqualTo(dir.resolve("Library").resolve("Application Support").resolve("RomMulus").resolve("config"))
        assertThat(macPaths.dataDir)
            .isEqualTo(dir.resolve("Library").resolve("Application Support").resolve("RomMulus").resolve("data"))
        assertThat(macPaths.stateDir)
            .isEqualTo(dir.resolve("Library").resolve("Application Support").resolve("RomMulus").resolve("state"))
        assertThat(macPaths.cacheDir)
            .isEqualTo(dir.resolve("Library").resolve("Caches").resolve("RomMulus"))

        val macSecrets = defaultDesktopSecretBackend(macPaths, osName = "Mac OS X")
        assertThat(macSecrets.state()).isEqualTo(KeyringState.Available)
        assertThat(macSecrets.store("https://romm.example|root", "rmm_test_token")).isTrue()
        assertThat(macSecrets.retrieve("https://romm.example|root")).isEqualTo("rmm_test_token")
        macSecrets.delete("https://romm.example|root")
        assertThat(macSecrets.retrieve("https://romm.example|root")).isNull()
    }

    @Test
    fun `MacOsAppPaths honors cacheDirOverride and sets 0700 on private dirs`(@TempDir dir: Path) {
        val customCache = dir.resolve("custom-cache")
        val paths = MacOsAppPaths(homeDir = dir, cacheDirOverride = customCache)

        assertThat(paths.cacheDir).isEqualTo(customCache.toAbsolutePath().normalize())
        assertThat(Files.isDirectory(paths.dataDir)).isTrue()
        assertThat(Files.isDirectory(paths.stateDir)).isTrue()
        assertThat(Files.isDirectory(paths.cacheDir)).isTrue()

        if (dir.fileSystem.supportedFileAttributeViews().contains("posix")) {
            val expectedPrivate = setOf(
                PosixFilePermission.OWNER_READ,
                PosixFilePermission.OWNER_WRITE,
                PosixFilePermission.OWNER_EXECUTE,
            )
            assertThat(Files.getPosixFilePermissions(paths.dataDir)).isEqualTo(expectedPrivate)
            assertThat(Files.getPosixFilePermissions(paths.stateDir)).isEqualTo(expectedPrivate)
            assertThat(Files.getPosixFilePermissions(paths.cacheDir)).isEqualTo(expectedPrivate)
        }
    }

    @Test
    fun `macOS core scanning and resolution accept dylib libraries for approved cores and exclude heavy cores`(@TempDir dir: Path) {
        Files.write(dir.resolve("libgambatte_core.dylib"), byteArrayOf(1))
        Files.write(dir.resolve("libmupen64plus_next_core.dylib"), byteArrayOf(2))
        Files.write(dir.resolve("libdolphin_core.dylib"), byteArrayOf(3))
        Files.write(dir.resolve("liblrps2_core.dylib"), byteArrayOf(4))
        Files.write(dir.resolve("libtest_core.dylib"), byteArrayOf(5))
        Files.write(dir.resolve("not-a-core.txt"), byteArrayOf(6))

        val scanned = scanInstalledCoreIds(dir, isWindows = false, isMacOs = true)
        assertThat(scanned).containsExactly("dolphin", "gambatte", "lrps2", "mupen64plus_next", "test")

        val allowed = deriveAllowedCores(scanned, hostAbi = MACOS_ARM64_ABI)
        assertThat(allowed).contains("gambatte=")
        assertThat(allowed).contains("mupen64plus_next=")
        assertThat(allowed).contains("test_core=")
        assertThat(allowed).doesNotContain("dolphin=")
        assertThat(allowed).doesNotContain("lrps2=")

        assertThat(coreLibraryFileNames("gambatte", isWindows = false, isMacOs = true))
            .containsExactly("libgambatte.dylib", "libgambatte_core.dylib", "gambatte.dylib", "gambatte_core.dylib")
        assertThat(resolveCoreLibraryPath(dir, "gambatte", isWindows = false, isMacOs = true))
            .isEqualTo(dir.resolve("libgambatte_core.dylib"))
        assertThat(resolveCoreLibraryPath(dir, "mupen64plus_next", isWindows = false, isMacOs = true))
            .isEqualTo(dir.resolve("libmupen64plus_next_core.dylib"))
    }

    @Test
    fun `MacOsKeychainSecretBackend round-trips and maps locked or denied states`() {
        val backing = mutableMapOf<Pair<String, String>, ByteArray>()
        var mode: String = "available"
        val fakeStore = object : KeychainStore {
            override fun isAvailable(): Boolean = mode != "unavailable"
            override fun read(service: String, account: String): KeychainReadResult = when (mode) {
                "locked" -> KeychainReadResult.Locked
                "denied" -> KeychainReadResult.Denied("denied")
                "unavailable" -> KeychainReadResult.Unavailable
                else -> backing[service to account]?.let { KeychainReadResult.Found(it.copyOf()) }
                    ?: KeychainReadResult.NotFound
            }

            override fun write(service: String, account: String, data: ByteArray): Boolean {
                if (mode != "available") return false
                backing[service to account] = data.copyOf()
                return true
            }

            override fun delete(service: String, account: String): Boolean {
                backing.remove(service to account)
                return true
            }
        }
        val backend = MacOsKeychainSecretBackend(store = fakeStore)

        assertThat(backend.state()).isEqualTo(KeyringState.Available)
        assertThat(backend.store("https://romm.example", "mac-token-123")).isTrue()
        assertThat(backend.retrieve("https://romm.example")).isEqualTo("mac-token-123")

        backend.delete("https://romm.example")
        assertThat(backend.retrieve("https://romm.example")).isNull()

        assertThat(backend.store("a", "1")).isTrue()
        backend.deleteAll()
        assertThat(backend.retrieve("a")).isNull()

        mode = "locked"
        assertThat(backend.state()).isEqualTo(KeyringState.Locked)
        assertThat(backend.store("a", "2")).isFalse()

        mode = "denied"
        assertThat(backend.state()).isInstanceOf(KeyringState.Denied::class.java)

        mode = "unavailable"
        assertThat(backend.state()).isEqualTo(KeyringState.Unavailable)
    }

    @Test
    @EnabledOnOs(OS.MAC)
    fun `MacOsKeychainSecretBackend handles native Security framework without throwing`() {
        val uniqueService = "com.devduford.rommulus.test.${UUID.randomUUID()}"
        val backend = MacOsKeychainSecretBackend(serviceName = uniqueService, accountName = "test-account")
        try {
            val state = backend.state()
            assertThat(state).isIn(
                KeyringState.Available,
                KeyringState.Locked,
                KeyringState.Unavailable,
            )
            if (state == KeyringState.Available &&
                backend.store("https://romm.example", "native-keychain-token")
            ) {
                assertThat(backend.retrieve("https://romm.example")).isEqualTo("native-keychain-token")
                backend.delete("https://romm.example")
                assertThat(backend.retrieve("https://romm.example")).isNull()
            }
        } finally {
            backend.deleteAll()
        }
    }

    @Test
    fun `DesktopBrowserLauncher discovers macOS Chrome app bundle with isolated profile and CDP`(@TempDir dir: Path) {
        val appsRoot = dir.resolve("Applications").toFile()
        val chromeBin = File(appsRoot, "Google Chrome.app/Contents/MacOS/Google Chrome")
        chromeBin.parentFile.mkdirs()
        chromeBin.writeBytes(byteArrayOf(1))
        chromeBin.setExecutable(true)

        val homeDir = dir.resolve("home").toFile()
        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = URI("http://127.0.0.1:42000/stream"),
            fullscreen = true,
            env = mapOf("HOME" to homeDir.absolutePath),
            pathDirs = emptyList(),
            flatpakBinDirs = emptyList(),
            osName = "Mac OS X",
            macOsAppRoots = listOf(appsRoot),
            remoteDebuggingPort = 9229,
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.NATIVE_CHROMIUM)
        assertThat(plan.target).isEqualTo(chromeBin.absolutePath)
        assertThat(plan.profileDir).isEqualTo(File(homeDir, "Library/Caches/RomMulus/stream-browser-profile"))
        assertThat(plan.remoteDebuggingPort).isEqualTo(9229)
        assertThat(plan.command.take(6)).containsExactly(
            "/usr/bin/open",
            "-W",
            "-n",
            "-a",
            File(appsRoot, "Google Chrome.app").absolutePath,
            "--args",
        )
        assertThat(plan.command).contains(
            "--app=http://127.0.0.1:42000/stream",
            "--start-fullscreen",
            "--remote-debugging-port=9229",
            "--disable-component-update",
            "--disable-background-networking",
        )
        assertThat(plan.command).anyMatch { it.startsWith("--user-data-dir=") }
    }

    @Test
    fun `DesktopBrowserLauncher sanitizes macOS DYLD environment variables`() {
        val env = mutableMapOf(
            "DYLD_INSERT_LIBRARIES" to "/tmp/evil.dylib",
            "DYLD_LIBRARY_PATH" to "/tmp/lib",
            "DYLD_FRAMEWORK_PATH" to "/tmp/fw",
            "PATH" to "/usr/bin",
        )
        DesktopBrowserLauncher.sanitizeBrowserEnvironment(env)
        assertThat(env).containsOnlyKeys("PATH")
    }

    @Test
    fun `MacOsControllerSource decodes button bitmask, deadzones, and trigger axes`() {
        val mask = (1 shl 0) or (1 shl 9) or (1 shl 10) or (1 shl 11) or (1 shl 12)
        val state = MacOsControllerSource.decodeState(
            buttonsMask = mask,
            rawAxes = floatArrayOf(0.03f, -0.75f, 0.9f, 0.01f, 0.02f, 0.85f),
        )

        assertThat(state.buttons).containsExactlyInAnyOrder(
            NeutralKey.BUTTON_A,
            NeutralKey.BUTTON_START,
            NeutralKey.BUTTON_THUMBL,
            NeutralKey.BUTTON_THUMBR,
            NeutralKey.DPAD_UP,
        )
        assertThat(state.axes[NeutralAxis.X]).isEqualTo(0f)
        assertThat(state.axes[NeutralAxis.Y]).isEqualTo(-0.75f)
        assertThat(state.axes[NeutralAxis.RX]).isEqualTo(0.9f)
        assertThat(state.axes[NeutralAxis.RY]).isEqualTo(0f)
        assertThat(state.axes[NeutralAxis.LTRIGGER]).isEqualTo(0f)
        assertThat(state.axes[NeutralAxis.RTRIGGER]).isEqualTo(0.85f)
    }

    @Test
    fun `MacOsControllerSource resolves bundled bridge next to app jar`(@TempDir dir: Path) {
        val appDir = dir.resolve("Contents/app")
        Files.createDirectories(appDir)
        val dylib = appDir.resolve("librommulus_macos_gamepad.dylib")
        Files.write(dylib, byteArrayOf(1))

        val resolved = MacOsControllerSource.resolveLibraryPath(
            overridePath = null,
            env = { null },
            codeSourceDir = appDir,
            cwd = dir,
        )
        assertThat(resolved).isEqualTo(dylib)
    }
}
