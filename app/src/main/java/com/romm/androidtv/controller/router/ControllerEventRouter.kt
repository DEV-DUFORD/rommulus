package com.romm.androidtv.controller.router

import android.hardware.input.InputManager
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import com.romm.androidtv.controller.adapters.AndroidControllerInputProfiles
import com.romm.androidtv.controller.adapters.AndroidDeviceSignatureAdapter
import com.romm.androidtv.controller.config.StickDeadzones
import com.romm.androidtv.controller.config.withStickDeadzones
import com.romm.androidtv.controller.isAndroidTvVirtualController
import com.romm.androidtv.controller.model.*
import com.romm.androidtv.controller.policy.AxisMappingPolicy
import com.romm.androidtv.controller.policy.EventConsumptionPolicy
import com.romm.androidtv.controller.policy.RemoteSlotPolicy
import com.romm.androidtv.controller.policy.SlotAssignmentPolicy
import com.romm.androidtv.controller.policy.SourceFilterPolicy
import com.romm.androidtv.controller.policy.SourceMask
import com.romm.androidtv.controller.util.AxisNormalizer
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * Lifecycle-aware controller event router.
 *
 * Responsibilities:
 * 1. Observes [android.hardware.input.InputManager.InputDeviceListener] for connect/disconnect.
 * 2. Filters SOURCE_GAMEPAD, SOURCE_JOYSTICK, and SOURCE_DPAD (controller-originated).
 * 3. Captures KeyEvent button transitions and MotionEvent axes/hat switches.
 * 4. Normalizes MotionRange values, applies deadzones/inversion/trigger normalization.
 * 5. Maintains exactly four browser-facing [ControllerSlot]s.
 * 6. Produces a [StateFlow] of slot states for Compose UI consumption.
 * 7. Enumerates already-connected controllers on startup and lifecycle resume.
 *
 * Persistence is supplied by the activity through stable reconnect keys; live
 * Android device IDs remain scoped to this router instance.
 */
class ControllerEventRouter : android.hardware.input.InputManager.InputDeviceListener {
    /** Current four-slot browser contract, exposed as StateFlow. */
    private val _slotsFlow = MutableStateFlow(ControllerSlot.createAllSlots())
    val slotsFlow: StateFlow<List<ControllerSlot>> = _slotsFlow.asStateFlow()

    private val _physicalInputActivity = MutableSharedFlow<Int>(extraBufferCapacity = 8)
    val physicalInputActivity: SharedFlow<Int> = _physicalInputActivity.asSharedFlow()

    private val _pauseMenuRequests = MutableSharedFlow<Int>(extraBufferCapacity = 8)
    /** Emits a slot index once when that controller newly holds its pause-menu combination. */
    val pauseMenuRequests: SharedFlow<Int> = _pauseMenuRequests.asSharedFlow()

    /** Whether the router is actively capturing events. */
    private var isActive = false

    /** Session-level device ID -> slot index assignment map. */
    private val deviceIdToSlotIndex = mutableMapOf<Int, Int>()

    /** Currently pressed keyCodes per device ID (for incremental snapshot building). */
    private val pressedKeysPerDevice = mutableMapOf<Int, MutableSet<Int>>()

    /** Hat-derived D-pad keyCodes per device ID, tracked separately from key events. */
    private val hatDpadKeysPerDevice = mutableMapOf<Int, MutableSet<Int>>()

    /** Current axis values per device ID. */
    private val axisValuesPerDevice = mutableMapOf<Int, MutableMap<Int, Float>>()

    /** Whether a device's configured pause combination was pressed on the prior rebuild. */
    private val pauseCombinationPressedPerDevice = mutableMapOf<Int, Boolean>()

    /** Capability-resolved physical-to-logical axes per device ID. */
    private val resolvedAxesPerDevice = mutableMapOf<Int, Map<Int, LogicalControl>>()

    /** Device signatures observed this session. */
    private val deviceIdToSignature = mutableMapOf<Int, DeviceSignature>()

    /** Preferred reconnect key per player port, retained across STOP/START cycles. */
    private var preferredSlotReconnectKeys: List<String?> = List(ControllerSlot.SLOT_COUNT) { null }

    /** Chosen stick deadzones by the controller's reconnect key. */
    private var stickDeadzones: Map<String, StickDeadzones> = emptyMap()

    private val virtualRemoteDeviceId = Int.MIN_VALUE

    /**
     * Returns the physical Android device assigned to an effective player slot.
     * Virtual TV-remote reservations are intentionally excluded from remapping.
     */
    fun connectedDeviceIdForSlot(slotIndex: Int): Int? {
        return physicalDeviceIdForEffectiveSlot(
            slotIndex = slotIndex,
            deviceSlots = deviceIdToSlotIndex,
            deviceSignatures = deviceIdToSignature,
            virtualRemoteDeviceId = virtualRemoteDeviceId,
        )
    }

    /** Connected physical gamepads in effective player order, excluding TV system devices. */
    fun connectedPhysicalDeviceIds(): List<Int> = physicalDeviceIds(
        deviceSlots = deviceIdToSlotIndex,
        deviceSignatures = deviceIdToSignature,
        virtualRemoteDeviceId = virtualRemoteDeviceId,
    )

    /** All connected physical gamepads and their current player slot, if assigned. */
    fun connectedPhysicalDeviceAssignments(): List<Pair<Int, Int?>> =
        deviceIdToSignature.keys
            .asSequence()
            .filter { deviceId ->
                deviceId != virtualRemoteDeviceId &&
                    !deviceIdToSignature[deviceId].isAndroidTvVirtualController()
            }
            .sortedWith(
                compareBy<Int> { deviceId -> deviceIdToSlotIndex[deviceId] ?: Int.MAX_VALUE }
                    .thenBy { it },
            )
            .map { deviceId -> deviceId to deviceIdToSlotIndex[deviceId] }
            .toList()

    /** Current physical Android device IDs by player port; -1 marks an empty port. */
    fun assignedPhysicalDeviceIds(): IntArray =
        IntArray(ControllerSlot.SLOT_COUNT) { slotIndex ->
            deviceIdToSlotIndex.entries
                .firstOrNull { (deviceId, assignedSlot) ->
                    assignedSlot == slotIndex &&
                        deviceId != virtualRemoteDeviceId &&
                        !deviceIdToSignature[deviceId].isAndroidTvVirtualController()
                }
                ?.key
                ?: -1
        }

    /**
     * Assign a connected physical controller to a player port, or leave that port empty.
     * A displaced controller remains connected and available in the controller picker.
     */
    fun assignControllerToSlot(slotIndex: Int, deviceId: Int?): Boolean {
        val result = applyControllerPortAssignment(
            slots = _slotsFlow.value,
            deviceSlots = deviceIdToSlotIndex,
            deviceSignatures = deviceIdToSignature,
            slotIndex = slotIndex,
            deviceId = deviceId,
            virtualRemoteDeviceId = virtualRemoteDeviceId,
        ) ?: return false

        deviceIdToSlotIndex.clear()
        deviceIdToSlotIndex.putAll(result.deviceSlots)
        preferredSlotReconnectKeys = result.slots.indices.map { assignedSlot ->
            result.deviceSlots.entries
                .firstOrNull { (assignedDeviceId, slot) ->
                    slot == assignedSlot &&
                        assignedDeviceId != virtualRemoteDeviceId &&
                        !deviceIdToSignature[assignedDeviceId].isAndroidTvVirtualController()
                }
                ?.key
                ?.let(deviceIdToSignature::get)
                ?.reconnectKey
        }
        pauseCombinationPressedPerDevice.keys.forEach { pauseCombinationPressedPerDevice[it] = false }

        val updatedSlots = result.slots.toMutableList()
        if (deviceId != null) {
            val device = InputDevice.getDevice(deviceId)
            if (device != null) {
                resolvedAxesPerDevice[deviceId] = resolveAxes(device, updatedSlots[slotIndex].mapping)
            }
            updatedSlots[slotIndex] = updatedSlots[slotIndex].updateSnapshot(
                snapshotForDevice(deviceId, updatedSlots[slotIndex].mapping),
            )
        }
        emitIfChanged(updatedSlots)
        return true
    }

    /** Seeds durable player-port preferences before connected devices are enumerated. */
    fun restorePreferredSlotAssignments(reconnectKeys: List<String?>) {
        preferredSlotReconnectKeys = List(ControllerSlot.SLOT_COUNT) { slotIndex ->
            reconnectKeys.getOrNull(slotIndex)
        }
        restoreManualSlotAssignments()
    }

    /** Stable player-port preferences suitable for durable storage. */
    fun preferredSlotReconnectKeys(): List<String?> {
        val currentAssignments = durablePreferredReconnectKeys(
            storedReconnectKeys = preferredSlotReconnectKeys,
            deviceSlots = deviceIdToSlotIndex,
            deviceSignatures = deviceIdToSignature,
            virtualRemoteDeviceId = virtualRemoteDeviceId,
        )
        preferredSlotReconnectKeys = currentAssignments
        return currentAssignments
    }

    /** Notify settings UI which assigned physical controller produced an input event. */
    fun recordPhysicalInputActivity(deviceId: Int) {
        if (deviceIdToSlotIndex.containsKey(deviceId) &&
            !deviceIdToSignature[deviceId].isAndroidTvVirtualController()
        ) {
            _physicalInputActivity.tryEmit(deviceId)
        }
    }

    /**
     * Releases live input while preserving connected devices and their mappings.
     * Pausing stops normal event routing, so this prevents the key-up events for
     * a pause shortcut from being missed and leaving core buttons stuck on resume.
     */
    fun releaseAllInputs() {
        pressedKeysPerDevice.values.forEach { it.clear() }
        hatDpadKeysPerDevice.values.forEach { it.clear() }
        axisValuesPerDevice.values.forEach { it.clear() }
        pauseCombinationPressedPerDevice.keys.forEach { pauseCombinationPressedPerDevice[it] = false }
        for (slotIndex in _slotsFlow.value.indices) {
            updateSlot(slotIndex) { it.updateSnapshot(GamepadSnapshot.EMPTY) }
        }
    }

    /**
     * Enumerate already-connected input devices and assign controllers.
     * Must be called after registerInputDeviceListener() to catch devices
     * that were connected before the listener was registered, and on lifecycle
     * resume (onStart) when deactivate() cleared device mappings.
     *
     * @param inputManager unused (retained for API compatibility; uses static InputDevice.getDeviceIds())
     */
    @Suppress("UNUSED_PARAMETER")
    fun enumerateExistingDevices(inputManager: InputManager) {
        // InputManager.inputDevices is not a public API; use InputDevice.getDeviceIds() instead.
        val deviceIds = android.view.InputDevice.getDeviceIds()
        for (deviceId in deviceIds) {
            // Skip if we're already tracking this device (prevents double-assignment)
            if (deviceIdToSignature.containsKey(deviceId)) continue
            onInputDeviceAdded(deviceId)
        }
        restoreManualSlotAssignments()
    }

    // ---- Lifecycle management ----

    /**
     * Register with a lifecycle owner. Router activates on STARTED, deactivates on STOPPED.
     * On deactivation, all assigned slots emit neutral (EMPTY) snapshots to prevent stuck inputs.
     * On STARTED, already-connected controllers are re-enumerated and reassigned.
     */
    fun attachLifecycle(owner: LifecycleOwner) {
        owner.lifecycle.addObserver(object : DefaultLifecycleObserver {
            override fun onStart(owner: LifecycleOwner) {
                isActive = true
            }

            override fun onStop(owner: LifecycleOwner) {
                deactivate()
            }
        })
    }

    /**
     * Register with a raw lifecycle object (for testing).
     */
    fun setActive(active: Boolean) {
        if (active) {
            isActive = true
        } else {
            deactivate()
        }
    }

    /**
     * Deactivate the router: clear per-device state, emit neutral snapshots
     * for all assigned slots, and remove device-to-slot mappings.
     */
    private fun deactivate() {
        isActive = false

        // Emit neutral snapshots for all currently-connected slots
        val currentSlots = _slotsFlow.value
        val clearedSlots = RemoteSlotPolicy.removeRemoteReservation(
            SlotAssignmentPolicy.clearAllSlots(currentSlots)
        )
        _slotsFlow.value = clearedSlots

        // Clear per-device state
        pressedKeysPerDevice.clear()
        hatDpadKeysPerDevice.clear()
        axisValuesPerDevice.clear()
        pauseCombinationPressedPerDevice.clear()
        resolvedAxesPerDevice.clear()
        deviceIdToSlotIndex.clear()
        deviceIdToSignature.clear()
    }

    // ---- InputDeviceListener callbacks ----

    override fun onInputDeviceAdded(deviceId: Int) {
        val device = InputDevice.getDevice(deviceId) ?: return

        val sources = device.sources
        if (!SourceFilterPolicy.isControllerSource(sourceMaskFromAndroid(sources))) return
        if (isTvRemoteByAxes(device, sources)) return

        val signature = AndroidDeviceSignatureAdapter.from(device)
        // Android TV exposes helpers such as "virtual-search" with GAMEPAD/JOYSTICK
        // capabilities. They are not playable controllers and must not consume a
        // player slot, otherwise Player 1 mappings are installed on the virtual
        // device while the first physical controller remains on the default map.
        if (signature.isAndroidTvVirtualController()) return

        deviceIdToSignature[deviceId] = signature
        pressedKeysPerDevice[deviceId] = mutableSetOf()
        hatDpadKeysPerDevice[deviceId] = mutableSetOf()
        axisValuesPerDevice[deviceId] = mutableMapOf()
        pauseCombinationPressedPerDevice[deviceId] = false

        // Assign to slot using deterministic policy
        assignDeviceToSlot(deviceId, signature)
        val slotIndex = deviceIdToSlotIndex[deviceId]
        val mapping = slotIndex?.let { _slotsFlow.value[it].mapping } ?: ControllerMapping()
        resolvedAxesPerDevice[deviceId] = resolveAxes(device, mapping)
        restoreManualSlotAssignments()
    }

    override fun onInputDeviceChanged(deviceId: Int) {
        val device = InputDevice.getDevice(deviceId) ?: return
        if (!SourceFilterPolicy.isControllerSource(sourceMaskFromAndroid(device.sources))) return
        val signature = AndroidDeviceSignatureAdapter.from(device)
        if (signature.isAndroidTvVirtualController()) {
            onInputDeviceRemoved(deviceId)
            return
        }
        deviceIdToSignature[deviceId] = signature
        val slotIndex = deviceIdToSlotIndex[deviceId]
        val mapping = slotIndex?.let { _slotsFlow.value[it].mapping } ?: ControllerMapping()
        resolvedAxesPerDevice[deviceId] = resolveAxes(device, mapping)
        axisValuesPerDevice[deviceId]?.clear()
        if (slotIndex != null) rebuildSnapshotForDevice(deviceId)
    }

    override fun onInputDeviceRemoved(deviceId: Int) {
        // Only process devices we were tracking
        if (deviceIdToSignature.remove(deviceId) == null) return
        pressedKeysPerDevice.remove(deviceId)
        hatDpadKeysPerDevice.remove(deviceId)
        axisValuesPerDevice.remove(deviceId)
        pauseCombinationPressedPerDevice.remove(deviceId)
        resolvedAxesPerDevice.remove(deviceId)

        val slotIdx = deviceIdToSlotIndex.remove(deviceId)
        if (slotIdx != null) {
            val currentSlots = _slotsFlow.value
            val updatedSlots = SlotAssignmentPolicy.applyDisconnect(currentSlots, slotIdx)
            emitIfChanged(updatedSlots)
        }
    }

    /**
     * Called by the Activity's dispatch layer to route a KeyEvent.
     * Returns true if this event was consumed by a controller slot.
     *
     * KEY_DOWN events with repeatCount > 0 are suppressed: they carry no new
     * state information (the key is already pressed) and would otherwise cause
     * spurious StateFlow emissions and bridge pushes.
     *
     * TV remote events are routed into the first available empty/disconnected
     * slot (0-3) to avoid creating a fifth browser slot.
     */
    fun onKeyEvent(event: KeyEvent): Boolean {
        if (!isActive) return false
        if (event.action != KeyEvent.ACTION_DOWN && event.action != KeyEvent.ACTION_UP) return false

        val deviceId = event.deviceId
        val device = InputDevice.getDevice(deviceId) ?: return false

        val sources = device.sources
        if (!SourceFilterPolicy.isControllerSource(sourceMaskFromAndroid(sources))) return false

        val keyCode = event.keyCode

        if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount > 0) {
            return isTvRemoteByAxes(device, sources) || EventConsumptionPolicy.shouldConsumeKeyEvent(keyCode)
        }

        if (isTvRemoteByAxes(device, sources)) {
            return routeTvRemoteKey(event.action, keyCode, event.repeatCount)
        }

        if (!EventConsumptionPolicy.shouldConsumeKeyEvent(keyCode)) return false

        pressedKeysPerDevice.getOrPut(deviceId) { mutableSetOf() }
        val isDown = event.action == KeyEvent.ACTION_DOWN

        if (isDown) {
            pressedKeysPerDevice[deviceId]!!.add(keyCode)
        } else {
            pressedKeysPerDevice[deviceId]!!.remove(keyCode)
        }

        rebuildSnapshotForDevice(deviceId)
        return true
    }

    /**
     * Handle TV remote key event by routing into an available physical slot.
     * Returns true if the event was consumed.
     */
    fun routeTvRemoteKey(action: Int, keyCode: Int, repeatCount: Int = 0): Boolean {
        if (!isActive) return false
        if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) return false

        val logicalKeyCode = when (keyCode) {
            KeyEvent.KEYCODE_DPAD_UP -> KeyEvent.KEYCODE_DPAD_UP
            KeyEvent.KEYCODE_DPAD_DOWN -> KeyEvent.KEYCODE_DPAD_DOWN
            KeyEvent.KEYCODE_DPAD_LEFT -> KeyEvent.KEYCODE_DPAD_LEFT
            KeyEvent.KEYCODE_DPAD_RIGHT -> KeyEvent.KEYCODE_DPAD_RIGHT
            KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER -> KeyEvent.KEYCODE_BUTTON_A
            else -> return false
        }

        if (action == KeyEvent.ACTION_DOWN && repeatCount > 0) return true

        val tvDeviceId = virtualRemoteDeviceId
        pressedKeysPerDevice.getOrPut(tvDeviceId) { mutableSetOf() }
        hatDpadKeysPerDevice.getOrPut(tvDeviceId) { mutableSetOf() }

        if (deviceIdToSlotIndex[tvDeviceId] == null) {
            val availableSlotIdx = findAvailableSlot()
            if (availableSlotIdx < 0) return false
            deviceIdToSlotIndex[tvDeviceId] = availableSlotIdx
            val currentSlots = _slotsFlow.value
            val updatedSlots = SlotAssignmentPolicy.applyAssignment(
                currentSlots, availableSlotIdx, DeviceSignature.VIRTUAL_REMOTE
            )
            emitIfChanged(updatedSlots)
        }

        val keys = pressedKeysPerDevice[tvDeviceId]!!
        if (action == KeyEvent.ACTION_DOWN) {
            keys.add(logicalKeyCode)
        } else {
            keys.remove(logicalKeyCode)
        }

        rebuildSnapshotForDevice(tvDeviceId)
        return true
    }

    /**
     * Find the first available (empty/disconnected) slot index.
     * Returns -1 if all slots are occupied.
     */
    private fun findAvailableSlot(): Int {
        return _slotsFlow.value.indexOfFirst {
            it.connectionState == SlotConnectionState.UNASSIGNED
        }
    }

    /**
     * Called by the Activity's dispatch layer to route a MotionEvent.
     * Returns true if this event was consumed by a controller slot.
     *
     * Axes not present in this event are reset to zero (neutral). MotionEvents
     * only carry data for axes that actually changed; stale values from prior
     * events must be cleared so return-to-center is correctly reflected.
     *
     * TV remote motion events are not processed (TV remotes don't have motion axes).
     */
    fun onMotionEvent(event: MotionEvent): Boolean {
        if (!isActive) return false
        val deviceId = event.deviceId
        val device = InputDevice.getDevice(deviceId) ?: return false

        val sources = event.source
        if (!SourceFilterPolicy.isControllerSource(sourceMaskFromAndroid(sources))) return false
        // Skip TV remote motion events (they don't have motion axes)
        if (isTvRemoteByAxes(device, sources)) return false

        axisValuesPerDevice.getOrPut(deviceId) { mutableMapOf() }
        val axes = axisValuesPerDevice[deviceId]!!

        val slotIndex = deviceIdToSlotIndex[deviceId] ?: return false
        val mapping = _slotsFlow.value[slotIndex].mapping
        val resolvedAxes = resolvedAxesPerDevice[deviceId]
            ?: resolveAxes(device, mapping).also { resolvedAxesPerDevice[deviceId] = it }

        for (axisConstant in resolvedAxes.keys) {
            axes[axisConstant] = 0f
        }

        // Process history items first (coalesce intermediate states)
        val historySize = event.historySize
        for (h in 0 until historySize) {
            processMotionAxes(device, event, axes, resolvedAxes, h)
        }

        // Process current event
        processMotionAxes(device, event, axes, resolvedAxes, -1)

        // Handle hat switch -> D-pad button mapping.
        // Hat-derived D-pad state is tracked SEPARATELY from key-derived D-pad state
        // to prevent neutral hat events from erasing held key D-pad state.
        val hatX = event.getAxisValue(android.view.MotionEvent.AXIS_HAT_X)
        val hatY = event.getAxisValue(android.view.MotionEvent.AXIS_HAT_Y)
        updateHatButtons(deviceId, hatX, hatY)

        rebuildSnapshotForDevice(deviceId)
        return true
    }

    /**
     * Process axis values from a MotionEvent at the given history index.
     * Uses -1 for the current event.
     *
     * All axes are always stored (including zeros). The caller resets axes
     * to zero before calling this; we overwrite with actual values from the event.
     */
    private fun processMotionAxes(
        device: InputDevice,
        event: MotionEvent,
        axes: MutableMap<Int, Float>,
        resolvedAxes: Map<Int, LogicalControl>,
        historyIndex: Int
    ) {
        for ((axisConstant, logicalControl) in resolvedAxes) {
            val rawValue = if (historyIndex >= 0) {
                event.getHistoricalAxisValue(axisConstant, historyIndex)
            } else {
                event.getAxisValue(axisConstant)
            }

            val normalized = normalizeAxis(device, axisConstant, logicalControl, rawValue)
            axes[axisConstant] = normalized
        }
    }

    // ---- Slot assignment ----

    /**
     * Assign a device to a slot. Delegates to [SlotAssignmentPolicy].
     */
    private fun assignDeviceToSlot(deviceId: Int, signature: DeviceSignature) {
        var currentSlots = _slotsFlow.value
        var slotIndex = SlotAssignmentPolicy.findSlotForDevice(currentSlots, signature)
        val remoteIndex = deviceIdToSlotIndex[virtualRemoteDeviceId]

        if (
            remoteIndex != null &&
            (
                slotIndex < 0 ||
                    (
                        currentSlots[slotIndex].connectionState == SlotConnectionState.UNASSIGNED &&
                            slotIndex > remoteIndex
                    )
                )
        ) {
            val result = RemoteSlotPolicy.makeRoomForPhysicalController(currentSlots)
            currentSlots = result.slots
            val newRemoteIndex = result.remoteSlotIndex
            if (newRemoteIndex == null) {
                deviceIdToSlotIndex.remove(virtualRemoteDeviceId)
                pressedKeysPerDevice.remove(virtualRemoteDeviceId)
                hatDpadKeysPerDevice.remove(virtualRemoteDeviceId)
            } else {
                deviceIdToSlotIndex[virtualRemoteDeviceId] = newRemoteIndex
            }
            slotIndex = SlotAssignmentPolicy.findSlotForDevice(currentSlots, signature)
        }

        if (slotIndex < 0) return // No available slot

        deviceIdToSlotIndex[deviceId] = slotIndex
        val updatedSlots = SlotAssignmentPolicy.applyAssignment(
            currentSlots, slotIndex, signature
        )
        emitIfChanged(updatedSlots)
    }

    private fun restoreManualSlotAssignments() {
        val result = reconcilePhysicalControllerAssignments(
            slots = _slotsFlow.value,
            deviceSignatures = deviceIdToSignature,
            preferredReconnectKeys = preferredSlotReconnectKeys,
            virtualRemoteDeviceId = virtualRemoteDeviceId,
        )
        val restoredSlots = result.slots.toMutableList()
        for ((deviceId, slotIndex) in result.deviceSlots) {
            InputDevice.getDevice(deviceId)?.let { device ->
                resolvedAxesPerDevice[deviceId] = resolveAxes(device, restoredSlots[slotIndex].mapping)
            }
            restoredSlots[slotIndex] = restoredSlots[slotIndex].updateSnapshot(
                snapshotForDevice(deviceId, restoredSlots[slotIndex].mapping),
            )
        }

        deviceIdToSlotIndex.clear()
        deviceIdToSlotIndex.putAll(result.deviceSlots)
        emitIfChanged(restoredSlots)
    }

    /**
     * Update a single slot by index. Thread-safe via main-thread assumption.
     */
    private fun updateSlot(index: Int, transform: (ControllerSlot) -> ControllerSlot) {
        val slots = _slotsFlow.value.toMutableList()
        slots[index] = transform(slots[index])
        emitIfChanged(slots)
    }

    /**
     * Emit a new slot list only if it differs from the current value.
     * Uses structural equality (content comparison) rather than identity
     * to suppress redundant StateFlow emissions. Without this, every
     * toMutableList() call produces a new list instance that triggers
     * an emission even when no actual state changed.
     */
    private fun emitIfChanged(newSlots: List<ControllerSlot>) {
        val current = _slotsFlow.value
        if (current.size != newSlots.size) {
            _slotsFlow.value = newSlots
            return
        }
        for (i in current.indices) {
            if (!slotContentEquals(current[i], newSlots[i])) {
                _slotsFlow.value = newSlots
                return
            }
        }
        // Content is identical — suppress emission
    }

    /**
     * Compare two slots by content, including FloatArray elements.
     * Data class equals() uses reference equality for arrays, so we
     * must compare button/axis arrays element-by-element.
     */
    private fun slotContentEquals(a: ControllerSlot, b: ControllerSlot): Boolean {
        return a.playerNumber == b.playerNumber &&
            a.preferredSignature == b.preferredSignature &&
            a.connectionState == b.connectionState &&
            a.mapping == b.mapping &&
            a.currentSnapshot.buttons contentEquals b.currentSnapshot.buttons &&
            a.currentSnapshot.axes contentEquals b.currentSnapshot.axes
    }

    // ---- Snapshot building ----

    private fun rebuildSnapshotForDevice(deviceId: Int) {
        val slotIdx = deviceIdToSlotIndex[deviceId] ?: return
        val slot = _slotsFlow.value[slotIdx]
        val pressedKeys = pressedKeysPerDevice[deviceId] ?: emptySet()
        val hatDpadKeys = hatDpadKeysPerDevice[deviceId] ?: emptySet()
        val mergedKeys = pressedKeys + hatDpadKeys
        val axisValues = axisValuesPerDevice[deviceId] ?: emptyMap()
        val snapshot = snapshotForDevice(deviceId, slot.mapping)
        updateSlot(slotIdx) { it.updateSnapshot(snapshot) }
        evaluatePauseMenuCombination(deviceId, slotIdx, slot.mapping.pauseMenuCombination, mergedKeys, axisValues)
    }

    private fun snapshotForDevice(deviceId: Int, mapping: ControllerMapping): GamepadSnapshot {
        val effectiveMapping = if (deviceId == virtualRemoteDeviceId) {
            mapping
        } else {
            mapping.copy(axes = resolvedAxesToNeutral(resolvedAxesPerDevice[deviceId]))
                .withStickDeadzones(stickDeadzonesOf(deviceId))
        }
        val mergedKeys = pressedKeysPerDevice[deviceId].orEmpty() +
            hatDpadKeysPerDevice[deviceId].orEmpty()
        return GamepadSnapshot.fromPhysicalInput(
            mergedKeys.mapNotNull { NeutralKey.fromPlatform(it) }.toSet(),
            axisValuesPerDevice[deviceId].orEmpty().mapNotNull { (code, value) ->
                NeutralAxis.fromPlatform(code)?.let { it to value }
            }.toMap(),
            effectiveMapping,
        )
    }

    private fun evaluatePauseMenuCombination(
        deviceId: Int,
        slotIndex: Int,
        combination: PauseMenuCombination?,
        pressedKeys: Set<Int>,
        axisValues: Map<Int, Float>,
    ) {
        val pressed = combination?.let {
            isPauseMenuCombinationPressed(it, pressedKeys, axisValues)
        } ?: false
        val wasPressed = pauseCombinationPressedPerDevice[deviceId] ?: false
        pauseCombinationPressedPerDevice[deviceId] = pressed
        if (pressed && !wasPressed) {
            _pauseMenuRequests.tryEmit(slotIndex)
        }
    }

    /**
     * Translate hat switch values to D-pad button presses.
     * Hat values are -1.0, 0.0, or +1.0 for left/neutral/right or up/neutral/down.
     *
     * CRITICAL: Hat-derived D-pad state is tracked SEPARATELY from key-derived
     * D-pad state. This prevents neutral hat events from erasing held key D-pad
     * state. The two sources are merged when building the snapshot.
     */
    private fun updateHatButtons(deviceId: Int, hatX: Float, hatY: Float) {
        hatDpadKeysPerDevice.getOrPut(deviceId) { mutableSetOf() }
        val hatKeys = hatDpadKeysPerDevice[deviceId]!!

        // Clear existing hat-derived D-pad keys
        hatKeys.clear()

        // Apply hat-derived D-pad state
        if (hatY < -0.5f) hatKeys.add(android.view.KeyEvent.KEYCODE_DPAD_UP)
        if (hatY > 0.5f) hatKeys.add(android.view.KeyEvent.KEYCODE_DPAD_DOWN)
        if (hatX < -0.5f) hatKeys.add(android.view.KeyEvent.KEYCODE_DPAD_LEFT)
        if (hatX > 0.5f) hatKeys.add(android.view.KeyEvent.KEYCODE_DPAD_RIGHT)
    }

    // ---- Axis normalization ----

    /**
     * Normalize a raw axis value using the device's MotionRange.
     * Delegates to [AxisNormalizer] for correct flat-region handling.
     */
    private fun normalizeAxis(
        device: InputDevice,
        axisConstant: Int,
        logicalControl: LogicalControl,
        rawValue: Float
    ): Float {
        val ranges = device.motionRanges
        val range = ranges?.find { it.axis == axisConstant }
        if (range == null) return AxisNormalizer.normalizeFallback(rawValue)

        val neutralAxis = NeutralAxis.fromPlatform(axisConstant)
        val normalized = if (
            neutralAxis == NeutralAxis.LTRIGGER ||
            neutralAxis == NeutralAxis.RTRIGGER ||
            neutralAxis == NeutralAxis.BRAKE ||
            neutralAxis == NeutralAxis.GAS ||
            logicalControl == LogicalControl.TRIGGER_LEFT ||
            logicalControl == LogicalControl.TRIGGER_RIGHT
        ) {
            AxisNormalizer.normalizeTrigger(rawValue, range.min, range.max, range.flat)
        } else {
            AxisNormalizer.normalize(rawValue, range.min, range.max, range.flat)
        }
        return AndroidControllerInputProfiles.applyDeadzone(
            vendorId = device.vendorId,
            productId = device.productId,
            axis = axisConstant,
            normalizedValue = normalized,
        )
    }

    private fun resolveAxes(
        device: InputDevice,
        mapping: ControllerMapping
    ): Map<Int, LogicalControl> {
        val supportedAxes = device.motionRanges.orEmpty()
            .mapNotNull { NeutralAxis.fromPlatform(it.axis) }
            .toMutableSet()
        val resolved = AxisMappingPolicy.resolve(supportedAxes, mapping.axes)
            .mapKeys { it.key.platformCode }
            .toMutableMap()
        for (direction in mapping.axisDirections.keys) {
            if (direction.axis in supportedAxes) {
                resolved.putIfAbsent(
                    direction.axis.platformCode,
                    NEUTRAL_AXIS_TO_CONTROL[direction.axis]
                        ?: mapping.axisDirections.getValue(direction),
                )
            }
        }
        mapping.pauseMenuCombination
            ?.let { listOf(it.first, it.second) }
            ?.filterIsInstance<PhysicalControl.AxisDirection>()
            ?.forEach { control ->
                NeutralAxis.fromPlatform(control.axis)?.let { neutralAxis ->
                    if (neutralAxis in supportedAxes) {
                        resolved.putIfAbsent(
                            neutralAxis.platformCode,
                            NEUTRAL_AXIS_TO_CONTROL[neutralAxis] ?: LogicalControl.AXIS_LX,
                        )
                    }
                }
            }
        return resolved
    }

    /**
     * Convert an Android-constant-keyed resolved-axes map into a
     * [NeutralAxis]-keyed map for installation into a [ControllerMapping].
     */
    private fun resolvedAxesToNeutral(resolved: Map<Int, LogicalControl>?): Map<NeutralAxis, LogicalControl> =
        resolved?.mapNotNull { (code, logical) ->
            NeutralAxis.fromPlatform(code)?.let { it to logical }
        }?.toMap() ?: emptyMap()

    /**
     * Check whether a device is likely a TV remote based on its motion ranges,
     * button capabilities, and device name.
     *
     * Many Android TV remotes (NVIDIA SHIELD Remote, TCL/Google TV remotes)
     * advertise SOURCE_GAMEPAD despite having zero joystick axes and no actual
     * gamepad action buttons (A/B/X/Y/L1/R1). Treating them as remotes prevents
     * them from stealing Controller 1 ahead of a connected gamepad (issue #10).
     */
    private fun isTvRemoteByAxes(device: InputDevice, sources: Int): Boolean {
        val neutralSources = sourceMaskFromAndroid(sources)
        val ranges = device.motionRanges
            ?: return SourceFilterPolicy.isTvRemote(neutralSources, 0)

        val joystickAxisCount = ranges.count { r ->
            val neutral = NeutralAxis.fromPlatform(r.axis)
            neutral == NeutralAxis.X ||
                neutral == NeutralAxis.Y ||
                neutral == NeutralAxis.RX ||
                neutral == NeutralAxis.RY ||
                neutral == NeutralAxis.Z ||
                neutral == NeutralAxis.RZ
        }

        if (SourceFilterPolicy.isTvRemote(neutralSources, joystickAxisCount)) return true

        if (joystickAxisCount == 0) {
            val hasGamepadActionButton = try {
                device.hasKeys(
                    KeyEvent.KEYCODE_BUTTON_A,
                    KeyEvent.KEYCODE_BUTTON_B,
                    KeyEvent.KEYCODE_BUTTON_X,
                    KeyEvent.KEYCODE_BUTTON_Y,
                    KeyEvent.KEYCODE_BUTTON_L1,
                    KeyEvent.KEYCODE_BUTTON_R1,
                ).any { it }
            } catch (_: Exception) {
                true
            }
            if (!hasGamepadActionButton || isLikelyTvRemoteName(device.name)) {
                return true
            }
        }
        return false
    }

    /**
     * Swap A/B buttons for a given slot. Used by the diagnostics screen.
     */
    fun swapAB(slotIndex: Int) {
        if (slotIndex !in 0..3) return
        replaceMapping(slotIndex) { ControllerMapping.swapAB(it) }
    }

    /**
     * Reset a slot's mapping to defaults.
     */
    fun resetMapping(slotIndex: Int) {
        if (slotIndex !in 0..3) return
        replaceMapping(slotIndex) { ControllerMapping() }
    }

    private fun replaceMapping(
        slotIndex: Int,
        transform: (ControllerMapping) -> ControllerMapping
    ) {
        val newMapping = transform(_slotsFlow.value[slotIndex].mapping)
        applyMapping(slotIndex, newMapping)
    }

    /**
     * Atomically apply mappings to potentially all four slots in a single call.
     *
     * This is the single call site for bulk configuration (e.g. loading a core's
     * saved config). Each affected slot is updated and pushed exactly once — callers
     * never loop a per-slot setter. Slots not present in [mappingsBySlot] keep their
     * current mapping. Out-of-range indices are ignored.
     *
     * @param mappingsBySlot map of slot index (0..3) -> the full mapping to install.
     */
    fun applyMappings(mappingsBySlot: Map<Int, ControllerMapping>) {
        for ((slotIndex, newMapping) in mappingsBySlot) {
            if (slotIndex !in 0..3) continue
            applyMapping(slotIndex, newMapping)
        }
    }

    /**
     * Use the stick deadzones in [byReconnectKey] from now on, for the controllers connected and
     * any that connect later. A controller that is not in it uses the defaults.
     */
    fun setStickDeadzones(byReconnectKey: Map<String, StickDeadzones>) {
        stickDeadzones = byReconnectKey
        deviceIdToSlotIndex.keys.toList().forEach(::rebuildSnapshotForDevice)
    }

    private fun stickDeadzonesOf(deviceId: Int): StickDeadzones =
        deviceIdToSignature[deviceId]?.reconnectKey?.let(stickDeadzones::get) ?: StickDeadzones()

    /**
     * Install [newMapping] on [slotIndex]: re-resolve the device's axis
     * capabilities, rebuild the live snapshot from current physical input,
     * and push the updated slot exactly once.
     */
    private fun applyMapping(slotIndex: Int, newMapping: ControllerMapping) {
        val deviceId = deviceIdToSlotIndex.entries
            .firstOrNull { it.value == slotIndex }
            ?.key

        if (deviceId != null && deviceId != virtualRemoteDeviceId) {
            val device = InputDevice.getDevice(deviceId)
            if (device != null) {
                resolvedAxesPerDevice[deviceId] = resolveAxes(device, newMapping)
            }
        }

        val pressedKeys = deviceId?.let { pressedKeysPerDevice[it] }.orEmpty()
        val hatKeys = deviceId?.let { hatDpadKeysPerDevice[it] }.orEmpty()
        val axisValues = deviceId?.let { axisValuesPerDevice[it] }.orEmpty()
        val effectiveMapping = if (deviceId == null || deviceId == virtualRemoteDeviceId) {
            newMapping
        } else {
            newMapping.copy(axes = resolvedAxesToNeutral(resolvedAxesPerDevice[deviceId]))
                .withStickDeadzones(stickDeadzonesOf(deviceId))
        }
        val snapshot = GamepadSnapshot.fromPhysicalInput(
            (pressedKeys + hatKeys).mapNotNull { NeutralKey.fromPlatform(it) }.toSet(),
            axisValues.mapNotNull { (code, value) ->
                NeutralAxis.fromPlatform(code)?.let { it to value }
            }.toMap(),
            effectiveMapping
        )
        updateSlot(slotIndex) { it.remap(newMapping).updateSnapshot(snapshot) }
        if (deviceId != null) {
            evaluatePauseMenuCombination(
                deviceId,
                slotIndex,
                newMapping.pauseMenuCombination,
                pressedKeys + hatKeys,
                axisValues,
            )
        }
    }

}

/**
 * True when both configured inputs are active. Axis values are normalized by
 * [ControllerEventRouter] before reaching this function; a half-axis becomes
 * a button at the same 0.5 threshold used by the Libretro mapping path.
 */
internal fun isPauseMenuCombinationPressed(
    combination: PauseMenuCombination,
    pressedKeys: Set<Int>,
    axisValues: Map<Int, Float>,
): Boolean = combination.first.isPressed(pressedKeys, axisValues) &&
    combination.second.isPressed(pressedKeys, axisValues)

private fun PhysicalControl.isPressed(
    pressedKeys: Set<Int>,
    axisValues: Map<Int, Float>,
): Boolean = when (this) {
    is PhysicalControl.Key -> keyCode in pressedKeys
    is PhysicalControl.AxisDirection -> {
        val value = axisValues[axis] ?: 0f
        if (polarity > 0) value >= PAUSE_AXIS_PRESS_THRESHOLD else value <= -PAUSE_AXIS_PRESS_THRESHOLD
    }
}

private const val PAUSE_AXIS_PRESS_THRESHOLD = 0.5f

internal fun physicalDeviceIdForEffectiveSlot(
    slotIndex: Int,
    deviceSlots: Map<Int, Int>,
    deviceSignatures: Map<Int, DeviceSignature>,
    virtualRemoteDeviceId: Int = Int.MIN_VALUE,
): Int? = deviceSlots.entries
    .firstOrNull { (deviceId, assignedSlot) ->
        assignedSlot == slotIndex &&
            deviceId != virtualRemoteDeviceId &&
            !deviceSignatures[deviceId].isAndroidTvVirtualController()
    }
    ?.key

internal fun physicalDeviceIds(
    deviceSlots: Map<Int, Int>,
    deviceSignatures: Map<Int, DeviceSignature>,
    virtualRemoteDeviceId: Int = Int.MIN_VALUE,
): List<Int> = deviceSlots.entries
    .asSequence()
    .filter { (deviceId, _) ->
        deviceId != virtualRemoteDeviceId &&
            !deviceSignatures[deviceId].isAndroidTvVirtualController()
    }
    .sortedBy { (_, assignedSlot) -> assignedSlot }
    .map { (deviceId, _) -> deviceId }
    .toList()

internal fun durablePreferredReconnectKeys(
    storedReconnectKeys: List<String?>,
    deviceSlots: Map<Int, Int>,
    deviceSignatures: Map<Int, DeviceSignature>,
    virtualRemoteDeviceId: Int = Int.MIN_VALUE,
): List<String?> = List(ControllerSlot.SLOT_COUNT) { slotIndex ->
    storedReconnectKeys.getOrNull(slotIndex)
        ?: deviceSlots.entries
            .firstOrNull { (deviceId, assignedSlot) ->
                assignedSlot == slotIndex &&
                    deviceId != virtualRemoteDeviceId &&
                    !deviceSignatures[deviceId].isAndroidTvVirtualController()
            }
            ?.key
            ?.let(deviceSignatures::get)
            ?.reconnectKey
}

internal data class ControllerPortAssignment(
    val slots: List<ControllerSlot>,
    val deviceSlots: Map<Int, Int>,
)

internal fun reconcilePhysicalControllerAssignments(
    slots: List<ControllerSlot>,
    deviceSignatures: Map<Int, DeviceSignature>,
    preferredReconnectKeys: List<String?>,
    virtualRemoteDeviceId: Int = Int.MIN_VALUE,
): ControllerPortAssignment {
    val existingRemoteSlot = slots.indexOfFirst {
        it.preferredSignature == DeviceSignature.VIRTUAL_REMOTE
    }
    val existingRemoteSnapshot = existingRemoteSlot
        .takeIf { it >= 0 }
        ?.let { slots[it].currentSnapshot }
    val availableDeviceIds = deviceSignatures.keys
        .filter { deviceId ->
            deviceId != virtualRemoteDeviceId &&
                !deviceSignatures[deviceId].isAndroidTvVirtualController()
        }
        .sortedWith(
            compareBy<Int> { deviceId ->
                if (isLikelyTvRemoteName(deviceSignatures[deviceId]?.name)) 1 else 0
            }.thenBy { it },
        )
        .toMutableSet()
    val restoredSlots = slots.map(::emptyControllerSlot).toMutableList()
    val restoredDeviceSlots = mutableMapOf<Int, Int>()

    preferredReconnectKeys.forEachIndexed { slotIndex, reconnectKey ->
        if (reconnectKey == null || slotIndex !in restoredSlots.indices) return@forEachIndexed
        val deviceId = availableDeviceIds.firstOrNull { candidate ->
            deviceSignatures[candidate]?.reconnectKey == reconnectKey
        } ?: return@forEachIndexed
        availableDeviceIds.remove(deviceId)
        restoredDeviceSlots[deviceId] = slotIndex
        restoredSlots[slotIndex] = restoredSlots[slotIndex].copy(
            preferredSignature = deviceSignatures.getValue(deviceId),
            connectionState = SlotConnectionState.CONNECTED,
            currentSnapshot = GamepadSnapshot.EMPTY,
        )
    }

    for (deviceId in availableDeviceIds) {
        val slotIndex = restoredSlots.indexOfFirst {
            it.connectionState == SlotConnectionState.UNASSIGNED
        }
        if (slotIndex < 0) break
        restoredDeviceSlots[deviceId] = slotIndex
        restoredSlots[slotIndex] = restoredSlots[slotIndex].copy(
            preferredSignature = deviceSignatures.getValue(deviceId),
            connectionState = SlotConnectionState.CONNECTED,
            currentSnapshot = GamepadSnapshot.EMPTY,
        )
    }

    if (existingRemoteSlot >= 0) {
        val remoteSlot = existingRemoteSlot.takeIf { slotIndex ->
            restoredSlots[slotIndex].connectionState == SlotConnectionState.UNASSIGNED
        } ?: restoredSlots.indexOfFirst {
            it.connectionState == SlotConnectionState.UNASSIGNED
        }
        if (remoteSlot >= 0) {
            restoredDeviceSlots[virtualRemoteDeviceId] = remoteSlot
            restoredSlots[remoteSlot] = restoredSlots[remoteSlot].copy(
                preferredSignature = DeviceSignature.VIRTUAL_REMOTE,
                connectionState = SlotConnectionState.CONNECTED,
                currentSnapshot = existingRemoteSnapshot ?: GamepadSnapshot.EMPTY,
            )
        }
    }

    return ControllerPortAssignment(restoredSlots, restoredDeviceSlots)
}

internal fun applyControllerPortAssignment(
    slots: List<ControllerSlot>,
    deviceSlots: Map<Int, Int>,
    deviceSignatures: Map<Int, DeviceSignature>,
    slotIndex: Int,
    deviceId: Int?,
    virtualRemoteDeviceId: Int = Int.MIN_VALUE,
): ControllerPortAssignment? {
    if (slotIndex !in slots.indices) return null
    if (
        deviceId != null &&
        (
            deviceId == virtualRemoteDeviceId ||
                deviceSignatures[deviceId] == null ||
                deviceSignatures[deviceId].isAndroidTvVirtualController()
            )
    ) {
        return null
    }

    val updatedSlots = slots.toMutableList()
    val updatedDeviceSlots = deviceSlots.toMutableMap()
    val targetDeviceId = updatedDeviceSlots.entries.firstOrNull { it.value == slotIndex }?.key
    if (targetDeviceId != null && targetDeviceId != deviceId) {
        updatedDeviceSlots.remove(targetDeviceId)
    }

    if (deviceId == null) {
        updatedSlots[slotIndex] = emptyControllerSlot(updatedSlots[slotIndex])
        return ControllerPortAssignment(updatedSlots, updatedDeviceSlots)
    }

    val previousSlot = updatedDeviceSlots[deviceId]
    if (previousSlot != null && previousSlot != slotIndex) {
        updatedSlots[previousSlot] = emptyControllerSlot(updatedSlots[previousSlot])
    }

    updatedDeviceSlots[deviceId] = slotIndex
    updatedSlots[slotIndex] = updatedSlots[slotIndex].copy(
        preferredSignature = deviceSignatures.getValue(deviceId),
        connectionState = SlotConnectionState.CONNECTED,
        currentSnapshot = GamepadSnapshot.EMPTY,
    )
    return ControllerPortAssignment(updatedSlots, updatedDeviceSlots)
}

internal fun isLikelyTvRemoteName(name: String?): Boolean {
    if (name.isNullOrBlank()) return false
    val lower = name.lowercase()
    return lower.contains("remote") ||
        lower.contains("tv rc") ||
        lower.startsWith("rc80") ||
        lower.startsWith("rc90") ||
        lower.contains("cec") ||
        lower.contains("shield accessory")
}

private fun emptyControllerSlot(slot: ControllerSlot): ControllerSlot =
    ControllerSlot(playerNumber = slot.playerNumber, mapping = slot.mapping)

internal fun sourceMaskFromAndroid(sources: Int): Int {
    var mask = 0
    if (sources.hasAndroidSource(InputDevice.SOURCE_GAMEPAD)) mask = mask or SourceMask.GAMEPAD
    if (sources.hasAndroidSource(InputDevice.SOURCE_JOYSTICK)) mask = mask or SourceMask.JOYSTICK
    if (sources.hasAndroidSource(InputDevice.SOURCE_DPAD)) mask = mask or SourceMask.DPAD
    return mask
}

private fun Int.hasAndroidSource(source: Int): Boolean =
    (this and source) == source
