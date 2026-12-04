@file:OptIn(ExperimentalStdlibApi::class)

package com.romm.androidtv.romm

import com.romm.androidtv.network.RommLog
import com.romm.androidtv.network.RommServerAddress
import com.romm.androidtv.network.ServerAddressResult
import com.squareup.moshi.JsonClass
import com.squareup.moshi.KotlinJsonAdapterFactory
import com.squareup.moshi.Moshi
import com.squareup.moshi.adapter
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import java.io.IOException
import java.time.Instant

/**
 * RomM 5.1+ / 5.4+ Remote Container Streaming REST API client (`/api/streaming/...`).
 *
 * All functions are blocking OkHttp calls meant to run on `Dispatchers.IO`.
 * Authenticated via the shared bearer-authenticated [OkHttpClient] (with CSRF
 * header fallback when cookie-authenticated).
 */

data class StreamingSlotCapabilities(
    val maxSlots: Int = 0,
    val hasAutosave: Boolean = false,
    val autosaveSlot: Int = 0,
    val hasMemoryCard: Boolean = false,
    val supportsDiscSwap: Boolean = false,
    val hasManualDiscSwap: Boolean = false,
)

data class StreamingContainerConfig(
    val platform: String,
    val host: String,
    val label: String,
    val emulator: String? = null,
    val capabilities: StreamingSlotCapabilities = StreamingSlotCapabilities(),
    val supportsMemoryCards: Boolean = false,
    val supportsSavePicker: Boolean = false,
    val supportsLiveStates: Boolean = false,
    val importKinds: List<String> = emptyList(),
)

data class StreamingConfig(
    val enabled: Boolean,
    val containers: List<StreamingContainerConfig> = emptyList(),
    val emulatorLabels: Map<String, String> = emptyMap(),
) {
    fun containerForPlatform(platformSlug: String): StreamingContainerConfig? {
        if (!enabled || platformSlug.isBlank()) return null
        return containers.firstOrNull { it.platform.equals(platformSlug, ignoreCase = true) }
    }
}

data class StreamingSessionClaim(
    val platform: String,
    val container: String?,
    val label: String?,
    val romName: String?,
    val claimedAt: String?,
)

data class StreamingSessionStatus(
    val status: String,
    val platform: String?,
    val host: String?,
    val core: String?,
    val coreTier: String?,
    val extractionPhase: String?,
    val terminationReason: String?,
    val endedBy: String?,
)

data class StreamingStatePicks(
    val nativeStateIds: List<Long>,
    val pickableStateIds: List<Long>,
)

/** One RomM server save state returned by `GET /api/states?rom_id=...` for stream resume picking. */
data class RommStreamStateInfo(
    val stateId: Long,
    val fileName: String,
    val emulator: String? = null,
    val fileSizeBytes: Long? = null,
    val updatedAt: Instant? = null,
    val isFavorite: Boolean = false,
    val labels: List<String> = emptyList(),
    val isNative: Boolean = true,
)

/** User's chosen resume target for an upcoming remote container stream launch. */
sealed interface StreamResumeChoice {
    /** Automatically resume the newest native server state (or fallback save if supported). */
    data object Latest : StreamResumeChoice

    /** Start the streamed game fresh without loading any server save state. */
    data object Fresh : StreamResumeChoice

    /** Resume a specific server save state (`state_id`). */
    data class State(val stateId: Long, val label: String) : StreamResumeChoice

    /** Boot into a specific server SRAM save (`save_id`, when `supportsSavePicker` is true). */
    data class Save(val saveId: Long, val label: String) : StreamResumeChoice

    fun summaryLabel(): String = when (this) {
        Latest -> "Latest server state"
        Fresh -> "Start fresh (no state)"
        is State -> label
        is Save -> label
    }
}

sealed interface StreamStateListResult {
    data class Success(val states: List<RommStreamStateInfo>) : StreamStateListResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : StreamStateListResult
}

/**
 * Active multiplayer streaming session hosted by another user on the RomM server
 * (`GET /api/streaming/sessions/joinable`), carrying enough ROM metadata to render
 * a live-multiplayer cover tile without extra per-session requests.
 */
data class JoinableStreamSession(
    val container: String,
    val label: String?,
    val platform: String,
    val romId: Long?,
    val romName: String?,
    val hostUsername: String?,
    val claimedAt: String?,
    val platformDisplayName: String?,
    val coverUrl: String?,
)

sealed interface JoinableSessionsResult {
    data class Success(val sessions: List<JoinableStreamSession>) : JoinableSessionsResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : JoinableSessionsResult
}

/** Room URL & metadata returned when joining an ongoing multiplayer session (`POST .../join`). */
data class JoinedStreamSession(
    val platform: String,
    val host: String,
    val label: String,
    val romId: Long?,
    val romName: String?,
)

sealed interface JoinStreamResult {
    data class Success(val session: JoinedStreamSession) : JoinStreamResult
    data class Failure(
        val error: RommApiError,
        val httpCode: Int? = null,
        val detail: String? = null,
    ) : JoinStreamResult
}

data class StreamingSaveAndExitInfo(
    val status: String,
    val saved: Boolean,
    val platform: String?,
    val released: Boolean,
)

sealed interface StreamingConfigResult {
    data class Success(val config: StreamingConfig) : StreamingConfigResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : StreamingConfigResult
}

sealed interface StreamingStatesResult {
    data class Success(val picks: StreamingStatePicks) : StreamingStatesResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : StreamingStatesResult
}

sealed interface StreamingClaimResult {
    data class Claimed(val claim: StreamingSessionClaim) : StreamingClaimResult
    data class ContainerBusy(val message: String, val romName: String? = null) : StreamingClaimResult
    data class MemoryCardImportRequired(val outcome: String?, val summary: String?, val reason: String?) : StreamingClaimResult
    data class Forbidden(val detail: String?) : StreamingClaimResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null, val detail: String? = null) : StreamingClaimResult
}

sealed interface StreamingStatusResult {
    data class Success(val status: StreamingSessionStatus) : StreamingStatusResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : StreamingStatusResult
}

sealed interface StreamingSaveAndExitResult {
    data class Success(val info: StreamingSaveAndExitInfo) : StreamingSaveAndExitResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : StreamingSaveAndExitResult
}

sealed interface StreamingControlResult {
    data class Success(val status: String, val slot: Int?) : StreamingControlResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null, val detail: String? = null) : StreamingControlResult
}

// ---- Wire DTOs ----

@JsonClass(generateAdapter = false)
internal data class SlotCapabilitiesJson(
    val max_slots: Int = 0,
    val has_autosave: Boolean = false,
    val autosave_slot: Int = 0,
    val has_memory_card: Boolean = false,
    val supports_disc_swap: Boolean = false,
    val has_manual_disc_swap: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class StreamingContainerJson(
    val platform: String = "",
    val host: String = "",
    val label: String = "",
    val emulator: String? = null,
    val capabilities: SlotCapabilitiesJson? = null,
    val supports_memory_cards: Boolean = false,
    val supports_save_picker: Boolean = false,
    val supports_live_states: Boolean = false,
    val import_kinds: List<String>? = null,
)

@JsonClass(generateAdapter = false)
internal data class StreamingConfigJson(
    val enabled: Boolean = false,
    val containers: List<StreamingContainerJson>? = null,
    val emulator_labels: Map<String, String>? = null,
)

@JsonClass(generateAdapter = false)
internal data class ClaimStreamingRequestJson(
    val rom_id: Long,
    val state_id: Long? = null,
    val save_id: Long? = null,
    val memory_card_id: Long? = null,
    val card_import: String? = null,
    val multiplayer: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class ClaimStreamingResponseJson(
    val platform: String = "",
    val container: String? = null,
    val label: String? = null,
    val rom_name: String? = null,
    val claimed_at: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class SessionTerminationJson(
    val ended_by: String? = null,
    val reason: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class SessionStatusResponseJson(
    val status: String = "",
    val platform: String? = null,
    val host: String? = null,
    val core: String? = null,
    val core_tier: String? = null,
    val extraction_phase: String? = null,
    val termination: SessionTerminationJson? = null,
)

@JsonClass(generateAdapter = false)
internal data class StreamStatePicksJson(
    val native: List<Long>? = null,
    val pickable: List<Long>? = null,
)

@JsonClass(generateAdapter = false)
internal data class ServerStateJson(
    val id: Long = 0L,
    val file_name: String = "",
    val emulator: String? = null,
    val file_size_bytes: Long? = null,
    val updated_at: String? = null,
    val is_favorite: Boolean = false,
    val labels: List<String>? = null,
    val missing_from_fs: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class JoinableSessionJson(
    val container: String = "",
    val label: String? = null,
    val platform: String? = null,
    val rom_id: Long? = null,
    val rom_name: String? = null,
    val host_username: String? = null,
    val claimed_at: String? = null,
    val platform_id: Long? = null,
    val platform_display_name: String? = null,
    val path_cover_small: String? = null,
    val path_cover_large: String? = null,
    val url_cover: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class JoinableSessionsResponseJson(
    val sessions: List<JoinableSessionJson>? = null,
)

@JsonClass(generateAdapter = false)
internal data class JoinedSessionResponseJson(
    val platform: String = "",
    val host: String = "",
    val label: String = "",
    val rom_id: Long? = null,
    val rom_name: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class SaveAndExitRequestJson(
    val slot: Int = 0,
    val wait: Boolean = true,
)

@JsonClass(generateAdapter = false)
internal data class SaveAndExitResponseJson(
    val status: String = "",
    val saved: Boolean = false,
    val platform: String? = null,
    val released: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class SlotControlRequestJson(
    val slot: Int,
)

@JsonClass(generateAdapter = false)
internal data class SlotControlResponseJson(
    val status: String = "",
    val slot: Int? = null,
    val platform: String? = null,
    val loaded: Boolean? = null,
)

@JsonClass(generateAdapter = false)
internal data class VolumeRequestJson(
    val level: Int,
)

@JsonClass(generateAdapter = false)
internal data class MuteRequestJson(
    val mute: Boolean? = null,
)

@JsonClass(generateAdapter = false)
internal data class StreamingErrorEnvelopeJson(
    val detail: Any? = null,
)

object RommStreamingApi {

    private const val TAG = "RommStreamingApi"
    private val jsonMediaType = "application/json".toMediaType()
    private val moshi: Moshi = Moshi.Builder()
        .addLast(KotlinJsonAdapterFactory())
        .build()

    private val configAdapter = moshi.adapter<StreamingConfigJson>()
    private val claimRequestAdapter = moshi.adapter<ClaimStreamingRequestJson>()
    private val claimResponseAdapter = moshi.adapter<ClaimStreamingResponseJson>()
    private val statusResponseAdapter = moshi.adapter<SessionStatusResponseJson>()
    private val statePicksAdapter = moshi.adapter<StreamStatePicksJson>()
    private val stateListAdapter = moshi.adapter<List<ServerStateJson>>()
    private val joinableSessionsAdapter = moshi.adapter<JoinableSessionsResponseJson>()
    private val joinedSessionAdapter = moshi.adapter<JoinedSessionResponseJson>()
    private val saveExitRequestAdapter = moshi.adapter<SaveAndExitRequestJson>()
    private val saveExitResponseAdapter = moshi.adapter<SaveAndExitResponseJson>()
    private val slotControlRequestAdapter = moshi.adapter<SlotControlRequestJson>()
    private val slotControlResponseAdapter = moshi.adapter<SlotControlResponseJson>()
    private val volumeRequestAdapter = moshi.adapter<VolumeRequestJson>()
    private val muteRequestAdapter = moshi.adapter<MuteRequestJson>()
    private val errorEnvelopeAdapter = moshi.adapter<StreamingErrorEnvelopeJson>()

    /**
     * Resolves a room URL returned by RomM (`host`) against [origin].
     * RomM containers behind the same reverse proxy often use relative paths like
     * `"/streaming-1/?token=..."`; external containers return full `https://...` URLs.
     * Rejects any non-http/https scheme (e.g. `javascript:`, `file:`).
     */
    fun resolveRoomUrl(origin: String, rawHost: String): String? {
        val trimmed = rawHost.trim()
        if (trimmed.isEmpty()) return null
        val resolved = if (trimmed.startsWith("http://", ignoreCase = true) ||
            trimmed.startsWith("https://", ignoreCase = true)
        ) {
            trimmed.toHttpUrlOrNull()
        } else {
            val base = (RommServerAddress.parseAndNormalize(origin) as? ServerAddressResult.Valid)
                ?.let { RommServerAddress.toHttpUrl(it) }
                ?: origin.toHttpUrlOrNull()
                ?: return null
            base.resolve(trimmed)
        } ?: return null
        if (resolved.scheme != "http" && resolved.scheme != "https") return null
        return resolved.toString()
    }

    /** `GET /api/streaming/config` — check whether streaming is enabled and which platforms have containers. */
    fun fetchConfig(client: OkHttpClient, origin: String): StreamingConfigResult {
        val url = streamingUrl(origin, "config")
            ?: return StreamingConfigResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                if (response.code == 404) {
                    // Older RomM servers (< 5.1) have no streaming endpoint.
                    return StreamingConfigResult.Success(StreamingConfig(enabled = false))
                }
                classifyResponse(response)?.let {
                    return StreamingConfigResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val parsed = body?.let(::parseConfig)
                if (parsed == null) {
                    StreamingConfigResult.Failure(RommApiError.PARSE_ERROR, response.code)
                } else {
                    StreamingConfigResult.Success(parsed)
                }
            }
        } catch (e: IOException) {
            StreamingConfigResult.Failure(classifyIOException(e))
        }
    }

    /** `GET /api/streaming/states/{romId}` — native/pickable resume state IDs for a ROM. */
    fun fetchStates(client: OkHttpClient, origin: String, romId: Long): StreamingStatesResult {
        val url = streamingUrl(origin, "states/$romId")
            ?: return StreamingStatesResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let {
                    return StreamingStatesResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val json = body?.let { runCatching { statePicksAdapter.fromJson(it.trim()) }.getOrNull() }
                    ?: return StreamingStatesResult.Failure(RommApiError.PARSE_ERROR, response.code)
                StreamingStatesResult.Success(
                    StreamingStatePicks(
                        nativeStateIds = json.native.orEmpty(),
                        pickableStateIds = json.pickable.orEmpty(),
                    ),
                )
            }
        } catch (e: IOException) {
            StreamingStatesResult.Failure(classifyIOException(e))
        }
    }

    /**
     * Fetches full metadata for every pickable server save state for [romId] by combining
     * `GET /api/streaming/states/{romId}` (compatibility/native filter) with
     * `GET /api/states?rom_id={romId}` (filename, emulator, size, timestamp, favorites/labels).
     * Results are ordered native-first (matching RomM's newest-first ordering), then other pickable states.
     */
    fun listPickableStates(client: OkHttpClient, origin: String, romId: Long): StreamStateListResult {
        val valid = RommServerAddress.parseAndNormalize(origin) as? ServerAddressResult.Valid
            ?: return StreamStateListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val picks = when (val res = fetchStates(client, origin, romId)) {
            is StreamingStatesResult.Success -> res.picks
            is StreamingStatesResult.Failure -> {
                if (res.httpCode == 404) return StreamStateListResult.Success(emptyList())
                return StreamStateListResult.Failure(res.error, res.httpCode)
            }
        }
        val pickableSet = (picks.nativeStateIds + picks.pickableStateIds).toSet()
        if (pickableSet.isEmpty()) return StreamStateListResult.Success(emptyList())

        val statesUrl = RommServerAddress.toHttpUrl(valid).newBuilder()
            .addPathSegments("api/states")
            .addQueryParameter("rom_id", romId.toString())
            .build()
            .toString()
        val request = Request.Builder().url(statesUrl).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let {
                    return StreamStateListResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val raw = body?.let { runCatching { stateListAdapter.fromJson(it.trim()) }.getOrNull() }
                    ?: return StreamStateListResult.Failure(RommApiError.PARSE_ERROR, response.code)
                val nativeSet = picks.nativeStateIds.toSet()
                val byId = raw
                    .filter { it.id in pickableSet && !it.missing_from_fs }
                    .associateBy { it.id }
                val orderedIds = (picks.nativeStateIds + picks.pickableStateIds).distinct()
                val states = orderedIds.mapNotNull { id ->
                    val s = byId[id] ?: return@mapNotNull null
                    RommStreamStateInfo(
                        stateId = s.id,
                        fileName = s.file_name.ifBlank { "state-$id" },
                        emulator = s.emulator?.takeIf(String::isNotBlank),
                        fileSizeBytes = s.file_size_bytes,
                        updatedAt = s.updated_at?.let { ts -> runCatching { Instant.parse(ts) }.getOrNull() },
                        isFavorite = s.is_favorite,
                        labels = s.labels.orEmpty(),
                        isNative = id in nativeSet,
                    )
                }
                StreamStateListResult.Success(states)
            }
        } catch (e: IOException) {
            StreamStateListResult.Failure(classifyIOException(e))
        }
    }

    /**
     * Resolves `(stateId, saveId)` for `POST /api/streaming/sessions` according to [choice],
     * mirroring RomM 5.4's browser streaming client:
     *  - [StreamResumeChoice.Fresh] → `(null, null)` (boots clean without restoring a state)
     *  - [StreamResumeChoice.State] → `(stateId, null)`
     *  - [StreamResumeChoice.Save]  → `(null, saveId)`
     *  - [StreamResumeChoice.Latest] → newest native state from `/api/streaming/states/{romId}`,
     *    falling back to newest matching server save when no native state exists and
     *    `container.supportsSavePicker` is true.
     */
    fun resolveClaimTargets(
        client: OkHttpClient,
        origin: String,
        romId: Long,
        container: StreamingContainerConfig,
        choice: StreamResumeChoice = StreamResumeChoice.Latest,
    ): Pair<Long?, Long?> = when (choice) {
        StreamResumeChoice.Fresh -> null to null
        is StreamResumeChoice.State -> choice.stateId to null
        is StreamResumeChoice.Save -> null to choice.saveId
        StreamResumeChoice.Latest -> {
            val stateId = when (val res = fetchStates(client, origin, romId)) {
                is StreamingStatesResult.Success -> res.picks.nativeStateIds.firstOrNull()
                is StreamingStatesResult.Failure -> null
            }
            if (stateId != null) {
                stateId to null
            } else if (!container.supportsSavePicker) {
                null to null
            } else {
                val saves = when (val res = RommSyncApi.listSaves(client, origin, romId)) {
                    is SaveListResult.Success -> res.saves
                    is SaveListResult.Failure -> emptyList()
                }
                val sorted = saves.sortedWith(
                    compareByDescending<ServerSaveInfo> { it.updatedAt?.toEpochMilli() ?: 0L }
                        .thenByDescending { it.saveId },
                )
                val containerEmu = container.emulator?.lowercase()
                val picked = when {
                    containerEmu == "retroarch" && "save" in container.importKinds ->
                        sorted.firstOrNull {
                            it.fileName.endsWith(".srm", ignoreCase = true) ||
                                (it.emulator?.lowercase() == containerEmu && it.fileName.endsWith(".zip", ignoreCase = true))
                        }
                    containerEmu != null ->
                        sorted.firstOrNull {
                            it.emulator?.lowercase() == containerEmu && it.fileName.endsWith(".zip", ignoreCase = true)
                        }
                    else -> sorted.firstOrNull()
                }
                null to picked?.saveId
            }
        }
    }

    /**
     * `GET /api/streaming/sessions/joinable` — lists active multiplayer sessions hosted by
     * other users that the current user can join. Returns an empty list cleanly on 404/405
     * (older RomM servers without multiplayer joinable sessions).
     */
    fun fetchJoinableSessions(
        client: OkHttpClient,
        origin: String,
        romId: Long? = null,
    ): JoinableSessionsResult {
        val base = streamingUrl(origin, "sessions/joinable")
            ?: return JoinableSessionsResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = base.toHttpUrlOrNull()?.newBuilder()?.apply {
            romId?.let { addQueryParameter("rom_id", it.toString()) }
        }?.build()?.toString()
            ?: return JoinableSessionsResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                if (response.code == 404 || response.code == 405) {
                    return JoinableSessionsResult.Success(emptyList())
                }
                classifyResponse(response)?.let {
                    return JoinableSessionsResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val json = body?.let { runCatching { joinableSessionsAdapter.fromJson(it.trim()) }.getOrNull() }
                    ?: return JoinableSessionsResult.Failure(RommApiError.PARSE_ERROR, response.code)
                val sessions = json.sessions.orEmpty().mapNotNull { s ->
                    val platform = s.platform?.trim()?.takeIf(String::isNotBlank) ?: return@mapNotNull null
                    val rawCover = s.path_cover_large?.takeIf(String::isNotBlank)
                        ?: s.path_cover_small?.takeIf(String::isNotBlank)
                        ?: s.url_cover?.takeIf(String::isNotBlank)
                    val coverUrl = rawCover?.let { resolveRoomUrl(origin, it) ?: it.takeIf { u -> u.startsWith("http://") || u.startsWith("https://") } }
                    JoinableStreamSession(
                        container = s.container,
                        label = s.label?.takeIf(String::isNotBlank),
                        platform = platform,
                        romId = s.rom_id,
                        romName = s.rom_name?.takeIf(String::isNotBlank),
                        hostUsername = s.host_username?.takeIf(String::isNotBlank),
                        claimedAt = s.claimed_at?.takeIf(String::isNotBlank),
                        platformDisplayName = s.platform_display_name?.takeIf(String::isNotBlank),
                        coverUrl = coverUrl,
                    )
                }
                JoinableSessionsResult.Success(sessions)
            }
        } catch (e: IOException) {
            JoinableSessionsResult.Failure(classifyIOException(e))
        }
    }

    /**
     * `POST /api/streaming/sessions/{platform}/join` — joins an ongoing multiplayer session
     * hosted by another user. Requires only `roms.read`; the caller receives a room URL and
     * cannot control the host's container or save states.
     */
    fun joinSession(
        client: OkHttpClient,
        origin: String,
        platform: String,
        container: String? = null,
    ): JoinStreamResult {
        val base = streamingUrl(origin, "sessions/$platform/join")
            ?: return JoinStreamResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = base.toHttpUrlOrNull()?.newBuilder()?.apply {
            container?.takeIf(String::isNotBlank)?.let { addQueryParameter("container", it) }
        }?.build()?.toString()
            ?: return JoinStreamResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val builder = Request.Builder()
            .url(url)
            .post("".toRequestBody(null))
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }

        return try {
            client.newCall(builder.build()).execute().use { response ->
                val body = response.body?.string().orEmpty()
                if (response.isSuccessful) {
                    val json = runCatching { joinedSessionAdapter.fromJson(body.trim()) }.getOrNull()
                        ?: return JoinStreamResult.Failure(RommApiError.PARSE_ERROR, response.code)
                    JoinStreamResult.Success(
                        JoinedStreamSession(
                            platform = json.platform.ifBlank { platform },
                            host = json.host,
                            label = json.label,
                            romId = json.rom_id,
                            romName = json.rom_name,
                        ),
                    )
                } else {
                    val err = classifyResponse(response) ?: RommApiError.SERVER_ERROR
                    JoinStreamResult.Failure(err, response.code, extractDetailMessage(body))
                }
            }
        } catch (e: IOException) {
            JoinStreamResult.Failure(classifyIOException(e))
        }
    }

    /** `POST /api/streaming/sessions` — reserve a remote container and start launching the ROM. */
    fun claimSession(
        client: OkHttpClient,
        origin: String,
        romId: Long,
        stateId: Long? = null,
        saveId: Long? = null,
        memoryCardId: Long? = null,
        cardImport: String? = null,
        multiplayer: Boolean = false,
    ): StreamingClaimResult {
        val url = streamingUrl(origin, "sessions")
            ?: return StreamingClaimResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val payload = claimRequestAdapter.toJson(
            ClaimStreamingRequestJson(
                rom_id = romId,
                state_id = stateId,
                save_id = saveId,
                memory_card_id = memoryCardId,
                card_import = cardImport,
                multiplayer = multiplayer,
            ),
        )
        val builder = Request.Builder()
            .url(url)
            .post(payload.toRequestBody(jsonMediaType))
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }

        return try {
            client.newCall(builder.build()).execute().use { response ->
                val body = response.body?.string().orEmpty()
                when (response.code) {
                    in 200..299 -> {
                        val json = runCatching { claimResponseAdapter.fromJson(body.trim()) }.getOrNull()
                            ?: return StreamingClaimResult.Failure(RommApiError.PARSE_ERROR, response.code)
                        StreamingClaimResult.Claimed(
                            StreamingSessionClaim(
                                platform = json.platform,
                                container = json.container,
                                label = json.label,
                                romName = json.rom_name,
                                claimedAt = json.claimed_at,
                            ),
                        )
                    }
                    401 -> StreamingClaimResult.Failure(RommApiError.AUTH_EXPIRED, 401)
                    403 -> StreamingClaimResult.Forbidden(extractDetailMessage(body))
                    409 -> {
                        val detailMap = extractDetailMap(body)
                        val msg = (detailMap?.get("message") as? String)
                            ?: extractDetailMessage(body)
                            ?: "Streaming container is currently busy"
                        val romName = detailMap?.get("rom_name") as? String
                        StreamingClaimResult.ContainerBusy(msg, romName)
                    }
                    428 -> {
                        val detailMap = extractDetailMap(body)
                        StreamingClaimResult.MemoryCardImportRequired(
                            outcome = detailMap?.get("outcome") as? String,
                            summary = detailMap?.get("summary") as? String,
                            reason = detailMap?.get("reason") as? String,
                        )
                    }
                    else -> {
                        val err = classifyResponse(response) ?: RommApiError.SERVER_ERROR
                        StreamingClaimResult.Failure(err, response.code, extractDetailMessage(body))
                    }
                }
            }
        } catch (e: IOException) {
            RommLog.warn(TAG, "claimSession ioError: ${e.javaClass.simpleName}")
            StreamingClaimResult.Failure(classifyIOException(e))
        }
    }

    /** `GET /api/streaming/sessions/{platform}/status` — poll launch readiness and room URL. */
    fun fetchStatus(
        client: OkHttpClient,
        origin: String,
        platform: String,
        claimedAt: String? = null,
    ): StreamingStatusResult {
        val base = streamingUrl(origin, "sessions/$platform/status")
            ?: return StreamingStatusResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val urlBuilder = base.toHttpUrlOrNull()?.newBuilder()
            ?: return StreamingStatusResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        claimedAt?.let { urlBuilder.addQueryParameter("claimed_at", it) }
        val request = Request.Builder().url(urlBuilder.build()).get().build()

        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let {
                    return StreamingStatusResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val parsed = body?.let(::parseStatus)
                if (parsed == null) {
                    StreamingStatusResult.Failure(RommApiError.PARSE_ERROR, response.code)
                } else {
                    StreamingStatusResult.Success(parsed)
                }
            }
        } catch (e: IOException) {
            StreamingStatusResult.Failure(classifyIOException(e))
        }
    }

    /** `POST /api/streaming/sessions/{platform}/heartbeat` — keep container claim alive (~30s interval). */
    fun heartbeat(
        client: OkHttpClient,
        origin: String,
        platform: String,
        container: String? = null,
        claimedAt: String? = null,
    ): StreamingStatusResult {
        val url = sessionActionUrl(origin, platform, "heartbeat", container, claimedAt)
            ?: return StreamingStatusResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val builder = Request.Builder()
            .url(url)
            .post(ByteArray(0).toRequestBody(null))
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }

        return try {
            client.newCall(builder.build()).execute().use { response ->
                classifyResponse(response)?.let {
                    return StreamingStatusResult.Failure(it, response.code)
                }
                val body = response.body?.string()
                val parsed = body?.let(::parseStatus)
                if (parsed == null) {
                    StreamingStatusResult.Failure(RommApiError.PARSE_ERROR, response.code)
                } else {
                    StreamingStatusResult.Success(parsed)
                }
            }
        } catch (e: IOException) {
            StreamingStatusResult.Failure(classifyIOException(e))
        }
    }

    /** `POST /api/streaming/sessions/{platform}/save-state`. */
    fun saveState(
        client: OkHttpClient,
        origin: String,
        platform: String,
        slot: Int = 1,
        container: String? = null,
        claimedAt: String? = null,
    ): StreamingControlResult = slotControl(client, origin, platform, "save-state", slot, container, claimedAt)

    /** `POST /api/streaming/sessions/{platform}/load-state`. */
    fun loadState(
        client: OkHttpClient,
        origin: String,
        platform: String,
        slot: Int = 1,
        container: String? = null,
        claimedAt: String? = null,
    ): StreamingControlResult = slotControl(client, origin, platform, "load-state", slot, container, claimedAt)

    /** `POST /api/streaming/sessions/{platform}/volume` (`level` in 0..100). */
    fun setVolume(
        client: OkHttpClient,
        origin: String,
        platform: String,
        level: Int,
        container: String? = null,
        claimedAt: String? = null,
    ): Boolean {
        val url = sessionActionUrl(origin, platform, "volume", container, claimedAt) ?: return false
        val body = volumeRequestAdapter.toJson(VolumeRequestJson(level.coerceIn(0, 100)))
            .toRequestBody(jsonMediaType)
        val builder = Request.Builder().url(url).post(body)
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }
        return try {
            client.newCall(builder.build()).execute().use { it.isSuccessful }
        } catch (_: IOException) {
            false
        }
    }

    /** `POST /api/streaming/sessions/{platform}/mute`. Pass `mute = null` to toggle. */
    fun setMute(
        client: OkHttpClient,
        origin: String,
        platform: String,
        mute: Boolean? = null,
        container: String? = null,
        claimedAt: String? = null,
    ): Boolean {
        val url = sessionActionUrl(origin, platform, "mute", container, claimedAt) ?: return false
        val body = muteRequestAdapter.toJson(MuteRequestJson(mute)).toRequestBody(jsonMediaType)
        val builder = Request.Builder().url(url).post(body)
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }
        return try {
            client.newCall(builder.build()).execute().use { it.isSuccessful }
        } catch (_: IOException) {
            false
        }
    }

    /** `POST /api/streaming/sessions/{platform}/save-and-exit` — save state/saves and release container. */
    fun saveAndExit(
        client: OkHttpClient,
        origin: String,
        platform: String,
        slot: Int = 0,
        wait: Boolean = true,
        container: String? = null,
        claimedAt: String? = null,
    ): StreamingSaveAndExitResult {
        val url = sessionActionUrl(origin, platform, "save-and-exit", container, claimedAt)
            ?: return StreamingSaveAndExitResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val body = saveExitRequestAdapter.toJson(SaveAndExitRequestJson(slot = slot, wait = wait))
            .toRequestBody(jsonMediaType)
        val builder = Request.Builder().url(url).post(body)
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }

        return try {
            client.newCall(builder.build()).execute().use { response ->
                classifyResponse(response)?.let {
                    return StreamingSaveAndExitResult.Failure(it, response.code)
                }
                val responseBody = response.body?.string()
                val json = responseBody?.let { runCatching { saveExitResponseAdapter.fromJson(it.trim()) }.getOrNull() }
                    ?: return StreamingSaveAndExitResult.Failure(RommApiError.PARSE_ERROR, response.code)
                StreamingSaveAndExitResult.Success(
                    StreamingSaveAndExitInfo(
                        status = json.status,
                        saved = json.saved,
                        platform = json.platform,
                        released = json.released,
                    ),
                )
            }
        } catch (e: IOException) {
            StreamingSaveAndExitResult.Failure(classifyIOException(e))
        }
    }

    /** `DELETE /api/streaming/sessions/{platform}` — release a container without saving (or with `save=true`). */
    fun releaseSession(
        client: OkHttpClient,
        origin: String,
        platform: String,
        save: Boolean = false,
        reason: String? = null,
        container: String? = null,
        claimedAt: String? = null,
    ): Boolean {
        val base = streamingUrl(origin, "sessions/$platform") ?: return false
        val urlBuilder = base.toHttpUrlOrNull()?.newBuilder() ?: return false
        urlBuilder.addQueryParameter("save", save.toString())
        reason?.let { urlBuilder.addQueryParameter("reason", it) }
        container?.let { urlBuilder.addQueryParameter("container", it) }
        claimedAt?.let { urlBuilder.addQueryParameter("claimed_at", it) }
        val url = urlBuilder.build().toString()
        val builder = Request.Builder().url(url).delete()
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }
        return try {
            client.newCall(builder.build()).execute().use { it.isSuccessful }
        } catch (_: IOException) {
            false
        }
    }

    // ---- Parsing & URL helpers ----

    fun parseConfig(body: String): StreamingConfig? {
        return try {
            val json = configAdapter.fromJson(body.trim()) ?: return null
            StreamingConfig(
                enabled = json.enabled,
                containers = json.containers.orEmpty().mapNotNull { c ->
                    if (c.platform.isBlank()) return@mapNotNull null
                    StreamingContainerConfig(
                        platform = c.platform,
                        host = c.host,
                        label = c.label.ifBlank { c.emulator ?: c.platform.uppercase() },
                        emulator = c.emulator,
                        capabilities = c.capabilities?.let { cap ->
                            StreamingSlotCapabilities(
                                maxSlots = cap.max_slots,
                                hasAutosave = cap.has_autosave,
                                autosaveSlot = cap.autosave_slot,
                                hasMemoryCard = cap.has_memory_card,
                                supportsDiscSwap = cap.supports_disc_swap,
                                hasManualDiscSwap = cap.has_manual_disc_swap,
                            )
                        } ?: StreamingSlotCapabilities(),
                        supportsMemoryCards = c.supports_memory_cards,
                        supportsSavePicker = c.supports_save_picker,
                        supportsLiveStates = c.supports_live_states,
                        importKinds = c.import_kinds.orEmpty(),
                    )
                },
                emulatorLabels = json.emulator_labels.orEmpty(),
            )
        } catch (_: Exception) {
            null
        }
    }

    fun parseStatus(body: String): StreamingSessionStatus? {
        return try {
            val json = statusResponseAdapter.fromJson(body.trim()) ?: return null
            StreamingSessionStatus(
                status = json.status,
                platform = json.platform,
                host = json.host,
                core = json.core,
                coreTier = json.core_tier,
                extractionPhase = json.extraction_phase,
                terminationReason = json.termination?.reason,
                endedBy = json.termination?.ended_by,
            )
        } catch (_: Exception) {
            null
        }
    }

    private fun slotControl(
        client: OkHttpClient,
        origin: String,
        platform: String,
        action: String,
        slot: Int,
        container: String?,
        claimedAt: String?,
    ): StreamingControlResult {
        val url = sessionActionUrl(origin, platform, action, container, claimedAt)
            ?: return StreamingControlResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val body = slotControlRequestAdapter.toJson(SlotControlRequestJson(slot)).toRequestBody(jsonMediaType)
        val builder = Request.Builder().url(url).post(body)
        csrfTokenFor(client, url)?.let { builder.header("X-CSRFToken", it) }

        return try {
            client.newCall(builder.build()).execute().use { response ->
                val responseBody = response.body?.string().orEmpty()
                classifyResponse(response)?.let {
                    return StreamingControlResult.Failure(it, response.code, extractDetailMessage(responseBody))
                }
                val json = runCatching { slotControlResponseAdapter.fromJson(responseBody.trim()) }.getOrNull()
                StreamingControlResult.Success(
                    status = json?.status ?: "ok",
                    slot = json?.slot ?: slot,
                )
            }
        } catch (e: IOException) {
            StreamingControlResult.Failure(classifyIOException(e))
        }
    }

    private fun streamingUrl(origin: String, subPath: String): String? {
        if (origin.isBlank()) return null
        val valid = RommServerAddress.parseAndNormalize(origin) as? ServerAddressResult.Valid ?: return null
        return RommServerAddress.toHttpUrl(valid).newBuilder()
            .addPathSegments("api/streaming/$subPath")
            .build()
            .toString()
    }

    private fun sessionActionUrl(
        origin: String,
        platform: String,
        action: String,
        container: String?,
        claimedAt: String?,
    ): String? {
        val base = streamingUrl(origin, "sessions/$platform/$action") ?: return null
        val urlBuilder = base.toHttpUrlOrNull()?.newBuilder() ?: return null
        container?.let { urlBuilder.addQueryParameter("container", it) }
        claimedAt?.let { urlBuilder.addQueryParameter("claimed_at", it) }
        return urlBuilder.build().toString()
    }

    private fun csrfTokenFor(client: OkHttpClient, url: String): String? =
        url.toHttpUrlOrNull()
            ?.let { client.cookieJar.loadForRequest(it) }
            ?.firstOrNull { it.name == "romm_csrftoken" }
            ?.value
            ?.takeIf { it.isNotBlank() }

    private fun classifyResponse(response: okhttp3.Response): RommApiError? = when {
        response.isSuccessful -> null
        response.code == 401 -> RommApiError.AUTH_EXPIRED
        response.code == 404 -> RommApiError.NOT_FOUND
        else -> RommApiError.SERVER_ERROR
    }

    private fun classifyIOException(e: IOException): RommApiError {
        val cause = e.cause ?: e
        return if (cause is javax.net.ssl.SSLException ||
            cause.javaClass.name.contains("SSL", ignoreCase = true)
        ) {
            RommApiError.TLS_ERROR
        } else {
            RommApiError.NETWORK_ERROR
        }
    }

    @Suppress("UNCHECKED_CAST")
    private fun extractDetailMap(body: String): Map<String, Any?>? = try {
        errorEnvelopeAdapter.fromJson(body.trim())?.detail as? Map<String, Any?>
    } catch (_: Exception) {
        null
    }

    private fun extractDetailMessage(body: String): String? = try {
        when (val d = errorEnvelopeAdapter.fromJson(body.trim())?.detail) {
            is String -> d
            is Map<*, *> -> d["message"] as? String ?: d["reason"] as? String
            else -> null
        }
    } catch (_: Exception) {
        null
    }
}
