package com.romm.desktop

import com.romm.androidtv.emulation.model.SavePathPolicy
import com.romm.desktop.player.LINUX_X86_64_ABI
import com.romm.desktop.player.WINDOWS_X86_64_ABI
import com.romm.desktop.player.coreLibraryFileNames
import com.romm.desktop.player.deriveAllowedCores
import com.romm.desktop.player.findExecutableOnPath
import com.romm.desktop.player.resolveCoreLibraryPath
import com.romm.desktop.player.scanInstalledCoreIds
import com.romm.desktop.storage.paths.WindowsAppPaths
import com.romm.desktop.storage.paths.XdgAppPaths
import com.romm.desktop.storage.secret.DpapiProtector
import com.romm.desktop.storage.secret.KeyringState
import com.romm.desktop.storage.secret.WindowsDpapiSecretBackend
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

@DisplayName("Windows desktop platform support")
class WindowsPlatformTest {

    @Test
    fun `host ABI and path factories dispatch per OS`(@TempDir dir: Path) {
        assertThat(currentDesktopAbi("Windows 11")).isEqualTo(WINDOWS_X86_64_ABI)
        assertThat(currentDesktopAbi("Linux")).isEqualTo(LINUX_X86_64_ABI)

        val winPaths = defaultDesktopAppPaths(
            env = mapOf("APPDATA" to dir.resolve("roaming").toString(), "LOCALAPPDATA" to dir.resolve("local").toString()),
            homeDir = dir,
            osName = "Windows 11",
        )
        assertThat(winPaths).isInstanceOf(WindowsAppPaths::class.java)
        assertThat(winPaths.configDir).isEqualTo(dir.resolve("roaming").resolve("RomMulus").resolve("config"))
        assertThat(winPaths.dataDir).isEqualTo(dir.resolve("local").resolve("RomMulus").resolve("data"))
        assertThat(winPaths.stateDir).isEqualTo(dir.resolve("local").resolve("RomMulus").resolve("state"))
        assertThat(winPaths.cacheDir).isEqualTo(dir.resolve("local").resolve("RomMulus").resolve("cache"))

        val linuxPaths = defaultDesktopAppPaths(
            env = emptyMap(),
            homeDir = dir,
            osName = "Linux",
        )
        assertThat(linuxPaths).isInstanceOf(XdgAppPaths::class.java)
    }

    @Test
    fun `WindowsAppPaths honors cacheDirOverride and falls back to user home`(@TempDir dir: Path) {
        val customCache = dir.resolve("custom-cache")
        val paths = WindowsAppPaths(
            env = emptyMap(),
            homeDir = dir,
            cacheDirOverride = customCache,
        )
        assertThat(paths.configDir).isEqualTo(dir.resolve("AppData").resolve("Roaming").resolve("RomMulus").resolve("config"))
        assertThat(paths.dataDir).isEqualTo(dir.resolve("AppData").resolve("Local").resolve("RomMulus").resolve("data"))
        assertThat(paths.cacheDir).isEqualTo(customCache.toAbsolutePath().normalize())
        assertThat(Files.isDirectory(paths.dataDir)).isTrue()
        assertThat(Files.isDirectory(paths.cacheDir)).isTrue()
    }

    @Test
    @EnabledOnOs(OS.WINDOWS)
    fun `WindowsAppPaths enforces owner-only ACL even when launcher pre-created data cores`(@TempDir dir: Path) {
        val localAppData = dir.resolve("local")
        Files.createDirectories(localAppData.resolve("RomMulus").resolve("data").resolve("cores"))

        val paths = WindowsAppPaths(
            env = mapOf("LOCALAPPDATA" to localAppData.toString()),
            homeDir = dir,
        )
        val dataDir = paths.dataDir
        val view = Files.getFileAttributeView(
            dataDir,
            java.nio.file.attribute.AclFileAttributeView::class.java,
        )
        assertThat(view).isNotNull
        assertThat(view!!.acl).hasSize(1)
        assertThat(view.acl.single().principal()).isEqualTo(view.owner)
    }

    @Test
    fun `Windows core scanning and resolution accept both bare and lib-prefixed DLLs`(@TempDir dir: Path) {
        Files.write(dir.resolve("gambatte_core.dll"), byteArrayOf(1))
        Files.write(dir.resolve("libmgba_core.dll"), byteArrayOf(2))
        Files.write(dir.resolve("test_core.dll"), byteArrayOf(3))
        Files.write(dir.resolve("not-a-core.txt"), byteArrayOf(4))

        val scanned = scanInstalledCoreIds(dir, isWindows = true)
        assertThat(scanned).containsExactly("gambatte", "mgba", "test")

        val allowed = deriveAllowedCores(scanned, hostAbi = WINDOWS_X86_64_ABI)
        assertThat(allowed).contains("gambatte=")
        assertThat(allowed).contains("mgba=")
        assertThat(allowed).contains("test_core=")

        assertThat(coreLibraryFileNames("gambatte", isWindows = true))
            .containsExactly("gambatte.dll", "gambatte_core.dll", "libgambatte.dll", "libgambatte_core.dll")
        assertThat(resolveCoreLibraryPath(dir, "gambatte", isWindows = true))
            .isEqualTo(dir.resolve("gambatte_core.dll"))
        assertThat(resolveCoreLibraryPath(dir, "mgba", isWindows = true))
            .isEqualTo(dir.resolve("libmgba_core.dll"))
    }

    @Test
    fun `findExecutableOnPath appends exe on Windows`(@TempDir dir: Path) {
        val exe = dir.resolve("rommulus_player.exe")
        Files.write(exe, byteArrayOf(1))
        exe.toFile().setExecutable(true)
        assertThat(findExecutableOnPath("rommulus_player", dir.toString(), isWindows = true))
            .isEqualTo(exe.toAbsolutePath().normalize())
    }

    @Test
    fun `WindowsDpapiSecretBackend encrypts and round-trips through protector`(@TempDir dir: Path) {
        val xorProtector = object : DpapiProtector {
            override fun isAvailable(): Boolean = true
            override fun protect(plaintext: ByteArray): ByteArray = plaintext.map { (it.toInt() xor 0x5A).toByte() }.toByteArray()
            override fun unprotect(ciphertext: ByteArray): ByteArray = ciphertext.map { (it.toInt() xor 0x5A).toByte() }.toByteArray()
        }
        val file = dir.resolve("credentials").resolve("client-tokens.dpapi")
        val backend = WindowsDpapiSecretBackend(file, protector = xorProtector)

        assertThat(backend.state()).isEqualTo(KeyringState.Available)
        assertThat(backend.store("https://romm.example", "secret-token-123")).isTrue()
        // Ciphertext on disk must not contain the plaintext token.
        assertThat(String(Files.readAllBytes(file), Charsets.UTF_8)).doesNotContain("secret-token-123")
        assertThat(backend.retrieve("https://romm.example")).isEqualTo("secret-token-123")

        backend.delete("https://romm.example")
        assertThat(backend.retrieve("https://romm.example")).isNull()

        assertThat(backend.store("a", "1")).isTrue()
        backend.deleteAll()
        assertThat(Files.exists(file)).isFalse()
    }

    @Test
    @EnabledOnOs(OS.WINDOWS)
    fun `WindowsDpapiSecretBackend works end-to-end with native Crypt32 DPAPI`(@TempDir dir: Path) {
        val file = dir.resolve("credentials").resolve("native-tokens.dpapi")
        val backend = WindowsDpapiSecretBackend(file)

        assertThat(backend.state()).isEqualTo(KeyringState.Available)
        assertThat(backend.store("https://romm.example", "native-dpapi-token-xyz")).isTrue()
        assertThat(String(Files.readAllBytes(file), Charsets.ISO_8859_1))
            .doesNotContain("native-dpapi-token-xyz")
        assertThat(backend.retrieve("https://romm.example")).isEqualTo("native-dpapi-token-xyz")
        backend.deleteAll()
        assertThat(backend.retrieve("https://romm.example")).isNull()
    }

    @Test
    fun `DesktopBrowserLauncher discovers Windows Edge in ProgramFiles with isolated profile`(@TempDir dir: Path) {
        val programFiles = dir.resolve("ProgramFiles").toFile()
        val edgeExe = File(programFiles, "Microsoft/Edge/Application/msedge.exe")
        edgeExe.parentFile.mkdirs()
        edgeExe.writeBytes(byteArrayOf(1))
        edgeExe.setExecutable(true)
        val localAppData = dir.resolve("LocalAppData").toFile()

        val plan = DesktopBrowserLauncher.resolveAppWindowLaunchPlan(
            safeUri = URI("http://127.0.0.1:42000/stream"),
            fullscreen = true,
            env = mapOf("LOCALAPPDATA" to localAppData.absolutePath),
            pathDirs = emptyList(),
            flatpakBinDirs = emptyList(),
            osName = "Windows 11",
            windowsInstallRoots = listOf(programFiles),
        )

        assertThat(plan).isNotNull
        assertThat(plan!!.kind).isEqualTo(DesktopBrowserLauncher.BrowserLaunchKind.NATIVE_CHROMIUM)
        assertThat(plan.target).isEqualTo(edgeExe.absolutePath)
        assertThat(plan.profileDir).isEqualTo(File(localAppData, "RomMulus/cache/stream-browser-profile"))
        assertThat(plan.command).contains("--app=http://127.0.0.1:42000/stream", "--start-fullscreen", "--edge-skip-compat-layer-relaunch")
        assertThat(plan.command).anyMatch { it.startsWith("--user-data-dir=") }
    }

    @Test
    @EnabledOnOs(OS.WINDOWS)
    fun `SavePathPolicy sanitizes Windows-illegal characters in server segments`(@TempDir dir: Path) {
        val sanitized = SavePathPolicy.sanitizeSegment("https://romm.example:8443")
        assertThat(sanitized).doesNotContain(":").doesNotContain("/")
        val path = SavePathPolicy.autosaveSramPath(dir.toFile(), "https://romm.example:8443", "alice", 42L, "abc123")
        // Must resolve as a valid Windows NIO Path without throwing InvalidPathException.
        assertThat(Path.of(path).fileName.toString()).isEqualTo("srm.srm")
    }
}
