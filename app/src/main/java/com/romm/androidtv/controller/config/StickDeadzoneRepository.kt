package com.romm.androidtv.controller.config

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/** Read/write access to the stick deadzones of each controller, by its reconnect key. */
class StickDeadzoneRepository(private val dao: StickDeadzoneDao) {

    private val writes = Mutex()

    /** Emits the chosen deadzones, then re-emits on any change. Controllers without any are absent. */
    fun observe(): Flow<Map<String, StickDeadzones>> =
        dao.observeAll().map { rows -> rows.associate { it.controllerKey to it.toDeadzones() } }

    /** Replace the deadzones of [controllerKey] with what [change] makes of them. Quick repeats each count. */
    suspend fun update(controllerKey: String, change: (StickDeadzones) -> StickDeadzones) = writes.withLock {
        val changed = change(dao.load(controllerKey)?.toDeadzones() ?: StickDeadzones())
        dao.upsert(StickDeadzoneEntity(controllerKey, changed.left, changed.right))
    }

    private fun StickDeadzoneEntity.toDeadzones() =
        StickDeadzones(left = leftPercent.inRange(), right = rightPercent.inRange())

    private fun Int.inRange() = coerceIn(StickDeadzones.MIN_PERCENT, StickDeadzones.MAX_PERCENT)
}
