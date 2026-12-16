package com.romm.desktop.storage.paths

import com.romm.androidtv.storage.AppPaths
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.attribute.AclEntry
import java.nio.file.attribute.AclEntryFlag
import java.nio.file.attribute.AclEntryPermission
import java.nio.file.attribute.AclEntryType
import java.nio.file.attribute.AclFileAttributeView
import java.util.EnumSet

/**
 * Windows Known-Folders [AppPaths] implementation.
 *
 * Directory layout:
 * - config: `%APPDATA%\RomMulus\config` (fallback `~/AppData/Roaming/RomMulus/config`)
 * - data:   `%LOCALAPPDATA%\RomMulus\data` (fallback `~/AppData/Local/RomMulus/data`)
 * - state:  `%LOCALAPPDATA%\RomMulus\state` (fallback `~/AppData/Local/RomMulus/state`)
 * - cache:  `%LOCALAPPDATA%\RomMulus\cache` (fallback `~/AppData/Local/RomMulus/cache`)
 *
 * Newly created data/state/cache directories receive best-effort owner-only NTFS ACLs
 * via [AclFileAttributeView] (mirroring Linux's 0700 mode bits).
 */
class WindowsAppPaths(
    private val env: Map<String, String?> = System.getenv(),
    private val homeDir: Path = Path.of(System.getProperty("user.home")),
    private val cacheDirOverride: Path? = null,
) : AppPaths {

    private val roamingRoot: Path by lazy {
        resolveEnvOrFallback("APPDATA", homeDir.resolve("AppData").resolve("Roaming")).resolve(APP_DIR_NAME)
    }

    private val localRoot: Path by lazy {
        resolveEnvOrFallback("LOCALAPPDATA", homeDir.resolve("AppData").resolve("Local")).resolve(APP_DIR_NAME)
    }

    private val configBase: Path by lazy { roamingRoot.resolve("config") }
    private val dataBase: Path by lazy { localRoot.resolve("data") }
    private val stateBase: Path by lazy { localRoot.resolve("state") }
    private val cacheBase: Path by lazy {
        cacheDirOverride?.toAbsolutePath()?.normalize() ?: localRoot.resolve("cache")
    }

    private val dataAclApplied = java.util.concurrent.atomic.AtomicBoolean(false)
    private val stateAclApplied = java.util.concurrent.atomic.AtomicBoolean(false)
    private val cacheAclApplied = java.util.concurrent.atomic.AtomicBoolean(false)

    override val configDir: Path get() = ensureDirectory(configBase, ownerOnly = false, aclApplied = null)
    override val dataDir: Path get() = ensureDirectory(dataBase, ownerOnly = true, aclApplied = dataAclApplied)
    override val stateDir: Path get() = ensureDirectory(stateBase, ownerOnly = true, aclApplied = stateAclApplied)
    override val cacheDir: Path get() = ensureDirectory(cacheBase, ownerOnly = true, aclApplied = cacheAclApplied)

    private fun resolveEnvOrFallback(envVar: String, fallback: Path): Path {
        val value = env[envVar]?.takeIf { it.isNotBlank() }
        return if (value != null) Path.of(value) else fallback
    }

    private fun ensureDirectory(
        base: Path,
        ownerOnly: Boolean,
        aclApplied: java.util.concurrent.atomic.AtomicBoolean?,
    ): Path {
        if (!Files.exists(base)) {
            Files.createDirectories(base)
        }
        if (ownerOnly && (aclApplied == null || aclApplied.compareAndSet(false, true))) {
            applyOwnerOnlyAclQuietly(base)
        }
        return base
    }

    internal companion object {
        const val APP_DIR_NAME = "RomMulus"

        fun applyOwnerOnlyAclQuietly(path: Path) {
            runCatching {
                val view = Files.getFileAttributeView(path, AclFileAttributeView::class.java) ?: return
                val owner = view.owner ?: return
                val entry = AclEntry.newBuilder()
                    .setType(AclEntryType.ALLOW)
                    .setPrincipal(owner)
                    .setPermissions(EnumSet.allOf(AclEntryPermission::class.java))
                    .apply {
                        if (Files.isDirectory(path)) {
                            setFlags(AclEntryFlag.FILE_INHERIT, AclEntryFlag.DIRECTORY_INHERIT)
                        }
                    }
                    .build()
                view.acl = listOf(entry)
            }
        }
    }
}
