package com.romm.desktop

import com.romm.androidtv.storage.AppPaths
import com.romm.desktop.player.LINUX_X86_64_ABI
import com.romm.desktop.player.MACOS_ARM64_ABI
import com.romm.desktop.player.WINDOWS_X86_64_ABI
import com.romm.desktop.storage.paths.MacOsAppPaths
import com.romm.desktop.storage.paths.WindowsAppPaths
import com.romm.desktop.storage.paths.XdgAppPaths
import com.romm.desktop.storage.secret.FileSecretBackend
import com.romm.desktop.storage.secret.MacOsKeychainSecretBackend
import com.romm.desktop.storage.secret.SecretBackend
import com.romm.desktop.storage.secret.UnavailableSecretServiceFallback
import com.romm.desktop.storage.secret.WindowsDpapiSecretBackend
import com.romm.desktop.storage.secret.dbus.SecretServiceDbusBackend
import jnr.ffi.LibraryLoader
import jnr.ffi.Memory
import jnr.ffi.Pointer
import jnr.ffi.Runtime
import java.nio.charset.StandardCharsets
import java.nio.file.Path
import java.util.Locale

internal const val WINDOWS_APP_USER_MODEL_ID = "com.devduford.rommulus"

internal interface Shell32AppId {
    fun SetCurrentProcessExplicitAppUserModelID(appId: Pointer): Int
}

/**
 * Assigns an explicit Windows AppUserModelID before any AWT/Compose window is created so the
 * Windows taskbar treats RomMulus as its own application (with its own icon and pinning) rather
 * than grouping it under generic `javaw.exe`. Best-effort no-op on non-Windows hosts.
 */
internal fun setWindowsAppUserModelId(
    appId: String = WINDOWS_APP_USER_MODEL_ID,
    osName: String = System.getProperty("os.name").orEmpty(),
) {
    if (!isWindowsHost(osName)) return
    runCatching {
        val shell32 = LibraryLoader.create(Shell32AppId::class.java).load("Shell32")
        val runtime = Runtime.getRuntime(shell32)
        val utf16 = (appId + "\u0000").toByteArray(StandardCharsets.UTF_16LE)
        val ptr = Memory.allocateDirect(runtime, utf16.size)
        ptr.put(0, utf16, 0, utf16.size)
        shell32.SetCurrentProcessExplicitAppUserModelID(ptr)
    }
}

/**
 * Configures macOS AWT/AppKit system properties before the first window is created so the
 * menu bar title displays "RomMulus" instead of the Kotlin main class name and window chrome
 * matches the dark theme. Best-effort no-op on non-macOS hosts.
 */
internal fun configureMacOsDesktopEnvironment(
    osName: String = System.getProperty("os.name").orEmpty(),
) {
    if (!isMacOsHost(osName)) return
    if (System.getProperty("apple.awt.application.name").isNullOrBlank()) {
        System.setProperty("apple.awt.application.name", "RomMulus")
    }
    if (System.getProperty("apple.awt.application.appearance").isNullOrBlank()) {
        System.setProperty("apple.awt.application.appearance", "NSAppearanceNameDarkAqua")
    }
}

internal fun isWindowsHost(osName: String = System.getProperty("os.name").orEmpty()): Boolean =
    osName.lowercase(Locale.ROOT).contains("win")

internal fun isLinuxHost(osName: String = System.getProperty("os.name").orEmpty()): Boolean =
    osName.lowercase(Locale.ROOT).contains("linux")

internal fun isMacOsHost(osName: String = System.getProperty("os.name").orEmpty()): Boolean =
    osName.lowercase(Locale.ROOT).contains("mac")

/**
 * First-class desktop host ABI matching [com.romm.androidtv.emulation.model.CoreLicenseFinding.supportedAbis].
 */
fun currentDesktopAbi(osName: String = System.getProperty("os.name").orEmpty()): String =
    when {
        isWindowsHost(osName) -> WINDOWS_X86_64_ABI
        isMacOsHost(osName) -> MACOS_ARM64_ABI
        else -> LINUX_X86_64_ABI
    }

/**
 * Selects the OS-appropriate [AppPaths] implementation:
 * - Windows: [WindowsAppPaths] (`%APPDATA%\RomMulus` / `%LOCALAPPDATA%\RomMulus`)
 * - macOS: [MacOsAppPaths] (`~/Library/Application Support/RomMulus` / `~/Library/Caches/RomMulus`)
 * - Linux: [XdgAppPaths] (`$XDG_*_HOME/rommulus`)
 */
fun defaultDesktopAppPaths(
    cacheDirOverride: Path? = null,
    env: Map<String, String?> = System.getenv(),
    homeDir: Path = Path.of(System.getProperty("user.home")),
    osName: String = System.getProperty("os.name").orEmpty(),
): AppPaths =
    when {
        isWindowsHost(osName) -> WindowsAppPaths(
            env = env,
            homeDir = homeDir,
            cacheDirOverride = cacheDirOverride,
        )
        isMacOsHost(osName) -> MacOsAppPaths(
            homeDir = homeDir,
            cacheDirOverride = cacheDirOverride,
        )
        else -> XdgAppPaths(
            xdgEnv = env,
            homeDir = homeDir,
            cacheDirOverride = cacheDirOverride,
        )
    }

/**
 * Selects the OS-appropriate [SecretBackend]:
 * - Windows: DPAPI-encrypted per-user token store ([WindowsDpapiSecretBackend]) with
 *   [FileSecretBackend] fallback only if DPAPI is unavailable.
 * - macOS: Owner-only (`0700`/`0600`) [FileSecretBackend] under
 *   `~/Library/Application Support/RomMulus/state/credentials`. Ad-hoc signed macOS builds
 *   receive a new CDHash on every build, so Login Keychain ACLs lock out upgraded builds
 *   (`errSecInteractionNotAllowed`); [MacOsKeychainSecretBackend] is retained for future
 *   Apple Developer ID signed builds with a stable Team ID.
 * - Linux: freedesktop Secret Service over D-Bus with [FileSecretBackend] fallback
 *   when no Secret Service daemon is running (e.g. Steam Deck Gaming Mode).
 */
fun defaultDesktopSecretBackend(
    paths: AppPaths,
    osName: String = System.getProperty("os.name").orEmpty(),
): SecretBackend {
    val credentialsDir = paths.stateDir.resolve("credentials")
    val fallback = FileSecretBackend(credentialsDir.resolve("client-tokens.properties"))
    return when {
        isWindowsHost(osName) -> UnavailableSecretServiceFallback(
            primary = WindowsDpapiSecretBackend(credentialsDir.resolve("client-tokens.dpapi")),
            fallback = fallback,
        )
        isMacOsHost(osName) -> fallback
        else -> UnavailableSecretServiceFallback(
            primary = SecretServiceDbusBackend(),
            fallback = fallback,
        )
    }
}
