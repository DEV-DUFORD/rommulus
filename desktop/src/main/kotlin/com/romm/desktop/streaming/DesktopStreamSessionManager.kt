package com.romm.desktop.streaming

import com.romm.androidtv.romm.RommStreamingApi
import com.romm.androidtv.romm.StreamingClaimResult
import com.romm.androidtv.romm.StreamingContainerConfig
import com.romm.androidtv.romm.StreamingControlResult
import com.romm.androidtv.romm.StreamingSaveAndExitResult
import com.romm.androidtv.romm.StreamingSessionClaim
import com.romm.androidtv.romm.StreamingStatusResult
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import java.util.concurrent.atomic.AtomicBoolean
import java.util.logging.Level
import java.util.logging.Logger

private const val STATUS_POLL_INTERVAL_MS = 1_200L
private const val STATUS_POLL_TIMEOUT_MS = 90_000L
private const val HEARTBEAT_INTERVAL_MS = 30_000L
private const val REOPEN_DEBOUNCE_MS = 1_500L

/**
 * Manages the full RomM 5.1+ / 5.4+ remote container streaming lifecycle on Linux/Desktop:
 * claim (including 428 memory-card import & 409 busy handling), status polling,
 * chromeless browser/app-window launch, 30s heartbeat, live save states, and clean
 * save-and-exit or disconnect release.
 */
class DesktopStreamSessionManager(
    private val scope: CoroutineScope,
    private val client: OkHttpClient,
    private val originProvider: () -> String,
    private val launchWindow: (String) -> Result<Process?> = { url ->
        DesktopBrowserLauncher.openAppWindow(url, fullscreen = true)
    },
) {
    sealed interface UiState {
        data object Idle : UiState
        data class Claiming(
            val romTitle: String,
            val containerLabel: String,
            val message: String,
        ) : UiState
        data class MemoryCardPrompt(
            val romId: Long,
            val romTitle: String,
            val container: StreamingContainerConfig,
            val multiplayer: Boolean,
            val summary: String?,
            val reason: String?,
            val explicitSaveId: Long? = null,
            val explicitStateId: Long? = null,
        ) : UiState
        data class Active(
            val romTitle: String,
            val container: StreamingContainerConfig,
            val multiplayer: Boolean,
            val roomUrl: String,
            val claim: StreamingSessionClaim,
            val statusNotice: String? = null,
            val exiting: Boolean = false,
        ) : UiState
        data class Error(
            val romId: Long,
            val romTitle: String,
            val container: StreamingContainerConfig,
            val multiplayer: Boolean,
            val message: String,
            val retryable: Boolean = true,
            val explicitSaveId: Long? = null,
            val explicitStateId: Long? = null,
        ) : UiState
    }

    private val _uiState = MutableStateFlow<UiState>(UiState.Idle)
    val uiState: StateFlow<UiState> = _uiState.asStateFlow()

    private val _streamWindowAlive = MutableStateFlow(false)
    val streamWindowAlive: StateFlow<Boolean> = _streamWindowAlive.asStateFlow()

    /** Increments whenever a long-lived stream browser window exits on its own. */
    private val _streamWindowClosedSeq = MutableStateFlow(0)
    val streamWindowClosedSeq: StateFlow<Int> = _streamWindowClosedSeq.asStateFlow()

    private val sessionReleased = AtomicBoolean(true)
    @Volatile
    private var activeClaim: StreamingSessionClaim? = null
    @Volatile
    private var activeOrigin: String = ""
    @Volatile
    private var activePlatform: String = ""
    @Volatile
    private var browserProcess: Process? = null
    @Volatile
    private var streamProxy: DesktopStreamProxy? = null
    @Volatile
    private var preferredBitrateKbps: Int? = null
    @Volatile
    private var lastWindowLaunchMs: Long = 0L
    private var sessionJob: Job? = null
    private var heartbeatJob: Job? = null

    fun startStream(
        romId: Long,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean = false,
        cardImport: String? = null,
        explicitSaveId: Long? = null,
        explicitStateId: Long? = null,
    ) {
        val origin = originProvider().trim()
        if (origin.isBlank()) {
            _uiState.value = UiState.Error(
                romId = romId,
                romTitle = romTitle,
                container = container,
                multiplayer = multiplayer,
                message = "RomM server address is not configured.",
                retryable = false,
                explicitSaveId = explicitSaveId,
                explicitStateId = explicitStateId,
            )
            return
        }

        sessionJob?.cancel()
        heartbeatJob?.cancel()
        sessionReleased.set(false)
        activeOrigin = origin
        activePlatform = container.platform
        val label = container.label.ifBlank { container.platform.uppercase() }
        _uiState.value = UiState.Claiming(
            romTitle = romTitle,
            containerLabel = label,
            message = "Claiming $label container for $romTitle…",
        )

        sessionJob = scope.launch {
            // Mirror RomM's web streaming client: resolve the latest native resume state via
            // GET /api/streaming/states/{romId} unless the user explicitly selected an SRAM save.
            val (resolvedStateId, resolvedSaveId) = withContext(Dispatchers.IO) {
                resolveResumeTargets(
                    origin = origin,
                    romId = romId,
                    container = container,
                    explicitSaveId = explicitSaveId,
                    explicitStateId = explicitStateId,
                )
            }
            val claimResult = withContext(Dispatchers.IO) {
                RommStreamingApi.claimSession(
                    client = client,
                    origin = origin,
                    romId = romId,
                    stateId = resolvedStateId,
                    saveId = resolvedSaveId,
                    cardImport = cardImport,
                    multiplayer = multiplayer,
                )
            }
            when (claimResult) {
                is StreamingClaimResult.Claimed -> {
                    activeClaim = claimResult.claim
                    pollUntilReady(origin, romId, romTitle, container, multiplayer, claimResult.claim)
                }
                is StreamingClaimResult.MemoryCardImportRequired -> {
                    sessionReleased.set(true)
                    _uiState.value = UiState.MemoryCardPrompt(
                        romId = romId,
                        romTitle = romTitle,
                        container = container,
                        multiplayer = multiplayer,
                        summary = claimResult.summary,
                        reason = claimResult.reason,
                        explicitSaveId = explicitSaveId,
                        explicitStateId = explicitStateId,
                    )
                }
                is StreamingClaimResult.ContainerBusy -> {
                    sessionReleased.set(true)
                    val busyTitle = claimResult.romName?.let { " (playing $it)" }.orEmpty()
                    _uiState.value = UiState.Error(
                        romId = romId,
                        romTitle = romTitle,
                        container = container,
                        multiplayer = multiplayer,
                        message = "${claimResult.message}$busyTitle",
                        retryable = true,
                        explicitSaveId = explicitSaveId,
                        explicitStateId = explicitStateId,
                    )
                }
                is StreamingClaimResult.Forbidden -> {
                    sessionReleased.set(true)
                    _uiState.value = UiState.Error(
                        romId = romId,
                        romTitle = romTitle,
                        container = container,
                        multiplayer = multiplayer,
                        message = claimResult.detail
                            ?: "Your RomM account does not have permission to start streaming sessions.",
                        retryable = false,
                        explicitSaveId = explicitSaveId,
                        explicitStateId = explicitStateId,
                    )
                }
                is StreamingClaimResult.Failure -> {
                    sessionReleased.set(true)
                    _uiState.value = UiState.Error(
                        romId = romId,
                        romTitle = romTitle,
                        container = container,
                        multiplayer = multiplayer,
                        message = claimResult.detail
                            ?: "Failed to start streaming session (${claimResult.error.name.lowercase().replace('_', ' ')})",
                        retryable = true,
                        explicitSaveId = explicitSaveId,
                        explicitStateId = explicitStateId,
                    )
                }
            }
        }
    }

    /**
     * Resolves `(stateId, saveId)` to pass to `POST /api/streaming/sessions`, matching RomM's
     * browser client:
     *  - If the user explicitly picked a save (and the container supports save picking), pass
     *    that `saveId` and omit `stateId` so the chosen SRAM save boots cleanly.
     *  - Otherwise query `GET /api/streaming/states/{romId}` and pick the newest native state
     *    (`native.firstOrNull()`).
     *  - If no native state exists yet and the container supports save picking, fall back to
     *    the newest server save (preferring `.srm` / matching emulator `.zip`).
     */
    internal fun resolveResumeTargets(
        origin: String,
        romId: Long,
        container: StreamingContainerConfig,
        explicitSaveId: Long? = null,
        explicitStateId: Long? = null,
    ): Pair<Long?, Long?> {
        if (explicitSaveId != null && container.supportsSavePicker) {
            return explicitStateId to explicitSaveId
        }
        val stateId = explicitStateId ?: when (val res = RommStreamingApi.fetchStates(client, origin, romId)) {
            is com.romm.androidtv.romm.StreamingStatesResult.Success -> res.picks.nativeStateIds.firstOrNull()
            is com.romm.androidtv.romm.StreamingStatesResult.Failure -> null
        }
        if (stateId != null) {
            return stateId to null
        }
        if (!container.supportsSavePicker) {
            return null to null
        }
        val saves = when (val res = com.romm.androidtv.romm.RommSyncApi.listSaves(client, origin, romId)) {
            is com.romm.androidtv.romm.SaveListResult.Success -> res.saves
            is com.romm.androidtv.romm.SaveListResult.Failure -> emptyList()
        }
        if (saves.isEmpty()) return null to null
        val sorted = saves.sortedWith(
            compareByDescending<com.romm.androidtv.romm.ServerSaveInfo> { it.updatedAt?.toEpochMilli() ?: 0L }
                .thenByDescending { it.saveId },
        )
        val containerEmu = container.emulator?.lowercase()
        val picked = when {
            containerEmu == "retroarch" && "save" in container.importKinds ->
                sorted.firstOrNull {
                    it.fileName.endsWith(".srm", ignoreCase = true) ||
                        (it.emulator?.lowercase() == containerEmu && it.fileName.endsWith(".zip", ignoreCase = true))
                } ?: sorted.firstOrNull()
            containerEmu != null ->
                sorted.firstOrNull {
                    it.emulator?.lowercase() == containerEmu && it.fileName.endsWith(".zip", ignoreCase = true)
                } ?: sorted.firstOrNull()
            else -> sorted.firstOrNull()
        }
        return null to picked?.saveId
    }

    private suspend fun pollUntilReady(
        origin: String,
        romId: Long,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean,
        claim: StreamingSessionClaim,
    ) {
        val platform = claim.platform.ifBlank { container.platform }
        val label = claim.label?.ifBlank { container.label } ?: platform.uppercase()
        activePlatform = platform
        val deadline = System.currentTimeMillis() + STATUS_POLL_TIMEOUT_MS

        while (System.currentTimeMillis() < deadline) {
            val statusResult = withContext(Dispatchers.IO) {
                RommStreamingApi.fetchStatus(
                    client = client,
                    origin = origin,
                    platform = platform,
                    claimedAt = claim.claimedAt,
                )
            }
            when (statusResult) {
                is StreamingStatusResult.Success -> {
                    val st = statusResult.status
                    if (st.status.equals("ended", ignoreCase = true)) {
                        sessionReleased.set(true)
                        activeClaim = null
                        _uiState.value = UiState.Error(
                            romId = romId,
                            romTitle = romTitle,
                            container = container,
                            multiplayer = multiplayer,
                            message = st.terminationReason
                                ?: "Streaming session ended before launch completed.",
                            retryable = true,
                        )
                        return
                    }
                    val resolvedUrl = st.host?.let { RommStreamingApi.resolveRoomUrl(origin, it) }
                    if (resolvedUrl != null) {
                        val launchTargetUrl = startStreamProxy(
                            origin = origin,
                            romTitle = romTitle,
                            container = container,
                            multiplayer = multiplayer,
                            claim = claim,
                            upstreamRoomUrl = resolvedUrl,
                        ) ?: resolvedUrl
                        lastWindowLaunchMs = System.currentTimeMillis()
                        val launchRes = withContext(Dispatchers.IO) { launchWindow(launchTargetUrl) }
                        trackBrowserProcess(launchRes.getOrNull())
                        val notice = launchRes.exceptionOrNull()?.let {
                            "Could not launch browser automatically (${it.message}). Use Re-open Stream Window."
                        }
                        _uiState.value = UiState.Active(
                            romTitle = romTitle,
                            container = container,
                            multiplayer = multiplayer,
                            roomUrl = launchTargetUrl,
                            claim = claim,
                            statusNotice = notice,
                        )
                        startHeartbeatLoop(origin, romId, romTitle, container, multiplayer, claim)
                        return
                    }
                    val phaseNote = st.extractionPhase?.takeIf(String::isNotBlank)?.let { " ($it)" }.orEmpty()
                    _uiState.value = UiState.Claiming(
                        romTitle = romTitle,
                        containerLabel = label,
                        message = "Starting $label$phaseNote…",
                    )
                }
                is StreamingStatusResult.Failure -> {
                    // Transient poll failure; keep retrying until deadline.
                }
            }
            delay(STATUS_POLL_INTERVAL_MS)
        }

        if (sessionReleased.compareAndSet(false, true)) {
            activeClaim = null
            withContext(Dispatchers.IO) {
                RommStreamingApi.releaseSession(
                    client = client,
                    origin = origin,
                    platform = platform,
                    save = false,
                    reason = "startup_timeout",
                    container = claim.container,
                    claimedAt = claim.claimedAt,
                )
            }
        }
        _uiState.value = UiState.Error(
            romId = romId,
            romTitle = romTitle,
            container = container,
            multiplayer = multiplayer,
            message = "Timed out waiting for the $label container to start.",
            retryable = true,
        )
    }

    private fun startHeartbeatLoop(
        origin: String,
        romId: Long,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean,
        claim: StreamingSessionClaim,
    ) {
        heartbeatJob?.cancel()
        val platform = claim.platform.ifBlank { container.platform }
        heartbeatJob = scope.launch {
            while (isActive && !sessionReleased.get()) {
                delay(HEARTBEAT_INTERVAL_MS)
                val result = withContext(Dispatchers.IO) {
                    RommStreamingApi.heartbeat(
                        client = client,
                        origin = origin,
                        platform = platform,
                        container = claim.container,
                        claimedAt = claim.claimedAt,
                    )
                }
                if (result is StreamingStatusResult.Success &&
                    result.status.status.equals("ended", ignoreCase = true)
                ) {
                    sessionReleased.set(true)
                    activeClaim = null
                    destroyBrowserProcess()
                    stopStreamProxy()
                    val reason = result.status.terminationReason
                        ?: result.status.endedBy?.let { "Session ended by $it" }
                        ?: "Streaming session ended."
                    _uiState.value = UiState.Error(
                        romId = romId,
                        romTitle = romTitle,
                        container = container,
                        multiplayer = multiplayer,
                        message = reason,
                        retryable = false,
                    )
                    return@launch
                }
            }
        }
    }

    fun reopenStreamWindow() {
        val current = _uiState.value as? UiState.Active ?: return
        val now = System.currentTimeMillis()
        if (now - lastWindowLaunchMs < REOPEN_DEBOUNCE_MS) return
        lastWindowLaunchMs = now
        scope.launch {
            val res = withContext(Dispatchers.IO) { launchWindow(current.roomUrl) }
            res.getOrNull()?.let(::trackBrowserProcess)
            val latest = _uiState.value as? UiState.Active ?: return@launch
            _uiState.value = latest.copy(
                statusNotice = res.exceptionOrNull()?.let { "Failed to open browser: ${it.message}" }
                    ?: "Opened stream window",
            )
        }
    }

    fun performSlotControl(isSave: Boolean, slot: Int) {
        val current = _uiState.value as? UiState.Active ?: return
        val origin = activeOrigin
        val platform = current.claim.platform.ifBlank { current.container.platform }
        _uiState.value = current.copy(
            statusNotice = if (isSave) "Saving state to slot $slot…" else "Loading state from slot $slot…",
        )
        scope.launch {
            val result = withContext(Dispatchers.IO) {
                if (isSave) {
                    RommStreamingApi.saveState(client, origin, platform, slot, current.claim.container, current.claim.claimedAt)
                } else {
                    RommStreamingApi.loadState(client, origin, platform, slot, current.claim.container, current.claim.claimedAt)
                }
            }
            val latest = _uiState.value as? UiState.Active ?: return@launch
            val notice = when (result) {
                is StreamingControlResult.Success ->
                    if (isSave) "Saved state to slot $slot" else "Loaded state from slot $slot"
                is StreamingControlResult.Failure ->
                    result.detail ?: "State action failed (${result.error.name.lowercase()})"
            }
            _uiState.value = latest.copy(statusNotice = notice)
        }
    }

    fun endStream(save: Boolean) {
        val claim = activeClaim
        val origin = activeOrigin
        val platform = claim?.platform?.ifBlank { activePlatform } ?: activePlatform
        val current = _uiState.value
        if (current is UiState.Active) {
            _uiState.value = current.copy(
                exiting = true,
                statusNotice = if (save) "Saving progress and releasing container…" else "Disconnecting…",
            )
        }
        sessionJob?.cancel()
        heartbeatJob?.cancel()
        destroyBrowserProcess()
        stopStreamProxy()

        if (claim == null || !sessionReleased.compareAndSet(false, true)) {
            activeClaim = null
            _uiState.value = UiState.Idle
            return
        }
        activeClaim = null

        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    if (save) {
                        when (
                            val res = RommStreamingApi.saveAndExit(
                                client = client,
                                origin = origin,
                                platform = platform,
                                slot = 0,
                                wait = true,
                                container = claim.container,
                                claimedAt = claim.claimedAt,
                            )
                        ) {
                            is StreamingSaveAndExitResult.Success -> {
                                if (!res.info.released) {
                                    RommStreamingApi.releaseSession(
                                        client, origin, platform, save = false,
                                        container = claim.container, claimedAt = claim.claimedAt,
                                    )
                                }
                                Unit
                            }
                            is StreamingSaveAndExitResult.Failure -> {
                                RommStreamingApi.releaseSession(
                                    client, origin, platform, save = false,
                                    container = claim.container, claimedAt = claim.claimedAt,
                                )
                                Unit
                            }
                        }
                    } else {
                        RommStreamingApi.releaseSession(
                            client, origin, platform, save = false,
                            container = claim.container, claimedAt = claim.claimedAt,
                        )
                    }
                }
            } catch (c: CancellationException) {
                throw c
            } catch (e: Exception) {
                log.log(Level.WARNING, "Error releasing desktop streaming session", e)
            }
            _uiState.value = UiState.Idle
        }
    }

    fun dismiss() {
        val current = _uiState.value
        if (current is UiState.Active || current is UiState.Claiming) {
            endStream(save = false)
        } else {
            sessionJob?.cancel()
            heartbeatJob?.cancel()
            _uiState.value = UiState.Idle
        }
    }

    /** Synchronous best-effort cleanup called when the desktop app closes. */
    fun closeBlocking() {
        sessionJob?.cancel()
        heartbeatJob?.cancel()
        destroyBrowserProcess()
        stopStreamProxy()
        val claim = activeClaim
        if (claim != null && sessionReleased.compareAndSet(false, true)) {
            activeClaim = null
            val platform = claim.platform.ifBlank { activePlatform }
            runCatching {
                RommStreamingApi.saveAndExit(
                    client = client,
                    origin = activeOrigin,
                    platform = platform,
                    slot = 0,
                    wait = false,
                    container = claim.container,
                    claimedAt = claim.claimedAt,
                )
            }
        }
        _uiState.value = UiState.Idle
    }

    private fun startStreamProxy(
        origin: String,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean,
        claim: StreamingSessionClaim,
        upstreamRoomUrl: String,
    ): String? {
        stopStreamProxy()
        val platform = claim.platform.ifBlank { container.platform }
        val label = claim.label?.ifBlank { container.label } ?: platform.uppercase()
        return runCatching {
            val proxy = DesktopStreamProxy(
                upstreamOrigin = origin,
                client = client,
                overlayConfigBuilder = { token ->
                    DesktopStreamOverlayScript.Config(
                        controlToken = token,
                        romTitle = romTitle,
                        containerLabel = label,
                        multiplayer = multiplayer,
                        supportsLiveStates = container.supportsLiveStates,
                        maxSlots = container.capabilities.maxSlots,
                        initialBitrateKbps = preferredBitrateKbps,
                    )
                },
                onSlotControl = { isSave, slot ->
                    val result = if (isSave) {
                        RommStreamingApi.saveState(client, origin, platform, slot, claim.container, claim.claimedAt)
                    } else {
                        RommStreamingApi.loadState(client, origin, platform, slot, claim.container, claim.claimedAt)
                    }
                    when (result) {
                        is StreamingControlResult.Success ->
                            true to (if (isSave) "Saved state to slot #$slot" else "Loaded state from slot #$slot")
                        is StreamingControlResult.Failure ->
                            false to (result.detail ?: "State action failed (${result.error.name.lowercase()})")
                    }
                },
                onBitrateSelected = { kbps -> preferredBitrateKbps = kbps },
                onExit = { save -> endStream(save = save) },
            )
            streamProxy = proxy
            proxy.toLocalRoomUrl(upstreamRoomUrl)
        }.onFailure { e ->
            log.log(Level.WARNING, "Failed to start local stream proxy; falling back to direct URL", e)
        }.getOrNull()
    }

    private fun stopStreamProxy() {
        val proxy = streamProxy ?: return
        streamProxy = null
        runCatching { proxy.close() }
    }

    private fun trackBrowserProcess(proc: Process?) {
        browserProcess = proc
        if (proc == null) {
            _streamWindowAlive.value = false
            return
        }
        val startedAtMs = System.currentTimeMillis()
        _streamWindowAlive.value = proc.isAlive
        runCatching {
            proc.onExit().thenRun {
                if (browserProcess === proc) {
                    browserProcess = null
                    _streamWindowAlive.value = false
                    // Only treat exit as "user closed the stream window" when the process ran
                    // long enough not to be a Chromium IPC handoff to an existing browser instance.
                    if (System.currentTimeMillis() - startedAtMs >= 3_000L &&
                        _uiState.value is UiState.Active
                    ) {
                        _streamWindowClosedSeq.value = _streamWindowClosedSeq.value + 1
                    }
                }
            }
        }
    }

    private fun destroyBrowserProcess() {
        val proc = browserProcess ?: return
        browserProcess = null
        _streamWindowAlive.value = false
        runCatching {
            if (proc.isAlive) proc.destroy()
        }
    }

    companion object {
        private val log: Logger = Logger.getLogger(DesktopStreamSessionManager::class.java.name)
    }
}
