package com.romm.desktop.streaming

import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.romm.JoinStreamResult
import com.romm.androidtv.romm.JoinableStreamSession
import com.romm.androidtv.romm.RommStreamingApi
import com.romm.androidtv.romm.StreamResumeChoice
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
    private val pauseShortcutProvider: () -> StreamPauseShortcut = { StreamPauseShortcut.DEFAULT },
    private val onPauseShortcutChanged: (StreamPauseShortcut) -> Unit = {},
    private val allowDisplayModeToggle: Boolean = true,
    private val launchWindow: (String, Boolean) -> Result<DesktopBrowserLauncher.ManagedAppWindow> = { url, fullscreen ->
        DesktopBrowserLauncher.openManagedAppWindow(
            url = url,
            fullscreen = fullscreen,
            enableWindowControl = allowDisplayModeToggle,
        )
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
            val resumeChoice: StreamResumeChoice = StreamResumeChoice.Latest,
        ) : UiState
        data class Active(
            val romTitle: String,
            val container: StreamingContainerConfig,
            val multiplayer: Boolean,
            val roomUrl: String,
            val claim: StreamingSessionClaim,
            val isJoiner: Boolean = false,
            val hostUsername: String? = null,
            val pauseShortcutLabel: String = "L3 + R3",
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
            val resumeChoice: StreamResumeChoice = StreamResumeChoice.Latest,
            val joinSession: JoinableStreamSession? = null,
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
    private var browserCdpPort: Int? = null
    @Volatile
    private var streamFullscreen: Boolean = true
    @Volatile
    private var streamProxy: DesktopStreamProxy? = null
    @Volatile
    private var preferredBitrateKbps: Int? = null
    @Volatile
    private var lastWindowLaunchMs: Long = 0L
    private var sessionJob: Job? = null
    private var heartbeatJob: Job? = null
    private var initialFullscreenJob: Job? = null

    fun joinSession(session: JoinableStreamSession) {
        val origin = originProvider().trim()
        val label = session.label ?: session.platformDisplayName ?: session.platform.uppercase()
        val title = session.romName ?: session.platformDisplayName ?: session.platform.uppercase()
        val syntheticContainer = StreamingContainerConfig(
            platform = session.platform,
            host = "",
            label = label,
            supportsLiveStates = false,
        )
        if (origin.isBlank()) {
            _uiState.value = UiState.Error(
                romId = session.romId ?: -1L,
                romTitle = title,
                container = syntheticContainer,
                multiplayer = true,
                message = "RomM server address is not configured.",
                retryable = false,
                joinSession = session,
            )
            return
        }

        sessionJob?.cancel()
        heartbeatJob?.cancel()
        sessionReleased.set(true) // Joiners never own or release the host's container.
        activeClaim = null
        activeOrigin = origin
        activePlatform = session.platform
        val hostPrefix = session.hostUsername?.let { "$it's " }.orEmpty()
        _uiState.value = UiState.Claiming(
            romTitle = title,
            containerLabel = label,
            message = "Joining ${hostPrefix}multiplayer session for $title…",
        )

        sessionJob = scope.launch {
            val joinResult = withContext(Dispatchers.IO) {
                RommStreamingApi.joinSession(
                    client = client,
                    origin = origin,
                    platform = session.platform,
                    container = session.container,
                )
            }
            when (joinResult) {
                is JoinStreamResult.Success -> {
                    val joined = joinResult.session
                    val resolvedTitle = joined.romName?.takeIf(String::isNotBlank) ?: title
                    val resolvedLabel = joined.label.ifBlank { label }
                    val container = syntheticContainer.copy(platform = joined.platform, label = resolvedLabel)
                    val resolvedUrl = RommStreamingApi.resolveRoomUrl(origin, joined.host)
                    if (resolvedUrl == null) {
                        _uiState.value = UiState.Error(
                            romId = joined.romId ?: session.romId ?: -1L,
                            romTitle = resolvedTitle,
                            container = container,
                            multiplayer = true,
                            message = "Server returned an invalid room URL for this multiplayer session.",
                            retryable = false,
                            joinSession = session,
                        )
                        return@launch
                    }
                    val claimStub = StreamingSessionClaim(
                        platform = joined.platform,
                        container = session.container,
                        label = resolvedLabel,
                        romName = resolvedTitle,
                        claimedAt = null,
                    )
                    streamFullscreen = true
                    val launchTargetUrl = startStreamProxy(
                        origin = origin,
                        romTitle = resolvedTitle,
                        container = container,
                        multiplayer = true,
                        claim = claimStub,
                        upstreamRoomUrl = resolvedUrl,
                        isJoiner = true,
                        hostUsername = session.hostUsername,
                    ) ?: resolvedUrl
                    lastWindowLaunchMs = System.currentTimeMillis()
                    val launchRes = withContext(Dispatchers.IO) { launchWindow(launchTargetUrl, streamFullscreen) }
                    trackManagedWindow(launchRes.getOrNull())
                    val notice = launchRes.exceptionOrNull()?.let {
                        "Could not launch browser automatically (${it.message}). Use Re-open Stream Window."
                    }
                    _uiState.value = UiState.Active(
                        romTitle = resolvedTitle,
                        container = container,
                        multiplayer = true,
                        roomUrl = launchTargetUrl,
                        claim = claimStub,
                        isJoiner = true,
                        hostUsername = session.hostUsername,
                        pauseShortcutLabel = currentPauseShortcutSummary(),
                        statusNotice = notice,
                    )
                }
                is JoinStreamResult.Failure -> {
                    _uiState.value = UiState.Error(
                        romId = session.romId ?: -1L,
                        romTitle = title,
                        container = syntheticContainer,
                        multiplayer = true,
                        message = joinResult.detail
                            ?: "Could not join multiplayer session (${joinResult.error.name.lowercase().replace('_', ' ')}).",
                        retryable = joinResult.httpCode != 404 && joinResult.httpCode != 403,
                        joinSession = session,
                    )
                }
            }
        }
    }

    fun startStream(
        romId: Long,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean = false,
        cardImport: String? = null,
        resumeChoice: StreamResumeChoice = StreamResumeChoice.Latest,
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
                resumeChoice = resumeChoice,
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
            val (resolvedStateId, resolvedSaveId) = withContext(Dispatchers.IO) {
                RommStreamingApi.resolveClaimTargets(
                    client = client,
                    origin = origin,
                    romId = romId,
                    container = container,
                    choice = resumeChoice,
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
                        resumeChoice = resumeChoice,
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
                        resumeChoice = resumeChoice,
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
                        resumeChoice = resumeChoice,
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
                        resumeChoice = resumeChoice,
                    )
                }
            }
        }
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
                        streamFullscreen = true
                        val launchTargetUrl = startStreamProxy(
                            origin = origin,
                            romTitle = romTitle,
                            container = container,
                            multiplayer = multiplayer,
                            claim = claim,
                            upstreamRoomUrl = resolvedUrl,
                        ) ?: resolvedUrl
                        lastWindowLaunchMs = System.currentTimeMillis()
                        val launchRes = withContext(Dispatchers.IO) { launchWindow(launchTargetUrl, streamFullscreen) }
                        trackManagedWindow(launchRes.getOrNull())
                        val notice = launchRes.exceptionOrNull()?.let {
                            "Could not launch browser automatically (${it.message}). Use Re-open Stream Window."
                        }
                        _uiState.value = UiState.Active(
                            romTitle = romTitle,
                            container = container,
                            multiplayer = multiplayer,
                            roomUrl = launchTargetUrl,
                            claim = claim,
                            pauseShortcutLabel = currentPauseShortcutSummary(),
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
            val res = withContext(Dispatchers.IO) { launchWindow(current.roomUrl, streamFullscreen) }
            res.getOrNull()?.let(::trackManagedWindow)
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

    private fun currentPauseShortcutSummary(
        shortcut: StreamPauseShortcut = pauseShortcutProvider(),
    ): String = shortcut.summaryLabel(
        labelFormatter = { com.romm.desktop.ui.screens.controller.desktopBindingLabel(it) },
    )

    private fun startStreamProxy(
        origin: String,
        romTitle: String,
        container: StreamingContainerConfig,
        multiplayer: Boolean,
        claim: StreamingSessionClaim,
        upstreamRoomUrl: String,
        isJoiner: Boolean = false,
        hostUsername: String? = null,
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
                        isJoiner = isJoiner,
                        hostUsername = hostUsername,
                        supportsLiveStates = !isJoiner && container.supportsLiveStates,
                        maxSlots = if (isJoiner) 0 else container.capabilities.maxSlots,
                        initialBitrateKbps = preferredBitrateKbps,
                        initialPauseShortcut = pauseShortcutProvider(),
                        initialFullscreen = streamFullscreen,
                        allowDisplayModeToggle = allowDisplayModeToggle,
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
                onPauseShortcutUpdated = { updated ->
                    onPauseShortcutChanged(updated)
                    val cur = _uiState.value as? UiState.Active
                    if (cur != null) {
                        _uiState.value = cur.copy(
                            pauseShortcutLabel = currentPauseShortcutSummary(updated),
                        )
                    }
                },
                onQueryDisplayMode = {
                    val cdpPort = browserCdpPort
                    if (cdpPort != null) {
                        DesktopBrowserWindowController.queryFullscreen(cdpPort)?.also { live ->
                            streamFullscreen = live
                        } ?: streamFullscreen
                    } else {
                        streamFullscreen
                    }
                },
                onDisplayModeToggle = { requestedFullscreen ->
                    toggleStreamDisplayMode(requestedFullscreen)
                },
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

    private fun toggleStreamDisplayMode(requestedFullscreen: Boolean?): Pair<Boolean, Boolean> {
        if (!allowDisplayModeToggle) return false to streamFullscreen
        val cdpPort = browserCdpPort
        if (cdpPort != null) {
            val result = DesktopBrowserWindowController.setOrToggleFullscreen(
                cdpPort = cdpPort,
                targetFullscreen = requestedFullscreen,
            )
            if (result != null && result.applied) {
                streamFullscreen = result.fullscreen
                return true to result.fullscreen
            }
        }
        // Fallback for non-CDP browsers (e.g. Firefox): relaunch the tracked browser window
        // in the requested mode while keeping the container session and proxy alive.
        val current = _uiState.value as? UiState.Active ?: return false to streamFullscreen
        val targetFullscreen = requestedFullscreen ?: !streamFullscreen
        if (browserProcess != null) {
            streamFullscreen = targetFullscreen
            lastWindowLaunchMs = System.currentTimeMillis()
            destroyBrowserProcess()
            val relaunch = launchWindow(current.roomUrl, targetFullscreen)
            relaunch.getOrNull()?.let(::trackManagedWindow)
            return relaunch.isSuccess to streamFullscreen
        }
        return false to streamFullscreen
    }

    private fun trackManagedWindow(handle: DesktopBrowserLauncher.ManagedAppWindow?) {
        initialFullscreenJob?.cancel()
        initialFullscreenJob = null
        browserCdpPort = handle?.cdpPort
        trackBrowserProcess(handle?.process)
        val cdpPort = handle?.cdpPort
        if (cdpPort != null && streamFullscreen && com.romm.desktop.isMacOsHost()) {
            // Google Chrome on macOS ignores `--start-fullscreen` on `--app=` windows and
            // can leave the initial WebRTC `<video>` layer black until the window transitions
            // size. Applying fullscreen via CDP once Chrome's page target is ready fixes both.
            initialFullscreenJob = scope.launch(Dispatchers.IO) {
                for (attempt in 0 until 20) {
                    if (!isActive || browserCdpPort != cdpPort) break
                    delay(250L)
                    val currentlyFullscreen =
                        DesktopBrowserWindowController.queryFullscreen(cdpPort) ?: continue
                    if (!currentlyFullscreen) {
                        DesktopBrowserWindowController.setOrToggleFullscreen(
                            cdpPort = cdpPort,
                            targetFullscreen = true,
                        )
                    }
                    break
                }
            }
        }
    }

    private fun trackBrowserProcess(proc: Process?) {
        browserProcess = proc
        if (proc == null) {
            browserCdpPort = null
            _streamWindowAlive.value = false
            return
        }
        val startedAtMs = System.currentTimeMillis()
        _streamWindowAlive.value = proc.isAlive
        runCatching {
            proc.onExit().thenRun {
                if (browserProcess === proc) {
                    browserProcess = null
                    browserCdpPort = null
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
        initialFullscreenJob?.cancel()
        initialFullscreenJob = null
        val proc = browserProcess ?: return
        val cdpPort = browserCdpPort
        browserProcess = null
        browserCdpPort = null
        _streamWindowAlive.value = false
        if (cdpPort != null) {
            runCatching { DesktopBrowserWindowController.closeBrowser(cdpPort) }
        }
        runCatching {
            proc.descendants().forEach { child ->
                runCatching { child.destroy() }
            }
            if (proc.isAlive) proc.destroy()
        }
    }

    companion object {
        private val log: Logger = Logger.getLogger(DesktopStreamSessionManager::class.java.name)
    }
}
