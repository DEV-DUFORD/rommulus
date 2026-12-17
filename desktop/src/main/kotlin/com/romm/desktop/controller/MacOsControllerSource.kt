package com.romm.desktop.controller

import com.romm.androidtv.controller.model.DeviceSignature
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey
import com.romm.androidtv.controller.util.AxisNormalizer
import com.romm.desktop.log.DesktopLogger
import jnr.ffi.LibraryLoader
import jnr.ffi.annotations.Out
import jnr.ffi.byref.IntByReference
import jnr.ffi.byref.LongLongByReference
import java.nio.charset.StandardCharsets
import java.nio.file.Files
import java.nio.file.Path
import java.util.logging.Level
import java.util.logging.Logger

/**
 * macOS [JInputSource] backed by Apple's `GameController.framework` through the
 * bundled `librommulus_macos_gamepad.dylib` bridge.
 *
 * JInput's 2010 `OSXEnvironmentPlugin` fails to enumerate buttons/axes on modern
 * macOS Xbox, PlayStation, Switch Pro, and MFi controllers (reporting 0 components).
 * Apple's `GameController.framework` natively supports all of them without
 * interfering with Compose/AWT's `NSApplication` event loop.
 */
class MacOsControllerSource(
    private val libraryPathOverride: Path? = null,
    private val fallbackSource: JInputSource? = null,
) : JInputSource {

    internal interface NativeGamepadBridge {
        fun romm_macos_gamepad_init()
        fun romm_macos_gamepad_count(): Int
        fun romm_macos_gamepad_get_info(
            index: Int,
            @Out idOut: LongLongByReference,
            @Out nameBuf: ByteArray,
            nameBufLen: Int,
        ): Int
        fun romm_macos_gamepad_poll(
            controllerId: Long,
            @Out buttonsMaskOut: IntByReference,
            @Out axesOut: FloatArray,
        ): Int
    }

    private val logger: Logger = DesktopLogger.get()
    private val wrappers = HashMap<Long, MacOsGameController>()
    private var bridgeLoaded = false
    private var bridge: NativeGamepadBridge? = null
    private var lastLoggedControllers: List<String>? = null

    private fun currentBridge(): NativeGamepadBridge? {
        if (bridgeLoaded) return bridge
        bridgeLoaded = true
        val dylibPath = resolveLibraryPath(libraryPathOverride)
        if (dylibPath == null) {
            logger.warning(
                "librommulus_macos_gamepad.dylib not found; macOS GameController support unavailable",
            )
            return null
        }
        bridge = try {
            LibraryLoader.create(NativeGamepadBridge::class.java)
                .load(dylibPath.toAbsolutePath().toString())
                .also { it.romm_macos_gamepad_init() }
        } catch (t: Throwable) {
            logger.log(
                Level.WARNING,
                "Failed to load macOS GameController bridge from $dylibPath",
                t,
            )
            null
        }
        return bridge
    }

    override fun enumerate(): List<JInputController> {
        return synchronized(this) {
            val nativeBridge = currentBridge()
            if (nativeBridge == null) {
                return@synchronized fallbackSource?.enumerate().orEmpty()
            }

            val count = runCatching { nativeBridge.romm_macos_gamepad_count() }.getOrDefault(0)
            val result = ArrayList<JInputController>(count.coerceAtLeast(0))
            val seenIds = HashSet<Long>()
            val names = ArrayList<String>(count.coerceAtLeast(0))
            val idRef = LongLongByReference()
            val nameBuf = ByteArray(256)

            for (i in 0 until count) {
                val ok = runCatching {
                    nativeBridge.romm_macos_gamepad_get_info(i, idRef, nameBuf, nameBuf.size)
                }.getOrDefault(0)
                if (ok == 0) continue
                val controllerId = idRef.value
                val name = decodeCString(nameBuf).ifBlank { "macOS Game Controller" }
                seenIds.add(controllerId)
                names.add(name)
                result.add(
                    wrappers.getOrPut(controllerId) {
                        MacOsGameController(nativeBridge, controllerId, name)
                    },
                )
            }

            wrappers.keys.retainAll(seenIds)
            if (names != lastLoggedControllers) {
                lastLoggedControllers = names
                logger.info("macOS GameController detected ${names.size} controller(s): $names")
            }

            if (result.isEmpty() && fallbackSource != null) {
                return@synchronized fallbackSource.enumerate()
            }
            result
        }
    }

    private class MacOsGameController(
        private val bridge: NativeGamepadBridge,
        private val controllerId: Long,
        private val controllerName: String,
    ) : JInputController {
        override val id: String = "macos-gc:${java.lang.Long.toUnsignedString(controllerId, 16)}"

        override val signature: DeviceSignature = DeviceSignature(
            descriptor = id,
            vendorId = 0,
            productId = 0,
            name = controllerName,
        )

        private val buttonsRef = IntByReference()
        private val axesBuf = FloatArray(6)

        override fun poll(): JInputControllerState {
            val ok = runCatching {
                bridge.romm_macos_gamepad_poll(controllerId, buttonsRef, axesBuf)
            }.getOrDefault(0)
            if (ok == 0) {
                return JInputControllerState(buttons = emptySet(), axes = emptyMap())
            }
            return decodeState(buttonsRef.value, axesBuf)
        }
    }

    companion object {
        private const val DYLIB_NAME = "librommulus_macos_gamepad.dylib"
        private const val STICK_DEADZONE = 0.08f
        private const val TRIGGER_DEADZONE = 0.05f

        private val BUTTON_BITS: List<Pair<Int, NeutralKey>> = listOf(
            (1 shl 0) to NeutralKey.BUTTON_A,
            (1 shl 1) to NeutralKey.BUTTON_B,
            (1 shl 2) to NeutralKey.BUTTON_X,
            (1 shl 3) to NeutralKey.BUTTON_Y,
            (1 shl 4) to NeutralKey.BUTTON_L1,
            (1 shl 5) to NeutralKey.BUTTON_R1,
            (1 shl 6) to NeutralKey.BUTTON_L2,
            (1 shl 7) to NeutralKey.BUTTON_R2,
            (1 shl 8) to NeutralKey.BUTTON_SELECT,
            (1 shl 9) to NeutralKey.BUTTON_START,
            (1 shl 10) to NeutralKey.BUTTON_THUMBL,
            (1 shl 11) to NeutralKey.BUTTON_THUMBR,
            (1 shl 12) to NeutralKey.DPAD_UP,
            (1 shl 13) to NeutralKey.DPAD_DOWN,
            (1 shl 14) to NeutralKey.DPAD_LEFT,
            (1 shl 15) to NeutralKey.DPAD_RIGHT,
        )

        internal fun decodeState(buttonsMask: Int, rawAxes: FloatArray): JInputControllerState {
            val buttons = LinkedHashSet<NeutralKey>()
            for ((bit, key) in BUTTON_BITS) {
                if ((buttonsMask and bit) != 0) buttons.add(key)
            }
            val axes = HashMap<NeutralAxis, Float>(6)
            if (rawAxes.size >= 6) {
                axes[NeutralAxis.X] =
                    AxisNormalizer.normalize(rawAxes[0], -1f, 1f, STICK_DEADZONE)
                axes[NeutralAxis.Y] =
                    AxisNormalizer.normalize(rawAxes[1], -1f, 1f, STICK_DEADZONE)
                axes[NeutralAxis.RX] =
                    AxisNormalizer.normalize(rawAxes[2], -1f, 1f, STICK_DEADZONE)
                axes[NeutralAxis.RY] =
                    AxisNormalizer.normalize(rawAxes[3], -1f, 1f, STICK_DEADZONE)
                axes[NeutralAxis.LTRIGGER] =
                    AxisNormalizer.normalizeTrigger(rawAxes[4], 0f, 1f, TRIGGER_DEADZONE)
                axes[NeutralAxis.RTRIGGER] =
                    AxisNormalizer.normalizeTrigger(rawAxes[5], 0f, 1f, TRIGGER_DEADZONE)
            }
            return JInputControllerState(buttons = buttons, axes = axes)
        }

        internal fun decodeCString(buf: ByteArray): String {
            var end = buf.indexOf(0)
            if (end < 0) end = buf.size
            return String(buf, 0, end, StandardCharsets.UTF_8)
        }

        internal fun resolveLibraryPath(
            overridePath: Path? = null,
            env: (String) -> String? = System::getenv,
            codeSourceDir: Path? = defaultCodeSourceDir(),
            cwd: Path = Path.of("").toAbsolutePath(),
        ): Path? {
            val candidates = buildList {
                overridePath?.let(::add)
                env("ROMM_MACOS_GAMEPAD_LIB")?.takeIf { it.isNotBlank() }?.let { add(Path.of(it)) }
                codeSourceDir?.let { dir ->
                    add(dir.resolve(DYLIB_NAME))
                    dir.parent?.let { parent ->
                        add(parent.resolve("MacOS").resolve(DYLIB_NAME))
                        add(parent.resolve("app").resolve(DYLIB_NAME))
                    }
                }
                add(cwd.resolve("build/player/$DYLIB_NAME"))
                cwd.parent?.let { add(it.resolve("build/player/$DYLIB_NAME")) }
            }
            return candidates.firstOrNull { Files.isRegularFile(it) }
        }

        private fun defaultCodeSourceDir(): Path? = runCatching {
            val uri = MacOsControllerSource::class.java.protectionDomain?.codeSource?.location?.toURI()
                ?: return null
            val path = Path.of(uri)
            if (Files.isRegularFile(path)) path.parent else path
        }.getOrNull()
    }
}
