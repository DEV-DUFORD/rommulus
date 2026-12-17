package com.romm.desktop.storage.paths

import com.romm.androidtv.storage.AppPaths
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.attribute.PosixFilePermission

/**
 * macOS standard-folders [AppPaths] implementation.
 *
 * Directory layout:
 * - config: `~/Library/Application Support/RomMulus/config` (0755)
 * - data:   `~/Library/Application Support/RomMulus/data` (0700)
 * - state:  `~/Library/Application Support/RomMulus/state` (0700)
 * - cache:  `~/Library/Caches/RomMulus` (0700, or [cacheDirOverride] when configured)
 */
class MacOsAppPaths(
    private val homeDir: Path = Path.of(System.getProperty("user.home")),
    private val cacheDirOverride: Path? = null,
) : AppPaths {

    private val appSupportRoot: Path by lazy {
        homeDir.resolve("Library").resolve("Application Support").resolve(APP_DIR_NAME)
    }

    private val configBase: Path by lazy { appSupportRoot.resolve("config") }
    private val dataBase: Path by lazy { appSupportRoot.resolve("data") }
    private val stateBase: Path by lazy { appSupportRoot.resolve("state") }
    private val cacheBase: Path by lazy {
        cacheDirOverride?.toAbsolutePath()?.normalize()
            ?: homeDir.resolve("Library").resolve("Caches").resolve(APP_DIR_NAME)
    }

    override val configDir: Path get() = ensureDirectory(configBase, CONFIG_PERMISSIONS)
    override val dataDir: Path get() = ensureDirectory(dataBase, DATA_PERMISSIONS)
    override val stateDir: Path get() = ensureDirectory(stateBase, DATA_PERMISSIONS)
    override val cacheDir: Path get() = ensureDirectory(cacheBase, DATA_PERMISSIONS)

    private fun ensureDirectory(base: Path, perms: Set<PosixFilePermission>): Path {
        if (!Files.exists(base)) {
            Files.createDirectories(base)
            try {
                Files.setPosixFilePermissions(base, perms)
            } catch (_: UnsupportedOperationException) {
                // Non-POSIX filesystem fallback.
            }
        }
        return base
    }

    internal companion object {
        const val APP_DIR_NAME = "RomMulus"

        private val CONFIG_PERMISSIONS: Set<PosixFilePermission> = setOf(
            PosixFilePermission.OWNER_READ,
            PosixFilePermission.OWNER_WRITE,
            PosixFilePermission.OWNER_EXECUTE,
            PosixFilePermission.GROUP_READ,
            PosixFilePermission.GROUP_EXECUTE,
            PosixFilePermission.OTHERS_READ,
            PosixFilePermission.OTHERS_EXECUTE,
        )

        private val DATA_PERMISSIONS: Set<PosixFilePermission> = setOf(
            PosixFilePermission.OWNER_READ,
            PosixFilePermission.OWNER_WRITE,
            PosixFilePermission.OWNER_EXECUTE,
        )
    }
}
