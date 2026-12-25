package com.romm.androidtv.controller.adapters

import android.view.InputDevice

/**
 * The device's motion ranges that belong to its joystick source.
 *
 * Android merges every evdev node of one physical controller that shares a unique id
 * (e.g. a Bluetooth DualSense / DualShock 4: gamepad, touchpad and motion sensors) into a
 * single [InputDevice]. That device then reports AXIS_X / AXIS_Y more than once: once for
 * the joystick (-1..1) and again for the touchpad or pointer (0..~1919 / 0..~1079), in no
 * guaranteed order. Looking a range up by axis alone (`motionRanges.find { it.axis == x }`
 * or `getMotionRange(axis)`) can return the touchpad range, so a centered stick (raw 0)
 * normalizes to -1: the left stick reads as held fully left (and up).
 *
 * Falls back to all ranges for the rare device that reports no joystick-class range.
 */
internal fun InputDevice.joystickMotionRanges(): List<InputDevice.MotionRange> {
    val all = motionRanges.orEmpty()
    val joystick = all.filter { (it.source and InputDevice.SOURCE_CLASS_JOYSTICK) != 0 }
    return joystick.ifEmpty { all }
}

/** The joystick-source range for [axis], or null if the device has none. */
internal fun InputDevice.joystickMotionRange(axis: Int): InputDevice.MotionRange? =
    joystickMotionRanges().firstOrNull { it.axis == axis }
