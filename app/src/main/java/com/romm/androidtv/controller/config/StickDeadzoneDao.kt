package com.romm.androidtv.controller.config

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query
import kotlinx.coroutines.flow.Flow

/** Room DAO for [StickDeadzoneEntity]. */
@Dao
interface StickDeadzoneDao {

    /** Emits every controller's row, then re-emits on any change (multi-process aware). */
    @Query("SELECT * FROM stick_deadzones")
    fun observeAll(): Flow<List<StickDeadzoneEntity>>

    @Query("SELECT * FROM stick_deadzones WHERE controllerKey = :controllerKey")
    suspend fun load(controllerKey: String): StickDeadzoneEntity?

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsert(entity: StickDeadzoneEntity)
}
