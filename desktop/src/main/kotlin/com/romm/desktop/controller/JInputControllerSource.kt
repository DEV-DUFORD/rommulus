package com.romm.desktop.controller

import com.romm.androidtv.controller.model.DeviceSignature
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.model.NeutralKey
import com.romm.androidtv.controller.util.AxisNormalizer
import com.romm.desktop.log.DesktopLogger
import net.java.games.input.Component
import net.java.games.input.Controller
import net.java.games.input.ControllerEnvironment
import net.java.games.input.LinuxEnvironmentPlugin
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.util.logging.Level
import java.util.logging.Logger
import java.util.concurrent.atomic.AtomicBoolean

/**
 * JInput -> neutral model translation tables (the desktop ingestion boundary,
 * mirroring the Android `AndroidInputMappingAdapter`).
 *
 * NOTE on the JInput 2.0.10 API: the Maven artifact `net.java.jinput:jinput` ships the
 * package `net.java.games.input`, and its [Component] is a flat interface — there are NO
 * `Component.Button` / `Component.Axis` subtypes, no `isPressed()`, and no per-axis
 * min/max accessors. Components report their type through [Component.getIdentifier] (an
 * [Component.Identifier.Button] or [Component.Identifier.Axis]) and their value through
 * [Component.getPollData] (0.0f/1.0f for buttons, [-1, +1] for analog axes).
 *
 * The 2.0.10 button identifier set is `_0.._31`, TRIGGER, THUMB..., A/B/X/Y/C/Z, SELECT,
 * START, MODE, LEFT_THUMB/RIGHT_THUMB(2/3), TOOL_* — there are no BUTTON_A-style names,
 * no L/R shoulder constants, and no DPAD_* button constants. We therefore map only the
 * identifiers that exist. On Linux, BTN_TL/TR, BTN_TL2/TR2, and BTN_THUMBL/THUMBR map to
 * LEFT/RIGHT_THUMB, LEFT/RIGHT_THUMB2, and LEFT/RIGHT_THUMB3 respectively.
 */
private val BUTTON_TO_NEUTRAL: Map<Component.Identifier.Button, NeutralKey> = mapOf(
    Component.Identifier.Button._0 to NeutralKey.BUTTON_A,
    Component.Identifier.Button._1 to NeutralKey.BUTTON_B,
    Component.Identifier.Button._2 to NeutralKey.BUTTON_X,
    Component.Identifier.Button._3 to NeutralKey.BUTTON_Y,
    Component.Identifier.Button._4 to NeutralKey.BUTTON_L1,
    Component.Identifier.Button._5 to NeutralKey.BUTTON_R1,
    Component.Identifier.Button._6 to NeutralKey.BUTTON_SELECT,
    Component.Identifier.Button._7 to NeutralKey.BUTTON_START,
    Component.Identifier.Button._8 to NeutralKey.BUTTON_THUMBL,
    Component.Identifier.Button._9 to NeutralKey.BUTTON_THUMBR,
    Component.Identifier.Button.A to NeutralKey.BUTTON_A,
    Component.Identifier.Button.B to NeutralKey.BUTTON_B,
    // Linux evdev exposes BTN_NORTH as JInput X and BTN_WEST as JInput Y.
    Component.Identifier.Button.X to NeutralKey.BUTTON_Y,
    Component.Identifier.Button.Y to NeutralKey.BUTTON_X,
    Component.Identifier.Button.SELECT to NeutralKey.BUTTON_SELECT,
    Component.Identifier.Button.START to NeutralKey.BUTTON_START,
    Component.Identifier.Button.LEFT_THUMB to NeutralKey.BUTTON_L1,
    Component.Identifier.Button.RIGHT_THUMB to NeutralKey.BUTTON_R1,
    Component.Identifier.Button.LEFT_THUMB2 to NeutralKey.BUTTON_L2,
    Component.Identifier.Button.RIGHT_THUMB2 to NeutralKey.BUTTON_R2,
    Component.Identifier.Button.LEFT_THUMB3 to NeutralKey.BUTTON_THUMBL,
    Component.Identifier.Button.RIGHT_THUMB3 to NeutralKey.BUTTON_THUMBR,
)

/**
 * JInput -> neutral axis translation. JInput 2.0.10 exposes the six standard stick axes
 * plus slider/acceleration variants and POV; only X/Y/Z/RX/RY/RZ have neutral equivalents
 * here. Linux D-pad hats arrive as a combined POV component and are translated directly
 * into DPAD_* buttons in [LiveJInputController.poll]. Slider-family axes are ignored because
 * JInput gives triggers the same identifier and does not retain enough metadata to distinguish
 * them portably. There are no trigger-like identifiers
 * (THROTTLE/GAS/...)
 * in this API version, so every mapped axis normalizes as a stick via
 * [AxisNormalizer.normalize] with the JInput convention that polled analog data is already
 * in [-1, +1] (min = -1, max = +1) and the device dead zone comes from
 * [Component.getDeadZone].
 */
private val AXIS_TO_NEUTRAL: Map<Component.Identifier.Axis, NeutralAxis> = mapOf(
    Component.Identifier.Axis.X to NeutralAxis.X,
    Component.Identifier.Axis.Y to NeutralAxis.Y,
    Component.Identifier.Axis.RX to NeutralAxis.RX,
    Component.Identifier.Axis.RY to NeutralAxis.RY,
    // Linux evdev exposes ABS_Z / ABS_RZ as the left/right triggers. Their
    // resting value is -1, unlike the neutral 0 expected by the shared model.
    Component.Identifier.Axis.Z to NeutralAxis.LTRIGGER,
    Component.Identifier.Axis.RZ to NeutralAxis.RTRIGGER,
)

/** JInput reports polled analog axis data in this range (see [Component.getPollData]). */
private const val JINPUT_AXIS_MIN = -1f
private const val JINPUT_AXIS_MAX = 1f

/**
 * The system property every JInput 2.0.10 platform plugin's `loadLibrary()` checks first
 * (verified in LinuxEnvironmentPlugin, OSXEnvironmentPlugin, DirectInputEnvironmentPlugin
 * and RawInputEnvironmentPlugin bytecode): when set, the plugin `System.load()`s
 * `<property>/<File.separator>/<System.mapLibraryName(lib)>` instead of falling back to
 * `System.loadLibrary()` (which only searches `java.library.path`).
 */
private const val JINPUT_LIBRARYPATH_PROPERTY = "net.java.games.input.librarypath"

/**
 * Native library files shipped at the ROOT of the `natives-all` classifier jar
 * (`jinput-2.0.10-natives-all.jar`; verified by jar inspection). Extracted to a temp dir
 * so the [JINPUT_LIBRARYPATH_PROPERTY] hook above can find them. The per-OS plugin loads
 * exactly one of these (Linux: `libjinput-linux64.so`, macOS: `libjinput-osx.jnilib`,
 * Windows: `jinput-raw_64.dll` + `jinput-dx8_64.dll` [+ `jinput-wintab.dll` for the
 * WinTab plugin]), so extracting all of them is cheap and makes the bootstrap
 * OS-agnostic.
 */
private val JINPUT_NATIVE_RESOURCES = listOf(
    "libjinput-linux64.so",
    "libjinput-osx.jnilib",
    "jinput-raw_64.dll",
    "jinput-dx8_64.dll",
    "jinput-wintab.dll",
)

/**
 * Production [JInputSource] backed by JInput's `ControllerEnvironment` singleton.
 *
 * The environment is obtained lazily on first [enumerate] so that merely
 * constructing this class (e.g. in a headless test JVM) does not load any
 * platform native.
 */
class JInputControllerSource : JInputSource {

    private val logger: Logger = DesktopLogger.get()

    /**
     * The environment is obtained lazily on first [enumerate] so that merely
     * constructing this class (e.g. in a headless test JVM) does not load any
     * platform native. [ensureJinputNatives] must run BEFORE the first environment
     * access: the platform plugin classes (e.g. `LinuxEnvironmentPlugin`) load their
     * native in a static initializer, and `DefaultControllerEnvironment.getControllers()`
     * wraps plugin loading in `catch (Throwable)` — a swallowed `UnsatisfiedLinkError`
     * leaves the environment reporting zero controllers forever.
     */
    private var environmentInstance: ControllerEnvironment? = null

    private fun currentEnvironment(): ControllerEnvironment {
        environmentInstance?.let { return it }
        ensureJinputNatives()
        val created = createPlatformEnvironment()
        environmentInstance = created
        return created
    }

    private fun createPlatformEnvironment(): ControllerEnvironment {
        val os = System.getProperty("os.name").orEmpty()
        return when {
            os == "Linux" ->
                // Keep the plugin instance so its native device list can be refreshed in place.
                LinuxEnvironmentPlugin()
            os.lowercase().contains("win") ->
                // DirectAndRawInputEnvironmentPlugin can be re-instantiated cleanly for hot-plug
                // rescans on Windows without mutating JInput's static singleton.
                runCatching {
                    Class.forName("net.java.games.input.DirectAndRawInputEnvironmentPlugin")
                        .getDeclaredConstructor()
                        .newInstance() as ControllerEnvironment
                }.getOrElse { ControllerEnvironment.getDefaultEnvironment() }
            os.lowercase().contains("mac") ->
                // OSXEnvironmentPlugin can be re-instantiated cleanly for hot-plug rescans on
                // macOS without mutating JInput's static singleton.
                runCatching {
                    Class.forName("net.java.games.input.OSXEnvironmentPlugin")
                        .getDeclaredConstructor()
                        .newInstance() as ControllerEnvironment
                }.getOrElse { ControllerEnvironment.getDefaultEnvironment() }
            else -> ControllerEnvironment.getDefaultEnvironment()
        }
    }

    /** Wrappers are cached per underlying JInput controller instance. */
    private val wrappers = HashMap<Controller, JInputController>()
    private val rescanRequested = AtomicBoolean(false)
    private val inputTopologyTracker = InputDeviceTopologyTracker()
    private var nextRescanAllowedNanos = 0L
    private var lastEnumerationHadGameControllers: Boolean? = null

    /** Set when the native bootstrap could not make the native libraries available. */
    @Volatile
    private var nativeBootstrapFailed = false

    /** Last logged controller-name list; bounds the enumeration diagnostic to once (and on change). */
    @Volatile
    private var lastLoggedControllers: List<String>? = null

    /**
     * Synchronized because the focus router and the capture pump both call this at ~60 Hz
     * from different threads while a capture session is active: [wrappers] is a plain
     * [HashMap] (mutated below via getOrPut/retainAll) and
     * [ControllerEnvironment.getControllers] is a native call, neither of which tolerates
     * concurrent access. Holding the lock for the whole body also keeps the diagnostic
     * logging consistent with the controller set it describes.
     */
    override fun enumerate(): List<JInputController> {
        return synchronized(this) {
            if (inputTopologyTracker.changed(inputDeviceTopology()) ||
                lastEnumerationHadGameControllers == false
            ) {
                rescanRequested.set(true)
            }
            if (rescanRequested.compareAndSet(true, false)) {
                if (refreshCachedControllers()) {
                    wrappers.clear()
                } else {
                    // Do not lose a hot-plug or resume request merely because another
                    // caller refreshed within the cooldown window.
                    rescanRequested.set(true)
                }
            }
            // getControllers() returns a Controller[] (a snapshot array in 2.0.10).
            val controllers = currentEnvironment().controllers
            val gameControllers = selectGameplayControllers(controllers.asList())
            val result = ArrayList<JInputController>(gameControllers.size)
            val seen = HashSet<Controller>()
            for (controller in gameControllers) {
                seen.add(controller)
                result.add(
                    wrappers.getOrPut(controller) {
                        LiveJInputController(controller) { rescanRequested.set(true) }
                    }
                )
            }

            // Drop wrappers for controllers that were unplugged since the last tick.
            wrappers.keys.retainAll(seen)
            lastEnumerationHadGameControllers = result.isNotEmpty()

            // Diagnostic: log the detected set once (and whenever it changes) so "no
            // controllers detected" is distinguishable from "detected but unmapped" in a
            // single run.
            val names = controllers.map { it.name ?: "<unnamed>" }
            if (names != lastLoggedControllers) {
                lastLoggedControllers = names
                if (names.isEmpty() && nativeBootstrapFailed) {
                    logger.log(
                        Level.WARNING,
                        "JInput detected 0 controllers and the native library bootstrap failed; " +
                            "see the earlier WARNING for the cause. Controllers will not appear " +
                            "until the JInput native library is loadable."
                    )
                } else {
                    logger.log(Level.INFO, "JInput detected ${names.size} controller(s): $names")
                }
                // "Detected but unreadable" diagnostic: JInput enumerates controllers from
                // /dev/input/event* but cannot open them when this process lacks read
                // permission (open() fails with EACCES) — typically because the user is not
                // in the `input` group. JInput logs the per-device failures only to
                // java.util.logging internally, so without this probe the app would just
                // report "detected N controller(s)" while nothing works.
                if (names.isNotEmpty() && inputEventDevicesReadable() == false) {
                    logger.log(
                        Level.WARNING,
                        "Controllers were detected but no /dev/input/event* device is readable " +
                            "by this process (opening them fails with permission denied). " +
                            "Add your user to the 'input' group: sudo usermod -aG input \$USER, " +
                            "then log out and back in."
                    )
                }
            }

            result
        }
    }

    private fun refreshCachedControllers(): Boolean {
        val now = System.nanoTime()
        if (now < nextRescanAllowedNanos) return false
        nextRescanAllowedNanos = now + 2_000_000_000L
        val env = currentEnvironment()
        val osLower = System.getProperty("os.name").orEmpty().lowercase()
        if (osLower.contains("win") || osLower.contains("mac")) {
            return runCatching {
                environmentInstance = createPlatformEnvironment()
                true
            }.getOrElse { e ->
                logger.log(Level.WARNING, "JInput desktop controller rescan failed", e)
                false
            }
        }
        if (env !is LinuxEnvironmentPlugin) {
            return false
        }
        return try {
            val pluginClass = LinuxEnvironmentPlugin::class.java
            val devicesField = pluginClass.getDeclaredField("devices")
            devicesField.isAccessible = true
            @Suppress("UNCHECKED_CAST")
            val devices = devicesField.get(env) as MutableList<Any>
            for (device in devices.toList()) {
                device.javaClass.getMethod("close").apply { isAccessible = true }.invoke(device)
            }
            devices.clear()

            val enumerateMethod = pluginClass.getDeclaredMethod("enumerateControllers")
            enumerateMethod.isAccessible = true
            val controllers = enumerateMethod.invoke(env) as Array<*>
            val controllersField = pluginClass.getDeclaredField("controllers")
            controllersField.isAccessible = true
            controllersField.set(env, controllers)
            logger.info("JInput controller set changed or became unavailable; rescanning devices")
            true
        } catch (e: ReflectiveOperationException) {
            logger.log(
                Level.WARNING,
                "JInput controller poll failed and the device cache could not be refreshed",
                e,
            )
            false
        }
    }

    /**
     * JInput caches its Linux device list, so a newly connected controller cannot be
     * discovered unless an existing controller first fails a poll. Watching the input-node
     * names supplies the missing reconnect signal. Returning null keeps this inert on
     * non-Linux systems, where failed polls still drive the portable recovery path.
     */
    private fun inputDeviceTopology(): Set<String>? {
        return try {
            val inputDir = Path.of("/dev/input")
            if (!Files.isDirectory(inputDir)) return null
            Files.newDirectoryStream(inputDir).use { devices ->
                devices.mapNotNullTo(sortedSetOf()) { device ->
                    device.fileName.toString().takeIf { name ->
                        name.startsWith("event") || name.startsWith("js")
                    }
                }
            }
        } catch (t: Throwable) {
            null
        }
    }

    /**
     * Make the JInput native libraries loadable BEFORE the first [ControllerEnvironment]
     * access (see [environment]).
     *
     * JInput 2.0.10 ships its natives in the `natives-all` classifier jar (a plain
     * `implementation` dependency in `desktop/build.gradle.kts`) but does NOT extract
     * them from the classpath — there is no `NativeLibLoader` or equivalent in the jar.
     * Every platform plugin's `loadLibrary()` first checks the
     * [JINPUT_LIBRARYPATH_PROPERTY] system property and, when set, `System.load()`s
     * `<property>/<mapLibraryName(lib)>` (verified in the plugin bytecode). So: extract
     * the natives from the classpath to a temp dir and point the property at it.
     *
     * Best-effort: any failure is logged at WARNING and the environment is still created
     * afterwards — it may still find the native via `java.library.path` (e.g. when a
     * distribution installs libjinput into the system loader path), and the enumeration
     * diagnostic in [enumerate] will surface the resulting empty controller list.
     */
    private fun ensureJinputNatives() {
        if (!System.getProperty(JINPUT_LIBRARYPATH_PROPERTY).isNullOrBlank()) {
            // Already configured (e.g. by the launcher or a test) — trust it.
            return
        }
        try {
            val loader = JInputControllerSource::class.java.classLoader
            val dir: Path = Files.createTempDirectory("jinput-natives")
            var extracted = 0
            for (resource in JINPUT_NATIVE_RESOURCES) {
                loader.getResourceAsStream(resource)?.use { input ->
                    val target = dir.resolve(resource)
                    Files.copy(input, target, StandardCopyOption.REPLACE_EXISTING)
                    extracted++
                    // On modern JDKs (JDK 17+) on macOS, System.mapLibraryName("jinput-osx")
                    // returns "libjinput-osx.dylib" whereas the jinput-2.0.10 natives-all jar
                    // ships "libjinput-osx.jnilib". Mirror it under the .dylib name so
                    // OSXEnvironmentPlugin.loadLibrary("jinput-osx") succeeds on Apple Silicon
                    // and Intel macOS alike.
                    if (resource == "libjinput-osx.jnilib") {
                        Files.copy(target, dir.resolve("libjinput-osx.dylib"), StandardCopyOption.REPLACE_EXISTING)
                    }
                }
            }
            if (extracted == 0) {
                nativeBootstrapFailed = true
                logger.log(
                    Level.WARNING,
                    "JInput natives-all jar not found on the classpath (expected resources: " +
                        "$JINPUT_NATIVE_RESOURCES). Controllers will not be available unless " +
                        "the JInput native libraries are on java.library.path."
                )
            } else {
                System.setProperty(JINPUT_LIBRARYPATH_PROPERTY, dir.toString())
                logger.log(
                    Level.INFO,
                    "Extracted $extracted JInput native(s) to $dir; set $JINPUT_LIBRARYPATH_PROPERTY"
                )
            }
        } catch (t: Throwable) {
            nativeBootstrapFailed = true
            logger.log(Level.WARNING, "JInput native extraction failed: $t", t)
        }
    }

    /**
     * Best-effort readability probe for the "detected but unreadable" condition:
     * returns true if at least one `/dev/input/event*` device node is readable by this
     * process, false if event devices exist but NONE are readable, and null if the probe
     * cannot run (non-Linux platform, `/dev/input` missing, no event nodes, or any I/O
     * failure). Callers treat null as "unknown" and do not warn. [Files.isReadable]
     * evaluates the permission bits against the current uid/gid — the same check that
     * makes open() fail with EACCES — so it faithfully predicts JInput's open failures.
     */
    private fun inputEventDevicesReadable(): Boolean? {
        return try {
            val inputDir = Path.of("/dev/input")
            if (!Files.isDirectory(inputDir)) return null
            var found = false
            var anyReadable = false
            Files.newDirectoryStream(inputDir, "event*").use { devices ->
                for (device in devices) {
                    found = true
                    if (Files.isReadable(device)) {
                        anyReadable = true
                        break
                    }
                }
            }
            if (!found) null else anyReadable
        } catch (t: Throwable) {
            null
        }
    }
}

internal class InputDeviceTopologyTracker {
    private var previous: Set<String>? = null

    fun changed(current: Set<String>?): Boolean {
        if (current == null) return false
        val old = previous
        previous = current
        return old != null && old != current
    }
}

internal fun Controller.isGameController(): Boolean =
    type == Controller.Type.GAMEPAD || type == Controller.Type.STICK

internal fun steamInputControllerIndex(name: String): Int? {
    val prefix = "Microsoft X-Box 360 pad "
    if (!name.startsWith(prefix)) return null
    return name.removePrefix(prefix).toIntOrNull()?.takeIf { it >= 0 }
}

internal fun controllerDisplayName(name: String): String =
    steamInputControllerIndex(name)?.let { "Steam Input Controller ${it + 1}" } ?: name

internal fun selectGameplayControllers(controllers: List<Controller>): List<Controller> {
    val gameControllers = controllers.filter(Controller::isGameController)
    val steamInputControllers = gameControllers.filter {
        steamInputControllerIndex(it.name.orEmpty()) != null
    }
    return steamInputControllers.ifEmpty { gameControllers }
}

/**
 * Wraps one JInput [Controller], translating its components into the neutral
 * model on every [poll].
 *
 * JInput exposes no portable VID/PID, so the [DeviceSignature] identity combines
 * the controller name and JInput port. The visible name stays untouched so it
 * can also identify the same device when the native SDL player starts.
 */
internal class LiveJInputController(
    private val controller: Controller,
    private val onPollFailed: () -> Unit = {},
) : JInputController {

    private val controllerName =
        controller.name?.takeIf { it.isNotBlank() } ?: controller.javaClass.name
    override val id: String =
        "$controllerName:${controller.portType}:${controller.portNumber}"

    override val signature: DeviceSignature = DeviceSignature(
        descriptor = "jinput:$id",
        vendorId = 0,
        productId = 0,
        name = controllerName,
    )

    /**
     * Synchronized because the focus router and the capture pump can poll the same
     * controller instance from different threads at ~60 Hz while a capture session is
     * active; [Controller.poll] refreshes shared component state that must not be
     * read mid-refresh.
     */
    override fun poll(): JInputControllerState {
        return synchronized(this) {
            // JInput only refreshes Component.pollData when the owning controller is polled.
            // A failed poll means the device is unavailable, so expose a neutral state.
            if (!controller.poll()) {
                onPollFailed()
                return JInputControllerState(buttons = emptySet(), axes = emptyMap())
            }

            val buttons = LinkedHashSet<NeutralKey>()
            val axes = HashMap<NeutralAxis, Float>()

            // getComponents() returns a Component[] in 2.0.10; the component's identifier
            // (not its runtime class) tells us whether it is a button or an axis.
            for (component in controller.components) {
                when (val identifier = component.identifier) {
                    is Component.Identifier.Button -> {
                        val neutral = BUTTON_TO_NEUTRAL[identifier] ?: continue
                        // Button poll data is 0.0f (released) or 1.0f (pressed).
                        if (component.pollData > 0f) buttons.add(neutral)
                    }

                    is Component.Identifier.Axis -> {
                        if (identifier == Component.Identifier.Axis.POV) {
                            addPovButtons(component.pollData, buttons)
                        } else {
                            val neutral = AXIS_TO_NEUTRAL[identifier] ?: continue
                            axes[neutral] = if (neutral == NeutralAxis.LTRIGGER ||
                                neutral == NeutralAxis.RTRIGGER
                            ) {
                                AxisNormalizer.normalizeTrigger(
                                    rawValue = component.pollData,
                                    rangeMin = JINPUT_AXIS_MIN,
                                    rangeMax = JINPUT_AXIS_MAX,
                                    rangeFlat = component.deadZone,
                                )
                            } else {
                                AxisNormalizer.normalize(
                                    rawValue = component.pollData,
                                    rangeMin = JINPUT_AXIS_MIN,
                                    rangeMax = JINPUT_AXIS_MAX,
                                    rangeFlat = component.deadZone,
                                )
                            }
                        }
                    }
                }
            }

            JInputControllerState(buttons = buttons, axes = axes)
        }
    }

    private fun addPovButtons(value: Float, buttons: MutableSet<NeutralKey>) {
        when (value) {
            Component.POV.UP_LEFT -> {
                buttons.add(NeutralKey.DPAD_UP)
                buttons.add(NeutralKey.DPAD_LEFT)
            }
            Component.POV.UP -> buttons.add(NeutralKey.DPAD_UP)
            Component.POV.UP_RIGHT -> {
                buttons.add(NeutralKey.DPAD_UP)
                buttons.add(NeutralKey.DPAD_RIGHT)
            }
            Component.POV.RIGHT -> buttons.add(NeutralKey.DPAD_RIGHT)
            Component.POV.DOWN_RIGHT -> {
                buttons.add(NeutralKey.DPAD_DOWN)
                buttons.add(NeutralKey.DPAD_RIGHT)
            }
            Component.POV.DOWN -> buttons.add(NeutralKey.DPAD_DOWN)
            Component.POV.DOWN_LEFT -> {
                buttons.add(NeutralKey.DPAD_DOWN)
                buttons.add(NeutralKey.DPAD_LEFT)
            }
            Component.POV.LEFT -> buttons.add(NeutralKey.DPAD_LEFT)
        }
    }
}
