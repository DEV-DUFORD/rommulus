package com.romm.androidtv.controller.capture

import android.hardware.input.InputManager
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import com.romm.androidtv.controller.adapters.AndroidControllerInputProfiles
import com.romm.androidtv.controller.adapters.joystickMotionRanges
import com.romm.androidtv.controller.config.PhysicalBinding
import com.romm.androidtv.controller.policy.SourceFilterPolicy
import com.romm.androidtv.controller.util.AxisNormalizer
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlin.math.abs

/**
 * Immutable capture lifecycle exposed to the controller-settings UI.
 *
 * The coordinator is a one-shot state machine: `beginCapture` starts an
 * "awaiting neutral" phase, then moves to `Capturing` once every observed
 * button and axis is neutral, then emits exactly one terminal state
 * (`Result`, `Cancelled`, `TimedOut` or `NoDeviceAssigned`).
 *
 * @see ControllerBindingCaptureCoordinator
 */
sealed interface ControllerBindingCaptureState {
    /** No capture in progress. */
    data object Idle : ControllerBindingCaptureState

    /** Waiting for all gamepad buttons/axes to return to neutral. */
    data object AwaitingNeutral : ControllerBindingCaptureState

    /** Neutral, waiting for the first qualifying input. */
    data object Capturing : ControllerBindingCaptureState

    /** A binding was captured. Terminal. */
    data class Result(val binding: PhysicalBinding) : ControllerBindingCaptureState

    /** Capture cancelled (Back, disconnect, stop, tab change). Terminal. */
    data object Cancelled : ControllerBindingCaptureState

    /** No qualifying input within the timeout. Terminal; nothing saved. */
    data object TimedOut : ControllerBindingCaptureState

    /** No real controller is connected. Terminal. */
    data object NoDeviceAssigned : ControllerBindingCaptureState
}

/**
 * Captures a raw controller input for a single player port, following the
 * CONTROLLER_SETTINGS.md "Capture dialog" rules:
 *
 * 1. Capture begins only after all buttons/axes are neutral (so the press that
 *    opened the row does not become the binding).
 * 2. The first new gamepad `ACTION_DOWN` from any eligible physical device is accepted
 *    as a [PhysicalBinding.Key] for digital targets.
 * 3. Axis capture requires the axis to first be observed below
 *    [NEUTRAL_THRESHOLD], then cross [ENTER_THRESHOLD] in either direction.
 * 4. Repeats, TV-remote/keyboard/mouse devices, and noisy axes that never
 *    return to neutral are ignored.
 * 5/6. Triggers capture as unidirectional [PhysicalBinding.Axis]; sticks
 *    capture as [PhysicalBinding.Axis] (analog) or [PhysicalBinding.AxisDirection]
 *    (digital).
 * 8. Capture cancels on explicit cancel, device disconnect, or activity stop.
 * 9. Capturing times out after [DEFAULT_TIMEOUT_MILLIS] with no qualifying input.
 * 10. Only `SOURCE_GAMEPAD`/`SOURCE_JOYSTICK` devices are accepted.
 *
 * State is exposed as a [StateFlow] mirroring
 * `ControllerEventRouter.slotsFlow`. The Activity wires the not-yet-wired
 * `onKeyEvent`/`onMotionEvent` before its own dispatch path, and wires
 * disconnect handling to the router's `InputDeviceListener` via
 * [onInputDeviceRemoved]/[onDeviceRemoved].
 */
class ControllerBindingCaptureCoordinator(
    private val scope: CoroutineScope,
    private val timeoutMillis: Long = DEFAULT_TIMEOUT_MILLIS,
    private val sourceProvider: (Int) -> Int = { InputDevice.getDevice(it)?.sources ?: 0 },
) : InputManager.InputDeviceListener {

    private val _state = MutableStateFlow<ControllerBindingCaptureState>(
        ControllerBindingCaptureState.Idle
    )
    val state: StateFlow<ControllerBindingCaptureState> = _state.asStateFlow()

    private val eligibleDeviceIds = mutableSetOf<Int>()
    private var target: CaptureTarget = CaptureTarget.Digital

    /**
     * True once a key press has been observed during a capture target that
     * accepts keys. When set, axis deflections are ignored so the intended key
     * press takes priority.
     */
    private var keyPressedDuringCapture = false

    /** Device/key pairs currently held down across eligible devices (for neutral gating). */
    private val pressedKeys = mutableSetOf<Pair<Int, Int>>()

    /** Last observed normalized value per device/axis pair. */
    private val axisValues = mutableMapOf<Pair<Int, Int>, Float>()

    /** Axes that have been observed below [NEUTRAL_THRESHOLD] at least once. */
    private val axisSeenNeutral = mutableSetOf<Pair<Int, Int>>()

    private var timeoutJob: Job? = null

    /** Whether a capture session is currently active (pre- or post-neutral). */
    private val isActive: Boolean
        get() = _state.value is ControllerBindingCaptureState.AwaitingNeutral ||
            _state.value == ControllerBindingCaptureState.Capturing

    /**
     * Begin capturing a binding for [slotIndex] (0..3).
     *
     * @param deviceId the InputDevice id assigned to the selected effective
     *   player port, or null if no controller is connected there.
     * @param target digital or analog capture mode.
     */
    @Suppress("UNUSED_PARAMETER") // slotIndex reserved for caller-facing diagnostics
    fun beginCapture(slotIndex: Int, deviceId: Int?, target: CaptureTarget) {
        beginCapture(
            slotIndex = slotIndex,
            deviceIds = setOfNotNull(deviceId),
            target = target,
        )
    }

    /**
     * Begin capture across every connected physical gamepad. The first qualifying
     * input wins; TV remotes and Android virtual gamepads must be excluded by the caller.
     */
    @Suppress("UNUSED_PARAMETER")
    fun beginCapture(slotIndex: Int, deviceIds: Set<Int>, target: CaptureTarget) {
        cancelInternal()
        eligibleDeviceIds += deviceIds.filter { isGamepadSource(sourceProvider(it)) }
        if (eligibleDeviceIds.isEmpty()) {
            _state.value = ControllerBindingCaptureState.NoDeviceAssigned
            return
        }
        this.target = target
        pressedKeys.clear()
        axisValues.clear()
        axisSeenNeutral.clear()
        keyPressedDuringCapture = false
        _state.value = ControllerBindingCaptureState.AwaitingNeutral
        // The row-opening ACTION_DOWN has already passed through Activity dispatch.
        // Arm on the next coroutine turn when no eligible-device input was observed;
        // this avoids requiring an unrelated controller to be pressed twice.
        scope.launch { checkNeutralAndAdvance() }
        startTimeout()
    }

    /**
     * Cancel capture explicitly (remote Back, tab change, activity stop).
     * Emits [ControllerBindingCaptureState.Cancelled].
     */
    fun cancel() {
        cancelInternal()
        _state.value = ControllerBindingCaptureState.Cancelled
    }

    /**
     * Notify the coordinator that a device disconnected. The caller wires this
     * to the router's `InputDeviceListener` removal path (see
     * `ControllerEventRouter.onInputDeviceRemoved`). Cancels an in-progress
     * capture for that device.
     */
    fun onDeviceRemoved(deviceId: Int) {
        if (!eligibleDeviceIds.remove(deviceId)) return
        pressedKeys.removeAll { (heldDeviceId, _) -> heldDeviceId == deviceId }
        axisValues.keys.removeAll { (axisDeviceId, _) -> axisDeviceId == deviceId }
        axisSeenNeutral.removeAll { (axisDeviceId, _) -> axisDeviceId == deviceId }
        if (eligibleDeviceIds.isEmpty() && isActive) {
            cancel()
        }
    }

    override fun onInputDeviceAdded(deviceId: Int) = Unit
    override fun onInputDeviceChanged(deviceId: Int) = Unit
    override fun onInputDeviceRemoved(deviceId: Int) = onDeviceRemoved(deviceId)

    /**
     * Entry point called by the Activity's `dispatchKeyEvent` BEFORE its normal
     * routing. Returns `true` to consume the event, or `null` to let the
     * existing routing continue.
     */
    fun onKeyEvent(event: KeyEvent): Boolean? {
        return onKeySample(event.deviceId, event.action, event.keyCode, event.repeatCount)
    }

    /**
     * Entry point called by the Activity's `dispatchGenericMotionEvent` BEFORE
     * its normal routing. Returns `true` to consume, `null` to continue.
     */
    fun onMotionEvent(event: MotionEvent): Boolean? {
        val deviceId = event.deviceId
        if (deviceId !in eligibleDeviceIds) return null
        if (!isGamepadSource(sourceProvider(deviceId))) return null

        val device = InputDevice.getDevice(deviceId)
        val ranges = device?.joystickMotionRanges().orEmpty()
        for (h in 0 until event.historySize) {
            onAxisSamples(
                deviceId,
                ranges.map { range ->
                    range.axis to normalizeCaptureAxis(
                        range.axis,
                        event.getHistoricalAxisValue(range.axis, h),
                        range.min,
                        range.max,
                        range.flat,
                        device?.vendorId ?: 0,
                        device?.productId ?: 0,
                    )
                },
            )
        }
        onAxisSamples(
            deviceId,
            ranges.map { range ->
                range.axis to normalizeCaptureAxis(
                    range.axis,
                    event.getAxisValue(range.axis),
                    range.min,
                    range.max,
                    range.flat,
                    device?.vendorId ?: 0,
                    device?.productId ?: 0,
                )
            },
        )
        return true
    }

    /**
     * Pure batch-axis-sample seam. [onMotionEvent] delegates here for each
     * history sample and the current event, feeding every device axis together.
     *
     * Neutral gating is preserved: every sample is recorded so
     * [checkNeutralAndAdvance] and the noisy-axis guard see current state.
     * For analog targets (and single-axis sample sets) each axis is forwarded
     * to [onAxisSample], preserving the existing "first axis that crosses the
     * enter threshold wins" behavior.
     *
     * For digital targets with more than one axis in the sample, a dominant-axis
     * selection is applied instead: among the axes that have returned to neutral
     * and now cross [ENTER_THRESHOLD], only the one with the largest |value| is
     * captured. This guarantees a stick deflection is attributed to its dominant
     * axis (e.g. a right push on a non-standard Xbox layout attributes to AXIS_Z,
     * not an incidental AXIS_RZ component), so two directions can never share a
     * captured (axis, polarity) key.
     */
    internal fun onAxisSamples(deviceId: Int, samples: List<Pair<Int, Float>>): Boolean? {
        if (!isActive) return null
        if (deviceId !in eligibleDeviceIds) return null
        if (!isGamepadSource(sourceProvider(deviceId))) return null

        // Record every sample so neutral-gating / checkNeutralAndAdvance see it.
        for ((axis, value) in samples) {
            val deviceAxis = deviceId to axis
            axisValues[deviceAxis] = value
            if (abs(value) < NEUTRAL_THRESHOLD) axisSeenNeutral.add(deviceAxis)
        }

        if (_state.value == ControllerBindingCaptureState.AwaitingNeutral) {
            checkNeutralAndAdvance()
            return true
        }

        // Capturing phase.
        if (target != CaptureTarget.Digital || samples.size <= 1) {
            for ((axis, value) in samples) {
                onAxisSample(deviceId, axis, value)
            }
            return true
        }

        // Digital multi-axis: capture only the dominant qualifying deflection.
        // A prior/armed key press takes priority over a stick deflection so a
        // button row is never silently captured by a stick (see onAxisSample).
        if (keyPressedDuringCapture) return true
        val dominant = samples
            .filter { (axis, value) ->
                (deviceId to axis) in axisSeenNeutral && abs(value) >= ENTER_THRESHOLD
            }
            .maxByOrNull { abs(it.second) }
        if (dominant != null) {
            val (axis, value) = dominant
            finishWith(
                PhysicalBinding.AxisDirection(
                    axis = axis,
                    polarity = if (value > 0f) 1 else -1,
                ),
            )
        }
        return true
    }

    /**
     * Pure key-sample seam (extracted so the state machine is unit-testable
     * without a real [KeyEvent]). [onKeyEvent] delegates here after parsing.
     */
    internal fun onKeySample(deviceId: Int, action: Int, keyCode: Int, repeatCount: Int = 0): Boolean? {
        if (!isActive) return null
        if (deviceId !in eligibleDeviceIds) return null
        if (!isGamepadSource(sourceProvider(deviceId))) return null
        if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) return null

        if (_state.value == ControllerBindingCaptureState.AwaitingNeutral) {
            when (action) {
                KeyEvent.ACTION_DOWN -> {
                    if (repeatCount == 0) {
                        pressedKeys.add(deviceId to keyCode)
                        // An armed button press indicates the user intends a button;
                        // stick deflections must not capture this button row instead.
                        if (target.acceptsKeys) keyPressedDuringCapture = true
                    }
                    // A held button keeps us non-neutral; never capture it here.
                    return true
                }
                KeyEvent.ACTION_UP -> {
                    pressedKeys.remove(deviceId to keyCode)
                    checkNeutralAndAdvance()
                    return true
                }
            }
        }

        // Capturing phase.
        if (action == KeyEvent.ACTION_DOWN && repeatCount == 0 && target.acceptsKeys) {
            finishWith(PhysicalBinding.Key(keyCode))
        }
        return true
    }

    /**
     * Pure axis-sample seam (extracted so the state machine is unit-testable
     * without a real [MotionEvent]). [onMotionEvent] delegates here for each
     * axis sample (current and historical).
     */
    internal fun onAxisSample(deviceId: Int, axis: Int, value: Float): Boolean? {
        if (!isActive) return null
        if (deviceId !in eligibleDeviceIds) return null
        if (!isGamepadSource(sourceProvider(deviceId))) return null

        val deviceAxis = deviceId to axis
        axisValues[deviceAxis] = value
        if (abs(value) < NEUTRAL_THRESHOLD) axisSeenNeutral.add(deviceAxis)

        if (_state.value == ControllerBindingCaptureState.AwaitingNeutral) {
            checkNeutralAndAdvance()
            return true
        }

        // Capturing phase.
        if (deviceAxis !in axisSeenNeutral) return true // noisy axis that never returned to neutral
        if (abs(value) < ENTER_THRESHOLD) return true // not yet crossing the enter threshold

        // Digital (button-row) targets: once a key press has been observed during
        // the capture, the user intends to press a button, so a stick deflection
        // must not silently capture the row. Stick-to-button binding is still
        // allowed when no key press has been seen (see digitalStickPolarity).
        if (target.acceptsKeys && keyPressedDuringCapture) return true

        val binding = when (target) {
            CaptureTarget.Analog, CaptureTarget.Trigger -> PhysicalBinding.Axis(axis)
            CaptureTarget.Digital -> PhysicalBinding.AxisDirection(
                axis = axis,
                polarity = if (value > 0f) 1 else -1
            )
        }
        finishWith(binding)
        return true
    }

    private fun finishWith(binding: PhysicalBinding) {
        _state.value = ControllerBindingCaptureState.Result(binding)
        cancelInternal()
    }

    /** Transition [AwaitingNeutral] -> [Capturing] once every button/axis is neutral. */
    private fun checkNeutralAndAdvance() {
        if (_state.value != ControllerBindingCaptureState.AwaitingNeutral) return
        if (pressedKeys.isNotEmpty()) return
        if (axisValues.values.any { abs(it) >= NEUTRAL_THRESHOLD }) return
        _state.value = ControllerBindingCaptureState.Capturing
    }

    private fun startTimeout() {
        timeoutJob = scope.launch {
            delay(timeoutMillis)
            if (isActive) {
                cancelInternal()
                _state.value = ControllerBindingCaptureState.TimedOut
            }
        }
    }

    private fun cancelInternal() {
        timeoutJob?.cancel()
        timeoutJob = null
        eligibleDeviceIds.clear()
        pressedKeys.clear()
        axisValues.clear()
        axisSeenNeutral.clear()
    }

    /**
     * MotionEvent trigger ranges are not uniform: some devices rest at zero,
     * while others rest at -1. Normalize them before neutral gating so L2/R2
     * can always arm and capture. Stick axes retain their signed normalization.
     */
    private fun normalizeCaptureAxis(
        axis: Int,
        rawValue: Float,
        min: Float,
        max: Float,
        flat: Float,
        vendorId: Int,
        productId: Int,
    ): Float {
        val normalized = if (axis in TRIGGER_AXES) {
            AxisNormalizer.normalizeTrigger(rawValue, min, max, flat)
        } else {
            AxisNormalizer.normalize(rawValue, min, max, flat)
        }
        return AndroidControllerInputProfiles.applyDeadzone(
            vendorId = vendorId,
            productId = productId,
            axis = axis,
            normalizedValue = normalized,
        )
    }

    /**
     * True only for real gamepad/joystick devices (rule 10). Delegates the
     * controller classification to the codebase-wide [SourceFilterPolicy]
     * (consistent with `ControllerEventRouter`) and additionally requires the
     * strict GAMEPAD/JOYSTICK bit, because `SourceFilterPolicy.isControllerSource`
     * also accepts DPAD-only devices (TV remotes), which capture must exclude
     * per rule 10 — the unit tests assert that DPAD-only remotes are rejected.
     * `sourceProvider` stays injectable so tests can drive source masks directly.
     */
    private fun isGamepadSource(sources: Int): Boolean =
        SourceFilterPolicy.isControllerSource(sources) &&
            ((sources and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
                (sources and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)

    private val CaptureTarget.acceptsKeys: Boolean
        get() = this == CaptureTarget.Digital || this == CaptureTarget.Trigger

    companion object {
        /** Axis magnitude at or below which the axis counts as "neutral". */
        const val NEUTRAL_THRESHOLD = 0.25f

        /** Axis magnitude that must be crossed (after neutral) to accept it. */
        const val ENTER_THRESHOLD = 0.65f

        /** Spec-mandated 15 s timeout for a capture session. */
        const val DEFAULT_TIMEOUT_MILLIS = 15_000L

        const val SOURCE_GAMEPAD = InputDevice.SOURCE_GAMEPAD
        const val SOURCE_JOYSTICK = InputDevice.SOURCE_JOYSTICK

        private val TRIGGER_AXES = setOf(
            MotionEvent.AXIS_LTRIGGER,
            MotionEvent.AXIS_RTRIGGER,
            MotionEvent.AXIS_BRAKE,
            MotionEvent.AXIS_GAS,
        )
    }
}
