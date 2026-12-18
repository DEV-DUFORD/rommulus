package com.romm.androidtv.streaming

import com.romm.androidtv.library.ui.localizeMessage
import com.romm.androidtv.library.ui.localizedMessage
import com.romm.androidtv.R
import androidx.compose.ui.res.stringResource
import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.graphics.Color as AndroidColor
import android.hardware.input.InputManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Build
import android.os.Bundle
import android.os.Process
import android.util.Base64
import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.webkit.ConsoleMessage
import android.webkit.CookieManager
import android.webkit.JavascriptInterface
import android.webkit.PermissionRequest
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Menu
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.lifecycleScope
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import com.romm.androidtv.auth.SessionStore
import com.romm.androidtv.controller.capture.CaptureTarget
import com.romm.androidtv.controller.capture.ControllerBindingCaptureCoordinator
import com.romm.androidtv.controller.capture.ControllerBindingCaptureState
import com.romm.androidtv.controller.config.BindingLabelFormatter
import com.romm.androidtv.controller.config.BindingSlot
import com.romm.androidtv.controller.config.ControllerConfigDatabase
import com.romm.androidtv.controller.config.ControllerConfigRepository
import com.romm.androidtv.controller.config.CoreControlId
import com.romm.androidtv.controller.config.CoreControllerProfiles
import com.romm.androidtv.controller.config.RoomControllerConfigRepository
import com.romm.androidtv.controller.config.StreamPauseShortcut
import com.romm.androidtv.controller.model.PhysicalControl
import com.romm.androidtv.controller.ui.ControllerCaptureDialog
import com.romm.androidtv.library.ui.RommTvColors
import com.romm.androidtv.library.ui.TvButton
import com.romm.androidtv.library.ui.TvOutlinedButton
import com.romm.androidtv.library.ui.tvButtonFocus
import com.romm.androidtv.network.RommOkHttpClient
import com.romm.androidtv.network.RommServerAddress
import com.romm.androidtv.network.ServerAddressResult
import com.romm.androidtv.platform.currentDeviceProfile
import com.romm.androidtv.romm.ClientTokenStore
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
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.concurrent.atomic.AtomicBoolean

private const val TAG = "RommStreamingActivity"
private const val STATUS_POLL_INTERVAL_MS = 1_200L
private const val STATUS_POLL_TIMEOUT_MS = 90_000L
private const val HEARTBEAT_INTERVAL_MS = 30_000L
private const val PREFS_STREAMING = "romm_streaming_prefs"
private const val KEY_VIDEO_BITRATE_KBPS = "video_bitrate_kbps"
private const val KEY_CONTROLLER_RUMBLE_ENABLED = "controller_rumble_enabled"

/**
 * Injected into the Webstation / Selkies streaming room page on load to hide
 * all web overlay chrome (purple Selkies sidebar handle, floating keyboard button,
 * Webstation video/chat strips) so only the full-screen game canvas is visible.
 */
private val HIDE_SELKIES_UI_JS = """
    (function() {
        var outerCss = '#video-grid,#chat-dock,#chat-peek,#video-toggle-handle,#touch-opacity-popover{display:none!important;visibility:hidden!important;pointer-events:none!important;}' +
            '#content,#session-frame{width:100vw!important;height:100vh!important;inset:0!important;}';
        var innerCss = '#dashboard-root{display:none!important;visibility:hidden!important;pointer-events:none!important;}' +
            'html,body,canvas,video{cursor:none!important;}' +
            'body>canvas[style*="999999"]{display:none!important;visibility:hidden!important;}';
        function inject(doc, id, css) {
            try {
                if (!doc || doc.getElementById(id)) return;
                var st = doc.createElement('style');
                st.id = id;
                st.textContent = css;
                (doc.head || doc.documentElement).appendChild(st);
            } catch (e) {}
        }
        inject(document, 'romm-hide-webstation-ui', outerCss);
        inject(document, 'romm-hide-selkies-ui', innerCss);
        function hideInFrames() {
            var frames = document.querySelectorAll('iframe');
            for (var i = 0; i < frames.length; i++) {
                (function(f) {
                    try { inject(f.contentDocument, 'romm-hide-selkies-ui', innerCss); } catch (e) {}
                    try {
                        f.addEventListener('load', function() {
                            try { inject(f.contentDocument, 'romm-hide-selkies-ui', innerCss); } catch (e) {}
                        });
                    } catch (e) {}
                })(frames[i]);
            }
        }
        hideInFrames();
    })();
""".trimIndent()

/**
 * Video bitrate presets offered in the streaming pause menu.
 * Values are in kbps (`null` = leave server default untouched).
 */
internal data class StreamBitrateOption(
    val label: String,
    val kbps: Int?,
)

internal val STREAM_BITRATE_OPTIONS: List<StreamBitrateOption> = listOf(
    StreamBitrateOption("Auto (Default)", null),
    StreamBitrateOption("2 Mbps", 2_000),
    StreamBitrateOption("4 Mbps", 4_000),
    StreamBitrateOption("8 Mbps", 8_000),
    StreamBitrateOption("12 Mbps", 12_000),
    StreamBitrateOption("16 Mbps", 16_000),
    StreamBitrateOption("20 Mbps", 20_000),
)

/**
 * Valid manual stream resolution presets (matching Selkies's supported presets
 * plus common 4:3 resolutions for classic games). Applied only when explicitly
 * chosen in the in-game stream pause menu — never switched automatically.
 */
internal data class StreamResolutionOption(
    val label: String,
    val shortLabel: String,
    val width: Int,
    val height: Int,
)

internal val STREAM_RESOLUTION_OPTIONS: List<StreamResolutionOption> = listOf(
    StreamResolutionOption("1280 × 720 (16:9 — Default)", "1280×720", 1280, 720),
    StreamResolutionOption("1280 × 800 (16:10)", "1280×800", 1280, 800),
    StreamResolutionOption("1920 × 1080 (16:9)", "1920×1080", 1920, 1080),
    StreamResolutionOption("1440 × 1080 (4:3)", "1440×1080 (4:3)", 1440, 1080),
    StreamResolutionOption("1280 × 960 (4:3)", "1280×960 (4:3)", 1280, 960),
    StreamResolutionOption("1024 × 768 (4:3)", "1024×768 (4:3)", 1024, 768),
    StreamResolutionOption("800 × 600 (4:3)", "800×600 (4:3)", 800, 600),
    StreamResolutionOption("640 × 480 (4:3)", "640×480 (4:3)", 640, 480),
    StreamResolutionOption("1366 × 768 (16:9)", "1366×768", 1366, 768),
    StreamResolutionOption("1920 × 1200 (16:10)", "1920×1200", 1920, 1200),
    StreamResolutionOption("2560 × 1440 (16:9)", "2560×1440", 2560, 1440),
    StreamResolutionOption("3840 × 2160 (16:9)", "3840×2160", 3840, 2160),
)

internal val DEFAULT_STREAM_PAUSE_SHORTCUT = StreamPauseShortcut.DEFAULT

/**
 * Full-screen remote container streaming client for RomM 5.1+ / 5.4+ (`/api/streaming/...`).
 *
 * Lifecycle:
 * 1. Claims a remote emulator container (`POST /api/streaming/sessions`), handling
 *    428 memory-card import prompts and 409 busy containers cleanly.
 * 2. Polls `GET /api/streaming/sessions/{platform}/status` until the Selkies room URL
 *    is ready, surfacing any container extraction progress.
 * 3. Renders the Selkies room URL inside a hardware-accelerated full-screen [WebView]
 *    focused for gamepad/keyboard input.
 * 4. Sends periodic heartbeats (`POST /api/streaming/sessions/{platform}/heartbeat`)
 *    every 30s and surfaces server/admin termination notices.
 * 5. Exposes an in-stream control overlay (Back / Menu) for Resume, Save State,
 *    Load State, Volume, Mute, Save & Exit, and Disconnect.
 */
class StreamingActivity : ComponentActivity() {

    internal enum class StreamSubMenu {
        NONE,
        CONTROLLER_PORTS,
        ASSIGN_PORT_PLAYER,
        BITRATE,
        RESOLUTION,
        PAUSE_SHORTCUT,
        SAVE_STATES,
        DISCONNECT_CONFIRM,
    }

    internal sealed interface UiState {
        data class Claiming(val message: String) : UiState
        data class MemoryCardPrompt(val summary: String?, val reason: String?) : UiState
        data class Active(
            val roomUrl: String,
            val claim: StreamingSessionClaim,
            val overlayOpen: Boolean = false,
            val subMenu: StreamSubMenu = StreamSubMenu.NONE,
            val selectedBitrateKbps: Int? = null,
            val selectedResolution: StreamResolutionOption? = null,
            val rumbleEnabled: Boolean = StreamRumbleSafeguard.defaultEnabledForSdk(),
            val pauseShortcut: StreamPauseShortcut = DEFAULT_STREAM_PAUSE_SHORTCUT,
            val capturingShortcutSlot: BindingSlot? = null,
            val captureConnectedDeviceName: String? = null,
            val roomParticipants: List<StreamRoomParticipant> = emptyList(),
            val connectedLocalGamepadCount: Int = 0,
            val selectedPortForAssignment: Int? = null,
            val statusNotice: String? = null,
            val exiting: Boolean = false,
        ) : UiState
        data class Error(val message: String, val retryable: Boolean = true) : UiState
    }

    private val uiState = MutableStateFlow<UiState>(UiState.Claiming("Connecting to streaming container…"))
    private val sessionReleased = AtomicBoolean(false)

    private var romId: Long = -1L
    private var romTitle: String = ""
    private var platformSlug: String = ""
    private var origin: String = ""
    private var containerLabel: String = ""
    private var maxSlots: Int = 0
    private var supportsLiveStates: Boolean = false
    private var supportsSavePicker: Boolean = false
    private var emulatorName: String? = null
    private var importKinds: List<String> = emptyList()
    private var multiplayer: Boolean = false
    private var isJoiner: Boolean = false
    private var joinContainer: String? = null
    private var hostUsername: String? = null
    private var startFresh: Boolean = false
    private var stateId: Long? = null
    private var saveId: Long? = null

    private var activeClaim: StreamingSessionClaim? = null
    private var heartbeatJob: Job? = null
    private var streamWebView: WebView? = null
    private val nativeAudioBridge = NativeStreamAudioBridge()
    private val multiplayerBridge = object {
        @JavascriptInterface
        fun onRoomState(viewersJson: String) {
            val participants = parseStreamRoomParticipants(viewersJson)
            runOnUiThread {
                val current = uiState.value as? UiState.Active ?: return@runOnUiThread
                uiState.value = current.copy(roomParticipants = participants)
            }
        }
    }

    // Controller "Open Menu" shortcut state (persisted under CoreControllerProfiles.STREAMING_CORE_ID)
    @Volatile
    private var pauseMenuShortcut: StreamPauseShortcut = DEFAULT_STREAM_PAUSE_SHORTCUT
    private val pressedKeysPerDevice = mutableMapOf<Int, MutableSet<Int>>()
    private val axisValuesPerDevice = mutableMapOf<Int, MutableMap<Int, Float>>()
    private val pauseChordActivePerDevice = mutableMapOf<Int, Boolean>()

    private val controllerConfigRepository: ControllerConfigRepository by lazy {
        RoomControllerConfigRepository.create(ControllerConfigDatabase.database(applicationContext))
    }
    private val captureCoordinator: ControllerBindingCaptureCoordinator by lazy {
        ControllerBindingCaptureCoordinator(lifecycleScope)
    }

    private val streamingPrefs by lazy {
        getSharedPreferences(PREFS_STREAMING, MODE_PRIVATE)
    }

    private val sessionStore by lazy {
        SessionStore(getSharedPreferences(SessionStore.PREFS_NAME, MODE_PRIVATE))
    }
    private val tokenStore by lazy { ClientTokenStore(this) }
    private val apiClient by lazy {
        RommOkHttpClient.nativeClient(
            originProvider = {
                RommServerAddress.parseAndNormalize(origin) as? ServerAddressResult.Valid
            },
            tokenProvider = {
                val sess = sessionStore.current() ?: return@nativeClient null
                tokenStore.getToken(sess.origin, sess.username.orEmpty())?.raw
            },
        )
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        romId = intent.getLongExtra(EXTRA_ROM_ID, -1L)
        romTitle = intent.getStringExtra(EXTRA_ROM_TITLE).orEmpty()
        platformSlug = intent.getStringExtra(EXTRA_PLATFORM_SLUG).orEmpty()
        origin = intent.getStringExtra(EXTRA_ORIGIN).orEmpty()
        containerLabel = intent.getStringExtra(EXTRA_CONTAINER_LABEL).orEmpty()
        maxSlots = intent.getIntExtra(EXTRA_MAX_SLOTS, 0)
        supportsLiveStates = intent.getBooleanExtra(EXTRA_SUPPORTS_LIVE_STATES, false)
        supportsSavePicker = intent.getBooleanExtra(EXTRA_SUPPORTS_SAVE_PICKER, false)
        emulatorName = intent.getStringExtra(EXTRA_EMULATOR_NAME)
        importKinds = intent.getStringArrayListExtra(EXTRA_IMPORT_KINDS).orEmpty()
        multiplayer = intent.getBooleanExtra(EXTRA_MULTIPLAYER, false)
        isJoiner = intent.getBooleanExtra(EXTRA_JOIN_SESSION, false)
        joinContainer = intent.getStringExtra(EXTRA_JOIN_CONTAINER)?.takeIf(String::isNotBlank)
        hostUsername = intent.getStringExtra(EXTRA_HOST_USERNAME)?.takeIf(String::isNotBlank)
        startFresh = intent.getBooleanExtra(EXTRA_START_FRESH, false)
        stateId = intent.getLongExtra(EXTRA_STATE_ID, -1L).takeIf { it > 0L }
        saveId = intent.getLongExtra(EXTRA_SAVE_ID, -1L).takeIf { it > 0L }

        if ((!isJoiner && romId <= 0L) || platformSlug.isBlank() || origin.isBlank()) {
            finish()
            return
        }

        val inputManager = getSystemService(INPUT_SERVICE) as InputManager
        inputManager.registerInputDeviceListener(captureCoordinator, null)
        observeConfiguredPauseMenuShortcut()
        observeShortcutCaptureResults()

        applyImmersiveMode(true)
        setContent {
            com.romm.androidtv.platform.ProvideDeviceProfile {
                val state by uiState.collectAsState()
                val captureState by captureCoordinator.state.collectAsState()
                StreamingRoot(
                    state = state,
                    captureState = captureState,
                    romTitle = romTitle,
                    containerLabel = containerLabel.ifBlank { platformSlug.uppercase() },
                    multiplayer = multiplayer,
                    isJoiner = isJoiner,
                    hostUsername = hostUsername,
                    maxSlots = maxSlots,
                    supportsLiveStates = supportsLiveStates,
                    httpClient = apiClient,
                    nativeAudioBridge = nativeAudioBridge,
                    multiplayerBridge = multiplayerBridge,
                    onWebViewCreated = { streamWebView = it },
                    onStreamPageReady = { applySavedBitrateIfConfigured() },
                    onRetry = {
                        if (isJoiner) startJoinFlow() else startClaimFlow(cardImport = null)
                    },
                    onCardImportDecision = { decision -> startClaimFlow(cardImport = decision) },
                    onToggleOverlay = { open -> toggleOverlay(open) },
                    onOpenSubMenu = { sub -> openSubMenu(sub) },
                    onOpenAssignPort = { port -> openAssignPortMenu(port) },
                    onAssignPort = { participant, port -> performAssignPort(participant, port) },
                    onUnassignPort = { holder, port -> performUnassignPort(holder, port) },
                    onAssignHostLocalPorts = { host -> performAssignHostLocalPorts(host) },
                    onSelectBitrate = { kbps -> performSelectBitrate(kbps) },
                    onSelectResolution = { res -> performSelectResolution(res) },
                    onToggleRumble = { performToggleRumble() },
                    onStartShortcutCapture = { slot -> beginShortcutCapture(slot) },
                    onDismissShortcutCapture = { cancelShortcutCapture() },
                    onClearShortcutCapture = { clearCapturingShortcutSlot() },
                    onResetShortcutDefault = { resetStreamPauseShortcut() },
                    onDisableShortcut = { disableStreamPauseShortcut() },
                    onSaveState = { slot -> performSlotControl(isSave = true, slot = slot) },
                    onLoadState = { slot -> performSlotControl(isSave = false, slot = slot) },
                    onSaveAndExit = { performExit(save = true) },
                    onDisconnectWithoutSaving = { performExit(save = false) },
                    onClose = { finish() },
                )
            }
        }

        if (isJoiner) {
            startJoinFlow()
        } else {
            startClaimFlow(cardImport = null)
        }
    }

    private fun observeConfiguredPauseMenuShortcut() {
        lifecycleScope.launch {
            runCatching {
                controllerConfigRepository
                    .observeCore(CoreControllerProfiles.STREAMING_CORE_ID)
                    .collect { config ->
                        val shortcut = StreamPauseShortcut.fromConfig(config)
                        pauseMenuShortcut = shortcut
                        val current = uiState.value as? UiState.Active
                        if (current != null && current.pauseShortcut != shortcut) {
                            uiState.value = current.copy(pauseShortcut = shortcut)
                        }
                    }
            }.onFailure { e ->
                Log.w(TAG, "Falling back to default L3+R3 pause menu shortcut", e)
            }
        }
    }

    private fun observeShortcutCaptureResults() {
        lifecycleScope.launch {
            captureCoordinator.state.collect { captureState ->
                val current = uiState.value as? UiState.Active ?: return@collect
                val activeSlot = current.capturingShortcutSlot ?: return@collect
                when (captureState) {
                    is ControllerBindingCaptureState.Result -> {
                        uiState.value = current.copy(
                            capturingShortcutSlot = null,
                            captureConnectedDeviceName = null,
                            statusNotice = "${activeSlot.displayName} button set to ${BindingLabelFormatter.label(captureState.binding)}",
                        )
                        withContext(Dispatchers.IO) {
                            controllerConfigRepository.setBinding(
                                coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                                playerIndex = 0,
                                controlId = CoreControlId.PAUSE_MENU,
                                binding = captureState.binding,
                                bindingSlot = activeSlot,
                            )
                        }
                    }
                    ControllerBindingCaptureState.Cancelled -> {
                        uiState.value = current.copy(
                            capturingShortcutSlot = null,
                            captureConnectedDeviceName = null,
                        )
                    }
                    ControllerBindingCaptureState.Idle,
                    ControllerBindingCaptureState.AwaitingNeutral,
                    ControllerBindingCaptureState.Capturing,
                    ControllerBindingCaptureState.TimedOut,
                    ControllerBindingCaptureState.NoDeviceAssigned -> Unit
                }
            }
        }
    }

    private fun connectedPhysicalGamepads(): List<InputDevice> =
        InputDevice.getDeviceIds().toList().mapNotNull { id ->
            val device = InputDevice.getDevice(id) ?: return@mapNotNull null
            if (device.isVirtual) return@mapNotNull null
            val sources = device.sources
            val isGamepad = (sources and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
                (sources and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
            if (isGamepad) device else null
        }

    /**
     * Returns connected physical gamepads excluding virtual helpers (such as Android TV's
     * `virtual-search` / `virtual-remote`, which advertise SOURCE_GAMEPAD via Generic.kl with
     * `isVirtual == false`) and TV remotes (such as NVIDIA SHIELD Remote).
     */
    private fun connectedRealGamepads(): List<InputDevice> =
        connectedPhysicalGamepads().filter { device ->
            if (isExcludedLocalGamepad(isVirtual = device.isVirtual, name = device.name)) {
                return@filter false
            }
            val hasJoystickAxes = device.motionRanges?.any { range ->
                when (range.axis) {
                    MotionEvent.AXIS_X,
                    MotionEvent.AXIS_Y,
                    MotionEvent.AXIS_Z,
                    MotionEvent.AXIS_RZ,
                    MotionEvent.AXIS_HAT_X,
                    MotionEvent.AXIS_HAT_Y,
                    -> true
                    else -> false
                }
            } == true
            if (hasJoystickAxes) return@filter true
            try {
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
        }

    private fun beginShortcutCapture(slot: BindingSlot) {
        val current = uiState.value as? UiState.Active ?: return
        if (current.capturingShortcutSlot != null) return
        val devices = connectedPhysicalGamepads()
        uiState.value = current.copy(
            capturingShortcutSlot = slot,
            captureConnectedDeviceName = devices.firstOrNull()?.name,
        )
        captureCoordinator.beginCapture(
            slotIndex = 0,
            deviceIds = devices.mapTo(mutableSetOf()) { it.id },
            target = CaptureTarget.Digital,
        )
    }

    private fun cancelShortcutCapture() {
        captureCoordinator.cancel()
        val current = uiState.value as? UiState.Active ?: return
        uiState.value = current.copy(
            capturingShortcutSlot = null,
            captureConnectedDeviceName = null,
        )
    }

    private fun clearCapturingShortcutSlot() {
        val current = uiState.value as? UiState.Active ?: return
        val activeSlot = current.capturingShortcutSlot ?: return
        captureCoordinator.cancel()
        uiState.value = current.copy(
            capturingShortcutSlot = null,
            captureConnectedDeviceName = null,
            statusNotice = "${activeSlot.displayName} button cleared",
        )
        lifecycleScope.launch(Dispatchers.IO) {
            controllerConfigRepository.clearBinding(
                coreId = CoreControllerProfiles.STREAMING_CORE_ID,
                playerIndex = 0,
                controlId = CoreControlId.PAUSE_MENU,
                bindingSlot = activeSlot,
            )
        }
    }

    private fun resetStreamPauseShortcut() {
        val current = uiState.value as? UiState.Active ?: return
        uiState.value = current.copy(statusNotice = getString(R.string.ui_pause_shortcut_reset_to_l3_r3))
        lifecycleScope.launch(Dispatchers.IO) {
            controllerConfigRepository.resetCore(CoreControllerProfiles.STREAMING_CORE_ID)
        }
    }

    private fun disableStreamPauseShortcut() {
        val current = uiState.value as? UiState.Active ?: return
        uiState.value = current.copy(statusNotice = getString(R.string.ui_controller_pause_shortcut_disabled))
        lifecycleScope.launch(Dispatchers.IO) {
            controllerConfigRepository.clearPlayerMappings(CoreControllerProfiles.STREAMING_CORE_ID, 0)
        }
    }

    override fun onPause() {
        cancelShortcutCapture()
        clearTrackedPauseInputs()
        super.onPause()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        val current = uiState.value
        val isCapturingShortcut = current is UiState.Active && current.capturingShortcutSlot != null
        if (isCapturingShortcut) {
            // Back is reserved for ControllerCaptureDialog (quick Back cancels, hold Back clears).
            if (event.keyCode == KeyEvent.KEYCODE_BACK) {
                return super.dispatchKeyEvent(event)
            }
            captureCoordinator.onKeyEvent(event)?.let { return it }
            return super.dispatchKeyEvent(event)
        }

        if (event.action == KeyEvent.ACTION_DOWN &&
            event.repeatCount == 0 &&
            (event.keyCode == KeyEvent.KEYCODE_BACK || event.keyCode == KeyEvent.KEYCODE_MENU)
        ) {
            if (current is UiState.Active && !current.exiting) {
                if (event.keyCode == KeyEvent.KEYCODE_BACK &&
                    current.overlayOpen &&
                    current.subMenu != StreamSubMenu.NONE
                ) {
                    val parent = if (current.subMenu == StreamSubMenu.ASSIGN_PORT_PLAYER) {
                        StreamSubMenu.CONTROLLER_PORTS
                    } else {
                        StreamSubMenu.NONE
                    }
                    openSubMenu(parent)
                } else {
                    toggleOverlay(!current.overlayOpen)
                }
                return true
            } else if (current !is UiState.Active) {
                performExit(save = false)
                return true
            }
        }

        if (current is UiState.Active && !current.exiting) {
            val deviceId = event.deviceId
            val keys = pressedKeysPerDevice.getOrPut(deviceId) { mutableSetOf() }
            when (event.action) {
                KeyEvent.ACTION_DOWN -> {
                    if (event.repeatCount == 0) {
                        keys.add(event.keyCode)
                        if (evaluatePauseShortcut(deviceId, current)) {
                            return true
                        }
                    }
                }
                KeyEvent.ACTION_UP -> {
                    keys.remove(event.keyCode)
                    evaluatePauseShortcut(deviceId, current)
                }
            }
        }

        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        captureCoordinator.onMotionEvent(event)?.let { return it }

        val current = uiState.value
        if (current is UiState.Active && !current.exiting &&
            current.capturingShortcutSlot == null &&
            event.action == MotionEvent.ACTION_MOVE
        ) {
            val axisControls = pauseMenuShortcut.requiredControls
                .filterIsInstance<PhysicalControl.AxisDirection>()
            if (axisControls.isNotEmpty()) {
                val deviceId = event.deviceId
                val axes = axisValuesPerDevice.getOrPut(deviceId) { mutableMapOf() }
                for (axisControl in axisControls) {
                    axes[axisControl.axis] = event.getAxisValue(axisControl.axis)
                }
                if (evaluatePauseShortcut(deviceId, current)) {
                    return true
                }
            }
        }
        return super.dispatchGenericMotionEvent(event)
    }

    private fun evaluatePauseShortcut(deviceId: Int, current: UiState.Active): Boolean {
        val keys = pressedKeysPerDevice[deviceId].orEmpty()
        val axes = axisValuesPerDevice[deviceId].orEmpty()
        val pressed = pauseMenuShortcut.isPressed(keys, axes)
        val wasPressed = pauseChordActivePerDevice[deviceId] == true
        pauseChordActivePerDevice[deviceId] = pressed
        if (pressed && !wasPressed) {
            toggleOverlay(!current.overlayOpen)
            return true
        }
        return false
    }

    private fun clearTrackedPauseInputs() {
        pressedKeysPerDevice.clear()
        axisValuesPerDevice.clear()
        pauseChordActivePerDevice.clear()
    }

    override fun onDestroy() {
        captureCoordinator.cancel()
        val inputManager = getSystemService(INPUT_SERVICE) as InputManager
        runCatching { inputManager.unregisterInputDeviceListener(captureCoordinator) }
        heartbeatJob?.cancel()
        nativeAudioBridge.release()
        streamWebView?.let { wv ->
            wv.stopLoading()
            wv.destroy()
        }
        streamWebView = null

        val claim = activeClaim
        if (!isJoiner && claim != null && sessionReleased.compareAndSet(false, true)) {
            val targetOrigin = origin
            val targetPlatform = claim.platform.ifBlank { platformSlug }
            val container = claim.container
            val claimedAt = claim.claimedAt
            val client = apiClient
            Thread {
                runCatching {
                    RommStreamingApi.saveAndExit(
                        client = client,
                        origin = targetOrigin,
                        platform = targetPlatform,
                        slot = 0,
                        wait = false,
                        container = container,
                        claimedAt = claimedAt,
                    )
                }
            }.start()
        }
        super.onDestroy()
    }

    private fun startJoinFlow() {
        heartbeatJob?.cancel()
        sessionReleased.set(true) // Joiners do not own or release the host's container.
        val targetName = romTitle.ifBlank { platformSlug.uppercase() }
        uiState.value = UiState.Claiming(hostUsername?.let { getString(R.string.ui_joining_s_multiplayer_session_for, it, targetName) }
                ?: getString(R.string.ui_joining_multiplayer_session_for, targetName))

        lifecycleScope.launch {
            val joinResult = withContext(Dispatchers.IO) {
                RommStreamingApi.joinSession(
                    client = apiClient,
                    origin = origin,
                    platform = platformSlug,
                    container = joinContainer,
                )
            }
            when (joinResult) {
                is JoinStreamResult.Success -> {
                    val joined = joinResult.session
                    if (joined.label.isNotBlank()) containerLabel = joined.label
                    if (!joined.romName.isNullOrBlank()) romTitle = joined.romName!!
                    val resolvedUrl = RommStreamingApi.resolveRoomUrl(origin, joined.host)
                    if (resolvedUrl == null) {
                        uiState.value = UiState.Error(
                            message = getString(R.string.ui_server_returned_an_invalid_room_url_for),
                            retryable = false,
                        )
                        return@launch
                    }
                    val savedBitrate = streamingPrefs.getInt(KEY_VIDEO_BITRATE_KBPS, -1)
                        .takeIf { it > 0 }
                    uiState.value = UiState.Active(
                        roomUrl = resolvedUrl,
                        claim = StreamingSessionClaim(
                            platform = joined.platform,
                            container = joinContainer,
                            label = joined.label,
                            romName = joined.romName,
                            claimedAt = null,
                        ),
                        selectedBitrateKbps = savedBitrate,
                        rumbleEnabled = readSavedRumbleEnabled(),
                        pauseShortcut = pauseMenuShortcut,
                    )
                }
                is JoinStreamResult.Failure -> {
                    uiState.value = UiState.Error(
                        message = joinResult.detail
                            ?: getString(R.string.ui_could_not_join_multiplayer_session, localizeMessage(this@StreamingActivity, joinResult.error.name.lowercase().replace('_', ' '))),
                        retryable = joinResult.httpCode != 404 && joinResult.httpCode != 403,
                    )
                }
            }
        }
    }

    private fun startClaimFlow(cardImport: String?) {
        heartbeatJob?.cancel()
        sessionReleased.set(false)
        val label = containerLabel.ifBlank { platformSlug.uppercase() }
        uiState.value = UiState.Claiming(getString(R.string.ui_claiming_container_for, label, romTitle))

        lifecycleScope.launch {
            val resumeChoice = when {
                startFresh -> StreamResumeChoice.Fresh
                stateId != null -> StreamResumeChoice.State(stateId!!, "")
                saveId != null -> StreamResumeChoice.Save(saveId!!, "")
                else -> StreamResumeChoice.Latest
            }
            val (resolvedStateId, resolvedSaveId) = withContext(Dispatchers.IO) {
                RommStreamingApi.resolveClaimTargets(
                    client = apiClient,
                    origin = origin,
                    romId = romId,
                    container = StreamingContainerConfig(
                        platform = platformSlug,
                        host = "",
                        label = containerLabel,
                        emulator = emulatorName,
                        supportsSavePicker = supportsSavePicker,
                        supportsLiveStates = supportsLiveStates,
                        importKinds = importKinds,
                    ),
                    choice = resumeChoice,
                )
            }
            val claimResult = withContext(Dispatchers.IO) {
                RommStreamingApi.claimSession(
                    client = apiClient,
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
                    pollUntilReady(claimResult.claim)
                }
                is StreamingClaimResult.MemoryCardImportRequired -> {
                    uiState.value = UiState.MemoryCardPrompt(
                        summary = claimResult.summary,
                        reason = claimResult.reason,
                    )
                }
                is StreamingClaimResult.ContainerBusy -> {
                    val busyTitle = claimResult.romName?.let { " ("+getString(R.string.ui_playing, it) + ")" }.orEmpty()
                    uiState.value = UiState.Error(
                        message = localizeMessage(this@StreamingActivity, claimResult.message) + busyTitle,
                        retryable = true,
                    )
                }
                is StreamingClaimResult.Forbidden -> {
                    uiState.value = UiState.Error(
                        message = claimResult.detail
                            ?: getString(R.string.ui_your_romm_account_does_not_have_permission),
                        retryable = false,
                    )
                }
                is StreamingClaimResult.Failure -> {
                    uiState.value = UiState.Error(
                        message = claimResult.detail
                            ?: getString(R.string.ui_failed_to_start_streaming_session, localizeMessage(this@StreamingActivity, claimResult.error.name.lowercase().replace('_', ' '))),
                        retryable = true,
                    )
                }
            }
        }
    }

    private suspend fun pollUntilReady(claim: StreamingSessionClaim) {
        val platform = claim.platform.ifBlank { platformSlug }
        val label = claim.label?.ifBlank { containerLabel } ?: platform.uppercase()
        val deadline = System.currentTimeMillis() + STATUS_POLL_TIMEOUT_MS

        while (System.currentTimeMillis() < deadline) {
            val statusResult = withContext(Dispatchers.IO) {
                RommStreamingApi.fetchStatus(
                    client = apiClient,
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
                        uiState.value = UiState.Error(
                            message = st.terminationReason ?: getString(R.string.ui_streaming_session_ended_before_launch_completed),
                            retryable = true,
                        )
                        return
                    }
                    val resolvedUrl = st.host?.let { RommStreamingApi.resolveRoomUrl(origin, it) }
                    if (resolvedUrl != null) {
                        val savedBitrate = streamingPrefs.getInt(KEY_VIDEO_BITRATE_KBPS, -1)
                            .takeIf { it > 0 }
                        uiState.value = UiState.Active(
                            roomUrl = resolvedUrl,
                            claim = claim,
                            selectedBitrateKbps = savedBitrate,
                            rumbleEnabled = readSavedRumbleEnabled(),
                            pauseShortcut = pauseMenuShortcut,
                        )
                        startHeartbeatLoop(claim)
                        return
                    }
                    val phaseNote = st.extractionPhase?.takeIf { it.isNotBlank() }?.let { " ($it)" }.orEmpty()
                    uiState.value = UiState.Claiming(getString(R.string.ui_starting, label, phaseNote))
                }
                is StreamingStatusResult.Failure -> {
                    Log.d(TAG, "pollUntilReady: transient status failure=${statusResult.error} code=${statusResult.httpCode}")
                }
            }
            delay(STATUS_POLL_INTERVAL_MS)
        }

        uiState.value = UiState.Error(
            message = getString(R.string.ui_timed_out_waiting_for_the_container_to, label),
            retryable = true,
        )
    }

    private fun startHeartbeatLoop(claim: StreamingSessionClaim) {
        heartbeatJob?.cancel()
        val platform = claim.platform.ifBlank { platformSlug }
        heartbeatJob = lifecycleScope.launch {
            while (isActive && !sessionReleased.get()) {
                delay(HEARTBEAT_INTERVAL_MS)
                val result = withContext(Dispatchers.IO) {
                    RommStreamingApi.heartbeat(
                        client = apiClient,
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
                    val reason = result.status.terminationReason
                        ?: result.status.endedBy?.let { getString(R.string.ui_session_ended_by, it) }
                        ?: getString(R.string.ui_streaming_session_ended)
                    uiState.value = UiState.Error(message = reason, retryable = false)
                    return@launch
                }
            }
        }
    }

    private fun toggleOverlay(open: Boolean) {
        val current = uiState.value as? UiState.Active ?: return
        if (!open && current.capturingShortcutSlot != null) {
            captureCoordinator.cancel()
        }
        uiState.value = current.copy(
            overlayOpen = open,
            subMenu = StreamSubMenu.NONE,
            capturingShortcutSlot = if (!open) null else current.capturingShortcutSlot,
            captureConnectedDeviceName = if (!open) null else current.captureConnectedDeviceName,
            connectedLocalGamepadCount = if (open) {
                connectedRealGamepads().size.coerceAtMost(4)
            } else {
                current.connectedLocalGamepadCount
            },
            statusNotice = if (!open) null else current.statusNotice,
        )
        if (!open) {
            clearTrackedPauseInputs()
            streamWebView?.requestFocus()
        }
    }

    private fun openSubMenu(subMenu: StreamSubMenu) {
        val current = uiState.value as? UiState.Active ?: return
        if (current.capturingShortcutSlot != null) {
            captureCoordinator.cancel()
        }
        uiState.value = current.copy(
            subMenu = subMenu,
            capturingShortcutSlot = null,
            captureConnectedDeviceName = null,
            connectedLocalGamepadCount = if (subMenu == StreamSubMenu.CONTROLLER_PORTS) {
                connectedRealGamepads().size.coerceAtMost(4)
            } else {
                current.connectedLocalGamepadCount
            },
            selectedPortForAssignment = if (subMenu == StreamSubMenu.ASSIGN_PORT_PLAYER) {
                current.selectedPortForAssignment
            } else {
                null
            },
        )
    }

    private fun openAssignPortMenu(port: Int) {
        val current = uiState.value as? UiState.Active ?: return
        uiState.value = current.copy(
            subMenu = StreamSubMenu.ASSIGN_PORT_PLAYER,
            selectedPortForAssignment = port,
        )
    }

    private fun performAssignPort(participant: StreamRoomParticipant, port: Int) {
        val current = uiState.value as? UiState.Active ?: return
        streamWebView?.evaluateJavascript(buildAssignSlotJs(participant.publicId, port), null)
        uiState.value = current.copy(
            subMenu = StreamSubMenu.CONTROLLER_PORTS,
            selectedPortForAssignment = null,
            statusNotice = getString(R.string.ui_assigned_port_to, port, participant.username),
        )
    }

    private fun performUnassignPort(holder: StreamRoomParticipant, port: Int) {
        val current = uiState.value as? UiState.Active ?: return
        streamWebView?.evaluateJavascript(buildUnassignPortJs(holder, port), null)
        uiState.value = current.copy(
            subMenu = StreamSubMenu.CONTROLLER_PORTS,
            selectedPortForAssignment = null,
            statusNotice = getString(R.string.ui_unassigned_port_from, port, holder.username),
        )
    }

    private fun performAssignHostLocalPorts(host: StreamRoomParticipant) {
        val current = uiState.value as? UiState.Active ?: return
        val localCount = connectedRealGamepads().size.coerceIn(1, 4)
        val (missing, script) = buildAssignHostLocalPortsJs(host, localCount)
        if (script.isNotEmpty()) {
            streamWebView?.evaluateJavascript(script, null)
        }
        val notice = if (missing.isEmpty()) {
            getString(R.string.ui_ports_1_already_assigned_to, localCount, host.username)
        } else {
            getString(R.string.ui_assigned_ports_1_to, localCount, host.username)
        }
        uiState.value = current.copy(
            connectedLocalGamepadCount = localCount,
            statusNotice = notice,
        )
    }

    private fun performSelectBitrate(kbps: Int?) {
        val current = uiState.value as? UiState.Active ?: return
        streamingPrefs.edit().apply {
            if (kbps == null) remove(KEY_VIDEO_BITRATE_KBPS) else putInt(KEY_VIDEO_BITRATE_KBPS, kbps)
        }.apply()

        val label = STREAM_BITRATE_OPTIONS.firstOrNull { it.kbps == kbps }?.label
            ?: kbps?.let { "${it / 1000} Mbps" }
            ?: "Auto (Default)"
        applyBitrateToSelkies(kbps)
        uiState.value = current.copy(
            selectedBitrateKbps = kbps,
            subMenu = StreamSubMenu.NONE,
            statusNotice = getString(R.string.ui_video_bitrate_2, localizeMessage(this, label)),
        )
    }

    private fun readSavedRumbleEnabled(): Boolean {
        val defaultEnabled = StreamRumbleSafeguard.defaultEnabledForSdk()
        return if (streamingPrefs.contains(KEY_CONTROLLER_RUMBLE_ENABLED)) {
            streamingPrefs.getBoolean(KEY_CONTROLLER_RUMBLE_ENABLED, defaultEnabled)
        } else {
            defaultEnabled
        }
    }

    private fun performToggleRumble() {
        val current = uiState.value as? UiState.Active ?: return
        val nextEnabled = !current.rumbleEnabled
        streamingPrefs.edit().putBoolean(KEY_CONTROLLER_RUMBLE_ENABLED, nextEnabled).apply()
        applyRumbleConfigToWebView(nextEnabled)
        val notice = if (nextEnabled) {
            getString(R.string.ui_controller_rumble_on_rate_limited)
        } else {
            getString(R.string.ui_controller_rumble_off_2)
        }
        uiState.value = current.copy(
            rumbleEnabled = nextEnabled,
            statusNotice = notice,
        )
    }

    private fun applyRumbleConfigToWebView(enabled: Boolean) {
        val wv = streamWebView ?: return
        val js = StreamRumbleSafeguard.buildUpdateConfigScript(enabled = enabled)
        wv.post {
            wv.evaluateJavascript(js, null)
        }
    }

    private fun performSelectResolution(option: StreamResolutionOption) {
        val current = uiState.value as? UiState.Active ?: return
        applyResolutionToSelkies(option.width, option.height)
        uiState.value = current.copy(
            selectedResolution = option,
            subMenu = StreamSubMenu.NONE,
            statusNotice = getString(R.string.ui_resolution, option.shortLabel),
        )
    }

    private fun applyResolutionToSelkies(width: Int, height: Int) {
        val wv = streamWebView ?: return
        // Dispatch Selkies's exact manual-resolution message to both the outer window
        // and the same-origin child #session-frame iframe.
        val js = """
            (function() {
                var msg = { type: 'setManualResolution', width: $width, height: $height };
                try { window.postMessage(msg, window.location.origin); } catch (e) {}
                var frames = document.querySelectorAll('iframe');
                for (var i = 0; i < frames.length; i++) {
                    try {
                        if (frames[i].contentWindow) {
                            frames[i].contentWindow.postMessage(msg, window.location.origin);
                        }
                    } catch (e) {}
                }
            })();
        """.trimIndent()
        wv.post {
            wv.evaluateJavascript(js, null)
        }
    }

    private fun applySavedBitrateIfConfigured() {
        val active = uiState.value as? UiState.Active ?: return
        val kbps = active.selectedBitrateKbps
        val rumbleEnabled = active.rumbleEnabled
        lifecycleScope.launch {
            // Allow Selkies WebSocket / settings pipeline a moment to initialize before posting.
            delay(1_500L)
            applyRumbleConfigToWebView(rumbleEnabled)
            if (kbps != null) {
                applyBitrateToSelkies(kbps)
            }
        }
    }

    private fun applyBitrateToSelkies(kbps: Int?) {
        val wv = streamWebView ?: return
        val settingsJson = if (kbps != null) {
            "{ rate_control_mode: 'cbr', video_bitrate: $kbps }"
        } else {
            // Reset to Selkies's default 8 Mbps bitrate when returning to Auto (Default).
            "{ video_bitrate: 8000 }"
        }
        // Selkies runs inside a same-origin child iframe (#session-frame) on RomM 5.4+,
        // so dispatch the settings message to both the top window and every child iframe.
        val js = """
            (function() {
                var msg = { type: 'settings', settings: $settingsJson };
                try { window.postMessage(msg, window.location.origin); } catch (e) {}
                var frames = document.querySelectorAll('iframe');
                for (var i = 0; i < frames.length; i++) {
                    try {
                        if (frames[i].contentWindow) {
                            frames[i].contentWindow.postMessage(msg, window.location.origin);
                        }
                    } catch (e) {}
                }
            })();
        """.trimIndent()
        wv.post {
            wv.evaluateJavascript(js, null)
        }
    }

    private fun performSlotControl(isSave: Boolean, slot: Int) {
        val current = uiState.value as? UiState.Active ?: return
        val platform = current.claim.platform.ifBlank { platformSlug }
        uiState.value = current.copy(statusNotice = if (isSave) getString(R.string.ui_saving_state_to_slot, slot) else getString(R.string.ui_loading_state_from_slot, slot))
        lifecycleScope.launch {
            val result = withContext(Dispatchers.IO) {
                if (isSave) {
                    RommStreamingApi.saveState(apiClient, origin, platform, slot, current.claim.container, current.claim.claimedAt)
                } else {
                    RommStreamingApi.loadState(apiClient, origin, platform, slot, current.claim.container, current.claim.claimedAt)
                }
            }
            val latest = uiState.value as? UiState.Active ?: return@launch
            val notice = when (result) {
                is StreamingControlResult.Success ->
                    if (isSave) getString(R.string.ui_saved_state_to_slot, slot) else getString(R.string.ui_loaded_state_from_slot, slot)
                is StreamingControlResult.Failure ->
                    result.detail ?: getString(R.string.ui_state_action_failed, localizeMessage(this@StreamingActivity, result.error.name.lowercase().replace('_', ' ')))
            }
            uiState.value = latest.copy(statusNotice = notice)
        }
    }

    private fun performExit(save: Boolean) {
        val claim = activeClaim
        if (claim == null) {
            finish()
            return
        }
        val current = uiState.value
        if (current is UiState.Active) {
            uiState.value = current.copy(
                overlayOpen = true,
                exiting = true,
                statusNotice = if (save) getString(R.string.ui_saving_progress_and_releasing_container) else getString(R.string.ui_disconnecting),
            )
        }
        heartbeatJob?.cancel()
        val platform = claim.platform.ifBlank { platformSlug }

        lifecycleScope.launch {
            try {
                if (sessionReleased.compareAndSet(false, true)) {
                    withContext(Dispatchers.IO) {
                        if (save) {
                            when (
                                val res = RommStreamingApi.saveAndExit(
                                    client = apiClient,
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
                                            apiClient, origin, platform, save = false,
                                            container = claim.container, claimedAt = claim.claimedAt,
                                        )
                                    }
                                    Unit
                                }
                                is StreamingSaveAndExitResult.Failure -> {
                                    RommStreamingApi.releaseSession(
                                        apiClient, origin, platform, save = false,
                                        container = claim.container, claimedAt = claim.claimedAt,
                                    )
                                    Unit
                                }
                            }
                        } else {
                            RommStreamingApi.releaseSession(
                                apiClient, origin, platform, save = false,
                                container = claim.container, claimedAt = claim.claimedAt,
                            )
                        }
                    }
                }
            } catch (c: CancellationException) {
                throw c
            } catch (e: Exception) {
                Log.w(TAG, "performExit error", e)
            }
            finish()
        }
    }

    private fun applyImmersiveMode(active: Boolean) {
        val controller = WindowCompat.getInsetsController(window, window.decorView)
        if (active) {
            controller.systemBarsBehavior =
                WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            controller.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            controller.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    companion object {
        const val EXTRA_ROM_ID = "com.romm.androidtv.streaming.EXTRA_ROM_ID"
        const val EXTRA_ROM_TITLE = "com.romm.androidtv.streaming.EXTRA_ROM_TITLE"
        const val EXTRA_PLATFORM_SLUG = "com.romm.androidtv.streaming.EXTRA_PLATFORM_SLUG"
        const val EXTRA_ORIGIN = "com.romm.androidtv.streaming.EXTRA_ORIGIN"
        const val EXTRA_CONTAINER_LABEL = "com.romm.androidtv.streaming.EXTRA_CONTAINER_LABEL"
        const val EXTRA_MAX_SLOTS = "com.romm.androidtv.streaming.EXTRA_MAX_SLOTS"
        const val EXTRA_SUPPORTS_LIVE_STATES = "com.romm.androidtv.streaming.EXTRA_SUPPORTS_LIVE_STATES"
        const val EXTRA_SUPPORTS_SAVE_PICKER = "com.romm.androidtv.streaming.EXTRA_SUPPORTS_SAVE_PICKER"
        const val EXTRA_EMULATOR_NAME = "com.romm.androidtv.streaming.EXTRA_EMULATOR_NAME"
        const val EXTRA_IMPORT_KINDS = "com.romm.androidtv.streaming.EXTRA_IMPORT_KINDS"
        const val EXTRA_MULTIPLAYER = "com.romm.androidtv.streaming.EXTRA_MULTIPLAYER"
        const val EXTRA_JOIN_SESSION = "com.romm.androidtv.streaming.EXTRA_JOIN_SESSION"
        const val EXTRA_JOIN_CONTAINER = "com.romm.androidtv.streaming.EXTRA_JOIN_CONTAINER"
        const val EXTRA_HOST_USERNAME = "com.romm.androidtv.streaming.EXTRA_HOST_USERNAME"
        const val EXTRA_START_FRESH = "com.romm.androidtv.streaming.EXTRA_START_FRESH"
        const val EXTRA_STATE_ID = "com.romm.androidtv.streaming.EXTRA_STATE_ID"
        const val EXTRA_SAVE_ID = "com.romm.androidtv.streaming.EXTRA_SAVE_ID"

        fun createIntent(
            context: Context,
            origin: String,
            romId: Long,
            romTitle: String,
            container: StreamingContainerConfig,
            stateId: Long? = null,
            saveId: Long? = null,
            startFresh: Boolean = false,
            multiplayer: Boolean = false,
        ): Intent = Intent(context, StreamingActivity::class.java).apply {
            putExtra(EXTRA_ORIGIN, origin)
            putExtra(EXTRA_ROM_ID, romId)
            putExtra(EXTRA_ROM_TITLE, romTitle)
            putExtra(EXTRA_PLATFORM_SLUG, container.platform)
            putExtra(EXTRA_CONTAINER_LABEL, container.label)
            putExtra(EXTRA_MAX_SLOTS, container.capabilities.maxSlots)
            putExtra(EXTRA_SUPPORTS_LIVE_STATES, container.supportsLiveStates)
            putExtra(EXTRA_SUPPORTS_SAVE_PICKER, container.supportsSavePicker)
            container.emulator?.let { putExtra(EXTRA_EMULATOR_NAME, it) }
            if (container.importKinds.isNotEmpty()) {
                putStringArrayListExtra(EXTRA_IMPORT_KINDS, ArrayList(container.importKinds))
            }
            putExtra(EXTRA_MULTIPLAYER, multiplayer)
            putExtra(EXTRA_START_FRESH, startFresh)
            stateId?.let { putExtra(EXTRA_STATE_ID, it) }
            saveId?.let { putExtra(EXTRA_SAVE_ID, it) }
        }

        fun createJoinIntent(
            context: Context,
            origin: String,
            session: JoinableStreamSession,
        ): Intent = Intent(context, StreamingActivity::class.java).apply {
            putExtra(EXTRA_ORIGIN, origin)
            putExtra(EXTRA_ROM_ID, session.romId ?: -1L)
            putExtra(EXTRA_ROM_TITLE, session.romName ?: session.platformDisplayName ?: session.platform.uppercase())
            putExtra(EXTRA_PLATFORM_SLUG, session.platform)
            putExtra(EXTRA_CONTAINER_LABEL, session.label ?: session.platformDisplayName ?: session.platform.uppercase())
            putExtra(EXTRA_MULTIPLAYER, true)
            putExtra(EXTRA_JOIN_SESSION, true)
            putExtra(EXTRA_JOIN_CONTAINER, session.container)
            session.hostUsername?.let { putExtra(EXTRA_HOST_USERNAME, it) }
        }
    }
}

@Composable
private fun StreamingRoot(
    state: StreamingActivity.UiState,
    captureState: ControllerBindingCaptureState,
    romTitle: String,
    containerLabel: String,
    multiplayer: Boolean,
    isJoiner: Boolean,
    hostUsername: String?,
    maxSlots: Int,
    supportsLiveStates: Boolean,
    httpClient: okhttp3.OkHttpClient,
    nativeAudioBridge: NativeStreamAudioBridge,
    multiplayerBridge: Any,
    onWebViewCreated: (WebView) -> Unit,
    onStreamPageReady: () -> Unit,
    onRetry: () -> Unit,
    onCardImportDecision: (String) -> Unit,
    onToggleOverlay: (Boolean) -> Unit,
    onOpenSubMenu: (StreamingActivity.StreamSubMenu) -> Unit,
    onOpenAssignPort: (Int) -> Unit,
    onAssignPort: (participant: StreamRoomParticipant, port: Int) -> Unit,
    onUnassignPort: (holder: StreamRoomParticipant, port: Int) -> Unit,
    onAssignHostLocalPorts: (host: StreamRoomParticipant) -> Unit,
    onSelectBitrate: (Int?) -> Unit,
    onSelectResolution: (StreamResolutionOption) -> Unit,
    onToggleRumble: () -> Unit,
    onStartShortcutCapture: (BindingSlot) -> Unit,
    onDismissShortcutCapture: () -> Unit,
    onClearShortcutCapture: () -> Unit,
    onResetShortcutDefault: () -> Unit,
    onDisableShortcut: () -> Unit,
    onSaveState: (Int) -> Unit,
    onLoadState: (Int) -> Unit,
    onSaveAndExit: () -> Unit,
    onDisconnectWithoutSaving: () -> Unit,
    onClose: () -> Unit,
) {
    val profile = currentDeviceProfile()

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black),
    ) {
        when (state) {
            is StreamingActivity.UiState.Claiming -> {
                Column(
                    modifier = Modifier.align(Alignment.Center).padding(32.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    CircularProgressIndicator(color = RommTvColors.Romm500)
                    Spacer(modifier = Modifier.height(20.dp))
                    Text(
                        text = localizedMessage(state.message),
                        style = MaterialTheme.typography.titleMedium,
                        color = RommTvColors.TextPrimary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(16.dp))
                    TextButton(onClick = onClose, modifier = Modifier.tvButtonFocus()) {
                        Text(stringResource(R.string.ui_cancel), color = RommTvColors.TextSecondary)
                    }
                }
            }

            is StreamingActivity.UiState.MemoryCardPrompt -> {
                val adoptFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { adoptFocus.requestFocus() } }
                Column(
                    modifier = Modifier
                        .align(Alignment.Center)
                        .widthIn(max = 560.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(RommTvColors.NightHi)
                        .padding(28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Text(
                        text = stringResource(R.string.ui_existing_memory_card_found),
                        style = MaterialTheme.typography.headlineSmall,
                        color = RommTvColors.TextPrimary,
                    )
                    Spacer(modifier = Modifier.height(12.dp))
                    Text(
                        text = state.summary
                            ?: state.reason
                            ?: stringResource(R.string.ui_the_streaming_container_holds_an_unadopted_memory),
                        style = MaterialTheme.typography.bodyMedium,
                        color = RommTvColors.TextSecondary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(20.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        TvButton(
                            onClick = { onCardImportDecision("adopt") },
                            modifier = Modifier.focusRequester(adoptFocus),
                        ) {
                            Text(stringResource(R.string.ui_adopt_memory_card))
                        }
                        TvOutlinedButton(onClick = { onCardImportDecision("discard") }) {
                            Text(stringResource(R.string.ui_discard_start_fresh))
                        }
                    }
                }
            }

            is StreamingActivity.UiState.Error -> {
                val actionFocus = remember { FocusRequester() }
                LaunchedEffect(Unit) { runCatching { actionFocus.requestFocus() } }
                Column(
                    modifier = Modifier
                        .align(Alignment.Center)
                        .widthIn(max = 540.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(RommTvColors.NightHi)
                        .padding(28.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Text(
                        text = stringResource(R.string.ui_streaming_unavailable),
                        style = MaterialTheme.typography.headlineSmall,
                        color = RommTvColors.TextPrimary,
                    )
                    Spacer(modifier = Modifier.height(10.dp))
                    Text(
                        text = localizedMessage(state.message),
                        style = MaterialTheme.typography.bodyMedium,
                        color = RommTvColors.TextSecondary,
                        textAlign = TextAlign.Center,
                    )
                    Spacer(modifier = Modifier.height(20.dp))
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        if (state.retryable) {
                            TvButton(
                                onClick = onRetry,
                                modifier = Modifier.focusRequester(actionFocus),
                            ) {
                                Text(stringResource(R.string.ui_retry))
                            }
                            TvOutlinedButton(onClick = onClose) {
                                Text(stringResource(R.string.ui_back))
                            }
                        } else {
                            TvButton(
                                onClick = onClose,
                                modifier = Modifier.focusRequester(actionFocus),
                            ) {
                                Text(stringResource(R.string.ui_back))
                            }
                        }
                    }
                }
            }

            is StreamingActivity.UiState.Active -> {
                StreamWebViewContainer(
                    roomUrl = state.roomUrl,
                    initialRumbleEnabled = state.rumbleEnabled,
                    httpClient = httpClient,
                    nativeAudioBridge = nativeAudioBridge,
                    multiplayerBridge = multiplayerBridge,
                    onWebViewCreated = onWebViewCreated,
                    onStreamPageReady = onStreamPageReady,
                )

                // On phones and tablets (not TV), offer a compact translucent menu icon button.
                if (profile.hasTouchscreen && !profile.isTv && !state.overlayOpen) {
                    Box(
                        modifier = Modifier
                            .align(Alignment.TopEnd)
                            .displayCutoutPadding()
                            .padding(12.dp),
                    ) {
                        Surface(
                            shape = CircleShape,
                            color = RommTvColors.NightHi.copy(alpha = 0.65f),
                            border = BorderStroke(1.dp, RommTvColors.TextPrimary.copy(alpha = 0.35f)),
                            modifier = Modifier.size(40.dp),
                        ) {
                            IconButton(
                                onClick = { onToggleOverlay(true) },
                                modifier = Modifier.fillMaxSize(),
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.Menu,
                                    contentDescription = stringResource(R.string.ui_stream_menu),
                                    tint = RommTvColors.TextPrimary,
                                    modifier = Modifier.size(20.dp),
                                )
                            }
                        }
                    }
                }

                if (state.overlayOpen) {
                    StreamPauseMenuOverlay(
                        state = state,
                        captureState = captureState,
                        romTitle = romTitle,
                        containerLabel = containerLabel,
                        multiplayer = multiplayer,
                        isJoiner = isJoiner,
                        hostUsername = hostUsername,
                        maxSlots = maxSlots,
                        supportsLiveStates = supportsLiveStates,
                        onResume = { onToggleOverlay(false) },
                        onOpenSubMenu = onOpenSubMenu,
                        onOpenAssignPort = onOpenAssignPort,
                        onAssignPort = onAssignPort,
                        onUnassignPort = onUnassignPort,
                        onAssignHostLocalPorts = onAssignHostLocalPorts,
                        onSelectBitrate = onSelectBitrate,
                        onSelectResolution = onSelectResolution,
                        onToggleRumble = onToggleRumble,
                        onStartShortcutCapture = onStartShortcutCapture,
                        onDismissShortcutCapture = onDismissShortcutCapture,
                        onClearShortcutCapture = onClearShortcutCapture,
                        onResetShortcutDefault = onResetShortcutDefault,
                        onDisableShortcut = onDisableShortcut,
                        onSaveState = onSaveState,
                        onLoadState = onLoadState,
                        onSaveAndExit = onSaveAndExit,
                        onDisconnectWithoutSaving = onDisconnectWithoutSaving,
                        onLeaveJoinedStream = onClose,
                    )
                }
            }
        }
    }
}

@Composable
private fun StreamPauseMenuOverlay(
    state: StreamingActivity.UiState.Active,
    captureState: ControllerBindingCaptureState,
    romTitle: String,
    containerLabel: String,
    multiplayer: Boolean,
    isJoiner: Boolean,
    hostUsername: String?,
    maxSlots: Int,
    supportsLiveStates: Boolean,
    onResume: () -> Unit,
    onOpenSubMenu: (StreamingActivity.StreamSubMenu) -> Unit,
    onOpenAssignPort: (Int) -> Unit,
    onAssignPort: (participant: StreamRoomParticipant, port: Int) -> Unit,
    onUnassignPort: (holder: StreamRoomParticipant, port: Int) -> Unit,
    onAssignHostLocalPorts: (host: StreamRoomParticipant) -> Unit,
    onSelectBitrate: (Int?) -> Unit,
    onSelectResolution: (StreamResolutionOption) -> Unit,
    onToggleRumble: () -> Unit,
    onStartShortcutCapture: (BindingSlot) -> Unit,
    onDismissShortcutCapture: () -> Unit,
    onClearShortcutCapture: () -> Unit,
    onResetShortcutDefault: () -> Unit,
    onDisableShortcut: () -> Unit,
    onSaveState: (Int) -> Unit,
    onLoadState: (Int) -> Unit,
    onSaveAndExit: () -> Unit,
    onDisconnectWithoutSaving: () -> Unit,
    onLeaveJoinedStream: () -> Unit,
) {
    val scrollState = rememberScrollState()
    val mainMenuEnabled = !state.exiting && state.subMenu == StreamingActivity.StreamSubMenu.NONE

    var lastFocusedSubMenu by remember { mutableStateOf(StreamingActivity.StreamSubMenu.NONE) }
    val resumeFocus = remember { FocusRequester() }
    val controllerPortsFocus = remember { FocusRequester() }
    val bitrateFocus = remember { FocusRequester() }
    val resolutionFocus = remember { FocusRequester() }
    val pauseShortcutFocus = remember { FocusRequester() }
    val saveStatesFocus = remember { FocusRequester() }
    val disconnectFocus = remember { FocusRequester() }

    LaunchedEffect(state.subMenu, state.exiting) {
        if (!mainMenuEnabled) return@LaunchedEffect
        val target = when (lastFocusedSubMenu) {
            StreamingActivity.StreamSubMenu.CONTROLLER_PORTS,
            StreamingActivity.StreamSubMenu.ASSIGN_PORT_PLAYER -> controllerPortsFocus
            StreamingActivity.StreamSubMenu.BITRATE -> bitrateFocus
            StreamingActivity.StreamSubMenu.RESOLUTION -> resolutionFocus
            StreamingActivity.StreamSubMenu.PAUSE_SHORTCUT -> pauseShortcutFocus
            StreamingActivity.StreamSubMenu.SAVE_STATES -> saveStatesFocus
            StreamingActivity.StreamSubMenu.DISCONNECT_CONFIRM -> disconnectFocus
            StreamingActivity.StreamSubMenu.NONE -> resumeFocus
        }
        runCatching { target.requestFocus() }
        lastFocusedSubMenu = StreamingActivity.StreamSubMenu.NONE
    }

    val currentBitrateLabel = localizedMessage(
        STREAM_BITRATE_OPTIONS.firstOrNull { it.kbps == state.selectedBitrateKbps }?.label
            ?: state.selectedBitrateKbps?.let { "${it / 1000} Mbps" }
            ?: "Auto (Default)",
    )
    val currentResolutionLabel = state.selectedResolution?.shortLabel ?: stringResource(R.string.ui_default_1280_720)
    val currentShortcutLabel = localizedMessage(state.pauseShortcut.summaryLabel(BindingLabelFormatter::label))

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.78f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(horizontal = 32.dp, vertical = 16.dp)
                .width(420.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(20.dp)
                .verticalScroll(scrollState),
        ) {
            Text(
                text = romTitle.ifBlank { stringResource(R.string.ui_paused) },
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = when {
                    isJoiner && !hostUsername.isNullOrBlank() -> stringResource(R.string.ui_joined_s_stream, hostUsername, containerLabel)
                    isJoiner -> stringResource(R.string.ui_multiplayer_stream, containerLabel)
                    multiplayer -> stringResource(R.string.ui_streaming_via_multiplayer, containerLabel)
                    else -> stringResource(R.string.ui_streaming_via, containerLabel)
                },
                style = MaterialTheme.typography.labelMedium,
                color = RommTvColors.Romm300,
                modifier = Modifier.padding(top = 4.dp),
            )

            state.statusNotice?.let { notice ->
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = localizedMessage(notice),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.Romm300,
                )
            }

            Spacer(modifier = Modifier.height(14.dp))

            if (state.exiting) {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(vertical = 12.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    CircularProgressIndicator(color = RommTvColors.Romm500)
                }
            } else {
                TvButton(
                    onClick = onResume,
                    enabled = mainMenuEnabled,
                    modifier = Modifier
                        .fillMaxWidth()
                        .focusRequester(resumeFocus),
                ) {
                    Text(stringResource(R.string.ui_resume_2))
                }
                Spacer(modifier = Modifier.height(8.dp))

                if (!isJoiner && (multiplayer || state.roomParticipants.size > 1)) {
                    val waitingCount = state.roomParticipants.count { it.isWaiting }
                    val portsLabel = when {
                        waitingCount > 0 -> stringResource(R.string.ui_controller_ports_waiting, waitingCount)
                        state.roomParticipants.isNotEmpty() -> stringResource(R.string.ui_controller_ports_online, state.roomParticipants.size)
                        else -> stringResource(R.string.ui_controller_ports)
                    }
                    TvOutlinedButton(
                        onClick = {
                            lastFocusedSubMenu = StreamingActivity.StreamSubMenu.CONTROLLER_PORTS
                            onOpenSubMenu(StreamingActivity.StreamSubMenu.CONTROLLER_PORTS)
                        },
                        enabled = mainMenuEnabled,
                        modifier = Modifier
                            .fillMaxWidth()
                            .focusRequester(controllerPortsFocus),
                    ) {
                        Text(portsLabel)
                    }
                    Spacer(modifier = Modifier.height(8.dp))
                }

                TvOutlinedButton(
                    onClick = {
                        lastFocusedSubMenu = StreamingActivity.StreamSubMenu.BITRATE
                        onOpenSubMenu(StreamingActivity.StreamSubMenu.BITRATE)
                    },
                    enabled = mainMenuEnabled,
                    modifier = Modifier
                        .fillMaxWidth()
                        .focusRequester(bitrateFocus),
                ) {
                    Text(stringResource(R.string.ui_video_bitrate, currentBitrateLabel))
                }
                Spacer(modifier = Modifier.height(8.dp))

                TvOutlinedButton(
                    onClick = {
                        lastFocusedSubMenu = StreamingActivity.StreamSubMenu.RESOLUTION
                        onOpenSubMenu(StreamingActivity.StreamSubMenu.RESOLUTION)
                    },
                    enabled = mainMenuEnabled,
                    modifier = Modifier
                        .fillMaxWidth()
                        .focusRequester(resolutionFocus),
                ) {
                    Text(stringResource(R.string.ui_resolution, currentResolutionLabel))
                }
                Spacer(modifier = Modifier.height(8.dp))

                TvOutlinedButton(
                    onClick = onToggleRumble,
                    enabled = mainMenuEnabled,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Text(if (state.rumbleEnabled) stringResource(R.string.ui_controller_rumble_on) else stringResource(R.string.ui_controller_rumble_off))
                }
                Spacer(modifier = Modifier.height(8.dp))

                TvOutlinedButton(
                    onClick = {
                        lastFocusedSubMenu = StreamingActivity.StreamSubMenu.PAUSE_SHORTCUT
                        onOpenSubMenu(StreamingActivity.StreamSubMenu.PAUSE_SHORTCUT)
                    },
                    enabled = mainMenuEnabled,
                    modifier = Modifier
                        .fillMaxWidth()
                        .focusRequester(pauseShortcutFocus),
                ) {
                    Text(stringResource(R.string.ui_pause_menu_shortcut_2, currentShortcutLabel))
                }
                Spacer(modifier = Modifier.height(8.dp))

                if (isJoiner) {
                    TvOutlinedButton(
                        onClick = onLeaveJoinedStream,
                        enabled = mainMenuEnabled,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Text(stringResource(R.string.ui_leave_stream))
                    }
                } else {
                    if (supportsLiveStates && maxSlots > 0) {
                        TvOutlinedButton(
                            onClick = {
                                lastFocusedSubMenu = StreamingActivity.StreamSubMenu.SAVE_STATES
                                onOpenSubMenu(StreamingActivity.StreamSubMenu.SAVE_STATES)
                            },
                            enabled = mainMenuEnabled,
                            modifier = Modifier
                                .fillMaxWidth()
                                .focusRequester(saveStatesFocus),
                        ) {
                            Text(stringResource(R.string.ui_save_states))
                        }
                        Spacer(modifier = Modifier.height(8.dp))
                    }

                    TvOutlinedButton(
                        onClick = onSaveAndExit,
                        enabled = mainMenuEnabled,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Text(stringResource(R.string.ui_save_exit))
                    }
                    Spacer(modifier = Modifier.height(8.dp))

                    TvOutlinedButton(
                        onClick = {
                            lastFocusedSubMenu = StreamingActivity.StreamSubMenu.DISCONNECT_CONFIRM
                            onOpenSubMenu(StreamingActivity.StreamSubMenu.DISCONNECT_CONFIRM)
                        },
                        enabled = mainMenuEnabled,
                        modifier = Modifier
                            .fillMaxWidth()
                            .focusRequester(disconnectFocus),
                    ) {
                        Text(stringResource(R.string.ui_exit_without_save_state))
                    }
                }
            }
        }

        when (state.subMenu) {
            StreamingActivity.StreamSubMenu.CONTROLLER_PORTS -> {
                StreamControllerPortsOverlay(
                    participants = state.roomParticipants,
                    connectedLocalGamepadCount = state.connectedLocalGamepadCount,
                    statusNotice = state.statusNotice,
                    onSelectPort = onOpenAssignPort,
                    onAssignHostLocalPorts = onAssignHostLocalPorts,
                    onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                )
            }
            StreamingActivity.StreamSubMenu.ASSIGN_PORT_PLAYER -> {
                val port = state.selectedPortForAssignment
                if (port != null) {
                    StreamAssignPortOverlay(
                        port = port,
                        participants = state.roomParticipants,
                        onAssign = { participant ->
                            onAssignPort(participant, port)
                        },
                        onUnassign = { holder ->
                            onUnassignPort(holder, port)
                        },
                        onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.CONTROLLER_PORTS) },
                    )
                }
            }
            StreamingActivity.StreamSubMenu.BITRATE -> {
                StreamBitratePickerOverlay(
                    selectedBitrateKbps = state.selectedBitrateKbps,
                    onSelect = onSelectBitrate,
                    onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                )
            }
            StreamingActivity.StreamSubMenu.RESOLUTION -> {
                StreamResolutionPickerOverlay(
                    selectedResolution = state.selectedResolution,
                    onSelect = onSelectResolution,
                    onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                )
            }
            StreamingActivity.StreamSubMenu.PAUSE_SHORTCUT -> {
                StreamPauseShortcutOverlay(
                    shortcut = state.pauseShortcut,
                    capturingSlot = state.capturingShortcutSlot,
                    captureState = captureState,
                    connectedDeviceName = state.captureConnectedDeviceName,
                    statusNotice = state.statusNotice,
                    onSelectSlot = onStartShortcutCapture,
                    onDismissCapture = onDismissShortcutCapture,
                    onClearCapture = onClearShortcutCapture,
                    onResetDefault = onResetShortcutDefault,
                    onDisableShortcut = onDisableShortcut,
                    onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                )
            }
            StreamingActivity.StreamSubMenu.SAVE_STATES -> {
                StreamSaveStatesOverlay(
                    maxSlots = maxSlots,
                    statusNotice = state.statusNotice,
                    onSaveState = onSaveState,
                    onLoadState = onLoadState,
                    onBack = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                )
            }
            StreamingActivity.StreamSubMenu.DISCONNECT_CONFIRM -> {
                AlertDialog(
                    onDismissRequest = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                    title = { Text(stringResource(R.string.ui_exit_without_saving_state)) },
                    text = {
                        Text(
                            stringResource(R.string.ui_no_exit_save_state_will_be_created),
                        )
                    },
                    confirmButton = {
                        TextButton(
                            onClick = {
                                onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE)
                                onDisconnectWithoutSaving()
                            },
                            modifier = Modifier.tvButtonFocus(),
                        ) { Text(stringResource(R.string.ui_exit_stream)) }
                    },
                    dismissButton = {
                        TextButton(
                            onClick = { onOpenSubMenu(StreamingActivity.StreamSubMenu.NONE) },
                            modifier = Modifier.tvButtonFocus(),
                        ) { Text(stringResource(R.string.ui_cancel)) }
                    },
                )
            }
            StreamingActivity.StreamSubMenu.NONE -> Unit
        }
    }
}

@Composable
private fun StreamControllerPortsOverlay(
    participants: List<StreamRoomParticipant>,
    connectedLocalGamepadCount: Int,
    statusNotice: String?,
    onSelectPort: (Int) -> Unit,
    onAssignHostLocalPorts: (StreamRoomParticipant) -> Unit,
    onBack: () -> Unit,
) {
    val firstPortFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { firstPortFocus.requestFocus() } }
    val waitingPlayers = remember(participants) { participants.filter { it.isWaiting } }
    val hostParticipant = remember(participants) { participants.firstOrNull { it.isHost } }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(440.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_controller_ports),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(R.string.ui_select_a_port_to_assign_it_to),
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(top = 4.dp),
            )
            if (waitingPlayers.isNotEmpty()) {
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = stringResource(R.string.ui_unassigned, waitingPlayers.joinToString(", ") { it.username }),
                    style = MaterialTheme.typography.labelMedium,
                    color = Color(0xFFFCA5A5),
                )
            }
            statusNotice?.let { notice ->
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = localizedMessage(notice),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.Romm300,
                )
            }
            Spacer(modifier = Modifier.height(16.dp))

            (1..4).forEach { port ->
                val holder = findPortHolder(participants, port)
                val label = if (holder != null) {
                    val hostTag = if (holder.isHost) " (Host)" else ""
                    stringResource(R.string.ui_port, port, holder.username + hostTag)
                } else {
                    stringResource(R.string.ui_port_unassigned, port)
                }
                val modifier = Modifier
                    .fillMaxWidth()
                    .then(if (port == 1) Modifier.focusRequester(firstPortFocus) else Modifier)
                if (holder != null) {
                    TvButton(onClick = { onSelectPort(port) }, modifier = modifier) {
                        Text(label)
                    }
                } else {
                    TvOutlinedButton(onClick = { onSelectPort(port) }, modifier = modifier) {
                        Text(label)
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            if (hostParticipant != null && connectedLocalGamepadCount >= 2) {
                val targetCount = connectedLocalGamepadCount.coerceAtMost(4)
                val allAssigned = (1..targetCount).all { hostParticipant.holdsPort(it) }
                val shortcutLabel = if (allAssigned) {
                    stringResource(R.string.ui_ports_1_assigned_to_host, targetCount)
                } else {
                    stringResource(R.string.ui_assign_ports_1_to_host_controllers, targetCount, targetCount)
                }
                Spacer(modifier = Modifier.height(4.dp))
                TvOutlinedButton(
                    onClick = { onAssignHostLocalPorts(hostParticipant) },
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Text(shortcutLabel)
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            Spacer(modifier = Modifier.height(4.dp))
            TvOutlinedButton(onClick = onBack, modifier = Modifier.fillMaxWidth()) {
                Text(stringResource(R.string.ui_back))
            }
        }
    }
}

@Composable
private fun StreamAssignPortOverlay(
    port: Int,
    participants: List<StreamRoomParticipant>,
    onAssign: (StreamRoomParticipant) -> Unit,
    onUnassign: (StreamRoomParticipant) -> Unit,
    onBack: () -> Unit,
) {
    val firstFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { firstFocus.requestFocus() } }
    val currentHolder = remember(participants, port) { findPortHolder(participants, port) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(440.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_assign_port, port),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = if (participants.isEmpty()) {
                    stringResource(R.string.ui_waiting_for_players_to_connect_to_the)
                } else {
                    stringResource(R.string.ui_choose_who_controls_player, port)
                },
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(top = 4.dp),
            )
            Spacer(modifier = Modifier.height(16.dp))

            participants.forEachIndexed { idx, participant ->
                val isCurrent = participant.holdsPort(port)
                val hostTag = if (participant.isHost) " (Host)" else ""
                val slotTag = formatParticipantSlotBadge(participant.slots, port)
                val label = "${participant.username}$hostTag$slotTag" + if (isCurrent) "  ✓" else ""
                val modifier = Modifier
                    .fillMaxWidth()
                    .then(if (idx == 0) Modifier.focusRequester(firstFocus) else Modifier)
                if (isCurrent) {
                    TvButton(onClick = { onAssign(participant) }, modifier = modifier) {
                        Text(label)
                    }
                } else {
                    TvOutlinedButton(onClick = { onAssign(participant) }, modifier = modifier) {
                        Text(label)
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            if (currentHolder != null) {
                TvOutlinedButton(
                    onClick = { onUnassign(currentHolder) },
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Text(stringResource(R.string.ui_unassign_port, port))
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            Spacer(modifier = Modifier.height(4.dp))
            TvOutlinedButton(
                onClick = onBack,
                modifier = Modifier
                    .fillMaxWidth()
                    .then(if (participants.isEmpty()) Modifier.focusRequester(firstFocus) else Modifier),
            ) {
                Text(stringResource(R.string.ui_back))
            }
        }
    }
}

@Composable
private fun StreamBitratePickerOverlay(
    selectedBitrateKbps: Int?,
    onSelect: (Int?) -> Unit,
    onBack: () -> Unit,
) {
    val selectedFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { selectedFocus.requestFocus() } }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(420.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_video_bitrate_3),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(R.string.ui_higher_bitrates_look_sharper_on_fast_lans),
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(top = 4.dp),
            )
            Spacer(modifier = Modifier.height(16.dp))

            STREAM_BITRATE_OPTIONS.forEach { option ->
                val isSelected = option.kbps == selectedBitrateKbps
                val modifier = Modifier
                    .fillMaxWidth()
                    .then(if (isSelected) Modifier.focusRequester(selectedFocus) else Modifier)
                if (isSelected) {
                    TvButton(onClick = { onSelect(option.kbps) }, modifier = modifier) {
                        Text("${localizedMessage(option.label)}  ✓")
                    }
                } else {
                    TvOutlinedButton(onClick = { onSelect(option.kbps) }, modifier = modifier) {
                        Text(localizedMessage(option.label))
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            Spacer(modifier = Modifier.height(4.dp))
            TvOutlinedButton(onClick = onBack, modifier = Modifier.fillMaxWidth()) {
                Text(stringResource(R.string.ui_back))
            }
        }
    }
}

@Composable
private fun StreamResolutionPickerOverlay(
    selectedResolution: StreamResolutionOption?,
    onSelect: (StreamResolutionOption) -> Unit,
    onBack: () -> Unit,
) {
    val activeOption = selectedResolution ?: STREAM_RESOLUTION_OPTIONS.first()
    val selectedFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { selectedFocus.requestFocus() } }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(420.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_stream_resolution),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(R.string.ui_choose_a_4_3_resolution_for_classic),
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(top = 4.dp),
            )
            Spacer(modifier = Modifier.height(16.dp))

            STREAM_RESOLUTION_OPTIONS.forEach { option ->
                val isSelected = option.width == activeOption.width && option.height == activeOption.height
                val modifier = Modifier
                    .fillMaxWidth()
                    .then(if (isSelected) Modifier.focusRequester(selectedFocus) else Modifier)
                if (isSelected) {
                    TvButton(onClick = { onSelect(option) }, modifier = modifier) {
                        Text("${localizedMessage(option.label)}  ✓")
                    }
                } else {
                    TvOutlinedButton(onClick = { onSelect(option) }, modifier = modifier) {
                        Text(localizedMessage(option.label))
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            Spacer(modifier = Modifier.height(4.dp))
            TvOutlinedButton(onClick = onBack, modifier = Modifier.fillMaxWidth()) {
                Text(stringResource(R.string.ui_back))
            }
        }
    }
}

@Composable
private fun StreamPauseShortcutOverlay(
    shortcut: StreamPauseShortcut,
    capturingSlot: BindingSlot?,
    captureState: ControllerBindingCaptureState,
    connectedDeviceName: String?,
    statusNotice: String?,
    onSelectSlot: (BindingSlot) -> Unit,
    onDismissCapture: () -> Unit,
    onClearCapture: () -> Unit,
    onResetDefault: () -> Unit,
    onDisableShortcut: () -> Unit,
    onBack: () -> Unit,
) {
    val primaryFocus = remember { FocusRequester() }
    val secondaryFocus = remember { FocusRequester() }
    var lastSelectedSlot by remember { mutableStateOf(BindingSlot.PRIMARY) }
    var wasCapturing by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        runCatching { primaryFocus.requestFocus() }
    }

    LaunchedEffect(capturingSlot) {
        if (capturingSlot == null && wasCapturing) {
            val target = if (lastSelectedSlot == BindingSlot.PRIMARY) primaryFocus else secondaryFocus
            runCatching { target.requestFocus() }
        }
        wasCapturing = capturingSlot != null
    }

    val primaryLabel = shortcut.primary?.let { localizedMessage(BindingLabelFormatter.label(it)) } ?: stringResource(R.string.ui_unmapped)
    val secondaryLabel = shortcut.secondary?.let { localizedMessage(BindingLabelFormatter.label(it)) } ?: stringResource(R.string.ui_unmapped)
    val activeDescription = localizedMessage(shortcut.actionDescription(BindingLabelFormatter::label))

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(440.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_pause_menu_shortcut),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            Text(
                text = stringResource(R.string.ui_active, activeDescription),
                style = MaterialTheme.typography.labelLarge,
                color = RommTvColors.Romm300,
                modifier = Modifier.padding(top = 4.dp),
            )
            Text(
                text = stringResource(R.string.ui_set_both_buttons_to_require_holding_two),
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(top = 4.dp),
            )
            statusNotice?.let { notice ->
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = localizedMessage(notice),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.Romm300,
                )
            }
            Spacer(modifier = Modifier.height(16.dp))

            TvOutlinedButton(
                onClick = {
                    lastSelectedSlot = BindingSlot.PRIMARY
                    onSelectSlot(BindingSlot.PRIMARY)
                },
                enabled = capturingSlot == null,
                modifier = Modifier
                    .fillMaxWidth()
                    .focusRequester(primaryFocus),
            ) {
                Text(stringResource(R.string.ui_primary_button_2, primaryLabel))
            }
            Spacer(modifier = Modifier.height(8.dp))

            TvOutlinedButton(
                onClick = {
                    lastSelectedSlot = BindingSlot.SECONDARY
                    onSelectSlot(BindingSlot.SECONDARY)
                },
                enabled = capturingSlot == null,
                modifier = Modifier
                    .fillMaxWidth()
                    .focusRequester(secondaryFocus),
            ) {
                Text(stringResource(R.string.ui_secondary_button_2, secondaryLabel))
            }
            Spacer(modifier = Modifier.height(12.dp))

            TvOutlinedButton(
                onClick = onResetDefault,
                enabled = capturingSlot == null,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(stringResource(R.string.ui_reset_to_default_l3_r3))
            }
            Spacer(modifier = Modifier.height(8.dp))

            TvOutlinedButton(
                onClick = onDisableShortcut,
                enabled = capturingSlot == null,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(stringResource(R.string.ui_disable_controller_shortcut))
            }
            Spacer(modifier = Modifier.height(12.dp))

            TvOutlinedButton(
                onClick = onBack,
                enabled = capturingSlot == null,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(stringResource(R.string.ui_back))
            }
        }

        capturingSlot?.let { slot ->
            ControllerCaptureDialog(
                controlLabel = stringResource(R.string.ui_pause_menu, localizedMessage(slot.displayName)),
                playerLabel = stringResource(R.string.ui_any_controller),
                captureState = captureState,
                connectedDeviceName = connectedDeviceName,
                onDismiss = onDismissCapture,
                onClear = onClearCapture,
            )
        }
    }
}

@Composable
private fun StreamSaveStatesOverlay(
    maxSlots: Int,
    statusNotice: String?,
    onSaveState: (Int) -> Unit,
    onLoadState: (Int) -> Unit,
    onBack: () -> Unit,
) {
    val firstFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { firstFocus.requestFocus() } }
    val slots = if (maxSlots > 0) (1..maxSlots.coerceAtMost(5)).toList() else listOf(1)

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black.copy(alpha = 0.72f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier = Modifier
                .padding(32.dp)
                .width(420.dp)
                .clip(RoundedCornerShape(16.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = stringResource(R.string.ui_live_save_states),
                style = MaterialTheme.typography.headlineSmall,
                color = RommTvColors.TextPrimary,
            )
            statusNotice?.let { notice ->
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = localizedMessage(notice),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.Romm300,
                )
            }
            Spacer(modifier = Modifier.height(16.dp))

            slots.forEachIndexed { idx, slot ->
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    TvOutlinedButton(
                        onClick = { onSaveState(slot) },
                        modifier = Modifier
                            .weight(1f)
                            .then(if (idx == 0) Modifier.focusRequester(firstFocus) else Modifier),
                    ) {
                        Text(stringResource(R.string.ui_save_2, slot))
                    }
                    TvOutlinedButton(
                        onClick = { onLoadState(slot) },
                        modifier = Modifier.weight(1f),
                    ) {
                        Text(stringResource(R.string.ui_load, slot))
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
            }

            Spacer(modifier = Modifier.height(4.dp))
            TvOutlinedButton(onClick = onBack, modifier = Modifier.fillMaxWidth()) {
                Text(stringResource(R.string.ui_back))
            }
        }
    }
}

/**
 * Native Android [AudioTrack] sink bridged into Selkies via `@JavascriptInterface`
 * (`window.RommNativeAudio`).
 *
 * Bypasses Chromium WebView's WebAudio `AudioWorklet` / `PushPullFIFO`, which suffers
 * severe 512ms periodic underflows (`requestedFrames=8192`) on ARMv7 Android TV devices
 * when H.265 video decoding runs concurrently. Receives decoded 48 kHz stereo PCM directly
 * from Selkies's Audio Decoder Worker and writes it to a native `USAGE_GAME` [AudioTrack]
 * on a dedicated `THREAD_PRIORITY_AUDIO` thread.
 */
internal class NativeStreamAudioBridge {
    // Keep software queue minimal (~30ms max for 10ms packets) so startup bursts or
    // slight clock drift never accumulate audible A/V lag.
    private val queue = java.util.concurrent.ArrayBlockingQueue<ByteArray>(3)
    private val running = AtomicBoolean(false)
    @Volatile
    private var volume = 1f
    @Volatile
    private var muted = false
    @Volatile
    private var audioTrack: AudioTrack? = null
    private var writerThread: Thread? = null

    @Synchronized
    private fun ensureStarted() {
        if (running.get()) return
        val sampleRate = 48_000
        val minBuf = AudioTrack.getMinBufferSize(
            sampleRate,
            AudioFormat.CHANNEL_OUT_STEREO,
            AudioFormat.ENCODING_PCM_16BIT,
        ).coerceAtLeast(3_840) // >= 20ms

        val track = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build(),
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(sampleRate)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                    .build(),
            )
            .setBufferSizeInBytes(minBuf)
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()

        // Trim the active write threshold well below deep-buffer minBuf (e.g. 12,312 frames /
        // 256.5ms on HDMI) down to ~2x HAL burst (~2,048 frames = 42.7ms) and lower the Android 12+
        // startThresholdInFrames so AudioTrack starts outputting after ~20ms instead of holding a
        // permanent quarter-second backlog for the entire session.
        val capacityFrames = track.bufferCapacityInFrames
        val desiredFrames = 2_048.coerceAtMost(capacityFrames)
        val setResult = track.setBufferSizeInFrames(desiredFrames)
        val effectiveFrames = if (setResult > 0) setResult else track.bufferSizeInFrames
        val appliedStartThreshold = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val targetStart = (effectiveFrames / 2).coerceIn(960.coerceAtMost(effectiveFrames), effectiveFrames)
            track.startThresholdInFrames = targetStart
            track.startThresholdInFrames
        } else {
            -1
        }

        track.setVolume(if (muted) 0f else volume)
        track.play()
        audioTrack = track
        running.set(true)

        writerThread = Thread({
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO)
            } catch (_: Exception) {}
            while (running.get()) {
                val chunk = try {
                    queue.poll(100, java.util.concurrent.TimeUnit.MILLISECONDS)
                } catch (_: InterruptedException) {
                    break
                } ?: continue
                val t = audioTrack ?: break
                try {
                    t.write(chunk, 0, chunk.size, AudioTrack.WRITE_BLOCKING)
                } catch (e: Exception) {
                    Log.w(TAG, "NativeStreamAudioBridge write failed", e)
                }
            }
        }, "romm-stream-audio").apply {
            isDaemon = true
            start()
        }
        Log.i(
            TAG,
            "NativeStreamAudioBridge started: 48000Hz stereo lowLatency minBuf=$minBuf " +
                "capacityFrames=$capacityFrames effectiveFrames=$effectiveFrames " +
                "startThreshold=$appliedStartThreshold",
        )
    }

    @JavascriptInterface
    fun pushPcm(base64Pcm16: String) {
        if (base64Pcm16.isEmpty()) return
        if (!running.get()) ensureStarted()
        val bytes = try {
            Base64.decode(base64Pcm16, Base64.DEFAULT)
        } catch (_: Exception) {
            return
        }
        if (bytes.isEmpty()) return
        // Bounded drop-oldest to cap latency if audio arrives faster than playback.
        while (!queue.offer(bytes)) {
            queue.poll()
        }
    }

    @JavascriptInterface
    fun setVolume(level: Float) {
        volume = level.coerceIn(0f, 1f)
        audioTrack?.let { runCatching { it.setVolume(if (muted) 0f else volume) } }
    }

    @JavascriptInterface
    fun setMute(isMuted: Boolean) {
        muted = isMuted
        audioTrack?.let { runCatching { it.setVolume(if (muted) 0f else volume) } }
    }

    @Synchronized
    fun release() {
        running.set(false)
        queue.clear()
        writerThread?.interrupt()
        writerThread = null
        audioTrack?.let { track ->
            runCatching {
                track.pause()
                track.flush()
                track.stop()
                track.release()
            }
        }
        audioTrack = null
    }
}

private val SELKIES_NONSTANDARD_DPAD_AXIS_REGEX = Regex(
    """if\(([A-Za-z_$][\w$]*)\.mapping!==([`'"])standard\2&&\1\.axes\.length>=6\)""",
)

/**
 * Patches `selkies-core.js` for Android WebView:
 *  1. Routes decoded 48 kHz stereo PCM audio directly to Android's native
 *     [NativeStreamAudioBridge] (`window.RommNativeAudio`), bypassing Chromium WebView's
 *     `AudioWorklet` / `PushPullFIFO` underflows on ARMv7 Android TV during H.265 decoding.
 *  2. Guards Selkies's non-standard `axes[4]`/`axes[5]` → D-pad synthesis behind
 *     `buttons.length < 16`: Android Chromium's `UnknownGamepadMappings` (with
 *     `ANDROID_UNKNOWN_GAMEPAD_EXTRA_AXES`) already maps D-pad hats into `buttons[12..15]`
 *     (`buttons.length` 16–17) while appending duplicate trigger axes (`AXIS_BRAKE`/`AXIS_GAS`)
 *     into `axes[4]`/`axes[5]`, which otherwise caused L2/R2 on USB-C/HID gamepads (e.g.
 *     GameSir X2 Type-C) to fire phantom D-pad Right/Down presses.
 */
internal fun patchSelkiesAudioBufferForAndroidTv(js: String): String {
    if (!js.contains("AudioFrameProcessor") || !js.contains("MAX_BUFFER_PACKETS")) return js
    val nativeBridgeFn =
        """(function(){try{if(!document.getElementById("romm-hide-selkies-ui")){var st=document.createElement("style");st.id="romm-hide-selkies-ui";st.textContent="#dashboard-root{display:none!important;visibility:hidden!important;pointer-events:none!important;}html,body,canvas,video{cursor:none!important;}body>canvas[style*=\"999999\"]{display:none!important;visibility:hidden!important;}";(document.head||document.documentElement).appendChild(st);}}catch(e){}})();""" +
            """const __rommNativeAudio=()=>{try{return window.RommNativeAudio||(window.parent&&window.parent.RommNativeAudio)||null}catch(e){return null}};""" +
            """const __rommPushPcm=(buf)=>{const na=__rommNativeAudio();if(!na||!buf)return false;const f=new Float32Array(buf);const b=new Uint8Array(f.length*2);for(let i=0;i<f.length;i++){let s=f[i];if(s>1)s=1;else if(s<-1)s=-1;const v=s<0?(s*32768)|0:(s*32767)|0;b[i*2]=v&255;b[i*2+1]=(v>>8)&255;}let str="";const CHUNK=8192;for(let i=0;i<b.length;i+=CHUNK){str+=String.fromCharCode.apply(null,b.subarray(i,i+CHUNK));}na.pushPcm(btoa(str));return true;};"""

    val patched = (nativeBridgeFn + js)
        .replace(
            "async updateServerCursor(e){",
            "async updateServerCursor(e){if(this.cursorDiv)this.cursorDiv.style.display=`none`;if(this.element)this.element.style.setProperty(`cursor`,`none`,`important`);return;",
        )
        .replace(
            "function be(){if(!s||!y)return;",
            "function be(){if(__rommNativeAudio()){return}if(!s||!y)return;",
        )
        .replace(
            "_.gain.value=v,",
            "_.gain.value=__rommNativeAudio()?0:v,",
        )
        .replace(
            "else if(t===`decodedAudioData`){let t=e.data.pcmBuffer;t&&y&&h&&h.state===`running`&&window.currentAudioBufferDuration<80&&y.postMessage(e.data.quiet?{audioData:t,quiet:!0}:{audioData:t},[t])}",
            "else if(t===`decodedAudioData`){let t=e.data.pcmBuffer;if(t&&!__rommPushPcm(t)&&y&&h&&h.state===`running`&&window.currentAudioBufferDuration<550){y.postMessage(e.data.quiet?{audioData:t,quiet:!0}:{audioData:t},[t])}}",
        )
        .replace(
            "_.gain.setValueAtTime(v,h.currentTime)",
            "(__rommNativeAudio()?(__rommNativeAudio().setMute(false),__rommNativeAudio().setVolume(v)):_.gain.setValueAtTime(v,h.currentTime))",
        )
        .replace(
            "_.gain.setValueAtTime(0,h.currentTime)",
            "(__rommNativeAudio()?__rommNativeAudio().setMute(true):_.gain.setValueAtTime(0,h.currentTime))",
        )
        .replace("this.TARGET_MIN = 2;", "this.TARGET_MIN = packets(260);")
        .replace("this.TARGET_MAX = 1 + packets(50);", "this.TARGET_MAX = 1 + packets(380);")
        .replace("this.MAX_BUFFER_PACKETS = this.TARGET_MAX + packets(20);", "this.MAX_BUFFER_PACKETS = this.TARGET_MAX + packets(200);")
        .replace("window.currentAudioBufferDuration<80", "window.currentAudioBufferDuration<550")
        .replace("window.currentAudioBufferDuration>=80", "window.currentAudioBufferDuration>=550")

    return SELKIES_NONSTANDARD_DPAD_AXIS_REGEX.replace(patched) { m ->
        val ident = m.groupValues[1]
        val quote = m.groupValues[2]
        "if($ident.mapping!==${quote}standard${quote}&&$ident.axes.length>=6&&$ident.buttons.length<16)"
    }
}

@SuppressLint("SetJavaScriptEnabled")
@Composable
private fun StreamWebViewContainer(
    roomUrl: String,
    initialRumbleEnabled: Boolean,
    httpClient: okhttp3.OkHttpClient,
    nativeAudioBridge: NativeStreamAudioBridge,
    multiplayerBridge: Any,
    onWebViewCreated: (WebView) -> Unit,
    onStreamPageReady: () -> Unit,
) {
    var lastLoadedUrl by remember { mutableStateOf<String?>(null) }

    AndroidView(
        modifier = Modifier.fillMaxSize(),
        factory = { context ->
            WebView(context).apply {
                layoutParams = ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT,
                )
                setBackgroundColor(AndroidColor.BLACK)
                isFocusable = true
                isFocusableInTouchMode = true
                addJavascriptInterface(nativeAudioBridge, "RommNativeAudio")
                addJavascriptInterface(multiplayerBridge, "RommMultiplayerBridge")
                if (WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)) {
                    WebViewCompat.addDocumentStartJavaScript(
                        this,
                        MULTIPLAYER_ROOM_HOOK_JS,
                        setOf("*"),
                    )
                    WebViewCompat.addDocumentStartJavaScript(
                        this,
                        StreamRumbleSafeguard.buildDocumentStartScript(initialEnabled = initialRumbleEnabled),
                        setOf("*"),
                    )
                }
                // Do NOT force LAYER_TYPE_HARDWARE on WebView: the activity window is already
                // hardware-accelerated, and forcing an offscreen hardware layer breaks WebCodecs /
                // WebRTC / canvas video surfaces inside Selkies on Android TV (black screen).

                val cm = CookieManager.getInstance()
                cm.setAcceptCookie(true)
                cm.setAcceptThirdPartyCookies(this, true)

                settings.apply {
                    javaScriptEnabled = true
                    domStorageEnabled = true
                    mediaPlaybackRequiresUserGesture = false
                    useWideViewPort = true
                    loadWithOverviewMode = true
                    mixedContentMode = WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE
                    cacheMode = WebSettings.LOAD_DEFAULT
                    userAgentString = userAgentString.replace("; wv)", ")")
                }

                webChromeClient = object : WebChromeClient() {
                    override fun onPermissionRequest(request: PermissionRequest?) {
                        // Selkies audio/WebRTC stream playback may request protected media or audio output.
                        request?.grant(request.resources)
                    }

                    override fun onConsoleMessage(consoleMessage: ConsoleMessage?): Boolean {
                        consoleMessage?.let {
                            Log.d(TAG, "WebView[${it.messageLevel()}]: ${it.message()} (${it.sourceId()}:${it.lineNumber()})")
                        }
                        return true
                    }
                }

                webViewClient = object : WebViewClient() {
                    override fun shouldInterceptRequest(
                        view: WebView?,
                        request: WebResourceRequest?,
                    ): WebResourceResponse? {
                        val url = request?.url?.toString() ?: return super.shouldInterceptRequest(view, request)
                        if (request.method.equals("GET", ignoreCase = true) &&
                            url.substringBefore('?').endsWith("/selkies-core.js")
                        ) {
                            try {
                                val req = okhttp3.Request.Builder().url(url).get().build()
                                httpClient.newCall(req).execute().use { resp ->
                                    if (resp.isSuccessful) {
                                        val body = resp.body?.string()
                                        if (body != null) {
                                            val patched = patchSelkiesAudioBufferForAndroidTv(body)
                                            Log.i(TAG, "Patched selkies-core.js audio buffer for Android TV WebView (changed=${patched != body})")
                                            return WebResourceResponse(
                                                "application/javascript",
                                                "utf-8",
                                                200,
                                                "OK",
                                                mapOf(
                                                    "Access-Control-Allow-Origin" to "*",
                                                    "Cache-Control" to "no-store",
                                                ),
                                                patched.byteInputStream(Charsets.UTF_8),
                                            )
                                        }
                                    }
                                }
                            } catch (e: Exception) {
                                Log.w(TAG, "Failed to intercept/patch selkies-core.js; falling back to default load", e)
                            }
                        }
                        return super.shouldInterceptRequest(view, request)
                    }

                    override fun onPageFinished(view: WebView?, url: String?) {
                        super.onPageFinished(view, url)
                        Log.i(TAG, "Stream WebView loaded: $url")
                        // Hide Selkies / Webstation overlay chrome (purple sidebar handle,
                        // floating keyboard button, chat/video strips) so only the full-screen
                        // game canvas renders inside our native streaming Activity.
                        view?.evaluateJavascript(HIDE_SELKIES_UI_JS, null)
                        view?.requestFocus()
                        onStreamPageReady()
                    }

                    override fun onReceivedError(
                        view: WebView?,
                        request: WebResourceRequest?,
                        error: WebResourceError?,
                    ) {
                        Log.w(TAG, "Stream WebView error on ${request?.url}: ${error?.description}")
                    }
                }

                onWebViewCreated(this)
                lastLoadedUrl = roomUrl
                loadUrl(roomUrl)
                requestFocus()
            }
        },
        update = { webView ->
            if (lastLoadedUrl != roomUrl) {
                lastLoadedUrl = roomUrl
                webView.loadUrl(roomUrl)
            }
        },
    )
}
