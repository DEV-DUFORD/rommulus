package com.romm.androidtv.controller.config

import androidx.room.Entity
import androidx.room.PrimaryKey

/**
 * The stick deadzones chosen for one controller, in percent of the stick's travel.
 *
 * The row belongs to the controller itself, by its reconnect key, and to no core or player port:
 * how loose a stick is stays the same whatever is played on it. A controller with no row uses the
 * [StickDeadzones] defaults.
 */
@Entity(tableName = "stick_deadzones")
data class StickDeadzoneEntity(
    @PrimaryKey val controllerKey: String,
    val leftPercent: Int,
    val rightPercent: Int,
)
