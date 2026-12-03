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
