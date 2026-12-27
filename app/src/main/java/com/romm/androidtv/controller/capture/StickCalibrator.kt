package com.romm.androidtv.controller.capture

import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import com.romm.androidtv.controller.adapters.AndroidControllerInputProfiles
import com.romm.androidtv.controller.adapters.AndroidDeviceSignatureAdapter
import com.romm.androidtv.controller.config.Stick
import com.romm.androidtv.controller.model.ControllerMapping
import com.romm.androidtv.controller.model.LogicalControl
import com.romm.androidtv.controller.model.NeutralAxis
import com.romm.androidtv.controller.policy.AxisMappingPolicy
import com.romm.androidtv.controller.util.AxisNormalizer
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

/** Where a stick is, before any deadzone, and how much of its travel the device always ignores. */
data class StickReading(val x: Float = 0f, val y: Float = 0f, val flat: Float = 0f) {
    /** Distance from the center along the axis that is further out, which is what a deadzone is held against. */
    val offset: Float get() = max(abs(x), abs(y))
}

enum class StickMeasurement { IDLE, LETTING_GO, MEASURING, DONE, HELD, NOT_MOVED_YET }

data class StickCalibrationState(
    val deviceId: Int,
    val controllerKey: String,
    val controllerName: String,
    /** The sticks the controller has. */
    val sticks: Map<Stick, StickReading>,
    val selected: Stick,
    val measurement: StickMeasurement = StickMeasurement.IDLE,
)

/**
 * Reads one controller's sticks while the calibration screen is open.
 *
 * It takes that controller's motion events and every controller key before the Activity routes
 * them. Otherwise Android would turn a pushed stick into d-pad keys, and testing the stick would
 * move the focus. The d-pad of most controllers is a hat in the same motion events, so it is read
 * here too.
 */
class StickCalibrator(private val scope: CoroutineScope) {

    private class StickAxes(val x: InputDevice.MotionRange, val y: InputDevice.MotionRange)

    private val _state = MutableStateFlow<StickCalibrationState?>(null)

    /** Null while the calibration screen is closed. */
    val state: StateFlow<StickCalibrationState?> = _state.asStateFlow()

    private var axes: Map<Stick, StickAxes> = emptyMap()
    private var onStep: (Stick, Int) -> Unit = { _, _ -> }
    private var onMeasured: (Map<Stick, Float>) -> Boolean = { false }
    private var hat = 0 to 0
    private var backPressed = false
    private var sampled = false
    private var measuring: Job? = null

    /** The furthest each stick has been from its center in the measurement under way. */
    private val furthest = mutableMapOf<Stick, Float>()

    /**
     * Start reading [deviceId]. Does nothing when it has no stick.
     *
     * @param onStep the player moved the deadzone of a stick by a number of steps.
     * @param onMeasured the drift of each stick was measured; returns false if one was held.
     */
    fun open(
        deviceId: Int,
        onStep: (Stick, Int) -> Unit,
        onMeasured: (Map<Stick, Float>) -> Boolean,
    ) {
        val device = InputDevice.getDevice(deviceId) ?: return
        // A controller with a touchpad reports X and Y for that too, with a range of its own.
        val ranges = device.motionRanges
            .filter { it.source and InputDevice.SOURCE_CLASS_JOYSTICK != 0 }
            .associateBy { NeutralAxis.fromPlatform(it.axis) }
        val byControl = AxisMappingPolicy
            .resolve(ranges.keys.filterNotNull().toSet(), ControllerMapping.DEFAULT_AXES)
            .entries.associate { (axis, control) -> control to ranges.getValue(axis) }
        fun stick(x: LogicalControl, y: LogicalControl): StickAxes? {
            return StickAxes(byControl[x] ?: return null, byControl[y] ?: return null)
        }
        axes = buildMap {
            stick(LogicalControl.AXIS_LX, LogicalControl.AXIS_LY)?.let { put(Stick.LEFT, it) }
            stick(LogicalControl.AXIS_RX, LogicalControl.AXIS_RY)?.let { put(Stick.RIGHT, it) }
        }
        if (axes.isEmpty()) return

        this.onStep = onStep
        this.onMeasured = onMeasured
        hat = 0 to 0
        backPressed = false
        sampled = false
        _state.value = StickCalibrationState(
            deviceId = deviceId,
            controllerKey = AndroidDeviceSignatureAdapter.from(device).reconnectKey,
            controllerName = device.name,
            sticks = axes.mapValues { (_, axes) ->
                StickReading(flat = max(axes.x.flatFraction(device), axes.y.flatFraction(device)))
            },
            selected = axes.keys.first(),
        )
    }

    fun close() {
        measuring?.cancel()
        _state.value = null
    }

    fun select(stick: Stick) = _state.update { it?.copy(selected = stick) }

    /** Measure how far the sticks rest from their centers, once the player has let go of them. */
    fun measure() {
        if (measuring?.isActive == true || _state.value == null) return
        if (!sampled) {
            // A controller reports only changes, so a stick nobody has moved is not known to be centered.
            setMeasurement(StickMeasurement.NOT_MOVED_YET)
            return
        }
        measuring = scope.launch {
            setMeasurement(StickMeasurement.LETTING_GO)
            delay(LET_GO_MILLIS)
            furthest.clear()
            _state.value?.sticks?.forEach { (stick, reading) -> furthest[stick] = reading.offset }
            setMeasurement(StickMeasurement.MEASURING)
            delay(MEASURE_MILLIS)
            setMeasurement(if (onMeasured(furthest.toMap())) StickMeasurement.DONE else StickMeasurement.HELD)
        }
    }

    /** Called before the Activity's own routing. Returns true to consume the event, null to let it on. */
    fun onMotionEvent(event: MotionEvent): Boolean? {
        val open = _state.value ?: return null
        if (event.deviceId != open.deviceId) return null
        if (event.source and InputDevice.SOURCE_CLASS_JOYSTICK == 0) return null
        for (h in 0 until event.historySize) onSticks { event.getHistoricalAxisValue(it, h) }
        onSticks(event::getAxisValue)
        onHat(
            event.getAxisValue(MotionEvent.AXIS_HAT_X).roundToInt(),
            event.getAxisValue(MotionEvent.AXIS_HAT_Y).roundToInt(),
        )
        return true
    }

    /** Called before the Activity's own routing. Returns true to consume the event, null to let it on. */
    fun onKeyEvent(event: KeyEvent): Boolean? {
        if (_state.value == null) return null
        val down = event.action == KeyEvent.ACTION_DOWN
        when (event.keyCode) {
            KeyEvent.KEYCODE_DPAD_LEFT -> if (down) step(-1)
            KeyEvent.KEYCODE_DPAD_RIGHT -> if (down) step(1)
            KeyEvent.KEYCODE_DPAD_UP -> if (down) select(-1)
            KeyEvent.KEYCODE_DPAD_DOWN -> if (down) select(1)
            KeyEvent.KEYCODE_DPAD_CENTER,
            KeyEvent.KEYCODE_ENTER,
            KeyEvent.KEYCODE_BUTTON_A,
            -> if (down && event.repeatCount == 0) measure()
            KeyEvent.KEYCODE_BACK,
            KeyEvent.KEYCODE_BUTTON_B,
            -> if (down) {
                backPressed = true
            } else if (backPressed) {
                close()
            }
            else -> return if (KeyEvent.isGamepadButton(event.keyCode)) true else null
        }
        return true
    }

    private fun onSticks(value: (axis: Int) -> Float) {
        sampled = true
        _state.update { state ->
            state?.copy(
                sticks = state.sticks.mapValues { (stick, reading) ->
                    val axes = axes.getValue(stick)
                    reading.copy(x = axes.x.normalize(value(axes.x.axis)), y = axes.y.normalize(value(axes.y.axis)))
                },
            )
        }
        _state.value?.sticks?.forEach { (stick, reading) ->
            furthest[stick] = max(furthest[stick] ?: 0f, reading.offset)
        }
    }

    private fun onHat(x: Int, y: Int) {
        val (oldX, oldY) = hat
        hat = x to y
        if (x != oldX && x != 0) step(x)
        if (y != oldY && y != 0) select(y)
    }

    private fun step(steps: Int) {
        _state.value?.let { onStep(it.selected, steps) }
    }

    private fun select(direction: Int) {
        val state = _state.value ?: return
        val sticks = state.sticks.keys.toList()
        select(sticks[(sticks.indexOf(state.selected) + direction).coerceIn(sticks.indices)])
    }

    private fun setMeasurement(measurement: StickMeasurement) =
        _state.update { it?.copy(measurement = measurement) }

    private fun InputDevice.MotionRange.normalize(raw: Float): Float =
        AxisNormalizer.normalize(raw, min, max, rangeFlat = 0f)

    private fun InputDevice.MotionRange.flatFraction(device: InputDevice): Float = max(
        if (range > 0f) flat / (range / 2f) else 0f,
        AndroidControllerInputProfiles.minimumDeadzone(device.vendorId, device.productId, axis),
    )

    private companion object {
        const val LET_GO_MILLIS = 1_000L
        const val MEASURE_MILLIS = 3_000L
    }
}
