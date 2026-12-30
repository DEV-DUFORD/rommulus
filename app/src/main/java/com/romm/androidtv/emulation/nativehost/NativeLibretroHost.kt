package com.romm.androidtv.emulation.nativehost

import android.content.Context
import android.os.Build
import android.util.AtomicFile
import android.view.Surface
import java.io.File
import java.io.IOException
import java.util.zip.CRC32
import java.util.zip.ZipFile

/**
 * JNI boundary to the native Libretro host (`app/src/main/cpp/libretro_host`).
 *
 * Phase 2: proves the NDK/CMake toolchain, core loading, environment
 * callbacks, and the emulation thread all work on both ABIs, in particular
 * on the physical 32-bit Google TV Streamer that motivated this native pivot
 * (LIBRETRO_REFACTOR.md section 1). Nothing in this class touches real ROM
 * content, the network, or WebView; it only ever loads the app-owned
 * synthetic test core until a licensed core is approved (section 4.1).
 */
class NativeLibretroHost {

    /** Calls into native code and returns a fixed diagnostic string. Proves the JNI round trip. */
    external fun nativePing(): String

    /** True once the native library has loaded successfully. */
    external fun nativeIsAvailable(): Boolean

    /**
     * Loads the synthetic test core from [corePath] (an absolute path to
     * `libtest_core.so`, resolved by the caller — never a raw user-supplied
     * path) and starts the emulation thread. [systemDir]/[saveDir] are
     * app-private directories exposed to the core via the environment
     * callbacks. Returns false on any failure; see [nativeGetLastError].
     */
    external fun nativeLoadTestCore(corePath: String, systemDir: String, saveDir: String): Boolean

    /**
     * Loads a real core from [corePath] (e.g. an absolute path to
     * `libsameboy_core.so`) with real, already staged-and-verified ROM
     * content at [contentPath] (an absolute, app-private path a caller
     * resolved through the Phase 3 download/cache pipeline — this call
     * never touches the network itself). [systemDir]/[saveDir] are
     * app-private directories exposed to the core via the environment
     * callbacks. Returns false on any failure; see [nativeGetLastError].
     */
    external fun nativeLoadCoreWithContent(
        corePath: String,
        systemDir: String,
        saveDir: String,
        contentPath: String,
    ): Boolean

    /** Stops the emulation thread and unloads the core. Safe to call even if nothing is loaded. */
    external fun nativeStopSession()

    external fun nativeIsRunning(): Boolean

    /**
     * Freezes (true) or resumes (false) the emulation thread's `retro_run()`
     * calls in place (LIBRETRO_REFACTOR.md section 13, Phase 6 pause/quit
     * UI). While paused, video freezes on the last presented frame and audio
     * mutes through the existing underrun-fills-silence path in
     * `AudioOutput` — no separate freeze/mute mechanism exists. The loaded
     * core, its SRAM, and controller input routing are all left untouched;
     * this never stops or tears down the session. Safe to call even if no
     * session is active (no-op).
     */
    external fun nativeSetPaused(paused: Boolean)

    /** True if the emulation thread is currently frozen via [nativeSetPaused]. */
    external fun nativeIsPaused(): Boolean

    /** How many discs the running game has. `0` or `1` when there is nothing to change to. */
    external fun nativeGetDiscCount(): Int

    /** The disc that is in, counted from 0. */
    external fun nativeGetDiscIndex(): Int

    /**
     * Puts another disc in, counted from 0. It happens as the game runs on, so for a paused one when it
     * is resumed. False if there is no such disc.
     */
    external fun nativeChangeDisc(index: Int): Boolean

    /**
     * `[frameCount, audioFramesProduced, lastWidth, lastHeight, pixelFormat, coreRequestedShutdown,
     * audioUnderrunFrames, audioOverrunFrames, port0ButtonMask, port1ButtonMask, port2ButtonMask, port3ButtonMask,
     * port0LeftX, port0LeftY, port1LeftX, port1LeftY, port2LeftX, port2LeftY, port3LeftX, port3LeftY,
     * skippedVideoFrames, displayAspectRatioMicros]`.
     * `pixelFormat` is `-1` and all counts are `0` when no session is active.
     * The per-port button masks and left-stick analog values are
     * debug/diagnostics-only (LIBRETRO_REFACTOR.md section 9) — they show
     * live per-port RetroPad state regardless of which port a physical
     * controller was assigned to, since the synthetic test core itself
     * only ever reads port 0.
     */
    external fun nativeGetDiagnostics(): LongArray

    external fun nativeGetLastError(): String

    /**
     * Attaches [surface] as the native video output target
     * (LIBRETRO_REFACTOR.md section 8.1), or detaches the current one if
     * [surface] is null. This call is synchronous: passing null blocks
     * until the native side has released its `ANativeWindow` reference, so
     * it is safe to call from `SurfaceHolder.Callback.surfaceDestroyed`
     * without a further teardown race.
     */
    external fun nativeSetSurface(surface: Surface?)

    /**
     * Pushes the latest four-port RetroPad input snapshot
     * (LIBRETRO_REFACTOR.md section 9). [buttonMasks] must have length 4
     * (one packed `RETRO_DEVICE_ID_JOYPAD_MASK`-shaped bitmask per port,
     * see [com.romm.androidtv.controller.LibretroPadState]); [analogValues]
     * must have length 16 (4 ports * [leftX, leftY, rightX, rightY], already
     * clamped to Libretro's signed 16-bit range). Safe to call from any
     * thread; the native side only ever writes through lock-free atomics
     * that the emulation thread's `input_state` callback reads from
     * independently (see `input_state.h`'s thread-safety contract).
     */
    external fun nativeUpdateInputState(buttonMasks: IntArray, analogValues: IntArray)

    /**
     * Atomically writes the currently loaded core's RETRO_MEMORY_SAVE_RAM
     * region to [savePath] (write-temp/fsync/rename; LIBRETRO_REFACTOR.md
     * section 11.1). Returns false if no session is active, the core
     * exposes no save RAM, or the write fails.
     */
    external fun nativeCheckpointSaveRam(savePath: String): Boolean

    /**
     * Enables changed-only atomic SRAM checkpoints from the emulation thread.
     * This applies to every core exposing Libretro save memory and avoids
     * racing the core or pausing gameplay to take the snapshot.
     */
    external fun nativeConfigureAutosave(savePath: String, intervalSeconds: Long)

    /**
     * Restores RETRO_MEMORY_SAVE_RAM from [savePath] if it exists and is
     * a compatible size. Other cores require an exact match; mGBA accepts
     * known historical GBA save sizes and expands them into its stable
     * persistence buffer. Incompatible input leaves SRAM untouched.
     */
    external fun nativeRestoreSaveRam(savePath: String): Boolean

    /** Atomically writes a versioned, core-identified Libretro serialized state. */
    external fun nativeCheckpointState(statePath: String): Boolean

    /** Restores a state written by [nativeCheckpointState], rejecting incompatible envelopes. */
    external fun nativeRestoreState(statePath: String): Boolean

    /** The name and version of the loaded core, or an empty string when no session is active. */
    external fun nativeGetCoreIdentity(): String

    /**
     * The state of the running game as its core serializes it, or null if it can't be taken now. It is
     * taken between two frames, also while the game is paused, and waited for: not for the main thread.
     */
    external fun nativeSaveState(): ByteArray?

    /**
     * Loads a [state] from [nativeSaveState], after putting in the [disc] (from 0) it was saved with.
     * Only a core with the same [nativeGetCoreIdentity] may load it. Not for the main thread either.
     */
    external fun nativeLoadState(state: ByteArray, disc: Int): Boolean

    /**
     * Returns the exact byte-size of the currently loaded core's
     * RETRO_MEMORY_SAVE_RAM region, or 0 when no session is active or the
     * core exposes no save RAM. Consistent with existing JNI APIs that
     * return safe zeroed values under those conditions (e.g. diagnostics).
     */
    external fun nativeGetSramSizeBytes(): Long

    /**
     * Phase 8: returns a serialized snapshot of the currently loaded core's
     * `RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS` data (deep-copied natively).
     * Wire format is one line per descriptor, `port|device|index|id|description`
     * joined with `\n` — see [RetroInputDescriptorSnapshot.parse]. Returns an
     * empty string (which parses to an empty list) when no session is active
     * or the core has not populated any descriptors.
     */
    external fun nativeGetInputDescriptorsSnapshot(): String

    companion object {
        @Volatile
        private var loaded = false
        private var loadError: Throwable? = null

        /**
         * Loads the native library exactly once. Safe to call repeatedly.
         * Returns true only if the library is loaded and ready for JNI calls.
         */
        @Synchronized
        fun ensureLoaded(): Boolean {
            if (loaded) return true
            return try {
                System.loadLibrary("romm_libretro_host")
                loaded = true
                true
            } catch (t: UnsatisfiedLinkError) {
                loadError = t
                false
            } catch (t: Throwable) {
                loadError = t
                false
            }
        }

        /** The error from the last failed [ensureLoaded] call, if any. */
        fun lastLoadError(): Throwable? = loadError

        /**
         * Resolves an absolute, dlopen-able path to the bundled synthetic test
         * core, extracting it from the APK on first use.
         *
         * `libtest_core.so` is packaged as a normal JNI library, but some
         * devices/App Bundle configurations run native libraries directly out
         * of the APK ("run-from-apk") rather than extracting them to disk, so
         * `applicationInfo.nativeLibraryDir` may not contain a real file to
         * pass to `dlopen()`. This mirrors the real production path where an
         * installed core must exist as an actual file before the native host
         * can load it (LIBRETRO_REFACTOR.md section 7.1) — it is loading
         * mechanics, not a runtime download of executable code.
         */
        fun resolveBundledTestCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libtest_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * SameBoy core (LIBRETRO_REFACTOR.md section 13, Phase 4) — the only
         * entry in [com.romm.androidtv.emulation.model.CoreManifest] with
         * `approved == true` at the time of writing. Same run-from-apk
         * extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledSameBoyCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libsameboy_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * Genesis Plus GX core (LIBRETRO_REFACTOR.md section 13, Phase 7) —
         * approved under the owner's recorded Phase 7 licensing-risk
         * decision (see [com.romm.androidtv.emulation.model.CoreLicenseFinding.ownerRiskAcceptedBy]
         * on its `genesis_plus_gx` [com.romm.androidtv.emulation.model.CoreManifest] entry).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledGenesisPlusGxCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libgenesis_plus_gx_core.so")

        fun resolveBundledPcsxRearmedCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libpcsx_rearmed_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * Snes9x core (LIBRETRO_REFACTOR.md section 13, Phase 7) — approved
         * under the owner's recorded Phase 7 licensing-risk decision (see
         * [com.romm.androidtv.emulation.model.CoreLicenseFinding.ownerRiskAcceptedBy]
         * on its `snes9x` [com.romm.androidtv.emulation.model.CoreManifest] entry).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledSnes9xCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libsnes9x_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * FCEUmm core (NES) — approved under its own GPL-2.0-or-later license
         * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledFceummCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libfceumm_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * mGBA core (GBA) — approved under its own MPL-2.0 license
         * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledMgbaCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libmgba_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * Stella core (Atari 2600) — approved under its own GPL-2.0-only license
         * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledStellaCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libstella_core.so")

        /**
         * Resolves an absolute, dlopen-able path to the bundled, approved
         * gambatte core (Game Boy / Game Boy Color) — approved under its own
         * GPL-2.0-only license (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
         * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
         */
        fun resolveBundledGambatteCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libgambatte_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * Beetle PCE Fast core (PC Engine) — approved under its own GPL-2.0-only license
          * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
          * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
          */
        fun resolveBundledBeetlePceFastCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libbeetle_pce_fast_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * Beetle NeoPop core (Neo Geo Pocket / Neo Geo Pocket Color) — approved under its own
          * GPL-2.0-or-later license (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
          * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
          */
        fun resolveBundledMednafenNgpCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libmednafen_ngp_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * Beetle WonderSwan core (WonderSwan / WonderSwan Color) — approved under its own
          * GPL-2.0-or-later license (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
          * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
          */
        fun resolveBundledMednafenWswanCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libmednafen_wswan_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * Handy core (Atari Lynx) — approved under its own GPL-2.0-or-later license
          * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
          * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
          */
        fun resolveBundledHandyCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libhandy_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * ProSystem core (Atari 7800) — approved under its own GPL-2.0-or-later license
          * (PERMISSIVE_OR_COPYLEFT_OK, no owner risk acceptance needed).
          * Same run-from-apk extraction rationale as [resolveBundledTestCorePath].
          */
        fun resolveBundledProsystemCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libprosystem_core.so")

        /**
          * Resolves an absolute, dlopen-able path to the bundled, approved
          * Mupen64Plus-Next core (Nintendo 64) — approved under its own
          * GPL-2.0-or-later effective license (PERMISSIVE_OR_COPYLEFT_OK, no owner
          * risk acceptance needed). Same run-from-apk extraction rationale as
          * [resolveBundledTestCorePath].
          */
        fun resolveBundledMupen64PlusNextCorePath(context: Context): String =
            resolveBundledCoreSharedLibrary(context, "libmupen64plus_next_core.so")

        /**
          * Resolves [coreId] (a [com.romm.androidtv.emulation.model.CoreLicenseFinding.coreId])
         * to its bundled shared-library path, or null if [coreId] has no
         * bundled core in this build. Deliberately does not fall back to any
         * default — an unrecognized coreId must fail the launch explicitly,
         * never silently substitute a different core.
         */
        fun resolveBundledCorePathForCoreId(context: Context, coreId: String): String? = when (coreId) {
            "sameboy" -> resolveBundledSameBoyCorePath(context)
            "genesis_plus_gx" -> resolveBundledGenesisPlusGxCorePath(context)
            "pcsx_rearmed" -> resolveBundledPcsxRearmedCorePath(context)
            "snes9x" -> resolveBundledSnes9xCorePath(context)
            "fceumm" -> resolveBundledFceummCorePath(context)
            "mgba" -> resolveBundledMgbaCorePath(context)
            "stella" -> resolveBundledStellaCorePath(context)
            "gambatte" -> resolveBundledGambatteCorePath(context)
            "beetle_pce_fast" -> resolveBundledBeetlePceFastCorePath(context)
            "mednafen_ngp" -> resolveBundledMednafenNgpCorePath(context)
            "mednafen_wswan" -> resolveBundledMednafenWswanCorePath(context)
            "handy" -> resolveBundledHandyCorePath(context)
            "prosystem" -> resolveBundledProsystemCorePath(context)
            "mupen64plus_next" -> resolveBundledMupen64PlusNextCorePath(context)
            else -> null
        }

        /**
         * Shared extraction logic for [resolveBundledTestCorePath],
         * [resolveBundledSameBoyCorePath], [resolveBundledGenesisPlusGxCorePath],
         * [resolveBundledSnes9xCorePath], [resolveBundledFceummCorePath],
         * [resolveBundledMgbaCorePath], [resolveBundledStellaCorePath], and
         * [resolveBundledGambatteCorePath]:
         * every bundled core is a normal JNI
         * library shipped in the installed APK set, extracted to app-private storage under
         * a name derived from [soFileName] so multiple cores never collide.
         * The APK entry CRC is checked on every resolution so an app update
         * cannot keep loading a stale previously extracted core.
         */
        private fun resolveBundledCoreSharedLibrary(context: Context, soFileName: String): String {
            val destination = File(context.filesDir, "native_cores/$soFileName")
            destination.parentFile?.mkdirs()

            val abi = Build.SUPPORTED_ABIS.first()
            val entryName = "lib/$abi/$soFileName"
            val installedApks = buildList {
                add(context.applicationInfo.sourceDir)
                context.applicationInfo.splitSourceDirs?.let(::addAll)
            }.distinct()
            val coreApk = findApkContainingEntry(installedApks, entryName)

            ZipFile(coreApk).use { zip ->
                val entry = checkNotNull(zip.getEntry(entryName)) {
                    "$entryName disappeared from APK ($coreApk)"
                }
                if (destination.isFile && destination.length() == entry.size && crc32(destination) == entry.crc) {
                    return destination.absolutePath
                }

                val atomicDestination = AtomicFile(destination)
                val output = atomicDestination.startWrite()
                try {
                    zip.getInputStream(entry).use { input -> input.copyTo(output) }
                    atomicDestination.finishWrite(output)
                } catch (error: IOException) {
                    atomicDestination.failWrite(output)
                    throw error
                }
            }
            return destination.absolutePath
        }

        internal fun findApkContainingEntry(apkPaths: List<String>, entryName: String): String {
            for (apkPath in apkPaths) {
                ZipFile(apkPath).use { zip ->
                    if (zip.getEntry(entryName) != null) return apkPath
                }
            }
            error("$entryName not found in installed APKs: ${apkPaths.joinToString()}")
        }

        private fun crc32(file: File): Long {
            val crc = CRC32()
            file.inputStream().buffered().use { input ->
                val buffer = ByteArray(DEFAULT_BUFFER_SIZE)
                while (true) {
                    val count = input.read(buffer)
                    if (count < 0) break
                    crc.update(buffer, 0, count)
                }
            }
            return crc.value
        }
    }
}
