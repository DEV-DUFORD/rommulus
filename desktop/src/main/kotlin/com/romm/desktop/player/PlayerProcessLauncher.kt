package com.romm.desktop.player

import com.romm.androidtv.emulation.model.CoreManifest
import com.romm.androidtv.storage.AppPaths
import com.romm.desktop.currentDesktopAbi
import com.romm.desktop.isMacOsHost
import com.romm.desktop.isWindowsHost
import java.io.File
import java.nio.file.Files
import java.nio.file.Path
import java.util.Locale

/**
 * The Linux desktop player's host ABI. A core is launchable on Linux desktop only when its
 * [com.romm.androidtv.emulation.model.CoreLicenseFinding.supportedAbis] contains this value
 * (plans/LINUX_X64.md §13.1: `linux-x86_64` is a first-class build identity, not an Android ABI).
 */
const val LINUX_X86_64_ABI = "linux-x86_64"

/**
 * The Windows desktop player's host ABI.
 */
const val WINDOWS_X86_64_ABI = "windows-x86_64"

/**
 * The macOS Apple Silicon desktop player's host ABI.
 */
const val MACOS_ARM64_ABI = "macos-arm64"

/**
 * On-disk shared-library file names that may carry [coreId], in preference order.
 *
 * CMake names core targets `<coreId>_core` (e.g. `gambatte_core` → `libgambatte_core.so` on
 * Linux, `libgambatte_core.dylib` on macOS, `libgambatte_core.dll` or `gambatte_core.dll` on
 * Windows), while the synthetic `test_core` target is named `test_core` itself, so both
 * spellings are accepted wherever a core library is resolved.
 */
fun coreLibraryFileNames(
    coreId: String,
    isWindows: Boolean = isWindowsHost(),
    isMacOs: Boolean = isMacOsHost(),
): List<String> =
    when {
        isWindows -> listOf(
            "$coreId.dll",
            "${coreId}_core.dll",
            "lib$coreId.dll",
            "lib${coreId}_core.dll",
        )
        isMacOs -> listOf(
            "lib$coreId.dylib",
            "lib${coreId}_core.dylib",
            "$coreId.dylib",
            "${coreId}_core.dylib",
        )
        else -> listOf("lib$coreId.so", "lib${coreId}_core.so")
    }

/**
 * Scans [coresDir] for installed core shared libraries (`lib*.so` on Linux, `*.dylib` on macOS,
 * `*.dll` on Windows) and returns the extracted core ids, sorted for determinism. A missing (or
 * non-directory) [coresDir] yields an empty list.
 *
 * Extraction: strip the optional `lib` prefix and platform extension (`.so` / `.dylib` / `.dll`),
 * then a trailing `_core` CMake target suffix (`libgambatte_core.dylib` → `gambatte`).
 * Note the `_core` strip is lossy for the synthetic `test_core`; [deriveAllowedCores] resolves
 * that ambiguity against [CoreManifest].
 */
fun scanInstalledCoreIds(
    coresDir: Path,
    isWindows: Boolean = isWindowsHost(),
    isMacOs: Boolean = isMacOsHost(),
): List<String> {
    if (!Files.isDirectory(coresDir)) return emptyList()
    val names = Files.list(coresDir).use { stream ->
        stream
            .filter { Files.isRegularFile(it) }
            .map { it.fileName.toString() }
            .filter { name ->
                when {
                    isWindows -> name.lowercase(Locale.ROOT).endsWith(".dll")
                    isMacOs -> name.endsWith(".dylib")
                    else -> name.startsWith("lib") && name.endsWith(".so")
                }
            }
            .toList()
    }
    return names
        .map { name ->
            when {
                isWindows -> name.dropLast(".dll".length)
                    .removePrefix("lib")
                    .removeSuffix("_core")
                isMacOs -> name.removeSuffix(".dylib")
                    .removePrefix("lib")
                    .removeSuffix("_core")
                else -> name.removePrefix("lib").removeSuffix(".so").removeSuffix("_core")
            }
        }
        .filter { it.isNotEmpty() }
        .distinct()
        .sorted()
}

/**
 * Derives the `ROMM_PLAYER_ALLOWED_CORES` value from the installed [installedCoreIds]:
 * `coreId=revision` pairs, semicolon-joined, sorted by coreId for determinism.
 *
 * Only cores that exist in [CoreManifest], are approved, AND support [hostAbi] are
 * emitted. The revision is the manifest's [com.romm.androidtv.emulation.model.CoreLicenseFinding.releaseTag],
 * falling back to [com.romm.androidtv.emulation.model.CoreLicenseFinding.commitSha] when the tag
 * is blank (gambatte carries no upstream release tags). Unknown ids are dropped.
 */
fun deriveAllowedCores(
    installedCoreIds: Collection<String>,
    hostAbi: String = currentDesktopAbi(),
): String =
    installedCoreIds.distinct()
        .mapNotNull { id ->
            // The scan's `_core` strip is lossy for the synthetic test_core (libtest_core.so →
            // "test"); recover it by retrying with the CMake target suffix.
            CoreManifest.findById(id) ?: CoreManifest.findById("${id}_core")
        }
        .filter { it.approved && hostAbi in it.supportedAbis }
        .sortedBy { it.coreId }
        .joinToString(";") { core -> "${core.coreId}=${core.releaseTag.ifBlank { core.commitSha }}" }

/**
 * Resolves the on-disk core library for [coreId] under [coresDir]: the first existing
 * candidate from [coreLibraryFileNames]. When nothing is installed, falls back to the
 * canonical shared-library name so the player rejects the request with a clear missing-file
 * error instead of the desktop failing to compose a path.
 */
fun resolveCoreLibraryPath(
    coresDir: Path,
    coreId: String,
    isWindows: Boolean = isWindowsHost(),
    isMacOs: Boolean = isMacOsHost(),
): Path =
    coresDir.resolve(
        coreLibraryFileNames(coreId, isWindows = isWindows, isMacOs = isMacOs)
            .firstOrNull { Files.exists(coresDir.resolve(it)) }
            ?: when {
                isWindows -> "$coreId.dll"
                isMacOs -> "lib$coreId.dylib"
                else -> "lib$coreId.so"
            },
    )

/**
 * Spawns the `rommulus-player` process for a prepared launch request (§12.1):
 * `rommulus-player --request <trusted-request-file>`. The request file path is derived from
 * the validated [PlayerRequest.sessionId] — never from caller input.
 */
interface PlayerProcessLauncher {
    fun launch(request: PlayerRequest): LaunchOutcome
}

/** Outcome of a spawn attempt. */
sealed interface LaunchOutcome {
    /** The player process started; [pid] identifies it for diagnostics and journal recovery. */
    class Started(
        val pid: Long,
        internal val process: Process? = null,
    ) : LaunchOutcome {
        override fun equals(other: Any?): Boolean = other is Started && pid == other.pid
        override fun hashCode(): Int = pid.hashCode()
        override fun toString(): String = "Started(pid=$pid)"
    }

    /** Spawn failed (binary missing, request file invalid, OS error). No player is running. */
    data class Error(val message: String) : LaunchOutcome
}

/**
 * Production [PlayerProcessLauncher]: a thin `ProcessBuilder` wrapper.
 *
 * The player binary path is configurable. Unit tests exercise the spawn path through the
 * [starter] seam (command + env-var capture, no real binary); the supervisor logic is tested
 * through [PlayerProcessLauncher] with a fake.
 *
 * TOCTOU hardening: before spawning, the request file is re-resolved through [SecureFiles]
 * (canonical, regular, non-symlink) and re-verified to live under the journals root — a
 * previously validated path is never handed to the child process without re-verification.
 *
 * Env vars (§12.1): the launcher sets `ROMM_PLAYER_CORE_ROOT`, `ROMM_PLAYER_CACHE_ROOT`,
 * `ROMM_PLAYER_DATA_ROOT`, `ROMM_PLAYER_STATE_ROOT`, `ROMM_PLAYER_ALLOWED_CORES`, and
 * `ROMM_PLAYER_EXPECTED_CONTENT_HASH` on the child process from the desktop's [AppPaths]
 * and the request's content hash. `ROMM_PLAYER_ALLOWED_CORES` is derived at launch time via
 * [deriveAllowedCores] over [scanInstalledCoreIds] of the cores root — no hard-coded list.
 *
 * Diagnostics: the player's combined stdout+stderr are drained (async daemon thread, see
 * [PlayerLogCapture]) into the bounded per-session log `<sessionDir>/player.log` — never
 * discarded (the core's serial/renderer/shader diagnostics land there) and never left in an
 * unread pipe (a full pipe deadlocks the player). A failed spawn is recorded in the same file
 * as a `[pre-launch]` line, so launch failures are diagnosable on-device too.
 */
class ProcessBuilderPlayerLauncher(
    private val playerBinaryPath: Path,
    private val journalsRoot: Path,
    private val appPaths: AppPaths,
    /** Test seam: replaces `ProcessBuilder.start()` with full env-var capture. */
    private val starter: (List<String>, Map<String, String>) -> Process = { command, env ->
        ProcessBuilder(command).apply {
            environment().putAll(env)
            // Merge stderr into stdout so the async drain captures both in one stream. The
            // output stays piped (the default): [launch] drains it into the bounded per-session
            // log, so the pipe is never left unread (a full pipe deadlocks the player) and the
            // core's diagnostics are never discarded.
            redirectErrorStream(true)
        }.start()
    },
) : PlayerProcessLauncher {

    override fun launch(request: PlayerRequest): LaunchOutcome {
        // Per-session log capture, opened BEFORE the spawn so a failed spawn (missing binary,
        // invalid request file) is recorded in the same file the player's own diagnostics land
        // in. The session directory was prepared by the supervisor; if it is absent the
        // capture degrades to a no-op (no orphan directory is created).
        val playerLog = runCatching {
            SecureFiles.requireSessionId(request.sessionId).getOrThrow()
            PlayerLogCapture(journalsRoot.resolve(request.sessionId).resolve(LaunchJournalStore.PLAYER_LOG_FILE_NAME))
        }.getOrElse { e ->
            return LaunchOutcome.Error("failed to spawn player: ${e.message ?: e::class.java.simpleName}")
        }
        return runCatching {
            val rawPath = journalsRoot.resolve(request.sessionId).resolve(LaunchJournalStore.REQUEST_FILE_NAME)
            val requestFile = SecureFiles.resolveExistingRegular(rawPath).getOrThrow()
            if (!SecureFiles.isWithin(requestFile, journalsRoot.toRealPath())) {
                throw SecurityException("request file escapes the journals root: $requestFile")
            }
            val envVars = buildEnvVars(request)
            val command = listOf(playerBinaryPath.toString(), "--request", requestFile.toString())
            val process = starter(command, envVars)
            try {
                playerLog.startDraining(process)
            } catch (e: Exception) {
                // Without a drain the pipe would fill and deadlock the player: fail closed.
                runCatching { process.destroy() }
                throw e
            }
            process
        }.fold(
            onSuccess = { process -> LaunchOutcome.Started(process.pid(), process) },
            onFailure = { e ->
                playerLog.appendLine("[pre-launch] failed to spawn player: ${e.message ?: e::class.java.simpleName}")
                playerLog.close()
                LaunchOutcome.Error("failed to spawn player: ${e.message ?: e::class.java.simpleName}")
            },
        )
    }

    private fun buildEnvVars(request: PlayerRequest): Map<String, String> = buildMap {
        val coresDir = appPaths.dataDir.resolve("cores")
        put("ROMM_PLAYER_CORE_ROOT", coresDir.toString())
        put("ROMM_PLAYER_CACHE_ROOT", appPaths.cacheDir.toString())
        put("ROMM_PLAYER_DATA_ROOT", appPaths.dataDir.toString())
        put("ROMM_PLAYER_STATE_ROOT", appPaths.stateDir.toString())
        put("ROMM_PLAYER_ALLOWED_CORES", deriveAllowedCores(scanInstalledCoreIds(coresDir)))
        request.contentHash.takeIf { it.isNotEmpty() }?.let {
            put("ROMM_PLAYER_EXPECTED_CONTENT_HASH", it)
        }
    }

    companion object {
        /**
         * Resolves the locally built player for development runs; release bundles put
         * `rommulus_player` (`rommulus_player.exe` on Windows) on PATH through their launcher.
         */
        fun defaultFor(
            journalsRoot: Path,
            appPaths: AppPaths,
            playerBinaryPath: Path = Path.of(defaultPlayerBinaryName()),
        ): ProcessBuilderPlayerLauncher {
            val defaultName = defaultPlayerBinaryName()
            val isDefaultRequest = playerBinaryPath == Path.of("rommulus_player") ||
                playerBinaryPath == Path.of(defaultName)
            val resolvedPlayer = if (isDefaultRequest) {
                findExecutableOnPath(defaultName)
                    ?: findDevelopmentPlayer()
                    ?: Path.of(defaultName)
            } else {
                playerBinaryPath
            }
            return ProcessBuilderPlayerLauncher(resolvedPlayer, journalsRoot, appPaths)
        }

        internal fun defaultPlayerBinaryName(isWindows: Boolean = isWindowsHost()): String =
            if (isWindows) "rommulus_player.exe" else "rommulus_player"

        private fun findDevelopmentPlayer(): Path? {
            val binaryName = defaultPlayerBinaryName()
            var directory = Path.of(System.getProperty("user.dir")).toAbsolutePath().normalize()
            while (true) {
                val candidates = listOf(
                    directory.resolve("build").resolve("player").resolve(binaryName),
                    directory.resolve("build").resolve("player").resolve("Release").resolve(binaryName),
                )
                candidates.firstOrNull { Files.isRegularFile(it) && Files.isExecutable(it) }?.let { return it }
                directory = directory.parent ?: return null
            }
        }
    }
}

internal fun findExecutableOnPath(
    executableName: String,
    pathValue: String? = System.getenv("PATH"),
    isWindows: Boolean = isWindowsHost(),
): Path? {
    if (pathValue.isNullOrBlank()) return null
    val candidateNames = if (isWindows && !executableName.lowercase(Locale.ROOT).endsWith(".exe")) {
        listOf("$executableName.exe", executableName)
    } else {
        listOf(executableName)
    }
    return pathValue.split(File.pathSeparatorChar)
        .asSequence()
        .filter { it.isNotBlank() }
        .flatMap { entry ->
            val dir = Path.of(entry).toAbsolutePath().normalize()
            candidateNames.asSequence().map { dir.resolve(it) }
        }
        .firstOrNull { Files.isRegularFile(it) && Files.isExecutable(it) }
}
