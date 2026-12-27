package com.romm.androidtv.controller.config

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.runBlocking
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

@DisplayName("StickDeadzoneRepository — one row per controller")
class StickDeadzoneRepositoryTest {

    private class FakeDao : StickDeadzoneDao {
        val rows = MutableStateFlow<Map<String, StickDeadzoneEntity>>(emptyMap())
        override fun observeAll(): Flow<List<StickDeadzoneEntity>> = rows.map { it.values.toList() }
        override suspend fun load(controllerKey: String) = rows.value[controllerKey]
        override suspend fun upsert(entity: StickDeadzoneEntity) {
            rows.value += entity.controllerKey to entity
        }
    }

    private val dao = FakeDao()
    private val repository = StickDeadzoneRepository(dao)

    @Test
    fun `a change starts from the defaults and leaves other controllers and the other stick alone`() =
        runBlocking<Unit> {
            assertThat(repository.observe().first()).isEmpty()
            repository.update("pad-a") { it.with(Stick.LEFT, 30) }
            repository.update("pad-b") { it.with(Stick.RIGHT, 45) }
            assertThat(repository.observe().first()).isEqualTo(
                mapOf(
                    "pad-a" to StickDeadzones(left = 30, right = 15),
                    "pad-b" to StickDeadzones(left = 15, right = 45),
                ),
            )
        }

    @Test
    fun `a stored value outside the range is read as its nearest end`() = runBlocking<Unit> {
        dao.upsert(StickDeadzoneEntity("pad-a", leftPercent = 250, rightPercent = -3))
        assertThat(repository.observe().first()).isEqualTo(mapOf("pad-a" to StickDeadzones(left = 60, right = 5)))
    }
}
